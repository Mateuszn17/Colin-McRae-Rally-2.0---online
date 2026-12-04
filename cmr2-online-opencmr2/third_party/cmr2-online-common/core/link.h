// Connection of one client to the server. M1: LocalLink (server inside the
// same process); M2: ENet over UDP. Implementations must be safe to call from
// one thread while delivering from another.
#pragma once

#include "direct_paths.h"
#include "protocol.h"

#include <memory>
#include <string>
#include <vector>

namespace cmr2 {

struct Packet {
    proto::Channel channel = proto::kReliable;
    Bytes data;
};

// Game data that came directly from another client (direct connections,
// DirectPaths): the sender, already checked, and the body (from player, to
// player, blob).
struct RawDatagram {
    uint32_t client = 0;
    Bytes data;
};

class Link {
public:
    virtual ~Link() = default;
    // Starts the connection; false + error when it cannot even start.
    virtual bool Connect(std::string &error) = 0;
    virtual bool Connected() const = 0;
    // true when the connection was lost (or refused) after Connect.
    virtual bool Lost() const = 0;
    virtual void Send(proto::Channel channel, Bytes &&data) = 0;
    // Non-blocking: next received packet, if any.
    virtual bool Poll(Packet &out) = 0;
    virtual void Close() = 0;
    virtual std::string Describe() const = 0;

    // Direct connections (optional): the link's network thread runs the
    // DirectPaths (probes, keep-alives, round trips); datagrams that start with
    // proto::kDirectMagic do not reach the connection. Game data from peers
    // arrives through PollRaw; SendRaw sends a datagram from the same socket.
    virtual DirectPaths *Direct() { return nullptr; }
    virtual void SendRaw(uint32_t, uint16_t, Bytes &&) {}
    virtual bool PollRaw(RawDatagram &) { return false; }
    // The socket's local port (0 until known) and this computer's addresses in
    // private networks (for players behind the same router).
    virtual uint16_t LocalPort() const { return 0; }
    virtual std::vector<uint32_t> LocalAddresses() const { return {}; }
    // Tests: drop direct datagrams both ways (as a router that stops passing
    // them), or hold the outgoing ones back (a slow direct path).
    virtual void SetRawBlocked(bool) {}
    virtual void SetRawDelay(uint32_t) {}
};

} // namespace cmr2
