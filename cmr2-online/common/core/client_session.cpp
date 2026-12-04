#include "client_session.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>

namespace cmr2 {

using namespace proto;

namespace {

int64_t NowMs()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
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
        HandleDirectData(datagram);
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
    if (!m_reports.empty())
        if (DirectPaths *paths = m_link->Direct())
            paths->Clear();
    m_reports.clear();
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
        if (m_directOffered && m_directWanted && m_link->Direct()) {
            m_link->Direct()->SetSelf(m_clientId);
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
        if (r.Ok() && m_reports.erase(client))
            if (DirectPaths *paths = m_link->Direct())
                paths->RemovePeer(client);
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
    DirectPaths *paths = m_link->Direct();
    if (!guaranteed && paths && !m_reports.empty()) {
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
            std::vector<uint32_t> &list = paths->Uses(owner) ? direct : relay;
            if (std::find(list.begin(), list.end(), owner) == list.end())
                list.push_back(owner);
        }
        if (!direct.empty()) {
            Writer body;
            body.U32(from);
            body.U32(to);
            body.Blob(data, size);
            for (auto it = direct.begin(); it != direct.end();) {
                DirectPaths::Candidate path;
                Bytes datagram;
                if (paths->Route(*it, body.Out().data(), body.Out().size(), path, datagram)) {
                    m_link->SendRaw(path.address, path.port, std::move(datagram));
                    ++m_directStats.sent;
                    ++it;
                } else { // changed its mind meanwhile
                    relay.push_back(*it);
                    it = direct.erase(it);
                }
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
    DirectPaths *paths = m_link->Direct();
    return paths && m_reports.count(client) && paths->Uses(client);
}

size_t ClientSession::DirectPeers() const
{
    DirectPaths *paths = m_link->Direct();
    size_t n = 0;
    if (paths)
        for (const DirectPaths::PeerInfo &p : paths->Peers())
            n += p.use;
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
    uint32_t keyLo = r.U32();
    uint32_t keyHi = r.U32();
    uint8_t n = r.U8();
    std::vector<DirectPaths::Candidate> candidates;
    for (uint8_t i = 0; i < n && r.Ok() && i <= kMaxDirectAddresses; ++i) {
        DirectPaths::Candidate c;
        c.address = r.U32();
        c.port = r.U16();
        if (c.address && c.port)
            candidates.push_back(c);
    }
    DirectPaths *paths = m_link->Direct();
    if (!r.Ok() || !paths || !m_inRoom || !m_directWanted || client == m_clientId || candidates.empty())
        return;
    paths->AddPeer(client, keyLo, keyHi, candidates, NowMs());
    m_reports[client] = Report();
}

// Game data a peer sent directly (DirectPaths checked the key and the sender).
void ClientSession::HandleDirectData(const RawDatagram &d)
{
    if (!m_inRoom || !m_reports.count(d.client))
        return;
    Reader r(d.data.data(), d.data.size());
    Event e;
    e.type = Event::Data;
    e.from = r.U32();
    e.to = r.U32();
    e.data = r.Blob(kMaxGameMessage);
    e.guaranteed = false;
    // Only its own players may speak, and only to ours.
    if (!r.Ok() || OwnerOf(e.from) != d.client || IsLocalPlayer(e.from) || (e.to && !IsLocalPlayer(e.to)))
        return;
    ++m_directStats.received;
    m_events.push_back(std::move(e));
}

// Tells the server how each peer is reached (its window) and passes on the
// DirectPaths log.
void ClientSession::DirectTick()
{
    DirectPaths *paths = m_link->Direct();
    if (!paths || m_lost)
        return;
    for (const std::string &line : paths->TakeLog())
        DirectLog(line);
    if (m_reports.empty() || !m_inRoom)
        return;
    int64_t now = NowMs();
    for (const DirectPaths::PeerInfo &p : paths->Peers()) {
        auto it = m_reports.find(p.client);
        if (it == m_reports.end())
            continue;
        // 1 = directly, 2 = a direct path, but the server is faster, 0 = the server
        int mode = p.use ? 1 : p.reachable ? 2 : 0;
        bool settled = p.reachable || p.gaveUp;
        if (!settled && it->second.mode < 0)
            continue; // still trying: nothing to tell yet
        if (mode == it->second.mode && now - it->second.last < 5000)
            continue;
        it->second.mode = mode;
        it->second.last = now;
        Writer w;
        w.U8(uint8_t(Op::PeerStatus));
        w.U32(p.client);
        w.U8(uint8_t(mode));
        w.U16(p.directRttMs);
        w.U16(p.serverRttMs);
        Send(kReliable, w);
    }
}

} // namespace cmr2
