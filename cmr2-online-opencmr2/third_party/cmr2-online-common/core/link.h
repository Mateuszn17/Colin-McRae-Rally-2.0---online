// Connection of one client to the server. M1: LocalLink (server inside the
// same process); M2: ENet over UDP. Implementations must be safe to call from
// one thread while delivering from another.
#pragma once

#include "protocol.h"

#include <memory>
#include <string>

namespace cmr2 {

struct Packet {
    proto::Channel channel = proto::kReliable;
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
};

} // namespace cmr2
