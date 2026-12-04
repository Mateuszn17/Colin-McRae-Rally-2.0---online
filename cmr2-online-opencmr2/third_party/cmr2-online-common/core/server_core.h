// Room logic of the server, independent of the transport.
//
// The transport (in-process link in M1, ENet in cmr2-server.exe from M2) calls
// OnConnect / OnPacket / OnDisconnect and delivers what the core hands to the
// send callback. Not thread-safe: the caller serializes the calls.
#pragma once

#include "protocol.h"

#include <functional>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace cmr2 {

struct ServerConfig {
    uint32_t maxClients = 256;
    uint32_t maxRooms = 64;
    // Protection of a server open to the internet (see docs/BEZPIECZENSTWO.md).
    uint32_t maxPlayersPerClient = 2;   // CMR2 has one player per computer
    uint32_t helloTimeoutMs = 10000;    // connected but silent -> dropped
    uint32_t maxWrongPasswords = 5;     // per client within passwordWindowMs -> dropped
    uint32_t passwordWindowMs = 60000;
    uint32_t maxBadGameMessages = 20;   // messages the filter refused -> dropped
    uint32_t joinCheckTimeoutMs = 5000; // "host checks" room: the host must answer within this
    // Introduce the players of a room to each other for direct connections
    // (car states without the detour through the server). They then learn each
    // other's IP addresses; false = everything through the server.
    bool directConnections = true;
};

// What the server is doing, for its window (cmr2-server.exe). ServerCore fills
// the room part, the transport adds the network part.
struct ServerState {
    struct Client {
        uint32_t id = 0;
        proto::ClientKind kind = proto::ClientKind::Unknown;
        uint32_t room = 0;                // 0 = waiting room (connected, in no game)
        std::vector<std::string> players; // nicknames of its players
        std::string nick;                 // last nickname used (known after its first game)
        // network (transport)
        std::string address;
        bool relayed = true;      // some game traffic of this client still goes through the server
        bool directCapable = false; // asked for direct connections (DirectHello)
        uint32_t roomPeers = 0;   // other machines in its room
        uint32_t directPeers = 0; // ... reached directly (reported by the client)
        uint32_t fasterViaServer = 0; // ... with a direct path, but the server is faster
        uint32_t rttMs = 0;
        uint32_t lossPercent = 0;
        uint64_t bytesIn = 0, bytesOut = 0; // payload, since connected
        uint64_t connectedSeconds = 0;
    };
    struct Player {
        uint32_t id = 0;
        std::string name;
        uint32_t owner = 0; // client id
    };
    struct Room {
        uint32_t id = 0;
        std::string name;
        bool password = false;
        bool joinable = false; // accepts new players (DirectPlay flags)
        bool racing = false;   // car states flowing in the last seconds
        bool demo = false;
        uint32_t flags = 0;
        uint32_t maxPlayers = 0;
        uint32_t host = 0; // client id, 0 = nobody (demo room)
        std::vector<uint32_t> members;
        std::vector<Player> players;
    };
    std::vector<Client> clients;
    std::vector<Room> rooms;
    // protection (transport): addresses blocked right now, clients dropped since start
    size_t blockedAddresses = 0;
    uint64_t droppedClients = 0;
    // network totals (transport): real UDP traffic including ENet overhead
    uint64_t udpBytesIn = 0, udpBytesOut = 0, udpPacketsIn = 0, udpPacketsOut = 0;
};

class ServerCore {
public:
    using ClientId = uint32_t;
    using SendFn = std::function<void(ClientId, proto::Channel, Bytes &&)>;
    using LogFn = std::function<void(const std::string &)>;
    // The core asks the transport to disconnect a misbehaving client; block =
    // also refuse its address for a while (abuse, not just a silent client).
    // Called during OnPacket / Tick: the transport must act after the call returns.
    using DropFn = std::function<void(ClientId, const char *reason, bool block)>;

    ServerCore(SendFn send, LogFn log, ServerConfig config = ServerConfig());

    // false = refused (server full); the transport should drop the connection.
    // address / port: as the transport sees the client (ENet's form: IPv4 in
    // network byte order); 0 = unknown, then no direct connections for it.
    bool OnConnect(ClientId client, uint32_t address = 0, uint16_t port = 0);
    void OnDisconnect(ClientId client);
    void OnPacket(ClientId client, proto::Channel channel, const uint8_t *data, size_t size);

    // A room whose host is not a real client: lets a single game instance see a
    // room in the list and go through the password / join screens (M1 test).
    void AddDemoRoom(const std::string &name, const std::string &password, const Guid &application);

    void SetLog(LogFn log) { m_log = std::move(log); }
    void SetDrop(DropFn drop) { m_drop = std::move(drop); }

