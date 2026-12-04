// Client connection to cmr2-server over ENet (UDP).
//
// A background thread owns the ENet host: it keeps the connection alive while
// the game is busy (e.g. loading a stage for several seconds) and moves
// packets between ENet and two locked queues. Reliable messages go on channel
// 0 (reliable, ordered); unreliable game data on channel 1 as unsequenced
// packets, like DirectPlay's non-guaranteed messages (no ordering, no drops
// because of ordering).
#pragma once

#include "link.h"

#include <cstdint>
#include <string>

namespace cmr2 {

constexpr uint16_t kDefaultServerPort = 28700;

// "host", "host:port", "1.2.3.4:port". false when the text is not an address.
bool ParseServerAddress(const std::string &text, std::string &host, uint16_t &port);

std::unique_ptr<Link> NewEnetLink(const std::string &address);

// Calls enet_initialize once per process (never deinitialized: the game DLL
// may be unloaded while the process exits).
bool EnsureEnet();

} // namespace cmr2
