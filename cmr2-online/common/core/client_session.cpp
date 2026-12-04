#include "client_session.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>

namespace cmr2 {

using namespace proto;

namespace {

// Direct datagrams between clients (on the socket each uses for the server):
//   "C2OD" u8 kind, u32 from client, u32 to client, u32 key lo, u32 key hi, ...
//   Probe  u32 nonce          (also the keep-alive; answered with Ack)
//   Ack    u32 nonce
//   Data   u32 from player, u32 to player, blob   (unreliable game data)
// The key comes from the server (PeerAddress) and is shared by the two
// clients only: anything else is ignored.
enum DirectKind : uint8_t { kProbe = 1, kAck = 2, kData = 3 };
constexpr int64_t kProbeFastMs = 100;    // while starting (3 s), then
constexpr int64_t kProbeSlowMs = 500;    // until 10 s: no answer -> through the server
constexpr int64_t kGiveUpMs = 10000;
constexpr int64_t kRetryMs = 30000;      // and a new attempt later
constexpr int64_t kKeepAliveMs = 1000;   // while direct (keeps the routers' mappings open)
constexpr int64_t kLostMs = 8000;        // silent that long -> through the server again
constexpr uint32_t kMaxDatagramsPerSecond = 500;

int64_t NowMs()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

std::string AddressText(uint32_t address, uint16_t port)
{
    uint8_t o[4];
    memcpy(o, &address, 4);
    char b[32];
    snprintf(b, sizeof(b), "%u.%u.%u.%u:%u", o[0], o[1], o[2], o[3], port);
    return b;
}

} // namespace

ClientSession::ClientSession(std::unique_ptr<Link> link, ClientKind kind, const Guid &application)
    : m_link(std::move(link)), m_kind(kind), m_application(application)
{
}

ClientSession::~ClientSession()
{
    if (m_inRoom)
        LeaveRoom();
    m_link->Close();
}

void ClientSession::Send(Channel channel, Writer &w)
{
    if (!m_lost)
        m_link->Send(channel, std::move(w.Out()));
}

template <typename Done> Result ClientSession::WaitFor(uint32_t timeoutMs, Done done)
{
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    for (;;) {
        Poll();
        if (done())
            return Result::Ok;
        if (m_lost)
            return Result::ConnectionLost;
        if (std::chrono::steady_clock::now() >= deadline)
            return Result::Timeout;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

Result ClientSession::Connect(uint32_t timeoutMs, std::string &error)
{
    if (m_welcomed)
        return Result::Ok;
    if (!m_link->Connect(error)) {
        m_lost = true;
        return Result::ConnectionLost;
    }
    Writer w;
    w.U8(uint8_t(Op::Hello));
    w.U32(kMagic);
    w.U16(kVersion);
    w.U8(uint8_t(m_kind));
    w.Id(m_application);
    Send(kReliable, w);
    m_waitOp = Op::Hello;
    m_answered = false;
    Result r = WaitFor(timeoutMs, [this] { return m_answered; });
    if (r == Result::Ok && !m_welcomed) {
        error = std::string("server refused: ") + ReasonName(m_reject);
        return Result::Rejected;
    }
    if (r == Result::Timeout)
        error = "no answer from the server";
    else if (r == Result::ConnectionLost)
        error = "connection lost";
    return r;
}

void ClientSession::Poll()
{
    Packet packet;
    while (m_link->Poll(packet))
        Handle(packet);
    RawDatagram datagram;
    while (m_link->PollRaw(datagram))
        HandleRaw(datagram);
    DirectTick();
    if (!m_lost && m_welcomed && m_link->Lost()) {
        m_lost = true;
        if (m_inRoom) {
            Event e;
            e.type = Event::SessionLost;
            m_events.push_back(std::move(e));
            ResetRoom();
        }
    }
}

void ClientSession::ResetRoom()
{
    m_inRoom = false;
    m_isHost = false;
    m_session = SessionDesc();
    m_players.clear();
    m_localPlayers.clear();
    m_owner.clear();
    m_peers.clear();
}

const Player *ClientSession::FindPlayer(uint32_t id) const
{
    for (const Player &p : m_players)
        if (p.id == id)
            return &p;
    return nullptr;
}

bool ClientSession::IsLocalPlayer(uint32_t id) const
{
    return std::find(m_localPlayers.begin(), m_localPlayers.end(), id) != m_localPlayers.end();
}

void ClientSession::Handle(const Packet &packet)
{
    if (packet.data.empty())
        return;
    Reader r(packet.data.data() + 1, packet.data.size() - 1);
    switch (Op(packet.data[0])) {
    case Op::Welcome: {
        r.U16();
        m_clientId = r.U32();
        m_welcomed = r.Ok();
        uint8_t features = m_welcomed && !r.AtEnd() ? r.U8() : 0;
        m_directOffered = m_welcomed && r.Ok() && (features & kFeatureDirect);
        if (m_waitOp == Op::Hello)
            m_answered = true;
        if (m_directOffered && m_directWanted && m_link->RawSupported()) {
            std::vector<uint32_t> local = m_link->LocalAddresses();
            if (local.size() > kMaxDirectAddresses)
                local.resize(kMaxDirectAddresses);
            Writer w;
            w.U8(uint8_t(Op::DirectHello));
            w.U16(m_link->LocalPort());
            w.U8(uint8_t(local.size()));
            for (uint32_t a : local)
                w.U32(a);
            Send(kReliable, w);
        }
        break;
    }
    case Op::Rooms: {
        uint16_t n = r.U16();
        std::vector<SessionDesc> rooms;
        for (uint16_t i = 0; i < n && r.Ok(); ++i)
            rooms.push_back(GetSessionDesc(r));
        if (r.Ok()) {
            m_rooms = std::move(rooms);
            m_roomsReceived = true;
        }
        break;
    }
    case Op::RoomCreated:
        m_session = GetSessionDesc(r);
        if (r.Ok() && m_waitOp == Op::CreateRoom) {
            m_inRoom = true;
            m_isHost = true;
            m_answered = true;
        }
        break;
    case Op::RoomJoined: {
        SessionDesc desc = GetSessionDesc(r);
        uint16_t n = r.U16();
        std::vector<Player> players;
        for (uint16_t i = 0; i < n && r.Ok(); ++i)
            players.push_back(GetPlayer(r));
        bool ok = r.Ok();
        std::vector<uint32_t> owners; // extension
        if (ok && !r.AtEnd()) {
            uint16_t m = r.U16();
            for (uint16_t i = 0; i < m && r.Ok(); ++i)
                owners.push_back(r.U32());
            if (!r.Ok() || owners.size() != players.size())
                owners.clear();
        }
        if (ok && m_waitOp == Op::JoinRoom) {
            m_session = desc;
            m_owner.clear();
            for (size_t i = 0; i < owners.size(); ++i)
                m_owner[players[i].id] = owners[i];
            m_players = std::move(players);
            m_inRoom = true;
            m_isHost = false;
            m_answered = true;
        }
        break;
    }
    case Op::Rejected: {
        Op op = Op(r.U8());
        Reason reason = Reason(r.U32());
        m_rejectOp = op;
        m_reject = reason;
        if (op == m_waitOp)
            m_answered = true;
        break;
    }
    case Op::PlayerCreated: {
        uint32_t tag = r.U32();
        uint32_t id = r.U32();
        if (r.Ok() && m_waitOp == Op::CreatePlayer && tag == m_playerTag) {
            m_createdPlayer = id;
            m_answered = true;
        }
        break;
    }
    case Op::PlayerAdded: {
        Event e;
        e.type = Event::PlayerAdded;
        e.player = GetPlayer(r);
        e.currentPlayers = r.U32();
        if (!r.Ok() || !m_inRoom)
            break;
        if (!r.AtEnd())
            e.owner = r.U32();
        if (e.owner)
            m_owner[e.player.id] = e.owner;
        if (!FindPlayer(e.player.id))
            m_players.push_back(e.player);
        m_session.currentPlayers = e.currentPlayers;
        m_events.push_back(std::move(e));
        break;
    }
    case Op::PlayerRemoved: {
        Event e;
        e.type = Event::PlayerRemoved;
        e.player = GetPlayer(r);
        e.currentPlayers = r.U32();
        if (!r.Ok() || !m_inRoom)
            break;
        if (!r.AtEnd())
            e.owner = r.U32();
        m_players.erase(std::remove_if(m_players.begin(), m_players.end(),
                                       [&](const Player &p) { return p.id == e.player.id; }),
                        m_players.end());
        m_owner.erase(e.player.id);
        m_session.currentPlayers = e.currentPlayers;
        m_events.push_back(std::move(e));
        break;
    }
    case Op::PlayerData: {
        Event e;
        e.type = Event::PlayerData;
        e.from = r.U32();
        e.data = r.Blob(kMaxPlayerData);
        if (!r.Ok() || !m_inRoom)
            break;
        for (Player &p : m_players)
            if (p.id == e.from)
                p.data = e.data;
        m_events.push_back(std::move(e));
        break;
    }
    case Op::SessionDesc: {
        Event e;
        e.type = Event::SessionDesc;
        e.desc = GetSessionDesc(r);
        if (!r.Ok() || !m_inRoom)
            break;
        // The host keeps its own (newer) copy, like DirectPlay: echoes of its
        // earlier SetSessionDesc calls must not roll it back.
        if (m_isHost)
            m_session.currentPlayers = e.desc.currentPlayers;
        else
            m_session = e.desc;
        m_events.push_back(std::move(e));
        break;
    }
    case Op::YouAreHost: {
        if (!m_inRoom)
            break;
        m_isHost = true;
        Event e;
        e.type = Event::Host;
        m_events.push_back(std::move(e));
        break;
    }
    case Op::DataIn: {
        Event e;
        e.type = Event::Data;
        e.from = r.U32();
        e.to = r.U32();
        e.data = r.Blob(kMaxGameMessage);
        e.guaranteed = packet.channel == kReliable;
        if (r.Ok() && m_inRoom)
            m_events.push_back(std::move(e));
        break;
    }
    case Op::JoinCheck: {
        Event e;
        e.type = Event::JoinCheck;
        e.token = r.U32();
        e.owner = r.U32();
        e.password = Clamp(r.Str(), kMaxPassword);
        if (r.Ok() && m_inRoom && m_isHost)
            m_events.push_back(std::move(e));
        break;
    }
    case Op::MemberLeft: {
        Event e;
        e.type = Event::MemberLeft;
        e.owner = r.U32();
        if (r.Ok() && m_inRoom)
            m_events.push_back(std::move(e));
        break;
    }
    case Op::PeerAddress:
        HandlePeerAddress(r);
        break;
    case Op::PeerGone: {
        uint32_t client = r.U32();
        auto it = m_peers.find(client);
        if (r.Ok() && it != m_peers.end()) {
            if (it->second.direct)
                DirectLog("client " + std::to_string(client) + " left: direct connection closed");
            m_peers.erase(it);
        }
        break;
    }
    case Op::RoomLost: {
        if (!m_inRoom)
            break;
        ResetRoom();
        Event e;
        e.type = Event::SessionLost;
        m_events.push_back(std::move(e));
        break;
    }
    default:
        break;
    }
}

void ClientSession::AnswerJoin(uint32_t token, bool accepted)
{
    Writer w;
    w.U8(uint8_t(Op::JoinVerdict));
    w.U32(token);
    w.U8(accepted ? 1 : 0);
    Send(kReliable, w);
}

void ClientSession::RequestRooms()
{
    Writer w;
    w.U8(uint8_t(Op::ListRooms));
    w.Id(m_application);
    Send(kReliable, w);
}

Result ClientSession::WaitForRooms(uint32_t timeoutMs)
{
    m_roomsReceived = false;
    RequestRooms();
    return WaitFor(timeoutMs, [this] { return m_roomsReceived; });
}

Result ClientSession::CreateRoom(const SessionDesc &desc, uint32_t timeoutMs, bool hostChecks)
{
    if (m_inRoom) {
        m_reject = Reason::AlreadyInRoom;
        return Result::Rejected;
    }
    Writer w;
    w.U8(uint8_t(Op::CreateRoom));
    Put(w, desc, true);
    if (hostChecks)
        w.U8(kRoomHostChecks);
    m_waitOp = Op::CreateRoom;
    m_answered = false;
    m_events.clear();
    Send(kReliable, w);
    Result r = WaitFor(timeoutMs, [this] { return m_answered; });
    m_waitOp = Op(0);
    if (r == Result::Ok && !m_inRoom)
        return Result::Rejected;
    return r;
}

Result ClientSession::JoinRoom(const Guid &instance, const std::string &password, uint32_t timeoutMs)
{
    if (m_inRoom) {
        m_reject = Reason::AlreadyInRoom;
        return Result::Rejected;
    }
    Writer w;
    w.U8(uint8_t(Op::JoinRoom));
    w.Id(instance);
    w.Str(Clamp(password, kMaxPassword));
    m_waitOp = Op::JoinRoom;
    m_answered = false;
    m_events.clear();
    Send(kReliable, w);
    Result r = WaitFor(timeoutMs, [this] { return m_answered; });
    m_waitOp = Op(0);
    if (r == Result::Ok && !m_inRoom)
        return Result::Rejected;
    if (r == Result::Ok && m_session.password.empty())
        m_session.password = Clamp(password, kMaxPassword);
    return r;
}

void ClientSession::LeaveRoom()
{
    if (!m_inRoom)
        return;
    Writer w;
    w.U8(uint8_t(Op::LeaveRoom));
    Send(kReliable, w);
    ResetRoom();
    m_events.clear();
}

Result ClientSession::CreatePlayer(const std::string &shortName, const std::string &longName, const Bytes &data,
                                   uint32_t timeoutMs, uint32_t &id)
{
    if (!m_inRoom) {
        m_reject = Reason::NotInRoom;
        return Result::Rejected;
    }
    Writer w;
    w.U8(uint8_t(Op::CreatePlayer));
    w.U32(++m_playerTag);
    w.Str(Clamp(shortName, kMaxPlayerName));
    w.Str(Clamp(longName, kMaxPlayerName));
    w.Blob(data.size() > kMaxPlayerData ? Bytes(data.begin(), data.begin() + kMaxPlayerData) : data);
    m_waitOp = Op::CreatePlayer;
    m_answered = false;
    m_createdPlayer = 0;
    Send(kReliable, w);
    Result r = WaitFor(timeoutMs, [this] { return m_answered; });
    m_waitOp = Op(0);
    if (r != Result::Ok)
        return r;
    if (!m_createdPlayer)
        return Result::Rejected;
    id = m_createdPlayer;
    Player p;
    p.id = id;
    p.shortName = Clamp(shortName, kMaxPlayerName);
    p.longName = Clamp(longName, kMaxPlayerName);
    p.data = data;
    m_players.push_back(p);
    m_localPlayers.push_back(id);
    m_owner[id] = m_clientId;
    m_session.currentPlayers = uint32_t(m_players.size());
    return Result::Ok;
}

bool ClientSession::DestroyPlayer(uint32_t id)
{
    if (!IsLocalPlayer(id))
        return false;
    Writer w;
    w.U8(uint8_t(Op::DestroyPlayer));
    w.U32(id);
    Send(kReliable, w);
    m_localPlayers.erase(std::remove(m_localPlayers.begin(), m_localPlayers.end(), id), m_localPlayers.end());
    m_owner.erase(id);
    m_players.erase(std::remove_if(m_players.begin(), m_players.end(), [&](const Player &p) { return p.id == id; }),
                    m_players.end());
    return true;
}

bool ClientSession::SetPlayerData(uint32_t id, const Bytes &data)
{
    if (!IsLocalPlayer(id) || data.size() > kMaxPlayerData)
        return false;
    for (Player &p : m_players)
        if (p.id == id)
            p.data = data;
    Writer w;
    w.U8(uint8_t(Op::SetPlayerData));
    w.U32(id);
    w.Blob(data);
    Send(kReliable, w);
    return true;
}

bool ClientSession::SetSessionDesc(const SessionDesc &desc)
{
    if (!m_inRoom || !m_isHost)
        return false;
    SessionDesc d = desc;
    d.instance = m_session.instance;
    d.application = m_session.application;
    d.currentPlayers = m_session.currentPlayers;
    d.name = Clamp(d.name, kMaxSessionName);
    d.password = Clamp(d.password, kMaxPassword);
    m_session = d;
    Writer w;
    w.U8(uint8_t(Op::SetSessionDesc));
    Put(w, d, true);
    Send(kReliable, w);
    return true;
}

void ClientSession::SendData(uint32_t from, uint32_t to, bool guaranteed, const uint8_t *data, size_t size)
{
    if (!m_inRoom || size > kMaxGameMessage)
        return;
    if (!guaranteed && !m_peers.empty()) {
        // Unreliable data (car states): straight to the machines reached
        // directly, through the server to the others.
        std::vector<uint32_t> direct, relay;
        bool unknown = false;
        for (const Player &p : m_players) {
            if (IsLocalPlayer(p.id) || (to != 0 && p.id != to))
                continue;
            uint32_t owner = OwnerOf(p.id);
            if (!owner) {
                unknown = true;
                continue;
            }
            auto peer = m_peers.find(owner);
            std::vector<uint32_t> &list = peer != m_peers.end() && peer->second.direct ? direct : relay;
            if (std::find(list.begin(), list.end(), owner) == list.end())
                list.push_back(owner);
        }
        if (!direct.empty()) {
            Writer body;
            body.U32(from);
            body.U32(to);
            body.Blob(data, size);
            for (uint32_t client : direct) {
                const Peer &peer = m_peers[client];
                SendDirect(client, peer, peer.path, kData, &body);
                ++m_directStats.sent;
            }
            // Everyone reached directly: the server still gets a car state
            // (0x0B) once a second, for nobody, so that its window shows
            // the stage in progress.
            if (relay.empty() && !unknown) {
                int64_t now = NowMs();
                if (size == 0 || data[0] != 0x0B || now - m_lastCarStateToServer < 1000)
                    return;
                m_lastCarStateToServer = now;
            }
            Writer w;
            w.U8(uint8_t(Op::DataSkip));
            w.U32(from);
            w.U32(to);
            w.U8(uint8_t(direct.size()));
            for (uint32_t client : direct)
                w.U32(client);
            w.Blob(data, size);
            Send(kUnreliable, w);
            return;
        }
    }
    Writer w;
    w.U8(uint8_t(Op::Data));
    w.U32(from);
    w.U32(to);
    w.Blob(data, size);
    Send(guaranteed ? kReliable : kUnreliable, w);
}

// ---- direct connections ----

uint32_t ClientSession::OwnerOf(uint32_t player) const
{
    auto it = m_owner.find(player);
    return it == m_owner.end() ? 0 : it->second;
}

bool ClientSession::IsDirect(uint32_t client) const
{
    auto it = m_peers.find(client);
    return it != m_peers.end() && it->second.direct;
}

size_t ClientSession::DirectPeers() const
{
    size_t n = 0;
    for (const auto &entry : m_peers)
        n += entry.second.direct;
    return n;
}

void ClientSession::DirectLog(const std::string &text)
{
    if (m_log)
        m_log(text);
}

void ClientSession::HandlePeerAddress(Reader &r)
{
    uint32_t client = r.U32();
    Peer peer;
    peer.keyLo = r.U32();
    peer.keyHi = r.U32();
    uint8_t n = r.U8();
    for (uint8_t i = 0; i < n && r.Ok() && i <= kMaxDirectAddresses; ++i) {
        Candidate c;
        c.address = r.U32();
        c.port = r.U16();
        if (c.address && c.port)
            peer.candidates.push_back(c);
    }
    if (!r.Ok() || !m_inRoom || !m_directWanted || client == m_clientId || peer.candidates.empty())
        return;
    int64_t now = NowMs();
    peer.since = now;
    peer.nextProbe = now;
    m_peers[client] = peer;
}

void ClientSession::SendDirect(uint32_t client, const Peer &peer, const Candidate &to, uint8_t kind,
                               const Writer *body)
{
    Writer w;
    w.Raw(kDirectMagic, sizeof(kDirectMagic));
    w.U8(kind);
    w.U32(m_clientId);
    w.U32(client);
    w.U32(peer.keyLo);
    w.U32(peer.keyHi);
    if (body) {
        Bytes &b = const_cast<Writer *>(body)->Out();
        w.Raw(b.data(), b.size());
    }
    m_link->SendRaw(to.address, to.port, std::move(w.Out()));
}

void ClientSession::Report(uint32_t client, Peer &peer, int64_t now)
{
    peer.reported = true;
    peer.reportedDirect = peer.direct;
    peer.lastReport = now;
    Writer w;
    w.U8(uint8_t(Op::PeerStatus));
    w.U32(client);
    w.U8(peer.direct ? 1 : 0);
    w.U16(peer.rttMs);
    Send(kReliable, w);
}

void ClientSession::HandleRaw(const RawDatagram &d)
{
    if (d.data.size() < sizeof(kDirectMagic) + 17 || !m_inRoom)
        return;
    Reader r(d.data.data() + sizeof(kDirectMagic), d.data.size() - sizeof(kDirectMagic));
    uint8_t kind = r.U8();
    uint32_t from = r.U32();
    uint32_t to = r.U32();
    uint32_t keyLo = r.U32();
    uint32_t keyHi = r.U32();
    auto it = m_peers.find(from);
    if (!r.Ok() || to != m_clientId || it == m_peers.end())
        return;
    Peer &p = it->second;
    if (p.keyLo != keyLo || p.keyHi != keyHi)
        return;
    int64_t now = NowMs();
    if (now - p.windowStart >= 1000) {
        p.windowStart = now;
        p.windowCount = 0;
    }
    if (++p.windowCount > kMaxDatagramsPerSecond)
        return;
    p.lastHeard = now;
    Candidate source;
    source.address = d.address;
    source.port = d.port;
    switch (kind) {
    case kProbe: {
        uint32_t nonce = r.U32();
        if (!r.Ok())
            return;
        Writer body;
        body.U32(nonce);
        SendDirect(from, p, source, kAck, &body);
        break;
    }
    case kAck: {
        uint32_t nonce = r.U32();
        if (!r.Ok() || nonce == 0 || nonce != p.nonce)
            return;
        p.rttMs = uint16_t(std::min<int64_t>(now - p.probeSent, 65535));
        p.path = source;
        if (!p.direct) {
            p.direct = true;
            p.gaveUp = false;
            DirectLog("direct connection to client " + std::to_string(from) + " via " +
                      AddressText(source.address, source.port) + " (round trip " + std::to_string(p.rttMs) +
                      " ms)");
            Report(from, p, now);
        }
        break;
    }
    case kData: {
        Event e;
        e.type = Event::Data;
        e.from = r.U32();
        e.to = r.U32();
        e.data = r.Blob(kMaxGameMessage);
        e.guaranteed = false;
        // Only its own players may speak, to us.
        if (!r.Ok() || OwnerOf(e.from) != from || IsLocalPlayer(e.from) || (e.to && !IsLocalPlayer(e.to)))
            return;
        ++m_directStats.received;
        m_events.push_back(std::move(e));
        break;
    }
    default:
        break;
    }
}

void ClientSession::DirectTick()
{
    if (m_peers.empty() || m_lost)
        return;
    int64_t now = NowMs();
    for (auto &entry : m_peers) {
        uint32_t client = entry.first;
        Peer &p = entry.second;
        if (p.direct) {
            if (now - p.lastHeard > kLostMs) {
                p.direct = false;
                p.since = now;
                p.nextProbe = now;
                DirectLog("direct connection to client " + std::to_string(client) +
                          " lost: game data through the server");
                Report(client, p, now);
                continue;
            }
            if (now >= p.nextProbe) {
                p.nonce = m_nextNonce++;
                p.probeSent = now;
                Writer body;
                body.U32(p.nonce);
                SendDirect(client, p, p.path, kProbe, &body);
                p.nextProbe = now + kKeepAliveMs;
            }
            if (now - p.lastReport >= 5000)
                Report(client, p, now);
            continue;
        }
        if (p.gaveUp) {
            if (now < p.retryAt)
                continue;
            p.gaveUp = false;
            p.since = now;
            p.nextProbe = now;
        }
        int64_t phase = now - p.since;
        if (phase > kGiveUpMs) {
            p.gaveUp = true;
            p.retryAt = now + kRetryMs;
            if (!p.reported) {
                DirectLog("no direct connection to client " + std::to_string(client) +
                          " (routers do not let it through): game data through the server");
                Report(client, p, now);
            }
            continue;
        }
        if (now >= p.nextProbe) {
            p.nonce = m_nextNonce++;
            if (!p.nonce)
                p.nonce = m_nextNonce++;
            p.probeSent = now;
            Writer body;
            body.U32(p.nonce);
            for (const Candidate &c : p.candidates)
                SendDirect(client, p, c, kProbe, &body);
            p.nextProbe = now + (phase < 3000 ? kProbeFastMs : kProbeSlowMs);
        }
    }
}

} // namespace cmr2
