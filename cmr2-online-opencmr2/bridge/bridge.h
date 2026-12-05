// cmr2online-bridge: connects OpenCMR2 (the official one or the version with a
// lobby, github.com/prbartosh/cmr2; on macOS, Linux or Windows) to a CMR2 Online
// server without changing the game.
//
// The game finds network games at the addresses in [net] peers of
// opencmr2.ini. The bridge listens there (127.0.0.1:28710) and speaks the
// game's LAN protocol (opencmr2_lan.h) on one side and the CMR2 Online
// protocol on the other:
//
//   - search:  every room of the server is answered as a LAN game;
//   - joining: the game joins "the bridge", which joins the room on the server
//              and plays the host of a LAN session towards the game: the other
//              players appear as machines of that session;
//   - hosting: the bridge asks the game's own port whether it hosts a session;
//              if so it opens a room on the server ("host checks": the game
//              keeps the password). Every machine that joins the room gets its
//              own connection to the game (a "proxy"), so the game sees normal
//              LAN machines, and it checks their passwords itself;
//   - the server's host migration: when the bridge becomes the room's host,
//              it makes the game the host of its LAN session (the game's own
//              migration) and reconnects the other players as proxies.
//
// The bridge connects to the server only while the game searches, hosts or
// plays (and leaves it a minute after), so it can run all the time in the
// background (a LaunchAgent on macOS) without keeping a server slot.
//
// Single-threaded: call Step() in a loop.
#pragma once

#include "client_session.h"
#include "opencmr2_lan.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

typedef struct _ENetHost ENetHost;
typedef struct _ENetPeer ENetPeer;
typedef struct _ENetEvent ENetEvent;

namespace bridge {

struct Config {
    std::string server;        // CMR2 Online server: host[:port]
    uint16_t port = 28710;     // the bridge on 127.0.0.1 (the game's [net] peers); outside
                               // OpenCMR2's 28620 and the lobby ports 28630-28694
    uint16_t gamePort = 28620; // the game's own UDP port ([net] port), to see it host
    uint32_t timeoutMs = 5000;
    bool verbose = false;      // log the game's connections and the traffic every 5 s
    bool direct = true;        // car states straight to the other players' machines when possible
    std::function<void(const std::string &)> log;
};

class Bridge {
public:
    enum class Mode { Idle, Joined, Hosting };

    explicit Bridge(Config config);
    ~Bridge();

    bool Start(std::string &error);
    void Step(uint32_t waitMs);
    void Stop();

    bool ServerConnected() const;
    Mode GetMode() const { return m_mode; }

private:
    struct Proxy; // a connection to the hosting game for one remote machine

    static int Intercept(ENetHost *host, ENetEvent *event); // raw search datagrams
    bool IsProxyMachine(uint8_t machine) const;
    Proxy *ProxyForPlayer(uint32_t serverPlayer);
    void CloseProxy(Proxy &p, bool tellServer);
    void CloseAllProxies();
    std::vector<lan::Machine> Machines() const;

    // server
    void EnsureServer(int64_t now);
    bool NeedServer(int64_t now) const;
    void ServerEvents();
    void OnServerLost();
    // the game joining through the bridge ("face")
    void ServiceFace();
    void HandleRaw(const uint8_t *data, size_t size, uint32_t address, uint16_t port);
    void ReplyRooms(uint32_t nonce, const cmr2::Guid &application, uint32_t address, uint16_t port);
    void FaceReceive(ENetPeer *peer, const uint8_t *data, size_t size, uint8_t channel);
    void GameJoin(ENetPeer *peer, lan::Reader &r);
    void GameMessage(const uint8_t *data, size_t size, uint8_t channel);
    void GameGone();
    void SendGame(const lan::Writer &w, bool reliable);
    void SendMachines();
    uint8_t VirtualMachineFor(uint32_t serverPlayer);
    void MakeGameHost();
    // the game hosting
    void QueryGame(int64_t now);
    void GameHosts(const lan::Desc &desc, bool passwordRequired, uint16_t port);
    void StopHosting(const char *why);
    Proxy *NewProxy(uint32_t client, uint8_t resumeMachine);
    Proxy *ProxyOf(uint32_t client);
    Proxy *Primary();
    void ServiceProxies(int64_t now);
    void ProxyReceive(Proxy &p, const uint8_t *data, size_t size, uint8_t channel);
    void ProxySend(Proxy &p, const lan::Writer &w, bool reliable);
    void AddRemoteToProxy(Proxy &p, const cmr2::proto::Player &player);
    void SyncLocalPlayer(const lan::Player &player);
    // both
    void DeliverServerData(const cmr2::Event &e);
    lan::Desc LanDescFromRoom(const cmr2::proto::SessionDesc &room) const;
    cmr2::proto::SessionDesc RoomFromLan(const lan::Desc &d, bool passwordRequired) const;
    void Map(uint32_t serverId, uint32_t localId);
    void Unmap(uint32_t serverId);
    uint32_t LocalOf(uint32_t serverId) const;
    uint32_t ServerOf(uint32_t localId) const;
    void ResetSession();
    void Log(const std::string &line);
    void Verbose(const std::string &line);
    void TrafficReport(int64_t now);

    Config m_config;
    cmr2::Guid m_application; // CMR2's DirectPlay application GUID
    std::unique_ptr<cmr2::ClientSession> m_server;
    int64_t m_nextServerTry = 0;
    bool m_serverWarned = false;
    int64_t m_wantServer = -100000;  // the game hosts and the server is not there yet
    int64_t m_lastNeeded = -100000;

    // verbose: messages since the last report
    uint32_t m_fromGame = 0, m_toGame = 0, m_fromServer = 0;
    uint64_t m_directInBase = 0, m_directOutBase = 0; // ClientSession's direct counters at the last report
    int64_t m_lastTraffic = 0;

    ENetHost *m_face = nullptr;
    std::map<ENetPeer *, int64_t> m_pending; // connected, no JOIN yet
    ENetPeer *m_game = nullptr;              // Joined: the game's connection
    uint16_t m_gamePortSeen = 0;
    int64_t m_lastGameSearch = -100000;
    int64_t m_lastRoomRequest = -100000;

    Mode m_mode = Mode::Idle;
    cmr2::proto::SessionDesc m_room; // the server's room (with password when known)
    std::map<uint32_t, uint32_t> m_toLocal, m_toServer;
    std::set<uint32_t> m_ours;                 // server ids of the game's own players
    std::map<uint32_t, uint32_t> m_owner;      // server player -> owning client
    // Joined: the other players as machines of the bridge's LAN session
    static constexpr uint8_t kBridgeMachine = 1, kGameMachine = 2;
    std::map<uint8_t, uint32_t> m_virtual;     // machine -> its (one) server player

    // Hosting
    cmr2::Guid m_hostedInstance;                     // the game's own session instance
    lan::Desc m_hostedDesc;
    bool m_hostedPasswordRequired = false;
    std::string m_hostedPassword;              // known after a proxy joined (or from the server)
    bool m_hostChecks = false;                 // the server room asks us about joins
    int64_t m_lastHostedReply = 0;
    int64_t m_lastGameQuery = -100000;
    uint32_t m_queryNonce = 0;
    std::vector<std::unique_ptr<Proxy>> m_proxies;
};

} // namespace bridge
