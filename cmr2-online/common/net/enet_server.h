// ServerCore behind an ENet host on one UDP port: what cmr2-server.exe runs
// (and the network tests, inside their own process). Single-threaded: call
// Service() in a loop.
//
// Protection of a server open to the internet (docs/BEZPIECZENSTWO.md):
//   - ENet limits: packet size, buffered data per client, clients per address;
//   - message rate limits per client (packets/s and bytes/s, with bursts);
//   - misbehaving clients are disconnected and their address refused for a while.
#pragma once

#include "server_core.h"

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

typedef struct _ENetHost ENetHost;
typedef struct _ENetPeer ENetPeer;

namespace cmr2 {

struct NetLimits {
    size_t maxPacketSize = 16 * 1024;       // largest legitimate message: ~4.1 kB
    size_t maxWaitingData = 256 * 1024;     // buffered incoming data per client
    size_t clientsPerAddress = 8;           // several players behind one router
    double packetsPerSecond = 200;          // a driving player sends ~30/s
    double packetBurst = 400;
    double bytesPerSecond = 64 * 1024;      // a driving player sends ~1-2 kB/s
    double byteBurst = 128 * 1024;
    uint32_t blockMs = 10 * 60 * 1000;      // abuse: address refused for 10 minutes
    uint32_t shortBlockMs = 60 * 1000;      // not a CMR2 Online client: 1 minute
    size_t maxBlockedAddresses = 10000;
};

class EnetServer {
public:
    EnetServer(ServerConfig config, ServerCore::LogFn log, NetLimits limits = NetLimits());
    ~EnetServer();

    // bindAddress empty = all interfaces.
    bool Start(const std::string &bindAddress, uint16_t port, std::string &error);
    // Waits up to timeoutMs for network events and handles them.
    void Service(uint32_t timeoutMs);
    void Stop();

    ServerCore &Core() { return m_core; }
    size_t ConnectionCount() const { return m_peers.size(); }

    // Rooms and clients with addresses, ping, loss and traffic (for the window).
    void Describe(ServerState &out);

private:
    struct PeerInfo {
        ENetPeer *peer = nullptr;
        uint64_t bytesIn = 0, bytesOut = 0;
        int64_t connectedMs = 0;
        double packetTokens = 0, byteTokens = 0;
        int64_t refillMs = 0;
    };
    struct PendingDrop {
        ServerCore::ClientId id;
        std::string reason;
        bool block;
    };

    void Send(ServerCore::ClientId to, proto::Channel channel, Bytes &&data);
    void Log(const std::string &line);
    bool WithinRate(PeerInfo &p, size_t bytes);
    bool Blocked(uint32_t address, int64_t now);
    void Block(uint32_t address, uint32_t ms, int64_t now);
    void DropNow(ServerCore::ClientId id, const std::string &reason, bool block);
    void ApplyPendingDrops();

    ServerConfig m_config;
    NetLimits m_limits;
    ServerCore::LogFn m_log;
    ServerCore m_core;
    ENetHost *m_host = nullptr;
    std::map<ServerCore::ClientId, PeerInfo> m_peers;
    std::map<uint32_t, int64_t> m_blocked; // IPv4 address (network order) -> until (ms)
    std::vector<PendingDrop> m_pendingDrops;
    uint64_t m_droppedClients = 0;
    int64_t m_lastTick = 0;
    // ENet keeps 32-bit totals; summed here into 64-bit ones.
    uint32_t m_lastSent = 0, m_lastReceived = 0, m_lastSentPackets = 0, m_lastReceivedPackets = 0;
    uint64_t m_totalSent = 0, m_totalReceived = 0, m_totalSentPackets = 0, m_totalReceivedPackets = 0;
    ServerCore::ClientId m_nextId = 1;
};

} // namespace cmr2
