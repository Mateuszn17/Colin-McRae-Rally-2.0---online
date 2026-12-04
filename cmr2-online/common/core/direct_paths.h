// Direct paths to the other machines of a room (protocol.h: PeerAddress), run
// by the network thread of the link, so that probes are answered and sent
// while the game is busy (loading a stage) and round trips are measured
// without the game's frame time in them.
//
// For every peer: probes to its candidate addresses until one answers (NAT
// hole punching), then a keep-alive probe every second that also measures the
// round trip and the losses. Each probe carries the sender's round trip and
// losses to the server, so both sides can compare
//     direct:             the measured round trip
//     through the server: my round trip to the server + the peer's
// and use whichever is faster: a direct path that is clearly slower (by more
// than kSlowerMarginMs) or clearly lossier is set aside until it is no longer
// slower. Either side decides for what it sends.
//
// Datagrams (on the socket used for the server), all numbers little-endian:
//   "C2OD" u8 kind, u32 from client, u32 to client, u32 key lo, u32 key hi, ...
//   Probe  u32 nonce, u32 sent ms, u16 server rtt ms, u8 server loss %
//   Ack    u32 nonce, u32 sent ms (echo), u16 server rtt ms, u8 server loss %
//   Data   u32 from player, u32 to player, blob      (unreliable game data)
// The key comes from the server and is known to the two clients only;
// anything without it is ignored.
//
// Thread-safe: the network thread calls OnDatagram / Tick, the game's thread
// the rest.
#pragma once

#include "protocol.h"

#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace cmr2 {

class DirectPaths {
public:
    struct Candidate {
        uint32_t address = 0; // IPv4 in ENet's form
        uint16_t port = 0;
    };
    // What the session needs to know about a peer.
    struct PeerInfo {
        uint32_t client = 0;
        bool reachable = false;  // it answers: a direct path exists
        bool use = false;        // ... and it is the faster way (data goes there)
        bool gaveUp = false;     // no answer: through the server (a new attempt later)
        uint16_t directRttMs = 0;
        uint16_t serverRttMs = 0; // through the server: mine + the peer's
        uint8_t directLoss = 0, serverLoss = 0; // percent
    };
    // A link: what the network thread knows about the connection to the server.
    struct ServerLink {
        uint16_t rttMs = 0;
        uint8_t lossPercent = 0;
    };
    using SendFn = std::function<void(uint32_t address, uint16_t port, Bytes &&datagram)>;

    static constexpr int64_t kProbeFastMs = 100; // while starting (3 s), then
    static constexpr int64_t kProbeSlowMs = 500; // until kGiveUpMs: no answer -> the server
    static constexpr int64_t kGiveUpMs = 10000;
    static constexpr int64_t kRetryMs = 30000;
    static constexpr int64_t kKeepAliveMs = 1000;
    static constexpr int64_t kLostMs = 8000;
    static constexpr int kSlowerMarginMs = 5;
    static constexpr int kLossMarginPercent = 10;
    static constexpr uint32_t kMaxDatagramsPerSecond = 500;

    enum Kind : uint8_t { kProbe = 1, kAck = 2, kData = 3 };

    void SetSelf(uint32_t client);
    void AddPeer(uint32_t client, uint32_t keyLo, uint32_t keyHi, const std::vector<Candidate> &candidates,
                 int64_t now);
    void RemovePeer(uint32_t client);
    void Clear();

    // Network thread: a datagram that starts with kDirectMagic. Probes and
    // acks are handled here (answers go out through send at once); a valid
    // Data datagram returns true with its sender and body (from player, to
    // player, blob) for the session.
    bool OnDatagram(const uint8_t *data, size_t size, uint32_t address, uint16_t port, int64_t now,
                    const ServerLink &server, const SendFn &send, uint32_t &fromClient, Bytes &body);
    // Network thread, often (every few ms): probes, keep-alives, decisions.
    void Tick(int64_t now, const ServerLink &server, const SendFn &send);

    // Game thread: a Data datagram for the peer, when data to it should go
    // directly (false: through the server).
    bool Route(uint32_t client, const uint8_t *body, size_t size, Candidate &to, Bytes &datagram) const;
    std::vector<PeerInfo> Peers() const;
    bool Uses(uint32_t client) const;
    // Lines for the log (established, lost, server faster, ...).
    std::vector<std::string> TakeLog();

private:
    struct Peer {
        uint32_t keyLo = 0, keyHi = 0;
        std::vector<Candidate> candidates;
        bool reachable = false;
        bool use = false;
        Candidate path;
        int64_t since = 0, nextProbe = 0, lastHeard = 0;
        bool gaveUp = false;
        int64_t retryAt = 0;
        double rtt = 0;          // smoothed direct round trip
        uint16_t peerServerRtt = 0;
        uint8_t peerServerLoss = 0;
        uint16_t myServerRtt = 0;
        uint8_t myServerLoss = 0;
        std::deque<bool> answered; // last keep-alive probes: answered or not
        uint32_t nonce = 0;
        int64_t windowStart = 0;
        uint32_t windowCount = 0;
    };
    void Header(Bytes &out, uint8_t kind, uint32_t to, const Peer &p) const;
    void Probe(uint32_t client, Peer &p, const Candidate &to, int64_t now, const ServerLink &server, const SendFn &send);
    void Decide(uint32_t client, Peer &p);
    PeerInfo Info(uint32_t client, const Peer &p) const;
    void Log(const std::string &line);
    uint32_t NextNonce() { return m_nextNonce ? m_nextNonce++ : (m_nextNonce = 2, 1); }

    mutable std::mutex m_lock;
    uint32_t m_self = 0;
    std::map<uint32_t, Peer> m_peers;
    uint32_t m_nextNonce = 1;
    std::vector<std::string> m_log;
};

} // namespace cmr2