    // Time-based checks (silent clients); call regularly, e.g. every Service().
    void Tick();

    size_t RoomCount() const { return m_rooms.size(); }
    size_t ClientCount() const { return m_clients.size(); }

    // Rooms, members and players (the room part of ServerState).
    void Describe(ServerState &out) const;

    // Monotonic milliseconds (steady clock).
    static int64_t NowMs();

private:
    static constexpr ClientId kNobody = 0;

    struct Client {
        bool welcomed = false;
        proto::ClientKind kind = proto::ClientKind::Unknown;
        uint32_t room = 0; // 0 = none
        std::string lastNick; // of its last player, also shown in the waiting room
        int64_t connectedMs = 0;
        bool dropped = false; // asked the transport to disconnect it: ignore it from now on
        uint32_t wrongPasswords = 0;
        int64_t wrongPasswordSince = 0;
        uint32_t badGameMessages = 0;
        uint32_t pendingJoin = 0; // token of a join the room's host is checking
        // direct connections
        uint32_t address = 0; // as the transport sees it
        uint16_t port = 0;
        bool direct = false;  // sent DirectHello
        uint16_t localPort = 0;
        std::vector<uint32_t> localAddresses; // private networks
        struct PeerLink {
            uint8_t mode = 0; // PeerStatus: 1 direct, 2 server faster, 0 server
            uint16_t directRttMs = 0, serverRttMs = 0;
        };
        std::map<ClientId, PeerLink> peers; // as the client reports them (PeerStatus)
    };
    struct PlayerRec {
        proto::Player player;
        ClientId owner = kNobody;
    };
    struct Room {
        uint32_t id = 0;
        proto::SessionDesc desc;
        ClientId host = kNobody;
        std::vector<ClientId> members; // in join order; the first one becomes host on migration
        std::vector<PlayerRec> players;
        bool demo = false;
        int64_t lastCarStateMs = -1000000; // last 0x0B game message (car state, 25/s while driving)
        // "Host checks" room (OpenCMR2 bridge): the host keeps the password.
        bool hostChecks = false;
        bool hostPasswordRequired = false; // shown in the room list
        bool joinsClosed = false;          // its host left: nobody can check passwords any more
    };
    struct PendingJoin {
        ClientId client = kNobody;
        uint32_t room = 0;
        int64_t deadline = 0;
    };

    void HandleHello(ClientId id, Client &c, Reader &r);
    void HandleList(ClientId id, Reader &r);
    void HandleCreate(ClientId id, Client &c, Reader &r);
    void HandleJoin(ClientId id, Client &c, Reader &r);
    void HandleCreatePlayer(ClientId id, Room &room, Reader &r);
    void HandleDestroyPlayer(ClientId id, Room &room, Reader &r);
    void HandleSetPlayerData(ClientId id, Room &room, Reader &r);
    void HandleSetSessionDesc(ClientId id, Room &room, Reader &r);
    void HandleData(ClientId id, Room &room, proto::Channel channel, Reader &r, bool withSkip);
    void HandleDirectHello(ClientId id, Client &c, Reader &r);
    void HandlePeerStatus(ClientId id, Client &c, Reader &r);
    void IntroducePeers(ClientId id, const Room &room);
    void PutPeerAddress(Writer &w, ClientId about, const Client &of, const Client &to, uint32_t keyLo, uint32_t keyHi);
    void HandleJoinVerdict(ClientId id, Reader &r);
    void Admit(ClientId id, Client &c, Room &room);
    void CancelJoin(uint32_t token, proto::Reason reason);

    void LeaveRoom(ClientId id, Client &c);
    void RemovePlayer(Room &room, size_t index);
    proto::SessionDesc PublicDesc(const Room &room) const;
    Guid NewGuid();
    uint32_t NewPlayerId();
    Room *FindRoom(uint32_t id);

    void Send(ClientId to, proto::Channel channel, Writer &w);
    void SendToMembers(const Room &room, ClientId except, proto::Channel channel, Writer &w);
    void Reject(ClientId to, proto::Op op, proto::Reason reason);
    void Log(const char *fmt, ...);
    void Drop(ClientId id, Client &c, const char *reason, bool block = true);

    SendFn m_send;
    LogFn m_log;
    DropFn m_drop;
    ServerConfig m_config;
    std::map<ClientId, Client> m_clients;
    std::map<uint32_t, Room> m_rooms;
    uint32_t m_nextRoom = 1;
    std::map<uint32_t, PendingJoin> m_pendingJoins; // by token
    uint32_t m_nextToken = 1;
    uint32_t m_nextPlayer;
    std::mt19937 m_rng;
};

} // namespace cmr2
