// See bridge.h.
#include "bridge.h"

#include "enet_link.h"
#include "game_messages.h"

#include <enet/enet.h>

#include <algorithm>
#include <chrono>
#include <random>

namespace bridge {

using namespace cmr2;
using lan::Reader;
using lan::Writer;

namespace {

int64_t NowMs()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

bool IsLoopback(uint32_t host) // network byte order
{
    return reinterpret_cast<const uint8_t *>(&host)[0] == 127;
}

uint32_t Loopback()
{
    ENetAddress a = {};
    enet_address_set_host_ip(&a, "127.0.0.1");
    return a.host;
}

thread_local Bridge *t_bridge = nullptr;

void SendRaw(ENetHost *host, uint32_t address, uint16_t port, const Bytes &data)
{
    ENetAddress to = {};
    to.host = address;
    to.port = port;
    ENetBuffer buffer;
    buffer.data = const_cast<uint8_t *>(data.data());
    buffer.dataLength = data.size();
    enet_socket_send(host->socket, &to, &buffer, 1);
}

void SendPacket(ENetPeer *peer, const Bytes &data, bool reliable)
{
    if (!peer)
        return;
    ENetPacket *p = enet_packet_create(data.data(), data.size(),
                                       reliable ? ENET_PACKET_FLAG_RELIABLE : ENET_PACKET_FLAG_UNRELIABLE_FRAGMENT);
    if (p && enet_peer_send(peer, reliable ? 0 : 1, p) < 0)
        enet_packet_destroy(p);
}

void SetTimeouts(ENetPeer *peer)
{
    enet_peer_timeout(peer, 32, 5000, 10000); // as the game's own connections
}

// CMR2's DirectPlay application GUID {1BFF2D87-4CB7-11D2-B14C-0060084E01E0},
// in the byte order of a Windows GUID (as the game stores it).
Guid Cmr2Application()
{
    static const uint8_t bytes[16] = {0x87, 0x2D, 0xFF, 0x1B, 0xB7, 0x4C, 0xD2, 0x11,
                                      0xB1, 0x4C, 0x00, 0x60, 0x08, 0x4E, 0x01, 0xE0};
    Guid g;
    std::memcpy(g.b, bytes, 16);
    return g;
}

const uint32_t kPasswordRequired = proto::kSessionPasswordRequired;
const uint32_t kNotAvailable = proto::kSessionJoinDisabled | proto::kSessionNewPlayersDisabled;

uint32_t RejectCode(proto::Reason reason)
{
    switch (reason) {
    case proto::Reason::WrongPassword: return lan::kErrInvalidPassword;
    case proto::Reason::RoomFull:
    case proto::Reason::JoinDisabled: return lan::kErrNoNewPlayers;
    case proto::Reason::NoSuchRoom: return lan::kErrNoConnection;
    default: return lan::kErrAccessDenied;
    }
}

Bytes PlayerData(const Bytes &data)
{
    Bytes d = data;
    if (d.size() > proto::kMaxPlayerData)
        d.resize(proto::kMaxPlayerData);
    return d;
}

} // namespace

struct Bridge::Proxy {
    ENetHost *host = nullptr;
    ENetPeer *peer = nullptr;
    uint32_t client = 0;       // server client id of the remote machine (0 = not known)
    uint8_t machine = 0;       // its machine id in the game's session
    uint8_t resumeMachine = 0; // RESUME this machine instead of JOIN (after a migration)
    enum State { Connecting, Waiting, Joined, Closed } state = Connecting;
    uint32_t token = 0;        // JoinCheck to answer when the game decides
    std::string password;      // the joiner's password (JoinCheck)
    int64_t since = 0;
    uint16_t nextPlayer = 1;
    std::set<uint32_t> players;                 // server ids of its remote players
    std::vector<proto::Player> queued;          // to add once joined
};

Bridge::Bridge(Config config) : m_config(std::move(config)), m_application(Cmr2Application()) {}

Bridge::~Bridge()
{
    Stop();
}

void Bridge::Log(const std::string &line)
{
    if (m_config.log)
        m_config.log(line);
}

void Bridge::Verbose(const std::string &line)
{
    if (m_config.verbose)
        Log("  " + line);
}

void Bridge::TrafficReport(int64_t now)
{
    if (!m_config.verbose || now - m_lastTraffic < 5000)
        return;
    m_lastTraffic = now;
    uint64_t directIn = m_server ? m_server->Direct().received : 0;
    uint64_t directOut = m_server ? m_server->Direct().sent : 0;
    if (directIn < m_directInBase || directOut < m_directOutBase)
        m_directInBase = m_directOutBase = 0; // a new server connection
    if (m_fromGame || m_toGame || m_fromServer)
        Verbose("traffic in 5 s: game->bridge " + std::to_string(m_fromGame) + ", bridge->game " +
                std::to_string(m_toGame) + ", from other players " + std::to_string(m_fromServer) +
                " messages (directly: in " + std::to_string(directIn - m_directInBase) + ", out " +
                std::to_string(directOut - m_directOutBase) + ")");
    m_fromGame = m_toGame = m_fromServer = 0;
    m_directInBase = directIn;
    m_directOutBase = directOut;
}

bool Bridge::Start(std::string &error)
{
    if (!EnsureEnet()) {
        error = "network initialization failed";
        return false;
    }
    std::string host;
    uint16_t port = 0;
    if (!ParseServerAddress(m_config.server, host, port)) {
        error = "no valid server address (\"" + m_config.server + "\")";
        return false;
    }
    ENetAddress address = {};
    address.host = Loopback(); // only this computer's game can use the bridge
    address.port = m_config.port;
    m_face = enet_host_create(&address, 16, 2, 0, 0);
    if (!m_face) {
        error = "cannot open 127.0.0.1:" + std::to_string(m_config.port) + " (another bridge running?)";
        return false;
    }
    m_face->intercept = &Bridge::Intercept;
    Log("bridge on 127.0.0.1:" + std::to_string(m_config.port) + ", server " + m_config.server + ", game port " +
        std::to_string(m_config.gamePort));
    return true;
}

void Bridge::Stop()
{
    if (m_mode == Mode::Joined && m_game) {
        enet_peer_disconnect(m_game, 0);
        enet_host_flush(m_face);
    }
    CloseAllProxies();
    if (m_server && m_server->InRoom())
        m_server->LeaveRoom();
    m_server.reset();
    if (m_face) {
        enet_host_destroy(m_face);
        m_face = nullptr;
    }
}

bool Bridge::ServerConnected() const
{
    return m_server && m_server->Connected();
}

// ---- server ----------------------------------------------------------------------------------

bool Bridge::NeedServer(int64_t now) const
{
    return m_mode != Mode::Idle || now - m_lastGameSearch < 10000 || now - m_wantServer < 10000;
}

void Bridge::EnsureServer(int64_t now)
{
    bool needed = NeedServer(now);
    if (needed)
        m_lastNeeded = now;
    if (m_server && m_server->Connected()) {
        if (!needed && now - m_lastNeeded > 60000) {
            Log("the game is not using the network: leaving the server");
            m_server.reset();
        }
        return;
    }
    if (m_server)
        OnServerLost();
    if (!needed || now < m_nextServerTry)
        return;
    m_nextServerTry = now + 5000;
    auto session = std::make_unique<ClientSession>(NewEnetLink(m_config.server), proto::ClientKind::OpenCMR2,
                                                   m_application);
    session->EnableDirect(m_config.direct);
    session->SetLog([this](const std::string &line) { Log(line); });
    std::string error;
    if (session->Connect(3000, error) != Result::Ok) {
        if (!m_serverWarned)
            Log("cannot connect to the server " + m_config.server + ": " + error + " (trying again)");
        m_serverWarned = true;
        return;
    }
    m_server = std::move(session);
    m_serverWarned = false;
    m_lastRoomRequest = -100000;
    Log("connected to the server " + m_server->GetLink().Describe());
}

void Bridge::OnServerLost()
{
    Log("lost the server");
    if (m_mode == Mode::Joined && m_game) {
        // The game takes it as losing its session: a machine list without it,
        // then its host hangs up.
        Writer w;
        w.U8(lan::OP_MACHINES);
        lan::PutMachines(w, {lan::Machine{kBridgeMachine, 0, 0}});
        SendGame(w, true);
        enet_peer_disconnect_later(m_game, 0); // after the machine list has gone out
        m_game = nullptr;
    }
    CloseAllProxies();
    ResetSession();
    m_server.reset();
    m_nextServerTry = NowMs() + 2000;
}

void Bridge::ServerEvents()
{
    m_server->Poll();
    while (m_server && m_server->HasEvents()) {
        Event e = m_server->FrontEvent();
        m_server->PopEvent();
        switch (e.type) {
        case Event::SessionLost:
            Log("the server closed the room");
            if (m_mode == Mode::Joined && m_game) {
                Writer w;
                w.U8(lan::OP_MACHINES);
                lan::PutMachines(w, {lan::Machine{kBridgeMachine, 0, 0}});
                SendGame(w, true);
                enet_peer_disconnect_later(m_game, 0); // after the machine list has gone out
                m_game = nullptr;
            }
            CloseAllProxies();
            ResetSession();
            break;
        case Event::PlayerAdded: {
            if (m_ours.count(e.player.id))
                break;
            if (e.owner)
                m_owner[e.player.id] = e.owner;
            if (m_mode == Mode::Joined) {
                uint8_t vm = VirtualMachineFor(e.player.id);
                if (!vm) {
                    Log("too many players for the game's session; one is not shown");
                    break;
                }
                uint32_t local = uint32_t(vm) << 16 | 1;
                Map(e.player.id, local);
                SendMachines();
                lan::Player p;
                p.id = local;
                p.machine = vm;
                p.shortName = e.player.shortName;
                p.longName = e.player.longName;
                p.data = e.player.data;
                Writer w;
                w.U8(lan::OP_PLAYER_ADD);
                lan::PutPlayer(w, p);
                SendGame(w, true);
            } else if (m_mode == Mode::Hosting) {
                Proxy *p = e.owner ? ProxyOf(e.owner) : nullptr;
                if (!p)
                    p = NewProxy(e.owner, 0); // joined through the server's password check
                if (p)
                    AddRemoteToProxy(*p, e.player);
            }
            break;
        }
        case Event::PlayerRemoved: {
            uint32_t local = LocalOf(e.player.id);
            if (m_mode == Mode::Joined && local) {
                Writer w;
                w.U8(lan::OP_PLAYER_REMOVE);
                w.U32(local);
                SendGame(w, true);
                m_virtual.erase(uint8_t(local >> 16));
                SendMachines();
            } else if (m_mode == Mode::Hosting && local) {
                if (Proxy *p = ProxyForPlayer(e.player.id)) {
                    Writer w;
                    w.U8(lan::OP_PLAYER_REMOVE);
                    w.U32(local);
                    ProxySend(*p, w, true);
                    p->players.erase(e.player.id);
                }
            }
            Unmap(e.player.id);
            m_owner.erase(e.player.id);
            break;
        }
        case Event::PlayerData: {
            uint32_t local = LocalOf(e.from);
            if (m_ours.count(e.from) || !local)
                break; // the server echoes our own changes
            Writer w;
            w.U8(lan::OP_PLAYER_DATA);
            w.U32(local);
            w.Blob(e.data);
            if (m_mode == Mode::Joined)
                SendGame(w, true);
            else if (Proxy *p = ProxyForPlayer(e.from))
                ProxySend(*p, w, true);
            break;
        }
        case Event::SessionDesc:
            if (m_mode == Mode::Joined) {
                m_room = e.desc;
                Writer w;
                w.U8(lan::OP_SESSION_DESC);
                lan::PutDesc(w, LanDescFromRoom(e.desc), true);
                SendGame(w, true);
            }
            break;
        case Event::Host:
            if (m_mode == Mode::Joined)
                MakeGameHost();
            break;
        case Event::Data:
            DeliverServerData(e);
            break;
        case Event::JoinCheck:
            if (m_mode == Mode::Hosting && m_hostChecks) {
                Proxy *p = NewProxy(e.owner, 0);
                if (p) {
                    p->token = e.token;
                    p->password = e.password;
                } else {
                    m_server->AnswerJoin(e.token, false);
                }
            } else {
                m_server->AnswerJoin(e.token, false);
            }
            break;
        case Event::MemberLeft:
            if (Proxy *p = ProxyOf(e.owner))
                CloseProxy(*p, false);
            break;
        }
    }
}

void Bridge::DeliverServerData(const Event &e)
{
    ++m_fromServer;
    if (m_ours.count(e.from))
        return;
    if (const char *why = CheckGameMessage(e.data.data(), e.data.size(), m_room.user[0])) {
        Log(std::string("game message refused: ") + why);
        return;
    }
    uint32_t from = LocalOf(e.from);
    uint32_t to = e.to ? LocalOf(e.to) : 0;
    if (!from || (e.to && !to))
        return;
    Writer w;
    w.U8(lan::OP_DATA);
    w.U8(uint8_t(from >> 16));
    w.U32(from);
    w.U32(to);
    w.Raw(e.data.data(), e.data.size());
    if (m_mode == Mode::Joined) {
        SendGame(w, e.guaranteed);
    } else if (m_mode == Mode::Hosting) {
        Proxy *p = ProxyForPlayer(e.from);
        if (p && p->state == Proxy::Joined)
            ProxySend(*p, w, e.guaranteed);
    }
}

// ---- the game's side: search and joining -----------------------------------------------------

int Bridge::Intercept(ENetHost *host, ENetEvent *)
{
    Bridge *self = t_bridge;
    if (!self || host->receivedDataLength < 6 || std::memcmp(host->receivedData, lan::kMagic, 4) != 0)
        return 0;
    self->HandleRaw(host->receivedData, host->receivedDataLength, host->receivedAddress.host,
                    host->receivedAddress.port);
    return 1;
}

void Bridge::HandleRaw(const uint8_t *data, size_t size, uint32_t address, uint16_t port)
{
    if (!IsLoopback(address))
        return;
    Reader r(data + 4, size - 4);
    uint8_t kind = r.U8();
    if (r.U8() != lan::kProtocol)
        return;
    if (kind == lan::kQuery) {
        uint32_t nonce = r.U32();
        Guid application = r.Id();
        if (!r.Ok())
            return;
        m_lastGameSearch = NowMs();
        ReplyRooms(nonce, application, address, port);
    } else if (kind == lan::kReply) {
        uint32_t nonce = r.U32();
        lan::Desc d;
        if (nonce == 0 || nonce != m_queryNonce || !lan::GetDesc(r, d))
            return;
        bool passwordRequired = r.U8() != 0;
        if (r.Ok())
            GameHosts(d, passwordRequired, port);
    }
}

void Bridge::ReplyRooms(uint32_t nonce, const Guid &application, uint32_t address, uint16_t port)
{
    if (!ServerConnected())
        return;
    for (const proto::SessionDesc &room : m_server->Rooms()) {
        if (!application.IsNull() && room.application != application)
            continue;
        if (m_mode != Mode::Idle && room.instance == m_room.instance)
            continue; // the game's own session
        if (room.flags & kNotAvailable)
            continue; // like DirectPlay's "available sessions only"
        Writer w = lan::Raw(lan::kReply);
        w.U32(nonce);
        lan::Desc d = LanDescFromRoom(room);
        d.password.clear();
        lan::PutDesc(w, d, false);
        w.U8((room.flags & kPasswordRequired) ? 1 : 0);
        SendRaw(m_face, address, port, w.Out());
    }
}

void Bridge::ServiceFace()
{
    t_bridge = this;
    ENetEvent event;
    while (enet_host_service(m_face, &event, 0) > 0) {
        switch (event.type) {
        case ENET_EVENT_TYPE_CONNECT:
            Verbose("game connection from port " + std::to_string(event.peer->address.port));
            if (!IsLoopback(event.peer->address.host)) {
                enet_peer_disconnect_now(event.peer, 0);
                break;
            }
            SetTimeouts(event.peer);
            m_pending[event.peer] = NowMs();
            break;
        case ENET_EVENT_TYPE_RECEIVE:
            if (event.packet->dataLength > 0)
                FaceReceive(event.peer, event.packet->data, event.packet->dataLength, event.channelID);
            enet_packet_destroy(event.packet);
            break;
        case ENET_EVENT_TYPE_DISCONNECT:
            Verbose("game connection from port " + std::to_string(event.peer->address.port) + " closed (" +
                    (event.peer == m_game ? "the joined game" : m_pending.count(event.peer) ? "no join yet" : "other") +
                    ", round trip " + std::to_string(event.peer->roundTripTime) + " ms)");
            m_pending.erase(event.peer);
            if (event.peer == m_game)
                GameGone();
            break;
        default:
            break;
        }
    }
    t_bridge = nullptr;
}

void Bridge::FaceReceive(ENetPeer *peer, const uint8_t *data, size_t size, uint8_t channel)
{
    ++m_fromGame;
    if (peer == m_game) {
        GameMessage(data, size, channel);
        return;
    }
    if (!m_pending.count(peer))
        return;
    Reader r(data + 1, size - 1);
    if (data[0] == lan::OP_JOIN) {
        GameJoin(peer, r);
    } else {
        Writer w;
        w.U8(lan::OP_REJECT);
        w.U32(lan::kErrAccessDenied);
        SendPacket(peer, w.Out(), true);
    }
}

void Bridge::GameJoin(ENetPeer *peer, Reader &r)
{
    uint8_t version = r.U8();
    Guid instance = r.Id();
    std::string password = lan::GetStr(r, lan::kMaxText);
    auto reject = [&](uint32_t code) {
        Writer w;
        w.U8(lan::OP_REJECT);
        w.U32(code);
        SendPacket(peer, w.Out(), true);
        m_pending[peer] = NowMs() - 4000; // the game hangs up; dropped in a second otherwise
    };
    if (!r.Ok() || version != lan::kProtocol)
        return reject(lan::kErrAccessDenied);
    if (m_mode != Mode::Idle || !ServerConnected())
        return reject(lan::kErrNoConnection);
    Result result = m_server->JoinRoom(instance, password, m_config.timeoutMs);
    if (result != Result::Ok) {
        Log(std::string("the game's join refused by the server: ") +
            (result == Result::Rejected ? proto::ReasonName(m_server->LastReject()) : "no answer"));
        return reject(result == Result::Rejected ? RejectCode(m_server->LastReject()) : lan::kErrNoConnection);
    }
    m_pending.erase(peer);
    m_game = peer;
    m_gamePortSeen = peer->address.port;
    m_mode = Mode::Joined;
    m_room = m_server->Session();

    std::vector<lan::Player> players;
    for (const proto::Player &sp : m_server->Players()) {
        uint8_t vm = VirtualMachineFor(sp.id);
        if (!vm)
            continue;
        lan::Player p;
        p.id = uint32_t(vm) << 16 | 1;
        p.machine = vm;
        p.shortName = sp.shortName;
        p.longName = sp.longName;
        p.data = sp.data;
        Map(sp.id, p.id);
        players.push_back(p);
    }
    Writer w;
    w.U8(lan::OP_ACCEPT);
    lan::PutDesc(w, LanDescFromRoom(m_room), true);
    w.U8(kBridgeMachine);
    w.U8(kGameMachine);
    lan::PutMachines(w, Machines());
    w.U16(uint16_t(players.size()));
    for (const lan::Player &p : players)
        lan::PutPlayer(w, p);
    SendGame(w, true);
    Log("the game joined the room \"" + m_room.name + "\" (" + std::to_string(players.size()) + " players there)");
}

std::vector<lan::Machine> Bridge::Machines() const
{
    std::vector<lan::Machine> list;
    list.push_back({kBridgeMachine, 0, 0});
    if (m_game)
        list.push_back({kGameMachine, m_game->address.host, m_game->address.port});
    for (const auto &v : m_virtual)
        list.push_back({v.first, 0, 0});
    return list;
}

void Bridge::SendMachines()
{
    Writer w;
    w.U8(lan::OP_MACHINES);
    lan::PutMachines(w, Machines());
    SendGame(w, true);
}

uint8_t Bridge::VirtualMachineFor(uint32_t serverPlayer)
{
    for (uint8_t id = 3; id < lan::kMaxMachines; ++id) {
        if (!m_virtual.count(id)) {
            m_virtual[id] = serverPlayer;
            return id;
        }
    }
    return 0;
}

void Bridge::GameMessage(const uint8_t *data, size_t size, uint8_t channel)
{
    if (!ServerConnected())
        return;
    Reader r(data + 1, size - 1);
    switch (data[0]) {
    case lan::OP_PLAYER_ADD: {
        lan::Player p;
        if (!lan::GetPlayer(r, p) || p.machine != kGameMachine || ServerOf(p.id))
            break;
        uint32_t id = 0;
        if (m_server->CreatePlayer(p.shortName, p.longName, PlayerData(p.data), m_config.timeoutMs, id) ==
            Result::Ok) {
            Map(id, p.id);
            m_ours.insert(id);
        } else {
            Log("the server refused the game's player");
        }
        break;
    }
    case lan::OP_PLAYER_REMOVE: {
        uint32_t server = ServerOf(r.U32());
        if (r.Ok() && server && m_ours.count(server)) {
            m_server->DestroyPlayer(server);
            m_ours.erase(server);
            Unmap(server);
        }
        break;
    }
    case lan::OP_PLAYER_DATA: {
        uint32_t server = ServerOf(r.U32());
        Bytes blob = r.Blob(lan::kMaxPlayerData);
        if (r.Ok() && server && m_ours.count(server))
            m_server->SetPlayerData(server, PlayerData(blob));
        break;
    }
    case lan::OP_DATA: {
        r.U8(); // origin
        uint32_t from = ServerOf(r.U32());
        uint32_t toLocal = r.U32();
        uint32_t to = toLocal ? ServerOf(toLocal) : 0;
        if (r.Ok() && size >= 10 && from && m_ours.count(from) && (!toLocal || to))
            m_server->SendData(from, to, channel == 0, data + 10, size - 10);
        break;
    }
    default:
        break;
    }
}

void Bridge::SendGame(const Writer &w, bool reliable)
{
    ++m_toGame;
    SendPacket(m_game, const_cast<Writer &>(w).Out(), reliable);
}

void Bridge::GameGone()
{
    m_game = nullptr;
    if (m_mode == Mode::Joined) {
        Log("the game left the room");
        if (m_server && m_server->InRoom())
            m_server->LeaveRoom();
        ResetSession();
    }
}

// The server made the bridge the room's host: the game must become the host
// of its LAN session. Its host (the bridge) hangs up, so the game runs its own
// migration: the bridge's machine goes and the lowest one left - the game's -
// becomes the host. The other players' machines then come back as proxies.
void Bridge::MakeGameHost()
{
    if (!m_game)
        return;
    Log("the server made this machine the room's host: the game becomes the host");
    uint16_t port = m_game->address.port;
    std::map<uint8_t, uint32_t> machines = m_virtual;
    enet_peer_disconnect(m_game, 0);
    m_game = nullptr;
    m_virtual.clear();
    m_mode = Mode::Hosting;
    m_hostChecks = false; // the server checks passwords of this (normal) room
    m_hostedInstance = m_room.instance;
    m_hostedDesc = LanDescFromRoom(m_room);
    m_hostedPassword = m_room.password;
    m_hostedPasswordRequired = !m_room.password.empty();
    m_gamePortSeen = port;
    m_lastHostedReply = NowMs() + 5000; // time for the game's migration
    for (const auto &m : machines) {
        auto owner = m_owner.find(m.second);
        Proxy *p = NewProxy(owner == m_owner.end() ? 0 : owner->second, m.first);
        if (!p)
            continue;
        p->players.insert(m.second);
        p->nextPlayer = 2;
    }
}

// ---- the game's side: hosting ----------------------------------------------------------------

void Bridge::QueryGame(int64_t now)
{
    if (m_mode == Mode::Joined || now - m_lastGameQuery < 1000)
        return;
    m_lastGameQuery = now;
    static std::mt19937 rng{std::random_device{}()};
    m_queryNonce = uint32_t(rng()) | 1;
    Writer w = lan::Raw(lan::kQuery);
    w.U32(m_queryNonce);
    w.Id(m_application);
    SendRaw(m_face, Loopback(), m_config.gamePort, w.Out());
    if (m_gamePortSeen && m_gamePortSeen != m_config.gamePort)
        SendRaw(m_face, Loopback(), m_gamePortSeen, w.Out());
}

void Bridge::GameHosts(const lan::Desc &desc, bool passwordRequired, uint16_t port)
{
    if (m_mode == Mode::Joined)
        return;
    if (!ServerConnected()) {
        m_wantServer = NowMs(); // connect, the next answer opens the room
        return;
    }
    int64_t now = NowMs();
    if (m_mode == Mode::Hosting) {
        if (desc.instance != m_hostedInstance) {
            StopHosting("the game hosts another session");
        } else {
            m_gamePortSeen = port;
            m_lastHostedReply = (std::max)(m_lastHostedReply, now);
            bool changed = desc.name != m_hostedDesc.name || desc.maxPlayers != m_hostedDesc.maxPlayers ||
                           desc.flags != m_hostedDesc.flags || passwordRequired != m_hostedPasswordRequired ||
                           std::memcmp(desc.user, m_hostedDesc.user, sizeof(desc.user)) != 0;
            if (changed && !Primary()) { // with a proxy the game's SESSION_DESC tells us
                std::string password = m_hostedDesc.password;
                m_hostedDesc = desc;
                m_hostedDesc.password = password;
                m_hostedPasswordRequired = passwordRequired;
                m_server->SetSessionDesc(RoomFromLan(m_hostedDesc, passwordRequired));
            }
            return;
        }
    }
    m_gamePortSeen = port;
    proto::SessionDesc room = RoomFromLan(desc, passwordRequired);
    m_hostChecks = true; // RoomFromLan sends no password for these rooms
    room.password.clear();
    if (m_server->CreateRoom(room, m_config.timeoutMs, true) != Result::Ok) {
        Log("the server refused the game's room");
        m_hostChecks = false;
        return;
    }
    m_mode = Mode::Hosting;
    m_room = m_server->Session();
    m_hostedInstance = desc.instance;
    m_hostedDesc = desc;
    m_hostedPasswordRequired = passwordRequired;
    m_hostedPassword.clear();
    m_lastHostedReply = now;
    Log("the game hosts \"" + desc.name + "\": room open on the server" +
        (passwordRequired ? " (password checked by the game)" : ""));
}

void Bridge::StopHosting(const char *why)
{
    Log(std::string("hosting ended: ") + why);
    CloseAllProxies();
    if (m_server && m_server->InRoom())
        m_server->LeaveRoom();
    ResetSession();
}

Bridge::Proxy *Bridge::NewProxy(uint32_t client, uint8_t resumeMachine)
{
    auto p = std::make_unique<Proxy>();
    p->client = client;
    p->resumeMachine = resumeMachine;
    p->machine = resumeMachine;
    p->since = NowMs();
    p->host = enet_host_create(nullptr, 1, 2, 0, 0);
    if (!p->host)
        return nullptr;
    ENetAddress address = {};
    address.host = Loopback();
    address.port = m_gamePortSeen ? m_gamePortSeen : m_config.gamePort;
    p->peer = enet_host_connect(p->host, &address, 2, 0);
    if (!p->peer) {
        enet_host_destroy(p->host);
        return nullptr;
    }
    SetTimeouts(p->peer);
    m_proxies.push_back(std::move(p));
    return m_proxies.back().get();
}

Bridge::Proxy *Bridge::ProxyOf(uint32_t client)
{
    if (!client)
        return nullptr;
    for (auto &p : m_proxies)
        if (p->client == client && p->state != Proxy::Closed)
            return p.get();
    return nullptr;
}

Bridge::Proxy *Bridge::ProxyForPlayer(uint32_t serverPlayer)
{
    for (auto &p : m_proxies)
        if (p->players.count(serverPlayer) && p->state != Proxy::Closed)
            return p.get();
    return nullptr;
}

Bridge::Proxy *Bridge::Primary()
{
    for (auto &p : m_proxies)
        if (p->state == Proxy::Joined)
            return p.get();
    return nullptr;
}

bool Bridge::IsProxyMachine(uint8_t machine) const
{
    for (const auto &p : m_proxies)
        if (p->machine == machine && p->state != Proxy::Closed)
            return true;
    return false;
}

void Bridge::CloseProxy(Proxy &p, bool tellServer)
{
    if (p.state == Proxy::Closed)
        return;
    if (p.token && m_server && tellServer)
        m_server->AnswerJoin(p.token, false);
    p.token = 0;
    if (p.peer)
        enet_peer_disconnect(p.peer, 0);
    p.state = Proxy::Closed;
    p.since = NowMs();
    for (uint32_t id : p.players)
        Unmap(id);
    p.players.clear();
}

void Bridge::CloseAllProxies()
{
    for (auto &p : m_proxies) {
        if (p->peer && p->state != Proxy::Closed)
            enet_peer_disconnect_now(p->peer, 0);
        if (p->token && m_server)
            m_server->AnswerJoin(p->token, false);
        enet_host_destroy(p->host);
    }
    m_proxies.clear();
}

void Bridge::ServiceProxies(int64_t now)
{
    for (size_t i = 0; i < m_proxies.size(); ++i) {
        Proxy &p = *m_proxies[i];
        ENetEvent event;
        while (p.host && enet_host_service(p.host, &event, 0) > 0) {
            switch (event.type) {
            case ENET_EVENT_TYPE_CONNECT: {
                Writer w;
                if (p.resumeMachine) {
                    w.U8(lan::OP_RESUME);
                    w.U8(lan::kProtocol);
                    w.Id(m_hostedInstance);
                    w.U8(p.resumeMachine);
                } else {
                    w.U8(lan::OP_JOIN);
                    w.U8(lan::kProtocol);
                    w.Id(m_hostedInstance);
                    lan::PutStr(w, p.token ? p.password : m_hostedPassword);
                }
                SendPacket(p.peer, w.Out(), true);
                p.state = Proxy::Waiting;
                p.since = now;
                break;
            }
            case ENET_EVENT_TYPE_RECEIVE:
                if (event.packet->dataLength > 0 && p.state != Proxy::Closed)
                    ProxyReceive(p, event.packet->data, event.packet->dataLength, event.channelID);
                enet_packet_destroy(event.packet);
                break;
            case ENET_EVENT_TYPE_DISCONNECT:
                Verbose("the game closed a machine's connection");
                p.peer = nullptr;
                CloseProxy(p, true);
                break;
            default:
                break;
            }
        }
        if ((p.state == Proxy::Connecting || p.state == Proxy::Waiting) && now - p.since > 4000) {
            Log("the game did not answer a machine's connection");
            CloseProxy(p, true);
        }
        if (p.host)
            enet_host_flush(p.host);
    }
    // Closed proxies go once their goodbye had a moment to leave.
    for (size_t i = 0; i < m_proxies.size();) {
        Proxy &p = *m_proxies[i];
        if (p.state == Proxy::Closed && now - p.since > 1000) {
            enet_host_destroy(p.host);
            m_proxies.erase(m_proxies.begin() + std::ptrdiff_t(i));
        } else {
            ++i;
        }
    }
}

void Bridge::ProxyReceive(Proxy &p, const uint8_t *data, size_t size, uint8_t channel)
{
    Reader r(data + 1, size - 1);
    switch (data[0]) {
    case lan::OP_ACCEPT: {
        if (p.state != Proxy::Waiting)
            break;
        lan::Desc d;
        if (!lan::GetDesc(r, d))
            break;
        r.U8(); // the host's machine
        uint8_t self = r.U8();
        std::vector<lan::Machine> machines;
        lan::GetMachines(r, machines);
        uint16_t n = r.U16();
        std::vector<lan::Player> players;
        for (uint16_t i = 0; i < n && r.Ok(); ++i) {
            lan::Player pl;
            if (lan::GetPlayer(r, pl))
                players.push_back(pl);
        }
        if (!r.Ok() || !self) {
            CloseProxy(p, true);
            break;
        }
        p.machine = self;
        p.state = Proxy::Joined;
        m_hostedPassword = d.password;
        // The game's own players (and LAN machines) onto the server, before the
        // joiner is let in, so that it sees them.
        for (const lan::Player &pl : players)
            if (!IsProxyMachine(pl.machine) || pl.machine == 0)
                if (pl.machine != self)
                    SyncLocalPlayer(pl);
        if (p.token) {
            m_server->AnswerJoin(p.token, true);
            p.token = 0;
        }
        std::vector<proto::Player> queued;
        queued.swap(p.queued);
        for (const proto::Player &q : queued)
            AddRemoteToProxy(p, q);
        break;
    }
    case lan::OP_REJECT:
        Log(p.token ? "the game refused a machine (wrong password)" : "the game refused a machine");
        CloseProxy(p, true);
        break;
    case lan::OP_PLAYER_ADD: {
        lan::Player pl;
        if (lan::GetPlayer(r, pl) && !IsProxyMachine(pl.machine) && &p == Primary())
            SyncLocalPlayer(pl);
        break;
    }
    case lan::OP_PLAYER_REMOVE: {
        uint32_t server = ServerOf(r.U32());
        if (r.Ok() && &p == Primary() && server && m_ours.count(server)) {
            m_server->DestroyPlayer(server);
            m_ours.erase(server);
            Unmap(server);
        }
        break;
    }
    case lan::OP_PLAYER_DATA: {
        uint32_t server = ServerOf(r.U32());
        Bytes blob = r.Blob(lan::kMaxPlayerData);
        if (r.Ok() && &p == Primary() && server && m_ours.count(server))
            m_server->SetPlayerData(server, PlayerData(blob));
        break;
    }
    case lan::OP_SESSION_DESC: {
        lan::Desc d;
        if (&p != Primary() || !lan::GetDesc(r, d))
            break;
        d.instance = m_hostedInstance;
        m_hostedDesc = d;
        m_hostedPassword = d.password;
        m_hostedPasswordRequired = !d.password.empty();
        m_server->SetSessionDesc(RoomFromLan(d, m_hostedPasswordRequired));
        break;
    }
    case lan::OP_DATA: {
        uint8_t origin = r.U8();
        uint32_t fromLocal = r.U32();
        uint32_t toLocal = r.U32();
        if (!r.Ok() || size < 10 || IsProxyMachine(origin))
            break; // from another proxy: it came from the server
        if (!toLocal && &p != Primary())
            break; // to everybody: every proxy gets a copy, one is enough
        uint32_t from = ServerOf(fromLocal);
        uint32_t to = toLocal ? ServerOf(toLocal) : 0;
        if (from && m_ours.count(from) && (!toLocal || to))
            m_server->SendData(from, to, channel == 0, data + 10, size - 10);
        break;
    }
    default:
        break;
    }
}

void Bridge::ProxySend(Proxy &p, const Writer &w, bool reliable)
{
    SendPacket(p.peer, const_cast<Writer &>(w).Out(), reliable);
}

void Bridge::AddRemoteToProxy(Proxy &p, const proto::Player &player)
{
    if (p.state != Proxy::Joined) {
        p.queued.push_back(player);
        return;
    }
    lan::Player lp;
    lp.machine = p.machine;
    lp.id = uint32_t(p.machine) << 16 | p.nextPlayer++;
    lp.shortName = player.shortName;
    lp.longName = player.longName;
    lp.data = player.data;
    Map(player.id, lp.id);
    p.players.insert(player.id);
    Writer w;
    w.U8(lan::OP_PLAYER_ADD);
    lan::PutPlayer(w, lp);
    ProxySend(p, w, true);
}

void Bridge::SyncLocalPlayer(const lan::Player &pl)
{
    if (ServerOf(pl.id))
        return;
    uint32_t id = 0;
    if (m_server->CreatePlayer(pl.shortName, pl.longName, PlayerData(pl.data), m_config.timeoutMs, id) ==
        Result::Ok) {
        Map(id, pl.id);
        m_ours.insert(id);
    } else {
        Log("the server refused a player of the game (\"" + pl.shortName + "\")");
    }
}

// ---- both ----------------------------------------------------------------------------------

lan::Desc Bridge::LanDescFromRoom(const proto::SessionDesc &room) const
{
    lan::Desc d;
    d.flags = room.flags & ~kPasswordRequired;
    d.instance = room.instance;
    d.application = room.application;
    d.maxPlayers = room.maxPlayers;
    d.currentPlayers = room.currentPlayers;
    for (int i = 0; i < 4; ++i)
        d.user[i] = room.user[i];
    d.name = room.name;
    d.password = room.password;
    return d;
}

proto::SessionDesc Bridge::RoomFromLan(const lan::Desc &d, bool passwordRequired) const
{
    proto::SessionDesc s;
    s.flags = (d.flags & ~kPasswordRequired) | (passwordRequired ? kPasswordRequired : 0);
    s.instance = d.instance;
    s.application = d.application;
    s.maxPlayers = d.maxPlayers;
    s.currentPlayers = d.currentPlayers;
    for (int i = 0; i < 4; ++i)
        s.user[i] = d.user[i];
    s.name = proto::Clamp(d.name, proto::kMaxSessionName);
    // "Host checks" rooms keep no password on the server; after a migration
    // the room is a normal one and keeps the password the server knows.
    s.password = m_hostChecks ? std::string() : proto::Clamp(m_hostedPassword, proto::kMaxPassword);
    return s;
}

void Bridge::Map(uint32_t serverId, uint32_t localId)
{
    m_toLocal[serverId] = localId;
    m_toServer[localId] = serverId;
}

void Bridge::Unmap(uint32_t serverId)
{
    auto it = m_toLocal.find(serverId);
    if (it == m_toLocal.end())
        return;
    m_toServer.erase(it->second);
    m_toLocal.erase(it);
}

uint32_t Bridge::LocalOf(uint32_t serverId) const
{
    auto it = m_toLocal.find(serverId);
    return it == m_toLocal.end() ? 0 : it->second;
}

uint32_t Bridge::ServerOf(uint32_t localId) const
{
    auto it = m_toServer.find(localId);
    return it == m_toServer.end() ? 0 : it->second;
}

void Bridge::ResetSession()
{
    m_mode = Mode::Idle;
    m_room = proto::SessionDesc();
    m_toLocal.clear();
    m_toServer.clear();
    m_ours.clear();
    m_owner.clear();
    m_virtual.clear();
    m_hostChecks = false;
    m_hostedInstance = Guid();
    m_hostedDesc = lan::Desc();
    m_hostedPassword.clear();
    m_hostedPasswordRequired = false;
}

// ---- loop ----------------------------------------------------------------------------------

void Bridge::Step(uint32_t waitMs)
{
    if (!m_face)
        return;
    int64_t now = NowMs();
    EnsureServer(now);
    // Wait for the game (or the network) at most waitMs.
    enet_uint32 condition = ENET_SOCKET_WAIT_RECEIVE;
    enet_socket_wait(m_face->socket, &condition, waitMs);
    now = NowMs();
    ServiceFace();
    ServiceProxies(now);
    if (m_server) {
        ServerEvents();
        if (m_server && now - m_lastGameSearch < 3000 && now - m_lastRoomRequest >= 1000) {
            m_server->RequestRooms();
            m_lastRoomRequest = now;
        }
    }
    QueryGame(now);
    TrafficReport(now);
    if (m_mode == Mode::Hosting && now - m_lastHostedReply > 3500)
        StopHosting("the game stopped hosting");
    for (auto it = m_pending.begin(); it != m_pending.end();) {
        if (now - it->second > 5000) {
            enet_peer_disconnect(it->first, 0);
            it = m_pending.erase(it);
        } else {
            ++it;
        }
    }
    enet_host_flush(m_face);
}

} // namespace bridge
