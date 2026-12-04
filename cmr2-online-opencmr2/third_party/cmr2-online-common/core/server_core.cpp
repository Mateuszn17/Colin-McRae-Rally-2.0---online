#include "server_core.h"
#include "game_messages.h"

#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace cmr2 {

using namespace proto;

namespace {

std::string Hex8(uint32_t v)
{
    char b[16];
    snprintf(b, sizeof(b), "%08X", v);
    return b;
}

// IPv4 in ENet's form (network byte order in memory).
void Octets(uint32_t address, uint8_t o[4])
{
    memcpy(o, &address, 4);
}

// Private, loopback, link-local or shared (carrier NAT / Tailscale) address.
bool IsPrivate(uint32_t address)
{
    uint8_t o[4];
    Octets(address, o);
    return o[0] == 10 || o[0] == 127 || (o[0] == 172 && (o[1] & 0xF0) == 16) || (o[0] == 192 && o[1] == 168) ||
           (o[0] == 169 && o[1] == 254) || (o[0] == 100 && (o[1] & 0xC0) == 64);
}

} // namespace

ServerCore::ServerCore(SendFn send, LogFn log, ServerConfig config)
    : m_send(std::move(send)), m_log(std::move(log)), m_config(config), m_rng(std::random_device{}())
{
    // Player ids look like DirectPlay ones and never collide with 0 (system /
    // all players), 1 (server player) or 0xFFFFFFFF.
    m_nextPlayer = 0x10000000u | (m_rng() & 0x0FFF0000u);
}

