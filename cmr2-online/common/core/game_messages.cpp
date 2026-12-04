#include "game_messages.h"

#include <cstring>

namespace cmr2 {

namespace {

// Longest chat text that fits the game's line: 256 bytes for
// "<name> > <text>" with names up to 31 characters (server limit).
constexpr size_t kMaxChatText = 200;

// Sizes the game sends (Network_SendPlayerMessage calls in the decompilation,
// confirmed by the M0 LAN test where seen).
size_t ExpectedSize(uint8_t type)
{
    switch (type) {
    case 0x00: return 0x101; // chat: type + 256 bytes of text
    case 0x02:               // race start (setup, host)
    case 0x03: return 0x1c4; // setup (452 bytes)
    case 0x06: return 2;     // car class
    case 0x07: return 1;     // ready
    case 0x08: return 8;     // split time {type, index, pad[2], time}
    case 0x09: return 8;     // stage time
    case 0x0A: return 12;    // finish {type, pad[3], time, total}
    case 0x0B: return 32;    // car state {type, pad, NetStats[30]}
    case 0x0C: return 1;     // leave results
    case 0x0D: return 1;     // continue
    case 0x0E: return 1;     // close
    case 0x0F: return 1;     // restart
    case 0x10: return 1;     // leave results (other path)
    case 0x11: return 0x108; // published leaderboard {type, valid, pad[2], data[0x104]}
    default: return 0;
    }
}

} // namespace

const char *CheckGameMessage(const uint8_t *data, size_t size, uint32_t gameMode)
{
    if (!data || size == 0)
        return "empty";
    uint8_t type = data[0];
    size_t expected = ExpectedSize(type);
    if (expected == 0)
        return "unknown message type";
    if (size != expected)
        return "wrong size for its type";
    switch (type) {
    case 0x00: {
        // The text must end within the limit (the game copies it with sprintf).
        const void *end = std::memchr(data + 1, 0, kMaxChatText + 1);
        if (!end)
            return "chat text too long or not terminated";
        return nullptr;
    }
    case 0x02:
    case 0x03: {
        uint8_t mode = data[4];               // gameMode: network modes 8..12
        uint8_t stage = uint8_t(data[5] >> 4); // bits 12..15: stage 0..10 (11 stages)
        if (mode < 8 || mode > 12)
            return "setup: unknown game mode";
        if (stage > 10)
            return "setup: stage out of range";
        return nullptr;
    }
    case 0x08: // splits[index - 1], 1..8 (the game itself sends 1..8)
        if (data[1] < 1 || data[1] > 8)
            return "split index out of range";
        return nullptr;
    case 0x09: // stageTimes[index - 1], 1..10; in mode 12 the game ignores the index (and may send 0)
        if (gameMode != 12 && (data[1] < 1 || data[1] > 10))
            return "stage index out of range";
        return nullptr;
    default:
        return nullptr;
    }
}

} // namespace cmr2
