#include "direct_paths.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace cmr2 {

namespace {

constexpr size_t kHeaderSize = sizeof(proto::kDirectMagic) + 1 + 4 * 4;
constexpr size_t kLossWindow = 10;      // keep-alive probes (10 s)
constexpr size_t kLossMinSamples = 10;
constexpr size_t kRecoveredSamples = 5;  // answered in a row: the losses are over

std::string AddressText(uint32_t address, uint16_t port)
{
    uint8_t o[4];
    memcpy(o, &address, 4);
    char b[32];
    snprintf(b, sizeof(b), "%u.%u.%u.%u:%u", o[0], o[1], o[2], o[3], port);
    return b;
}

std::string Ms(int v)
{
    return std::to_string(v) + " ms";
}

} // namespace

void DirectPaths::SetSelf(uint32_t client)
{
    std::lock_guard<std::mutex> l(m_lock);
    m_self = client;
}

void DirectPaths::AddPeer(uint32_t client, uint32_t keyLo, uint32_t keyHi, const std::vector<Candidate> &candidates,
                          int64_t now)
{
    std::lock_guard<std::mutex> l(m_lock);
    Peer p;
    p.keyLo = keyLo;
    p.keyHi = keyHi;
    p.candidates = candidates;
    p.since = now;
    p.nextProbe = now;
    m_peers[client] = p;
}

void DirectPaths::RemovePeer(uint32_t client)
{
    std::lock_guard<std::mutex> l(m_lock);
    auto it = m_peers.find(client);
    if (it == m_peers.end())
        return;
    if (it->second.reachable)
        Log("client " + std::to_string(client) + " left: direct connection closed");
    m_peers.erase(it);
}

void DirectPaths::Clear()
{
    std::lock_guard<std::mutex> l(m_lock);
    m_peers.clear();
}

void DirectPaths::Log(const std::string &line)
{
    if (m_log.size() < 100)
        m_log.push_back(line);
}

std::vector<std::string> DirectPaths::TakeLog()
{
    std::lock_guard<std::mutex> l(m_lock);
    std::vector<std::string> out;
    out.swap(m_log);
    return out;
}

void DirectPaths::Header(Bytes &out, uint8_t kind, uint32_t to, const Peer &p) const
{
    Writer w;
    w.Raw(proto::kDirectMagic, sizeof(proto::kDirectMagic));
    w.U8(kind);
    w.U32(m_self);
    w.U32(to);
    w.U32(p.keyLo);
    w.U32(p.keyHi);
    out = std::move(w.Out());
}

void DirectPaths::Probe(uint32_t client, Peer &p, const Candidate &to, int64_t now, const ServerLink &server,
                        const SendFn &send)
{
    Bytes d;
    Header(d, kProbe, client, p);
    Writer w;
    w.U32(p.nonce);
    w.U32(uint32_t(now));
    w.U16(server.rttMs);
    w.U8(server.lossPercent);
    d.insert(d.end(), w.Out().begin(), w.Out().end());
    send(to.address, to.port, std::move(d));
}

DirectPaths::PeerInfo DirectPaths::Info(uint32_t client, const Peer &p) const
{
    PeerInfo i;
    i.client = client;
    i.reachable = p.reachable;
    i.use = p.use;
    i.gaveUp = p.gaveUp;
    i.directRttMs = uint16_t(std::lround(p.rtt));
    i.serverRttMs = uint16_t(std::min(65535, int(p.myServerRtt) + int(p.peerServerRtt)));
    size_t n = p.answered.size(), ok = size_t(std::count(p.answered.begin(), p.answered.end(), true));
    i.directLoss = n >= kLossMinSamples ? uint8_t((n - ok) * 100 / n) : 0;
    i.serverLoss = uint8_t(100 - (100 - p.myServerLoss) * (100 - p.peerServerLoss) / 100);
    return i;
}

// Which way the data to this peer goes: directly unless that is clearly
// slower or lossier than through the server; back to direct once it is not
// slower any more (no flapping on small differences).
void DirectPaths::Decide(uint32_t client, Peer &p)
{
    if (!p.reachable) {
        p.use = false;
        return;
    }
    PeerInfo i = Info(client, p);
    bool known = p.peerServerRtt != 0 && p.myServerRtt != 0;
    bool slower = known && i.directRttMs > i.serverRttMs + kSlowerMarginMs;
    bool lossier = i.directLoss > i.serverLoss + kLossMarginPercent;
    // Back to direct: not slower than the server, and the last probes all answered.
    bool recovered = p.answered.size() < kRecoveredSamples ||
                     std::all_of(p.answered.end() - kRecoveredSamples, p.answered.end(), [](bool a) { return a; });
    bool better = (!known || i.directRttMs <= i.serverRttMs) && recovered;
    std::string numbers = " (directly " + Ms(i.directRttMs) + (i.directLoss ? ", " + std::to_string(i.directLoss) + "% lost" : "") +
                          ", through the server " + Ms(i.serverRttMs) +
                          (i.serverLoss ? ", " + std::to_string(i.serverLoss) + "% lost" : "") + ")";
    if (p.use && (slower || lossier)) {
        p.use = false;
        Log("client " + std::to_string(client) + ": through the server is " + (slower ? "faster" : "more reliable") +
            ", using it" + numbers);
    } else if (!p.use && better) {
        p.use = true;
        p.answered.clear(); // losses from before do not count against the path any more
        Log("client " + std::to_string(client) + ": directly" + numbers);
    }
}