void ServerCore::Log(const char *fmt, ...)
{
    if (!m_log)
        return;
    char buffer[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    m_log(buffer);
}

void ServerCore::Drop(ClientId id, Client &c, const char *reason, bool block)
{
    if (c.dropped)
        return;
    c.dropped = true;
    Log("client %u dropped: %s", id, reason);
    if (m_drop)
        m_drop(id, reason, block);
}

void ServerCore::Tick()
{
    int64_t now = NowMs();
    for (auto &entry : m_clients) {
        Client &c = entry.second;
        if (!c.welcomed && !c.dropped && now - c.connectedMs > int64_t(m_config.helloTimeoutMs))
            Drop(entry.first, c, "no hello (not a CMR2 Online client)", false);
    }
    std::vector<uint32_t> late;
    for (const auto &pj : m_pendingJoins)
        if (now > pj.second.deadline)
            late.push_back(pj.first);
    for (uint32_t token : late) {
        Log("join check %u: the host did not answer", token);
        CancelJoin(token, Reason::JoinDisabled);
    }
}

int64_t ServerCore::NowMs()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

void ServerCore::Describe(ServerState &out) const
{
    out.clients.clear();
    out.rooms.clear();
    int64_t now = NowMs();
    for (const auto &entry : m_clients) {
        ServerState::Client c;
        c.id = entry.first;
        c.kind = entry.second.kind;
        c.room = entry.second.room;
        c.nick = entry.second.lastNick;
        c.directCapable = entry.second.direct;
        auto roomIt = m_rooms.find(entry.second.room);
        if (const Room *room = roomIt != m_rooms.end() ? &roomIt->second : nullptr) {
            for (ClientId m : room->members) {
                if (m == entry.first)
                    continue;
                ++c.roomPeers;
                auto link = entry.second.peers.find(m);
                if (link != entry.second.peers.end() && link->second.mode == 1)
                    ++c.directPeers;
                if (link != entry.second.peers.end() && link->second.mode == 2)
                    ++c.fasterViaServer;
            }
        }
        c.relayed = c.directPeers < c.roomPeers;
        out.clients.push_back(c);
    }
    for (const auto &entry : m_rooms) {
        const Room &room = entry.second;
        ServerState::Room r;
        r.id = room.id;
        r.name = room.desc.name;
        r.password = !room.desc.password.empty();
        r.flags = room.desc.flags;
        r.joinable = !(room.desc.flags & (kSessionJoinDisabled | kSessionNewPlayersDisabled)) &&
                     room.players.size() < room.desc.maxPlayers;
        r.racing = now - room.lastCarStateMs < 3000;
        r.demo = room.demo;
        r.maxPlayers = room.desc.maxPlayers;
        r.host = room.host;
        r.members = room.members;
        for (const PlayerRec &p : room.players) {
            r.players.push_back({p.player.id, p.player.shortName, p.owner});
            for (ServerState::Client &c : out.clients)
                if (c.id == p.owner)
                    c.players.push_back(p.player.shortName);
        }
        out.rooms.push_back(std::move(r));
    }
}

bool ServerCore::OnConnect(ClientId client, uint32_t address, uint16_t port)
{
    if (client == kNobody || m_clients.size() >= m_config.maxClients) {
        Log("client %u refused: server full", client);
        return false;
    }
    Client c;
    c.connectedMs = NowMs();
    c.address = address;
    c.port = port;
    m_clients[client] = c;
    Log("client %u connected", client);
    return true;
}

void ServerCore::OnDisconnect(ClientId client)
{
    auto it = m_clients.find(client);
    if (it == m_clients.end())
        return;
    if (uint32_t token = it->second.pendingJoin) {
        // Gone while its join was being checked: the host may have started
        // preparing for it.
        auto pj = m_pendingJoins.find(token);
        if (pj != m_pendingJoins.end()) {
            if (Room *room = FindRoom(pj->second.room)) {
                Writer left;
                left.U8(uint8_t(Op::MemberLeft));
                left.U32(client);
                Send(room->host, kReliable, left);
            }
            m_pendingJoins.erase(pj);
        }
        it->second.pendingJoin = 0;
    }
    LeaveRoom(client, it->second);
    m_clients.erase(it);
    Log("client %u disconnected", client);
}

void ServerCore::OnPacket(ClientId client, Channel channel, const uint8_t *data, size_t size)
{
    auto it = m_clients.find(client);
    if (it == m_clients.end() || size == 0)
        return;
    Client &c = it->second;
    if (c.dropped)
        return;
    Reader r(data + 1, size - 1);
    Op op = Op(data[0]);

    if (op == Op::Hello) {
        HandleHello(client, c, r);
        return;
    }
    if (!c.welcomed) {
        Reject(client, op, Reason::BadVersion);
        return;
    }
    switch (op) {
    case Op::ListRooms: HandleList(client, r); return;
    case Op::CreateRoom: HandleCreate(client, c, r); return;
    case Op::JoinRoom: HandleJoin(client, c, r); return;
    case Op::LeaveRoom: LeaveRoom(client, c); return;
    case Op::JoinVerdict: HandleJoinVerdict(client, r); return;
    case Op::DirectHello: HandleDirectHello(client, c, r); return;
    default: break;
    }

    Room *room = FindRoom(c.room);
    if (!room) {
        if (op != Op::Data && op != Op::DataSkip && op != Op::PeerStatus) // late, after leaving: normal
            Reject(client, op, Reason::NotInRoom);
        return;
    }
    switch (op) {
    case Op::CreatePlayer: HandleCreatePlayer(client, *room, r); return;
    case Op::DestroyPlayer: HandleDestroyPlayer(client, *room, r); return;
    case Op::SetPlayerData: HandleSetPlayerData(client, *room, r); return;
    case Op::SetSessionDesc: HandleSetSessionDesc(client, *room, r); return;
    case Op::Data: HandleData(client, *room, channel, r, false); return;
    case Op::DataSkip: HandleData(client, *room, channel, r, true); return;
    case Op::PeerStatus: HandlePeerStatus(client, c, r); return;
    default: Log("client %u: unexpected op %u", client, unsigned(op)); return;
    }
}

void ServerCore::HandleHello(ClientId id, Client &c, Reader &r)
{
    uint32_t magic = r.U32();
    uint16_t version = r.U16();
    uint8_t kind = r.U8();
    if (!r.Ok() || magic != kMagic || version != kVersion) {
        Log("client %u: bad hello (magic %08X, version %u)", id, magic, version);
        Reject(id, Op::Hello, Reason::BadVersion);
        return;
    }
    c.welcomed = true;
    c.kind = ClientKind(kind);
    Writer w;
    w.U8(uint8_t(Op::Welcome));
    w.U16(kVersion);
    w.U32(id);
    w.U8(m_config.directConnections && c.address ? kFeatureDirect : 0);
    Send(id, kReliable, w);
}

SessionDesc ServerCore::PublicDesc(const Room &room) const
{
    SessionDesc d = room.desc;
    d.currentPlayers = uint32_t(room.players.size());
    if (room.hostChecks || room.joinsClosed) {
        d.flags = (d.flags & ~kSessionPasswordRequired) | (room.hostPasswordRequired ? kSessionPasswordRequired : 0);
        if (room.joinsClosed)
            d.flags |= kSessionJoinDisabled;
    } else if (!d.password.empty())
        d.flags |= kSessionPasswordRequired;
    else
        d.flags &= ~kSessionPasswordRequired;
    return d;
}

void ServerCore::HandleList(ClientId id, Reader &r)
{
    Guid application = r.Id();
    if (!r.Ok())
        return Reject(id, Op::ListRooms, Reason::BadRequest);
    std::vector<const Room *> list;
    for (const auto &entry : m_rooms)
        if (application.IsNull() || entry.second.desc.application == application)
            list.push_back(&entry.second);
    Writer w;
    w.U8(uint8_t(Op::Rooms));
    w.U16(uint16_t(list.size()));
    for (const Room *room : list)
        Put(w, PublicDesc(*room), false);
    Send(id, kReliable, w);
}

void ServerCore::HandleCreate(ClientId id, Client &c, Reader &r)
{
    SessionDesc d = GetSessionDesc(r);
    uint8_t options = r.Ok() && !r.AtEnd() ? r.U8() : 0;
    if (!r.Ok())
        return Reject(id, Op::CreateRoom, Reason::BadRequest);
    if (c.room || c.pendingJoin)
        return Reject(id, Op::CreateRoom, Reason::AlreadyInRoom);
    if (m_rooms.size() >= m_config.maxRooms)
        return Reject(id, Op::CreateRoom, Reason::ServerFull);

    Room room;
    room.id = m_nextRoom++;
    room.desc = d;
    room.desc.instance = NewGuid();
    room.desc.currentPlayers = 0;
    if (room.desc.maxPlayers == 0 || room.desc.maxPlayers > kMaxPlayersPerRoom)
        room.desc.maxPlayers = kMaxPlayersPerRoom;
    room.host = id;
    room.members.push_back(id);
    if (options & kRoomHostChecks) {
        room.hostChecks = true;
        room.hostPasswordRequired = (d.flags & kSessionPasswordRequired) != 0;
        room.desc.password.clear();
    }
    c.room = room.id;
    c.peers.clear();
    Log("room %u created by client %u: \"%s\" (max %u, %s)", room.id, id, room.desc.name.c_str(),
        room.desc.maxPlayers,
        room.hostChecks ? "host checks passwords" : room.desc.password.empty() ? "no password" : "password");

    Writer w;
    w.U8(uint8_t(Op::RoomCreated));
    Put(w, PublicDesc(room), true);
    m_rooms[room.id] = std::move(room);
    Send(id, kReliable, w);
}

void ServerCore::HandleJoin(ClientId id, Client &c, Reader &r)
{
    Guid instance = r.Id();
    std::string password = r.Str();
    if (!r.Ok())
        return Reject(id, Op::JoinRoom, Reason::BadRequest);
    if (c.room || c.pendingJoin)
        return Reject(id, Op::JoinRoom, Reason::AlreadyInRoom);
    Room *room = nullptr;
    for (auto &entry : m_rooms)
        if (entry.second.desc.instance == instance)
            room = &entry.second;
    if (!room)
        return Reject(id, Op::JoinRoom, Reason::NoSuchRoom);
    if (room->joinsClosed || (room->desc.flags & (kSessionJoinDisabled | kSessionNewPlayersDisabled)))
        return Reject(id, Op::JoinRoom, Reason::JoinDisabled);
    if (room->players.size() >= room->desc.maxPlayers)
        return Reject(id, Op::JoinRoom, Reason::RoomFull);
    if (room->hostChecks) {
        // The host decides (it keeps the password): ask it and wait for JoinVerdict.
        uint32_t token = m_nextToken++;
        if (token == 0)
            token = m_nextToken++;
        m_pendingJoins[token] = PendingJoin{id, room->id, NowMs() + int64_t(m_config.joinCheckTimeoutMs)};
        c.pendingJoin = token;
        Writer w;
        w.U8(uint8_t(Op::JoinCheck));
        w.U32(token);
        w.U32(id);
        w.Str(Clamp(password, kMaxPassword));
        Send(room->host, kReliable, w);
        return;
    }
    if (!room->desc.password.empty() && password != room->desc.password) {
        int64_t now = NowMs();
        if (c.wrongPasswords == 0 || now - c.wrongPasswordSince > int64_t(m_config.passwordWindowMs)) {
            c.wrongPasswords = 0;
            c.wrongPasswordSince = now;
        }
        ++c.wrongPasswords;
        Log("client %u: wrong password for room %u (%u)", id, room->id, c.wrongPasswords);
        Reject(id, Op::JoinRoom, Reason::WrongPassword);
        if (c.wrongPasswords >= m_config.maxWrongPasswords)
            Drop(id, c, "too many wrong passwords (password guessing)");
        return;
    }

    Admit(id, c, *room);
}

void ServerCore::Admit(ClientId id, Client &c, Room &room)
{
    room.members.push_back(id);
    c.room = room.id;
    Log("client %u joined room %u (%zu machines)", id, room.id, room.members.size());

    Writer w;
    w.U8(uint8_t(Op::RoomJoined));
    Put(w, PublicDesc(room), true);
    w.U16(uint16_t(room.players.size()));
    for (const PlayerRec &p : room.players)
        Put(w, p.player);
    w.U16(uint16_t(room.players.size())); // extension: the owners
    for (const PlayerRec &p : room.players)
        w.U32(p.owner);
    Send(id, kReliable, w);
    c.peers.clear();
    IntroducePeers(id, room);
}

void ServerCore::HandleJoinVerdict(ClientId id, Reader &r)
{
    uint32_t token = r.U32();
    bool accepted = r.U8() != 0;
    auto it = m_pendingJoins.find(token);
    if (!r.Ok() || it == m_pendingJoins.end())
        return;
    Room *room = FindRoom(it->second.room);
    if (!room || room->host != id)
        return; // only the room's host answers
    ClientId joiner = it->second.client;
    m_pendingJoins.erase(it);
    auto jc = m_clients.find(joiner);
    if (jc == m_clients.end() || jc->second.pendingJoin != token)
        return;
    Client &c = jc->second;
    c.pendingJoin = 0;
    if (accepted && room->players.size() < room->desc.maxPlayers && !room->joinsClosed) {
        Admit(joiner, c, *room);
        return;
    }
    if (!accepted) {
        int64_t now = NowMs();
        if (c.wrongPasswords == 0 || now - c.wrongPasswordSince > int64_t(m_config.passwordWindowMs)) {
            c.wrongPasswords = 0;
            c.wrongPasswordSince = now;
        }
        ++c.wrongPasswords;
        Log("client %u: refused by the host of room %u (%u)", joiner, room->id, c.wrongPasswords);
        Reject(joiner, Op::JoinRoom, Reason::WrongPassword);
        if (c.wrongPasswords >= m_config.maxWrongPasswords)
            Drop(joiner, c, "too many wrong passwords (password guessing)");
        return;
    }
    Reject(joiner, Op::JoinRoom, Reason::RoomFull);
}

void ServerCore::CancelJoin(uint32_t token, Reason reason)
{
    auto it = m_pendingJoins.find(token);
    if (it == m_pendingJoins.end())
        return;
    ClientId joiner = it->second.client;
    m_pendingJoins.erase(it);
    auto jc = m_clients.find(joiner);
    if (jc == m_clients.end() || jc->second.pendingJoin != token)
        return;
    jc->second.pendingJoin = 0;
    Reject(joiner, Op::JoinRoom, reason);
}

void ServerCore::HandleCreatePlayer(ClientId id, Room &room, Reader &r)
{
    uint32_t tag = r.U32();
    Player p;
    p.shortName = Clamp(r.Str(), kMaxPlayerName);
    p.longName = Clamp(r.Str(), kMaxPlayerName);
    p.data = r.Blob(kMaxPlayerData);
    if (!r.Ok())
        return Reject(id, Op::CreatePlayer, Reason::BadRequest);
    if (room.players.size() >= room.desc.maxPlayers)
        return Reject(id, Op::CreatePlayer, Reason::RoomFull);
    uint32_t own = 0;
    for (const PlayerRec &rec : room.players)
        own += rec.owner == id;
    if (own >= m_config.maxPlayersPerClient)
        return Reject(id, Op::CreatePlayer, Reason::BadRequest);
    p.id = NewPlayerId();
    room.players.push_back(PlayerRec{p, id});
    auto owner = m_clients.find(id);
    if (owner != m_clients.end())
        owner->second.lastNick = p.shortName;
    Log("room %u: player %s \"%s\" created by client %u", room.id, Hex8(p.id).c_str(), p.shortName.c_str(), id);

    Writer reply;
    reply.U8(uint8_t(Op::PlayerCreated));
    reply.U32(tag);
    reply.U32(p.id);
    Send(id, kReliable, reply);

    Writer added;
    added.U8(uint8_t(Op::PlayerAdded));
    Put(added, p);
    added.U32(uint32_t(room.players.size()));
    added.U32(id); // owner (extension)
    SendToMembers(room, id, kReliable, added);
}

void ServerCore::RemovePlayer(Room &room, size_t index)
{
    Player p = room.players[index].player;
    ClientId owner = room.players[index].owner;
    room.players.erase(room.players.begin() + index);
    Log("room %u: player %s removed", room.id, Hex8(p.id).c_str());
    Writer w;
    w.U8(uint8_t(Op::PlayerRemoved));
    Put(w, p);
    w.U32(uint32_t(room.players.size()));
    w.U32(owner); // owner (extension)
    SendToMembers(room, owner, kReliable, w);
}

void ServerCore::HandleDestroyPlayer(ClientId id, Room &room, Reader &r)
{
    uint32_t player = r.U32();
    for (size_t i = 0; i < room.players.size(); ++i)
        if (room.players[i].player.id == player && room.players[i].owner == id)
            return RemovePlayer(room, i);
    Reject(id, Op::DestroyPlayer, Reason::BadRequest);
}

void ServerCore::HandleSetPlayerData(ClientId id, Room &room, Reader &r)
{
    uint32_t player = r.U32();
    Bytes data = r.Blob(kMaxPlayerData);
    if (!r.Ok())
        return Reject(id, Op::SetPlayerData, Reason::BadRequest);
    for (PlayerRec &p : room.players) {
        if (p.player.id != player || p.owner != id)
            continue;
        p.player.data = data;
        Writer w;
        w.U8(uint8_t(Op::PlayerData));
        w.U32(player);
        w.Blob(data);
        SendToMembers(room, kNobody, kReliable, w); // DirectPlay echoes it to the sender too
        return;
    }
    Reject(id, Op::SetPlayerData, Reason::BadRequest);
}

void ServerCore::HandleSetSessionDesc(ClientId id, Room &room, Reader &r)
{
    SessionDesc d = GetSessionDesc(r);
    if (!r.Ok())
        return Reject(id, Op::SetSessionDesc, Reason::BadRequest);
    if (room.host != id)
        return Reject(id, Op::SetSessionDesc, Reason::NotHost);
    room.desc.flags = d.flags & ~kSessionPasswordRequired;
    if (room.hostChecks)
        room.hostPasswordRequired = (d.flags & kSessionPasswordRequired) != 0;
    room.desc.maxPlayers = (d.maxPlayers == 0 || d.maxPlayers > kMaxPlayersPerRoom) ? kMaxPlayersPerRoom : d.maxPlayers;
    room.desc.name = d.name;
    room.desc.password = d.password;
    for (int i = 0; i < 4; ++i)
        room.desc.user[i] = d.user[i];
    Writer w;
    w.U8(uint8_t(Op::SessionDesc));
    Put(w, PublicDesc(room), true);
    SendToMembers(room, kNobody, kReliable, w); // echoed to the host as well
}

void ServerCore::HandleData(ClientId id, Room &room, Channel channel, Reader &r, bool withSkip)
{
    uint32_t from = r.U32();
    uint32_t to = r.U32();
    std::vector<ClientId> skip; // reached directly by the sender (DataSkip)
    if (withSkip) {
        uint8_t n = r.U8();
        if (n > kMaxPlayersPerRoom)
            return;
        for (uint8_t i = 0; i < n; ++i)
            skip.push_back(r.U32());
    }
    Bytes data = r.Blob(kMaxGameMessage);
    if (!r.Ok())
        return;
    bool ownsFrom = false;
    for (const PlayerRec &p : room.players)
        ownsFrom |= p.player.id == from && p.owner == id;
    if (!ownsFrom)
        return; // a machine may only speak for its own players
    if (const char *why = CheckGameMessage(data.data(), data.size(), room.desc.user[0])) {
        auto it = m_clients.find(id);
        if (it == m_clients.end())
            return;
        Client &c = it->second;
        ++c.badGameMessages;
        if (c.badGameMessages <= 3)
            Log("client %u: game message refused (type 0x%02X, %zu bytes): %s", id,
                data.empty() ? 0u : unsigned(data[0]), data.size(), why);
        if (c.badGameMessages >= m_config.maxBadGameMessages)
            Drop(id, c, "too many refused game messages");
        return;
    }
    if (!data.empty() && data[0] == 0x0B)
        room.lastCarStateMs = NowMs(); // also from DataSkip for nobody (all reached directly)

    Writer w;
    w.U8(uint8_t(Op::DataIn));
    w.U32(from);
    w.U32(to);
    w.Blob(data);
    // Deliver to every machine that has a player addressed by `to` (0 = all
    // players except the sender).
    std::vector<ClientId> targets;
    for (const PlayerRec &p : room.players) {
        if (p.owner == id && (to == 0 || p.player.id == from))
            continue;
        if (to != 0 && p.player.id != to)
            continue;
        if (std::find(skip.begin(), skip.end(), p.owner) != skip.end())
            continue;
        if (std::find(targets.begin(), targets.end(), p.owner) == targets.end())
            targets.push_back(p.owner);
    }
    for (ClientId target : targets) {
        if (target == kNobody)
            continue;
        Writer copy;
        copy.Out() = w.Out();
        Send(target, channel, copy);
    }
}

void ServerCore::LeaveRoom(ClientId id, Client &c)
{
    Room *room = FindRoom(c.room);
    c.room = 0;
    if (!room)
        return;
    for (size_t i = room->players.size(); i-- > 0;)
        if (room->players[i].owner == id)
            RemovePlayer(*room, i);
    room->members.erase(std::remove(room->members.begin(), room->members.end(), id), room->members.end());
    Log("client %u left room %u", id, room->id);
    c.peers.clear();
    for (ClientId m : room->members) {
        auto other = m_clients.find(m);
        if (other == m_clients.end())
            continue;
        other->second.peers.erase(id);
        if (other->second.direct && c.direct) {
            Writer gone;
            gone.U8(uint8_t(Op::PeerGone));
            gone.U32(id);
            Send(m, kReliable, gone);
        }
    }
    if (room->hostChecks && room->host != id) {
        Writer left;
        left.U8(uint8_t(Op::MemberLeft));
        left.U32(id);
        Send(room->host, kReliable, left);
    }
    if (room->hostChecks && room->host == id) {
        // Nobody else knows the password: no more joins (the game itself
        // cannot take new players after its host left either).
        room->hostChecks = false;
        room->joinsClosed = true;
        std::vector<uint32_t> waiting;
        for (const auto &pj : m_pendingJoins)
            if (pj.second.room == room->id)
                waiting.push_back(pj.first);
        for (uint32_t token : waiting)
            CancelJoin(token, Reason::JoinDisabled);
    }

    if (room->members.empty() && !room->demo) {
        Log("room %u closed (empty)", room->id);
        std::vector<uint32_t> waiting;
        for (const auto &pj : m_pendingJoins)
            if (pj.second.room == room->id)
                waiting.push_back(pj.first);
        for (uint32_t token : waiting)
            CancelJoin(token, Reason::NoSuchRoom);
        m_rooms.erase(room->id);
        return;
    }
    if (room->host != id || room->members.empty())
        return;
    if (!(room->desc.flags & 0x00000004 /* DPSESSION_MIGRATEHOST */)) {
        Log("room %u closed: the host left and the session does not migrate", room->id);
        Writer w;
        w.U8(uint8_t(Op::RoomLost));
        w.U32(uint32_t(Reason::NotHost));
        std::vector<ClientId> members = room->members;
        for (ClientId m : members) {
            Writer copy;
            copy.Out() = w.Out();
            Send(m, kReliable, copy);
            m_clients[m].room = 0;
        }
        m_rooms.erase(room->id);
        return;
    }
    room->host = room->members.front();
    Log("room %u: client %u is the new host", room->id, room->host);
    Writer w;
    w.U8(uint8_t(Op::YouAreHost));
    Send(room->host, kReliable, w);
}

// ---- direct connections ----

void ServerCore::HandleDirectHello(ClientId id, Client &c, Reader &r)
{
    uint16_t localPort = r.U16();
    uint8_t n = r.U8();
    std::vector<uint32_t> local;
    for (uint8_t i = 0; i < n && r.Ok() && i < kMaxDirectAddresses; ++i) {
        uint32_t a = r.U32();
        uint8_t o[4];
        Octets(a, o);
        if (IsPrivate(a) && o[0] != 127) // addresses in a LAN only (never loopback)
            local.push_back(a);
    }
    if (!r.Ok() || n > kMaxDirectAddresses)
        return Reject(id, Op::DirectHello, Reason::BadRequest);
    if (!m_config.directConnections || !c.address)
        return; // not offered in Welcome: ignore
    bool first = !c.direct;
    c.direct = true;
    c.localPort = localPort;
    c.localAddresses = local;
    if (first)
        if (const Room *room = FindRoom(c.room))
            IntroducePeers(id, *room);
}

void ServerCore::PutPeerAddress(Writer &w, ClientId about, const Client &of, const Client &to, uint32_t keyLo,
                                uint32_t keyHi)
{
    w.U8(uint8_t(Op::PeerAddress));
    w.U32(about);
    w.U32(keyLo);
    w.U32(keyHi);
    // The address the server sees; behind the same public address (one home
    // network) also the private ones, as the routers may not loop back.
    bool sameNetwork = of.address == to.address;
    size_t n = 1 + (sameNetwork && of.localPort ? of.localAddresses.size() : 0);
    w.U8(uint8_t(n));
    w.U32(of.address);
    w.U16(of.port);
    if (sameNetwork && of.localPort)
        for (uint32_t a : of.localAddresses) {
            w.U32(a);
            w.U16(of.localPort);
        }
}

// Introduces a client that just came into a room (or asked for direct
// connections while in one) to the other members, and them to it.
void ServerCore::IntroducePeers(ClientId id, const Room &room)
{
    auto self = m_clients.find(id);
    if (!m_config.directConnections || self == m_clients.end() || !self->second.direct)
        return;
    for (ClientId m : room.members) {
        auto other = m_clients.find(m);
        if (m == id || other == m_clients.end() || !other->second.direct || !other->second.address)
            continue;
        // A public and a private address (e.g. one player on the server's own
        // network) cannot reach each other: leave that pair on the server.
        if (IsPrivate(self->second.address) != IsPrivate(other->second.address))
            continue;
        uint32_t keyLo = m_rng(), keyHi = m_rng();
        Writer toSelf, toOther;
        PutPeerAddress(toSelf, m, other->second, self->second, keyLo, keyHi);
        PutPeerAddress(toOther, id, self->second, other->second, keyLo, keyHi);
        Send(id, kReliable, toSelf);
        Send(m, kReliable, toOther);
    }
}

void ServerCore::HandlePeerStatus(ClientId id, Client &c, Reader &r)
{
    ClientId peer = r.U32();
    uint8_t mode = r.U8();
    uint16_t directRtt = r.U16();
    uint16_t serverRtt = r.Ok() && !r.AtEnd() ? r.U16() : 0;
    if (!r.Ok() || peer == id || mode > 2)
        return;
    const Room *room = FindRoom(c.room);
    if (!room || std::find(room->members.begin(), room->members.end(), peer) == room->members.end())
        return;
    auto old = c.peers.find(peer);
    if (old == c.peers.end() || old->second.mode != mode) {
        if (mode == 1)
            Log("client %u -> client %u: direct connection (%u ms; through the server %u ms)", id, peer,
                unsigned(directRtt), unsigned(serverRtt));
        else if (mode == 2)
            Log("client %u -> client %u: through the server, better than directly (%u ms; directly %u ms)", id, peer,
                unsigned(serverRtt), unsigned(directRtt));
        else
            Log("client %u -> client %u: through the server (no direct connection)", id, peer);
    }
    c.peers[peer] = {mode, directRtt, serverRtt};
}

void ServerCore::AddDemoRoom(const std::string &name, const std::string &password, const Guid &application)
{
    Room room;
    room.id = m_nextRoom++;
    room.demo = true;
    room.host = kNobody;
    room.desc.flags = 0x2044; // as the original host after its settings (M0): joinable, migrate host
    room.desc.instance = NewGuid();
    room.desc.application = application;
    room.desc.maxPlayers = 6;
    room.desc.name = Clamp(name, kMaxSessionName);
    room.desc.password = Clamp(password, kMaxPassword);
    room.desc.user[0] = 8;
    room.desc.user[2] = 0x1E;
    Player host;
    host.id = NewPlayerId();
    host.shortName = host.longName = "Demo";
    host.data.assign(16, 0);
    room.players.push_back(PlayerRec{host, kNobody});
    Log("demo room %u \"%s\" (%s)", room.id, room.desc.name.c_str(),
        room.desc.password.empty() ? "no password" : "password");
    m_rooms[room.id] = std::move(room);
}

Guid ServerCore::NewGuid()
{
    Guid g;
    for (int i = 0; i < 16; i += 4) {
        uint32_t v = m_rng();
        std::memcpy(g.b + i, &v, 4);
    }
    g.b[7] = uint8_t((g.b[7] & 0x0F) | 0x40); // version 4 (Data3 high nibble, little-endian)
    g.b[8] = uint8_t((g.b[8] & 0x3F) | 0x80);
    return g;
}

uint32_t ServerCore::NewPlayerId()
{
    uint32_t id = m_nextPlayer++;
    if (id == 0 || id == 1 || id == 0xFFFFFFFFu)
        id = m_nextPlayer++;
    return id;
}

ServerCore::Room *ServerCore::FindRoom(uint32_t id)
{
    auto it = m_rooms.find(id);
    return it == m_rooms.end() ? nullptr : &it->second;
}

void ServerCore::Send(ClientId to, Channel channel, Writer &w)
{
    if (to != kNobody && m_send)
        m_send(to, channel, std::move(w.Out()));
}

void ServerCore::SendToMembers(const Room &room, ClientId except, Channel channel, Writer &w)
{
    for (ClientId m : room.members) {
        if (m == except)
            continue;
        Writer copy;
        copy.Out() = w.Out();
        Send(m, channel, copy);
    }
}

void ServerCore::Reject(ClientId to, Op op, Reason reason)
{
    Log("client %u: %s rejected (%s)", to, OpName(op), ReasonName(reason));
    Writer w;
    w.U8(uint8_t(Op::Rejected));
    w.U8(uint8_t(op));
    w.U32(uint32_t(reason));
    Send(to, kReliable, w);
}

} // namespace cmr2
