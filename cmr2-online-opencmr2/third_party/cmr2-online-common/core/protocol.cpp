#include "protocol.h"

namespace cmr2 {
namespace proto {

const char *ReasonName(Reason r)
{
    switch (r) {
    case Reason::None: return "none";
    case Reason::BadVersion: return "protocol version mismatch";
    case Reason::NoSuchRoom: return "no such room";
    case Reason::WrongPassword: return "wrong password";
    case Reason::RoomFull: return "room full";
    case Reason::JoinDisabled: return "joining disabled";
    case Reason::NotInRoom: return "not in a room";
    case Reason::AlreadyInRoom: return "already in a room";
    case Reason::ServerFull: return "server full";
    case Reason::BadRequest: return "bad request";
    case Reason::NotHost: return "not the host";
    case Reason::ServerShutdown: return "server shutdown";
    }
    return "unknown";
}

const char *OpName(Op op)
{
    switch (op) {
    case Op::Hello: return "Hello";
    case Op::ListRooms: return "ListRooms";
    case Op::CreateRoom: return "CreateRoom";
    case Op::JoinRoom: return "JoinRoom";
    case Op::LeaveRoom: return "LeaveRoom";
    case Op::CreatePlayer: return "CreatePlayer";
    case Op::DestroyPlayer: return "DestroyPlayer";
    case Op::SetPlayerData: return "SetPlayerData";
    case Op::SetSessionDesc: return "SetSessionDesc";
    case Op::Data: return "Data";
    case Op::JoinVerdict: return "JoinVerdict";
    case Op::DirectHello: return "DirectHello";
    case Op::DataSkip: return "DataSkip";
    case Op::PeerStatus: return "PeerStatus";
    case Op::Welcome: return "Welcome";
    case Op::Rooms: return "Rooms";
    case Op::RoomCreated: return "RoomCreated";
    case Op::RoomJoined: return "RoomJoined";
    case Op::Rejected: return "Rejected";
    case Op::PlayerCreated: return "PlayerCreated";
    case Op::PlayerAdded: return "PlayerAdded";
    case Op::PlayerRemoved: return "PlayerRemoved";
    case Op::PlayerData: return "PlayerData";
    case Op::SessionDesc: return "SessionDesc";
    case Op::YouAreHost: return "YouAreHost";
    case Op::DataIn: return "DataIn";
    case Op::RoomLost: return "RoomLost";
    case Op::JoinCheck: return "JoinCheck";
    case Op::MemberLeft: return "MemberLeft";
    case Op::PeerAddress: return "PeerAddress";
    case Op::PeerGone: return "PeerGone";
    }
    return "?";
}

std::string Clamp(const std::string &s, size_t max)
{
    std::string out = s.substr(0, s.size() < max ? s.size() : max);
    // The game copies names with strcpy: no embedded zeros; no control
    // characters either (they would also break the server's log lines).
    for (char &c : out)
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F)
            c = ' ';
    return out;
}

void Put(Writer &w, const SessionDesc &d, bool withPassword)
{
    w.U32(d.flags);
    w.Id(d.instance);
    w.Id(d.application);
    w.U32(d.maxPlayers);
    w.U32(d.currentPlayers);
    w.Str(d.name);
    w.Str(withPassword ? d.password : std::string());
    for (uint32_t u : d.user)
        w.U32(u);
}

SessionDesc GetSessionDesc(Reader &r)
{
    SessionDesc d;
    d.flags = r.U32();
    d.instance = r.Id();
    d.application = r.Id();
    d.maxPlayers = r.U32();
    d.currentPlayers = r.U32();
    d.name = Clamp(r.Str(), kMaxSessionName);
    d.password = Clamp(r.Str(), kMaxPassword);
    for (uint32_t &u : d.user)
        u = r.U32();
    return d;
}

void Put(Writer &w, const Player &p)
{
    w.U32(p.id);
    w.Str(p.shortName);
    w.Str(p.longName);
    w.Blob(p.data);
}

Player GetPlayer(Reader &r)
{
    Player p;
    p.id = r.U32();
    p.shortName = Clamp(r.Str(), kMaxPlayerName);
    p.longName = Clamp(r.Str(), kMaxPlayerName);
    p.data = r.Blob(kMaxPlayerData);
    return p;
}

} // namespace proto
} // namespace cmr2
