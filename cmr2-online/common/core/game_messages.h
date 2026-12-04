// Filter for CMR2 game messages (the player-to-player payload of DirectPlay
// Send) before they reach a game.
//
// The game's network code from 2000 trusts what it receives. Found in the
// decompilation (CMR2Decomp: NetRace_DispatchRacePacket, NetPlayers.cpp,
// GameInfo.cpp, FrontendScreens.cpp):
//   0x08 split time  - g_netPlayers[i].splits[index - 1] = time  (index from the message)
//   0x09 stage time  - stageTimes[index - 1], g_netStageBest[index - 1]
//   0x00 chat        - sprintf("%s > %s", name, text) into a 256-byte line
//   0x02/0x03 setup  - game mode and stage index used for menus and tables
// so a crafted message from another player could write outside the game's
// arrays. Only the formats the game itself sends pass; everything else is
// dropped. Used by the server (relay) and by dinput.dll (before the game).
#pragma once

#include <cstddef>
#include <cstdint>

namespace cmr2 {

// nullptr = the message is safe to hand to the game; otherwise a short reason.
// gameMode: the session's game mode (DirectPlay session user value 1, set by
// the host: 8..12), 0 if not known yet.
const char *CheckGameMessage(const uint8_t *data, size_t size, uint32_t gameMode);

// Player data ("remote data" of a player): the game copies 16 bytes from it
// (NetPlayerInfo) without looking at the size.
constexpr size_t kGamePlayerDataSize = 16;

} // namespace cmr2
