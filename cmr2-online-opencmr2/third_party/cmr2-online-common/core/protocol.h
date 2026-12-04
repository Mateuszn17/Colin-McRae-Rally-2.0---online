// Client <-> server protocol (see PROJEKT.md, section 4.4).
//
// Every packet starts with one Op byte. Two channels: reliable and ordered
// (everything except unreliable game data) and unreliable (game data sent by
// the game without DPSEND_GUARANTEED: car states, split times).
//
// The model mirrors DirectPlay: a room is a DirectPlay session, a client is one
// game instance ("machine"), a player is a DirectPlay player. The server keeps
// the rooms and relays everything; it never interprets game messages.
#pragma once

#include "wire.h"

namespace cmr2 {
namespace proto {

constexpr uint32_t kMagic = 0x4E324D43; // "CM2N"
constexpr uint16_t kVersion = 1;

enum Channel : uint8_t { kReliable = 0, kUnreliable = 1, kChannelCount = 2 };

enum class ClientKind : uint8_t { Unknown = 0, OriginalGame = 1, OpenCMR2 = 2, Test = 3 };

// Limits that protect the game's fixed-size buffers (CMR2Decomp: session name
// 0x104 bytes, password 20, player names 100) and the server.
constexpr size_t kMaxSessionName = 31;
constexpr size_t kMaxPassword = 19;
constexpr size_t kMaxPlayerName = 31;
constexpr size_t kMaxPlayerData = 64;     // the game uses 16 bytes
constexpr size_t kMaxGameMessage = 4096; // the biggest seen in M0 is 452 bytes
constexpr uint32_t kMaxPlayersPerRoom = 8; // CMR2 allows 8

// DirectPlay session flags the protocol cares about.
constexpr uint32_t kSessionJoinDisabled = 0x00000020;
constexpr uint32_t kSessionNewPlayersDisabled = 0x00000001;
constexpr uint32_t kSessionPasswordRequired = 0x00000400;

enum class Op : uint8_t {
    // client -> server
    Hello = 1,       // u32 magic, u16 version, u8 kind, Guid application
    ListRooms = 2,   // Guid application
    CreateRoom = 3,  // SessionDesc (with password)
    JoinRoom = 4,    // Guid instance, str password
    LeaveRoom = 5,   //
    CreatePlayer = 6,   // u32 tag, str short, str long, blob data
    DestroyPlayer = 7,  // u32 player
    SetPlayerData = 8,  // u32 player, blob data
    SetSessionDesc = 9, // SessionDesc (with password); host only
    Data = 10,          // u32 from, u32 to, blob (channel = guaranteed or not)
    JoinVerdict = 11,   // u32 token, u8 accepted   (host of a "host checks" room, answer to JoinCheck)
    DirectHello = 12,   // u16 local port, u8 n, u32 address[n]   (direct connections: see below)
    DataSkip = 13,      // u32 from, u32 to, u8 n, u32 client[n], blob   (Data, but not to these clients)
    PeerStatus = 14,    // u32 client, u8 mode, u16 direct rtt, u16 rtt through the server   (for the server's window)

    // server -> client
    Welcome = 64,       // u16 version, u32 client id
    Rooms = 65,         // u16 count, SessionDesc[] (without password)
    RoomCreated = 66,   // SessionDesc (with password); the client is the host
    RoomJoined = 67,    // SessionDesc (with password), u16 count, Player[]
    Rejected = 68,      // u8 op, u32 Reason
    PlayerCreated = 69, // u32 tag, u32 player   (answer to CreatePlayer)
    PlayerAdded = 70,   // Player, u32 current players   -> DPSYS_CREATEPLAYERORGROUP
    PlayerRemoved = 71, // Player, u32 current players   -> DPSYS_DESTROYPLAYERORGROUP
    PlayerData = 72,    // u32 player, blob              -> DPSYS_SETPLAYERORGROUPDATA
    SessionDesc = 73,   // SessionDesc (with password)   -> DPSYS_SETSESSIONDESC
    YouAreHost = 74,    //                               -> DPSYS_HOST
    DataIn = 75,        // u32 from, u32 to, blob
    RoomLost = 76,      // u32 Reason                    -> DPSYS_SESSIONLOST
    JoinCheck = 77,     // u32 token, u32 client, str password   (to the host of a "host checks" room)
    MemberLeft = 78,    // u32 client                            (to the host of a "host checks" room)
    PeerAddress = 79,   // u32 client, u32 key lo, u32 key hi, u8 n, (u32 address, u16 port)[n]
    PeerGone = 80,      // u32 client
};

// Extensions (version 1, optional fields at the end of a message; older
// clients ignore them and older servers do not send them):
//   CreateRoom    ... u8 options   kRoomHostChecks: the host checks passwords (JoinCheck)
//   PlayerAdded   ... u32 owner    client id of the machine that owns the player
//   PlayerRemoved ... u32 owner
// "Host checks" rooms are made by the OpenCMR2 bridge: the game hosting the
// session keeps the password, so the server asks the host whether a joining
// machine may come in.
constexpr uint8_t kRoomHostChecks = 0x01;

// Direct connections between players (extension of version 1):
//   Welcome     ... u8 features   kFeatureDirect: the server introduces players to each other
//   RoomJoined  ... u16 n, u32 owner[n]   client ids owning the listed players
// A client that wants direct connections answers Welcome with DirectHello (its
// socket's port and its addresses in private networks). For every two such
// clients in one room the server sends each a PeerAddress of the other: the
// addresses to try (the one the server sees, plus the private ones when both
// are behind the same public address) and a random key shared by the pair.
// The clients then send each other UDP datagrams from the socket they use for
// the server (NAT hole punching), see DirectPacket in client_session.cpp. Once
// a peer answers, unreliable game data (car states) goes to it directly and the
// rest to the server with DataSkip; everything reliable stays on the server.
// A direct path that is clearly slower than the way through the server is not
// used (core/direct_paths.h). PeerStatus tells the server how a client reaches
// a peer: mode 1 directly, 2 through the server because it is faster, 0
// through the server (no direct path).
// PeerGone ends a pair (a client left the room). Addresses are IPv4 in ENet's
// form (network byte order), written with U32 like any other number.
constexpr uint8_t kFeatureDirect = 0x01;
constexpr uint8_t kDirectMagic[4] = {'C', '2', 'O', 'D'}; // first bytes of a direct datagram
constexpr size_t kMaxDirectAddresses = 8;

enum class Reason : uint32_t {
    None = 0,
    BadVersion = 1,
    NoSuchRoom = 2,
    WrongPassword = 3,
    RoomFull = 4,
    JoinDisabled = 5,
    NotInRoom = 6,
    AlreadyInRoom = 7,
    ServerFull = 8,
    BadRequest = 9,
    NotHost = 10,
    ServerShutdown = 11,
};

const char *ReasonName(Reason r);
const char *OpName(Op op);

// DPSESSIONDESC2 without pointers.
struct SessionDesc {
    uint32_t flags = 0;
    Guid instance;
    Guid application;
    uint32_t maxPlayers = 0;
    uint32_t currentPlayers = 0;
    std::string name;
    std::string password;
    uint32_t user[4] = {};
};

struct Player {
    uint32_t id = 0;
    std::string shortName;
    std::string longName;
    Bytes data; // "remote data" given to CreatePlayer / SetPlayerData
};

void Put(Writer &w, const SessionDesc &d, bool withPassword);
SessionDesc GetSessionDesc(Reader &r);
void Put(Writer &w, const Player &p);
Player GetPlayer(Reader &r);

std::string Clamp(const std::string &s, size_t max);

} // namespace proto
} // namespace cmr2
