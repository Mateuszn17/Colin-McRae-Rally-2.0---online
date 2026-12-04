#include "enet_server.h"
#include "enet_link.h"

#include <enet/enet.h>

#include <algorithm>
#include <cstdint>

namespace cmr2 {

namespace {

std::string AddressText(const ENetAddress &address)
{
    char ip[64] = {};
    enet_address_get_host_ip(&address, ip, sizeof(ip));
    return ip;
}

std::string PeerAddress(const ENetPeer *peer)
{
    return AddressText(peer->address) + ":" + std::to_string(peer->address.port);
}

} // namespace

EnetServer::EnetServer(ServerConfig config, ServerCore::LogFn log, NetLimits limits)
    : m_config(config), m_limits(limits), m_log(log),
      m_core([this](ServerCore::ClientId to, proto::Channel channel, Bytes &&data) { Send(to, channel, std::move(data)); },
             log, config)
{
    m_core.SetDrop([this](ServerCore::ClientId id, const char *reason, bool block) {
        m_pendingDrops.push_back({id, reason, block});
    });
}

EnetServer::~EnetServer()
{
    Stop();
}

void EnetServer::Log(const std::string &line)
{
    if (m_log)
        m_log(line);
}

bool EnetServer::Start(const std::string &bindAddress, uint16_t port, std::string &error)
{
    if (!EnsureEnet()) {
        error = "network initialization failed";
        return false;
    }
    ENetAddress address = {};
    address.host = ENET_HOST_ANY;
    address.port = port;
    if (!bindAddress.empty() && enet_address_set_host(&address, bindAddress.c_str()) != 0) {
        error = "cannot use the bind address \"" + bindAddress + "\"";
        return false;
    }
    // One extra peer slot so that a client over the limit gets a clean refusal.
    m_host = enet_host_create(&address, m_config.maxClients + 1, proto::kChannelCount, 0, 0);
    if (!m_host) {
        error = "cannot open UDP port " + std::to_string(port) + " (already in use?)";
        return false;
    }
    // ENet's defaults (32 MB packets, 32 MB buffered per client, any number of
    // clients from one address) are far more than the game needs.
    m_host->maximumPacketSize = m_limits.maxPacketSize;
    m_host->maximumWaitingData = m_limits.maxWaitingData;
    m_host->duplicatePeers = m_limits.clientsPerAddress;
    return true;
}

void EnetServer::Send(ServerCore::ClientId to, proto::Channel channel, Bytes &&data)
{
    auto it = m_peers.find(to);
    if (it == m_peers.end())
        return;
    enet_uint32 flags = channel == proto::kReliable ? ENET_PACKET_FLAG_RELIABLE : ENET_PACKET_FLAG_UNSEQUENCED;
    ENetPacket *packet = enet_packet_create(data.data(), data.size(), flags);
    it->second.bytesOut += data.size();
    if (packet && enet_peer_send(it->second.peer, channel, packet) != 0)
        enet_packet_destroy(packet);
}

// Token buckets: a client may send packetsPerSecond / bytesPerSecond on
// average, with short bursts up to packetBurst / byteBurst.
bool EnetServer::WithinRate(PeerInfo &p, size_t bytes)
{
    int64_t now = ServerCore::NowMs();
    double seconds = double(now - p.refillMs) / 1000.0;
    p.refillMs = now;
    p.packetTokens = (std::min)(m_limits.packetBurst, p.packetTokens + seconds * m_limits.packetsPerSecond);
    p.byteTokens = (std::min)(m_limits.byteBurst, p.byteTokens + seconds * m_limits.bytesPerSecond);
    p.packetTokens -= 1;
    p.byteTokens -= double(bytes);
    return p.packetTokens >= 0 && p.byteTokens >= 0;
}

bool EnetServer::Blocked(uint32_t address, int64_t now)
{
    auto it = m_blocked.find(address);
    if (it == m_blocked.end())
        return false;
    if (it->second > now)
        return true;
    m_blocked.erase(it);
    return false;
}

void EnetServer::Block(uint32_t address, uint32_t ms, int64_t now)
{
    if (m_blocked.size() >= m_limits.maxBlockedAddresses) {
        for (auto it = m_blocked.begin(); it != m_blocked.end();)
            it = it->second <= now ? m_blocked.erase(it) : std::next(it);
        if (m_blocked.size() >= m_limits.maxBlockedAddresses)
            return;
    }
    int64_t &until = m_blocked[address];
    until = (std::max)(until, now + int64_t(ms));
}

void EnetServer::DropNow(ServerCore::ClientId id, const std::string &reason, bool block)
{
    auto it = m_peers.find(id);
    if (it == m_peers.end())
        return;
    ENetPeer *peer = it->second.peer;
    int64_t now = ServerCore::NowMs();
    if (block) {
        Block(peer->address.host, m_limits.blockMs, now);
        uint32_t ms = m_limits.blockMs;
        std::string time = ms >= 60000 ? std::to_string(ms / 60000) + " min" : std::to_string(ms / 1000) + " s";
        Log("address " + AddressText(peer->address) + " blocked for " + time + " (" + reason + ")");
    }
    ++m_droppedClients;
    peer->data = nullptr;
    // disconnect_now: no DISCONNECT event follows, so the core is told here.
    enet_peer_disconnect_now(peer, uint32_t(proto::Reason::BadRequest));
    m_peers.erase(it);
    m_core.OnDisconnect(id);
}

void EnetServer::ApplyPendingDrops()
{
    while (!m_pendingDrops.empty()) {
        std::vector<PendingDrop> drops;
        drops.swap(m_pendingDrops);
        for (const PendingDrop &d : drops)
            DropNow(d.id, d.reason, d.block);
    }
}

void EnetServer::Service(uint32_t timeoutMs)
{
    if (!m_host)
        return;
    ENetEvent event;
    int r = enet_host_service(m_host, &event, timeoutMs);
    while (r > 0) {
        int64_t now = ServerCore::NowMs();
        switch (event.type) {
        case ENET_EVENT_TYPE_CONNECT: {
            if (Blocked(event.peer->address.host, now)) {
                enet_peer_disconnect_now(event.peer, uint32_t(proto::Reason::BadRequest));
                break;
            }
            if (event.data != proto::kMagic) {
                // Port scanners and other programs: refuse, and quietly for a while.
                Log("connection from " + PeerAddress(event.peer) + " refused: not a CMR2 Online client");
                Block(event.peer->address.host, m_limits.shortBlockMs, now);
                enet_peer_disconnect_now(event.peer, 0);
                break;
            }
            ServerCore::ClientId id = m_nextId++;
            if (!m_core.OnConnect(id, event.peer->address.host, event.peer->address.port)) {
                enet_peer_disconnect_later(event.peer, uint32_t(proto::Reason::ServerFull));
                break;
            }
            event.peer->data = reinterpret_cast<void *>(uintptr_t(id));
            PeerInfo info;
            info.peer = event.peer;
            info.connectedMs = now;
            info.refillMs = now;
            info.packetTokens = m_limits.packetBurst;
            info.byteTokens = m_limits.byteBurst;
            m_peers[id] = info;
            Log("client " + std::to_string(id) + " is " + PeerAddress(event.peer));
            break;
        }
        case ENET_EVENT_TYPE_RECEIVE: {
            auto id = ServerCore::ClientId(reinterpret_cast<uintptr_t>(event.peer->data));
            auto peer = m_peers.find(id);
            if (id && peer != m_peers.end()) {
                peer->second.bytesIn += event.packet->dataLength;
                if (!WithinRate(peer->second, event.packet->dataLength)) {
                    Log("client " + std::to_string(id) + " dropped: sends too much (flooding)");
                    m_pendingDrops.push_back({id, "flooding", true});
                } else {
                    m_core.OnPacket(id, event.channelID == proto::kUnreliable ? proto::kUnreliable : proto::kReliable,
                                    event.packet->data, event.packet->dataLength);
                }
            }
            enet_packet_destroy(event.packet);
            ApplyPendingDrops();
            break;
        }
        case ENET_EVENT_TYPE_DISCONNECT: {
            auto id = ServerCore::ClientId(reinterpret_cast<uintptr_t>(event.peer->data));
            event.peer->data = nullptr;
            if (id) {
                m_peers.erase(id);
                m_core.OnDisconnect(id); // after erase: nothing more is sent to it
            }
            break;
        }
        default:
            break;
        }
        r = enet_host_check_events(m_host, &event);
    }
    int64_t now = ServerCore::NowMs();
    if (now - m_lastTick >= 1000) {
        m_lastTick = now;
        m_core.Tick();
        ApplyPendingDrops();
    }
    enet_host_flush(m_host);
}

void EnetServer::Describe(ServerState &out)
{
    m_core.Describe(out);
    if (m_host) {
        // Unsigned differences survive the 32-bit wrap-around.
        m_totalSent += uint32_t(m_host->totalSentData - m_lastSent);
        m_totalReceived += uint32_t(m_host->totalReceivedData - m_lastReceived);
        m_totalSentPackets += uint32_t(m_host->totalSentPackets - m_lastSentPackets);
        m_totalReceivedPackets += uint32_t(m_host->totalReceivedPackets - m_lastReceivedPackets);
        m_lastSent = m_host->totalSentData;
        m_lastReceived = m_host->totalReceivedData;
        m_lastSentPackets = m_host->totalSentPackets;
        m_lastReceivedPackets = m_host->totalReceivedPackets;
    }
    out.udpBytesOut = m_totalSent;
    out.udpBytesIn = m_totalReceived;
    out.udpPacketsOut = m_totalSentPackets;
    out.udpPacketsIn = m_totalReceivedPackets;
    int64_t now = ServerCore::NowMs();
    out.blockedAddresses = 0;
    for (const auto &entry : m_blocked)
        out.blockedAddresses += entry.second > now;
    out.droppedClients = m_droppedClients;
    for (ServerState::Client &c : out.clients) {
        auto it = m_peers.find(c.id);
        if (it == m_peers.end())
            continue;
        const PeerInfo &p = it->second;
        c.address = PeerAddress(p.peer);
        c.rttMs = p.peer->roundTripTime;
        c.lossPercent = uint32_t(uint64_t(p.peer->packetLoss) * 100 / ENET_PEER_PACKET_LOSS_SCALE);
        c.bytesIn = p.bytesIn;
        c.bytesOut = p.bytesOut;
        c.connectedSeconds = uint64_t((now - p.connectedMs) / 1000);
    }
}

void EnetServer::Stop()
{
    if (!m_host)
        return;
    for (auto &entry : m_peers)
        enet_peer_disconnect(entry.second.peer, uint32_t(proto::Reason::ServerShutdown));
    // Give the disconnects a moment to leave.
    for (int i = 0; i < 20 && !m_peers.empty(); ++i)
        Service(10);
    enet_host_destroy(m_host);
    m_host = nullptr;
    m_peers.clear();
}

} // namespace cmr2
