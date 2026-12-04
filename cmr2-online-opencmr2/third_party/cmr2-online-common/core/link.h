// Connection of one client to the server. M1: LocalLink (server inside the
// same process); M2: ENet over UDP. Implementations must be safe to call from
// one thread while delivering from another.
#pragma once

#include "protocol.h"

#include <memory>
#include <string>
#include <vector>

namespace cmr2 {

struct Packet {
    proto::Channel channel = proto::kReliable;
    Bytes data;
};

// A UDP datagram outside the connection to the server, on the same socket:
// direct connections between clients (ClientSession). IPv4 in ENet's form.
struct RawDatagram {
    uint32_t address = 0;
    uint16_t port = 0;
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

    // Direct connections (optional): datagrams that start with
    // proto::kDirectMagic arrive through PollRaw instead of the connection.
    virtual bool RawSupported() const { return false; }
    virtual void SendRaw(uint32_t, uint16_t, Bytes &&) {}
    virtual bool PollRaw(RawDatagram &) { return false; }
    // The socket's local port (0 until known) and this computer's addresses in
    // private networks (for players behind the same router).
    virtual uint16_t LocalPort() const { return 0; }
    virtual std::vector<uint32_t> LocalAddresses() const { return {}; }
    // Tests: drop direct datagrams both ways (as a router that stops passing them).
    virtual void SetRawBlocked(bool) {}
};

} // namespace cmr2
