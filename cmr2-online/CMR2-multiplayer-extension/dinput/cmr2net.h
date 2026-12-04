// cmr2net: dinput.dll for the original CMR2.exe that replaces DirectPlay with
// the CMR2 Online server (PROJEKT.md, sections 4.1 and 4.2).
#pragma once

#include "dplay_iface.h"

#include <string>

// Service provider GUID of the "CMR2 Online" connection in the game's list.
// {8C3B5E2A-4F61-4D7B-9A1E-6C2D3B4A5F01}
static const GUID GUID_Cmr2OnlineSP = {0x8C3B5E2A, 0x4F61, 0x4D7B, {0x9A, 0x1E, 0x6C, 0x2D, 0x3B, 0x4A, 0x5F, 0x01}};

// Private interface answered by the cmr2net objects (tests use it to check
// that CoCreateInstance returned the imitation).
// {3D7A1C55-2E84-4B9F-A6C3-71E0F2B48D19}
static const GUID IID_Cmr2Net = {0x3D7A1C55, 0x2E84, 0x4B9F, {0xA6, 0xC3, 0x71, 0xE0, 0xF2, 0xB4, 0x8D, 0x19}};

struct Cmr2NetConfig {
    std::string serverAddress;            // "host[:port]"; "local" = server built into the DLL (tests)
    bool askAddress = true;               // show the address window when connecting
    std::string connectionName = "Serwer CMR2 Online";
    bool showOriginalConnections = true;
    bool demoRoom = false;
    std::string demoRoomName = "Demo CMR2 Online";
    std::string demoRoomPassword = "demo";
    int logLevel = 1; // 0 = errors only, 1 = normal, 2 = every message
    unsigned timeoutMs = 5000;
    bool directConnections = true; // [net] direct: car states straight to the other players
};

const Cmr2NetConfig &Config();
void Config_Load(); // cmr2net.ini next to the game exe
void Config_SaveServerAddress(const std::string &address);
HMODULE Cmr2Net_Module();

// The original ole32!CoCreateInstance (before the hook).
HRESULT Real_CoCreateInstance(REFCLSID clsid, LPUNKNOWN outer, DWORD context, REFIID riid, LPVOID *out);
// true when the 32-bit DirectPlay COM class is registered (Windows feature
// "DirectPlay" enabled); creating it otherwise makes Windows offer to install it.
bool RealDirectPlayAvailable();

namespace cmr2 {
class LocalHub;
}
// The server built into the DLL (address=local), configured on first use.
cmr2::LocalHub &Cmr2Net_Hub();

IUnknown *NetDirectPlay_Create();
IUnknown *NetLobby_Create();