bool DirectPaths::OnDatagram(const uint8_t *data, size_t size, uint32_t address, uint16_t port, int64_t now,
                             const ServerLink &server, const SendFn &send, uint32_t &fromClient, Bytes &body)
{
    if (size < kHeaderSize || memcmp(data, proto::kDirectMagic, sizeof(proto::kDirectMagic)) != 0)
        return false;
    Reader r(data + sizeof(proto::kDirectMagic), size - sizeof(proto::kDirectMagic));
    uint8_t kind = r.U8();
    uint32_t from = r.U32(), to = r.U32(), keyLo = r.U32(), keyHi = r.U32();
    std::lock_guard<std::mutex> l(m_lock);
    auto it = m_peers.find(from);
    if (!r.Ok() || !m_self || to != m_self || it == m_peers.end())
        return false;
    Peer &p = it->second;
    if (p.keyLo != keyLo || p.keyHi != keyHi)
        return false;
    if (now - p.windowStart >= 1000) {
        p.windowStart = now;
        p.windowCount = 0;
    }
    if (++p.windowCount > kMaxDatagramsPerSecond)
        return false;
    p.lastHeard = now;
    p.myServerRtt = server.rttMs;
    p.myServerLoss = server.lossPercent;
    Candidate source;
    source.address = address;
    source.port = port;

    switch (kind) {
    case kProbe: {
        uint32_t nonce = r.U32(), sent = r.U32();
        uint16_t rtt = r.U16();
        uint8_t loss = r.U8();
        if (!r.Ok())
            return false;
        p.peerServerRtt = rtt;
        p.peerServerLoss = std::min<uint8_t>(loss, 100);
        Bytes d;
        Header(d, kAck, from, p);
        Writer w;
        w.U32(nonce);
        w.U32(sent);
        w.U16(server.rttMs);
        w.U8(server.lossPercent);
        d.insert(d.end(), w.Out().begin(), w.Out().end());
        send(address, port, std::move(d));
        return false;
    }
    case kAck: {
        uint32_t nonce = r.U32(), sent = r.U32();
        uint16_t rtt = r.U16();
        uint8_t loss = r.U8();
        // An answer to one of our recent probes (several are under way while
        // the round trip is longer than the probe interval).
        if (!r.Ok() || nonce == 0 || nonce > p.nonce || p.nonce - nonce > 64)
            return false;
        p.peerServerRtt = rtt;
        p.peerServerLoss = std::min<uint8_t>(loss, 100);
        uint32_t sample = uint32_t(now) - sent;
        if (sample < 10000)
            p.rtt = p.rtt == 0 ? double(sample) : 0.75 * p.rtt + 0.25 * double(sample);
        if (nonce == p.nonce && !p.answered.empty())
            p.answered.back() = true;
        p.path = source;
        if (!p.reachable) {
            p.reachable = true;
            p.gaveUp = false;
            p.answered.clear();
            Log("direct connection to client " + std::to_string(from) + " via " + AddressText(address, port) +
                " (round trip " + Ms(int(std::lround(p.rtt))) + ")");
        }
        Decide(from, p);
        return false;
    }
    case kData:
        fromClient = from;
        body.assign(data + kHeaderSize, data + size);
        return true;
    default:
        return false;
    }
}

void DirectPaths::Tick(int64_t now, const ServerLink &server, const SendFn &send)
{
    std::lock_guard<std::mutex> l(m_lock);
    if (!m_self)
        return;
    for (auto &entry : m_peers) {
        uint32_t client = entry.first;
        Peer &p = entry.second;
        p.myServerRtt = server.rttMs;
        p.myServerLoss = server.lossPercent;
        if (p.reachable) {
            if (now - p.lastHeard > kLostMs) {
                p.reachable = false;
                p.use = false;
                p.since = now;
                p.nextProbe = now;
                p.answered.clear();
                p.rtt = 0;
                Log("direct connection to client " + std::to_string(client) + " lost: game data through the server");
                continue;
            }
            if (now >= p.nextProbe) {
                p.nonce = NextNonce();
                p.answered.push_back(false);
                while (p.answered.size() > kLossWindow)
                    p.answered.pop_front();
                Probe(client, p, p.path, now, server, send);
                p.nextProbe = now + kKeepAliveMs;
                Decide(client, p);
            }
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
            Log("no direct connection to client " + std::to_string(client) +
                " (routers do not let it through): game data through the server");
            continue;
        }
        if (now >= p.nextProbe) {
            p.nonce = NextNonce();
            for (const Candidate &c : p.candidates)
                Probe(client, p, c, now, server, send);
            p.nextProbe = now + (phase < 3000 ? kProbeFastMs : kProbeSlowMs);
        }
    }
}

bool DirectPaths::Route(uint32_t client, const uint8_t *body, size_t size, Candidate &to, Bytes &datagram) const
{
    std::lock_guard<std::mutex> l(m_lock);
    auto it = m_peers.find(client);
    if (it == m_peers.end() || !it->second.use)
        return false;
    Header(datagram, kData, client, it->second);
    datagram.insert(datagram.end(), body, body + size);
    to = it->second.path;
    return true;
}

std::vector<DirectPaths::PeerInfo> DirectPaths::Peers() const
{
    std::lock_guard<std::mutex> l(m_lock);
    std::vector<PeerInfo> out;
    for (const auto &entry : m_peers)
        out.push_back(Info(entry.first, entry.second));
    return out;
}

bool DirectPaths::Uses(uint32_t client) const
{
    std::lock_guard<std::mutex> l(m_lock);
    auto it = m_peers.find(client);
    return it != m_peers.end() && it->second.use;
}

} // namespace cmr2
