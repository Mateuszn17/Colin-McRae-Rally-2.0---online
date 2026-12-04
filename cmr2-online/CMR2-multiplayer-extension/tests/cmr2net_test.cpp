// End-to-end test of bin/dinput.dll: loaded like the game loads it, the
// hooked CoCreateInstance hands out the imitation, and every call goes
// through the raw vtable offsets CMR2.exe uses. Two DirectPlay objects in this
// process play host and guest through a real ENet server on 127.0.0.1
// (cmr2net.ini written next to the test with ask_address=0).
#include "enet_server.h"

#include <windows.h>
#include <objbase.h>

#include <atomic>
#include <cstdio>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "dplay_types.h"

static const unsigned short kTestPort = 28791;

static const GUID IID_Cmr2Net_ = {0x3D7A1C55, 0x2E84, 0x4B9F, {0xA6, 0xC3, 0x71, 0xE0, 0xF2, 0xB4, 0x8D, 0x19}};
static const GUID GUID_Cmr2OnlineSP_ = {0x8C3B5E2A, 0x4F61, 0x4D7B, {0x9A, 0x1E, 0x6C, 0x2D, 0x3B, 0x4A, 0x5F, 0x01}};

static int g_failures = 0;
#define CHECK(cond, ...)                                                                                               \
    do {                                                                                                               \
        bool checkOk_ = (cond); /* once: the conditions call DirectPlay */                                           \
        printf(checkOk_ ? "ok   " : "FAIL ");                                                                          \
        printf(__VA_ARGS__);                                                                                           \
        printf("\n");                                                                                                  \
        if (!checkOk_)                                                                                                 \
            ++g_failures;                                                                                              \
    } while (0)

template <typename Fn> static Fn Method(IUnknown *object, unsigned offset)
{
    return (Fn)(*(void ***)object)[offset / 4];
}

typedef HRESULT(__stdcall *EnumConnectionsFn)(IUnknown *, const GUID *, LPDPENUMCONNECTIONSCALLBACK, LPVOID, DWORD);
typedef HRESULT(__stdcall *InitializeConnectionFn)(IUnknown *, LPVOID, DWORD);
typedef HRESULT(__stdcall *EnumSessionsFn)(IUnknown *, LPDPSESSIONDESC2, DWORD, LPDPENUMSESSIONSCALLBACK2, LPVOID,
                                           DWORD);
typedef HRESULT(__stdcall *OpenFn)(IUnknown *, LPDPSESSIONDESC2, DWORD);
typedef HRESULT(__stdcall *CreatePlayerFn)(IUnknown *, LPDPID, LPDPNAME, HANDLE, LPVOID, DWORD, DWORD);
typedef HRESULT(__stdcall *DestroyPlayerFn)(IUnknown *, DPID);
typedef HRESULT(__stdcall *CloseFn)(IUnknown *);
typedef HRESULT(__stdcall *GetSessionDescFn)(IUnknown *, LPVOID, LPDWORD);
typedef HRESULT(__stdcall *SetSessionDescFn)(IUnknown *, LPDPSESSIONDESC2, DWORD);
typedef HRESULT(__stdcall *EnumPlayersFn)(IUnknown *, LPGUID, LPDPENUMPLAYERSCALLBACK2, LPVOID, DWORD);
typedef HRESULT(__stdcall *SetPlayerDataFn)(IUnknown *, DPID, LPVOID, DWORD, DWORD);
typedef HRESULT(__stdcall *SendFn)(IUnknown *, DPID, DPID, DWORD, LPVOID, DWORD);
typedef HRESULT(__stdcall *ReceiveFn)(IUnknown *, LPDPID, LPDPID, DWORD, LPVOID, LPDWORD);

struct Connection {
    GUID sp;
    std::vector<BYTE> address;
    std::string name;
};

static BOOL __stdcall OnConnection(const GUID *sp, LPVOID address, DWORD size, LPCDPNAME name, DWORD, LPVOID ctx)
{
    auto list = (std::vector<Connection> *)ctx;
    Connection c;
    c.sp = *sp;
    c.address.assign((BYTE *)address, (BYTE *)address + size);
    c.name = name && name->lpszShortNameA ? name->lpszShortNameA : "";
    list->push_back(c);
    return TRUE;
}

struct FoundSession {
    DPSESSIONDESC2 desc;
    std::string name;
};

static BOOL __stdcall OnSession(LPCDPSESSIONDESC2 desc, LPDWORD, DWORD flags, LPVOID ctx)
{
    if (flags & DPESC_TIMEDOUT)
        return FALSE;
    auto list = (std::vector<FoundSession> *)ctx;
    list->push_back(FoundSession{*desc, desc->lpszSessionNameA ? desc->lpszSessionNameA : "(null)"});
    return TRUE;
}

static BOOL __stdcall OnPlayer(DPID id, DWORD type, LPCDPNAME name, DWORD, LPVOID ctx)
{
    auto list = (std::vector<std::pair<DPID, std::string>> *)ctx;
    list->push_back({id, name && name->lpszShortNameA ? name->lpszShortNameA : ""});
    return type == DPPLAYERTYPE_PLAYER;
}

static std::atomic<int> g_disconnects{0}; // "client N disconnected" lines of the server

static IUnknown *NewDirectPlay()
{
    IUnknown *dp = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_DirectPlay_, nullptr, CLSCTX_INPROC_SERVER, IID_IDirectPlay4A_, (LPVOID *)&dp);
    return SUCCEEDED(hr) ? dp : nullptr;
}

static std::vector<FoundSession> EnumSessions(IUnknown *dp, DWORD flags = 0x51)
{
    std::vector<FoundSession> found;
    DPSESSIONDESC2 filter = {};
    filter.dwSize = sizeof(filter);
    filter.guidApplication = GUID_CMR2Application;
    // The game calls this every frame; the imitation refreshes the list every
    // 0.5 s in the background, so poll like the game for up to 1.5 s.
    for (int i = 0; i < 100; ++i) {
        found.clear();
        Method<EnumSessionsFn>(dp, 0x34)(dp, &filter, 0, OnSession, &found, flags);
        if (!found.empty())
            break;
        Sleep(15);
    }
    return found;
}

// Receives the next message with the game's two-step pattern (size query, then
// read), polling like the game's frame loop for up to 2 s (the server is remote).
static HRESULT Receive(IUnknown *dp, DPID &from, DPID &to, std::vector<BYTE> &buffer, DWORD waitMs = 2000)
{
    DWORD start = GetTickCount();
    for (;;) {
        DWORD size = 0;
        from = to = 0;
        HRESULT hr = Method<ReceiveFn>(dp, 0x64)(dp, &from, &to, DPRECEIVE_ALL, nullptr, &size);
        if (hr == DPERR_BUFFERTOOSMALL) {
            buffer.assign(size, 0);
            return Method<ReceiveFn>(dp, 0x64)(dp, &from, &to, DPRECEIVE_ALL, buffer.data(), &size);
        }
        if (hr != DPERR_NOMESSAGES || GetTickCount() - start >= waitMs)
            return hr;
        Sleep(5);
    }
}

static bool InBuffer(const std::vector<BYTE> &b, const void *p)
{
    return p >= (const void *)b.data() && p < (const void *)(b.data() + b.size());
}

int main()
{
    setvbuf(stdout, nullptr, _IONBF, 0);

    // The DLL reads cmr2net.ini next to the exe when it loads.
    {
        std::ofstream ini("cmr2net.ini");
        ini << "[server]\naddress=127.0.0.1:" << kTestPort << "\nask_address=0\ntimeout_ms=3000\n"
            << "[log]\nlevel=1\n";
    }
    std::atomic<bool> stop{false};
    std::atomic<bool> started{false};
    std::thread serverThread([&] {
        cmr2::EnetServer server(cmr2::ServerConfig(),
                                [](const std::string &line) {
                                    printf("     server: %s\n", line.c_str());
                                    if (line.find(" disconnected") != std::string::npos)
                                        ++g_disconnects;
                                });
        std::string error;
        if (!server.Start("127.0.0.1", kTestPort, error)) {
            printf("FAIL server: %s\n", error.c_str());
            stop = true;
        }
        started = true;
        while (!stop)
            server.Service(2);
        server.Stop();
    });
    while (!started)
        Sleep(1);
    struct StopServer {
        std::atomic<bool> &stop;
        std::thread &thread;
        ~StopServer()
        {
            stop = true;
            thread.join();
        }
    } stopServer{stop, serverThread};

    HMODULE dll = LoadLibraryW(L"dinput.dll");
    char path[MAX_PATH] = {};
    if (dll)
        GetModuleFileNameA(dll, path, MAX_PATH);
    CHECK(dll && strstr(path, "\\bin\\dinput.dll"), "cmr2net dinput.dll loaded (%s)", path);
    if (!dll)
        return 1;
    CHECK(GetProcAddress(dll, "DirectInputCreateEx") != nullptr, "DirectInputCreateEx exported");

    CoInitialize(nullptr);
    IUnknown *host = NewDirectPlay();
    IUnknown *guest = NewDirectPlay();
    CHECK(host && guest, "CoCreateInstance(CLSID_DirectPlay) x2");
    if (!host || !guest)
        return 1;
    IUnknown *marker = nullptr;
    CHECK(host->QueryInterface(IID_Cmr2Net_, (void **)&marker) == S_OK, "the object is the cmr2net imitation");
    if (marker)
        marker->Release();

    IUnknown *lobby = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_DirectPlayLobby_, nullptr, CLSCTX_INPROC_SERVER, IID_IDirectPlayLobby3A_,
                                  (LPVOID *)&lobby);
    CHECK(hr == S_OK && lobby, "CoCreateInstance(CLSID_DirectPlayLobby) -> imitation");
    if (lobby)
        CHECK(lobby->Release() == 0, "lobby released");

    // Connection list: ours first.
    std::vector<Connection> connections;
    hr = Method<EnumConnectionsFn>(host, 0x8c)(host, nullptr, OnConnection, &connections, 0);
    CHECK(hr == DP_OK && !connections.empty() && IsEqualGUID(connections[0].sp, GUID_Cmr2OnlineSP_),
          "EnumConnections: \"%s\" first, %u connections in total", connections.empty() ? "" : connections[0].name.c_str(),
          unsigned(connections.size()));
    if (connections.empty())
        return 1;
    std::vector<BYTE> address = connections[0].address; // the game keeps its own copy
    CHECK(Method<InitializeConnectionFn>(host, 0x98)(host, address.data(), 0) == DP_OK, "host InitializeConnection");
    CHECK(Method<InitializeConnectionFn>(guest, 0x98)(guest, address.data(), 0) == DP_OK, "guest InitializeConnection");
    CHECK(Method<InitializeConnectionFn>(guest, 0x98)(guest, address.data(), 0) == DPERR_ALREADYINITIALIZED,
          "second InitializeConnection -> DPERR_ALREADYINITIALIZED");

    // Host: exactly like Network_HostNamedSession.
    char sessionName[260] = "", sessionPassword[260] = "";
    DPSESSIONDESC2 desc = {};
    desc.dwSize = sizeof(desc);
    desc.dwFlags = 0x2064;
    desc.guidApplication = GUID_CMR2Application;
    desc.dwMaxPlayers = 8;
    desc.lpszSessionNameA = sessionName;
    desc.lpszPasswordA = sessionPassword;
    desc.dwUser1 = 8;
    CHECK(Method<OpenFn>(host, 0x60)(host, &desc, DPOPEN_CREATE) == DP_OK, "host Open(CREATE, 0x2064)");
    DPNAME name = {sizeof(DPNAME), 0, (LPSTR) "aaa", (LPSTR) "aaa"};
    BYTE playerData[16] = {0, 0, 0, 0, 0xA0, 0x16, 0xA0, 0x75};
    DPID hostId = 0;
    CHECK(Method<CreatePlayerFn>(host, 0x18)(host, &hostId, &name, nullptr, playerData, 16, 0) == DP_OK && hostId,
          "host CreatePlayer -> 0x%08lX", hostId);

    CHECK(EnumSessions(guest).empty(), "guest: session hidden while JOINDISABLED (EnumSessions flags 0x51)");

    // GetSessionDesc: size query, then read; then SetSessionDesc like the game.
    DWORD size = 0;
    CHECK(Method<GetSessionDescFn>(host, 0x58)(host, nullptr, &size) == DPERR_BUFFERTOOSMALL && size == 82,
          "GetSessionDesc size query -> DPERR_BUFFERTOOSMALL, 82 bytes (as real DirectPlay)");
    std::vector<BYTE> descBuffer(size);
    CHECK(Method<GetSessionDescFn>(host, 0x58)(host, descBuffer.data(), &size) == DP_OK, "GetSessionDesc read");
    DPSESSIONDESC2 current = *(DPSESSIONDESC2 *)descBuffer.data();
    CHECK(InBuffer(descBuffer, current.lpszSessionNameA) && InBuffer(descBuffer, current.lpszPasswordA),
          "GetSessionDesc strings point into the caller's buffer");
    strcpy(sessionName, "Gra");
    strcpy(sessionPassword, "tajne");
    current.lpszSessionNameA = sessionName;
    current.lpszPasswordA = sessionPassword;
    current.dwMaxPlayers = 6;
    current.dwUser3 = 0x1E;
    current.dwFlags = 0x2044;
    CHECK(Method<SetSessionDescFn>(host, 0x7c)(host, &current, 0) == DP_OK, "host SetSessionDesc(0x2044, \"Gra\", password)");
    CHECK(Method<SetSessionDescFn>(guest, 0x7c)(guest, &current, 0) == DPERR_NOCONNECTION,
          "SetSessionDesc without a session fails");

    DPID from, to;
    std::vector<BYTE> msg;
    CHECK(Receive(host, from, to, msg) == DP_OK && from == DPID_SYSMSG && to == hostId &&
              ((DPMSG_SETSESSIONDESC *)msg.data())->dwType == DPSYS_SETSESSIONDESC,
          "host receives its own SETSESSIONDESC (to = its player)");
    if (msg.size() >= sizeof(DPMSG_SETSESSIONDESC)) {
        auto m = (DPMSG_SETSESSIONDESC *)msg.data();
        CHECK(InBuffer(msg, m->dpDesc.lpszSessionNameA) && strcmp(m->dpDesc.lpszSessionNameA, "Gra") == 0 &&
                  msg.size() == 4 + 80 + 4 + 6,
              "SETSESSIONDESC: 94 bytes, name pointer into the receive buffer");
    }

    std::vector<FoundSession> sessions = EnumSessions(guest);
    CHECK(sessions.size() == 1 && sessions[0].name == "Gra" && (sessions[0].desc.dwFlags & DPSESSION_PASSWORDREQUIRED) &&
              sessions[0].desc.lpszPasswordA == nullptr && sessions[0].desc.dwCurrentPlayers == 1 &&
              sessions[0].desc.dwMaxPlayers == 6 && sessions[0].desc.dwUser3 == 0x1E,
          "guest sees \"Gra\": password required, 1/6, user3 kept");
    CHECK(EnumSessions(guest, 0x11).empty(), "without DPENUMSESSIONS_PASSWORDREQUIRED the room is hidden");
    if (sessions.empty())
        return 1;

    // Join like Network_JoinEnumeratedSession: only the instance GUID and the password.
    char joinPassword[256] = "zle";
    DPSESSIONDESC2 join = {};
    join.dwSize = sizeof(join);
    join.guidInstance = sessions[0].desc.guidInstance;
    join.lpszSessionNameA = sessionName;
    join.lpszPasswordA = joinPassword;
    CHECK(Method<OpenFn>(guest, 0x60)(guest, &join, DPOPEN_JOIN) == DPERR_INVALIDPASSWORD,
          "wrong password -> DPERR_INVALIDPASSWORD");
    strcpy(joinPassword, "tajne");
    CHECK(Method<OpenFn>(guest, 0x60)(guest, &join, DPOPEN_JOIN) == DP_OK, "right password -> DP_OK");
    DPNAME guestName = {sizeof(DPNAME), 0, (LPSTR) "bbb", (LPSTR) "bbb"};
    DPID guestId = 0;
    CHECK(Method<CreatePlayerFn>(guest, 0x18)(guest, &guestId, &guestName, nullptr, playerData, 16, 0) == DP_OK,
          "guest CreatePlayer -> 0x%08lX", guestId);

    std::vector<std::pair<DPID, std::string>> players;
    Method<EnumPlayersFn>(guest, 0x30)(guest, nullptr, OnPlayer, &players, 0);
    CHECK(players.size() == 2, "guest EnumPlayers: 2 players (host found without CREATEPLAYER)");

    CHECK(Receive(host, from, to, msg) == DP_OK && from == DPID_SYSMSG &&
              ((DPMSG_CREATEPLAYERORGROUP *)msg.data())->dwType == DPSYS_CREATEPLAYERORGROUP,
          "host receives CREATEPLAYERORGROUP");
    if (msg.size() >= sizeof(DPMSG_CREATEPLAYERORGROUP)) {
        auto m = (DPMSG_CREATEPLAYERORGROUP *)msg.data();
        CHECK(m->dpId == guestId && m->dwCurrentPlayers == 2 && m->dwDataSize == 16 && InBuffer(msg, m->lpData) &&
                  InBuffer(msg, m->dpnName.lpszShortNameA) && strcmp(m->dpnName.lpszShortNameA, "bbb") == 0 &&
                  msg.size() == 72,
              "CREATEPLAYERORGROUP: 72 bytes (as real DirectPlay), id, 2 players, name and data in the buffer");
    }

    BYTE state[16] = {0x50, 0x2F, 0xFF, 0x20, 0xE0};
    CHECK(Method<SetPlayerDataFn>(guest, 0x74)(guest, guestId, state, 16, DPSET_GUARANTEED) == DP_OK,
          "guest SetPlayerData");
    CHECK(Receive(host, from, to, msg) == DP_OK && ((DPMSG_SETPLAYERORGROUPDATA *)msg.data())->dwType ==
                                                         DPSYS_SETPLAYERORGROUPDATA &&
              msg.size() == 36,
          "host receives SETPLAYERORGROUPDATA (36 bytes)");
    CHECK(Receive(guest, from, to, msg) == DP_OK && ((DPMSG_SETPLAYERORGROUPDATA *)msg.data())->dwType ==
                                                          DPSYS_SETPLAYERORGROUPDATA,
          "guest receives its own SETPLAYERORGROUPDATA");

    // Game data.
    BYTE setup[452] = {0x03};
    setup[4] = 8; // game mode (network modes 8..12; the message filter checks it)
    CHECK(Method<SendFn>(host, 0x68)(host, hostId, DPID_ALLPLAYERS, DPSEND_GUARANTEED, setup, sizeof(setup)) == DP_OK,
          "host Send 452 bytes to all, guaranteed");
    DWORD smallSize = 36;
    std::vector<BYTE> smallBuffer(36);
    for (int i = 0; i < 400; ++i) { // over the network: wait for it to arrive
        smallSize = 36;
        hr = Method<ReceiveFn>(guest, 0x64)(guest, &from, &to, DPRECEIVE_ALL, smallBuffer.data(), &smallSize);
        if (hr != DPERR_NOMESSAGES)
            break;
        Sleep(5);
    }
    CHECK(hr == DPERR_BUFFERTOOSMALL && smallSize == 452, "Receive with a 36-byte buffer -> DPERR_BUFFERTOOSMALL, 452");
    CHECK(Receive(guest, from, to, msg) == DP_OK && from == hostId && to == guestId && msg.size() == 452 &&
              msg[0] == 0x03,
          "guest receives it: from host, to its own player");
    BYTE car[32] = {0x0B, 0xA5};
    CHECK(Method<SendFn>(guest, 0x68)(guest, guestId, DPID_ALLPLAYERS, 0, car, sizeof(car)) == DP_OK,
          "guest Send car state, not guaranteed");
    CHECK(Receive(host, from, to, msg) == DP_OK && from == guestId && msg.size() == 32 && msg[0] == 0x0B,
          "host receives the car state");
    CHECK(Method<SendFn>(guest, 0x68)(guest, hostId, DPID_ALLPLAYERS, 0, car, sizeof(car)) == DPERR_INVALIDPLAYER,
          "Send from a player of another machine -> DPERR_INVALIDPLAYER");
    CHECK(Receive(host, from, to, msg, 300) == DPERR_NOMESSAGES, "queue empty -> DPERR_NOMESSAGES");

    // Host leaves (Network: DestroyPlayer + Close, then Release).
    CHECK(Method<DestroyPlayerFn>(host, 0x24)(host, hostId) == DP_OK, "host DestroyPlayer");
    CHECK(Method<CloseFn>(host, 0x10)(host) == DP_OK, "host Close");
    CHECK(Method<DestroyPlayerFn>(host, 0x24)(host, hostId) == DPERR_INVALIDPLAYER,
          "DestroyPlayer after Close -> DPERR_INVALIDPLAYER (as in M0)");
    CHECK(Receive(guest, from, to, msg) == DP_OK && ((DPMSG_DESTROYPLAYERORGROUP *)msg.data())->dwType ==
                                                         DPSYS_DESTROYPLAYERORGROUP,
          "guest receives DESTROYPLAYERORGROUP");
    if (msg.size() >= sizeof(DPMSG_DESTROYPLAYERORGROUP)) {
        auto m = (DPMSG_DESTROYPLAYERORGROUP *)msg.data();
        CHECK(m->dpId == hostId && msg.size() == 76 && m->lpLocalData == nullptr && InBuffer(msg, m->lpRemoteData) &&
                  strcmp(m->dpnName.lpszShortNameA, "aaa") == 0,
              "DESTROYPLAYERORGROUP: 76 bytes (as real DirectPlay), host's name and data");
    }
    CHECK(Receive(guest, from, to, msg) == DP_OK && msg.size() == 4 && *(DWORD *)msg.data() == DPSYS_HOST,
          "then HOST (4 bytes): the guest is the new host");
    current.dwFlags = 0x2064;
    CHECK(Method<SetSessionDescFn>(guest, 0x7c)(guest, &current, 0) == DP_OK, "new host may SetSessionDesc");

    CHECK(host->Release() == 0, "host released");
    Method<CloseFn>(guest, 0x10)(guest);
    CHECK(guest->Release() == 0, "guest released");

    for (int i = 0; i < 300 && g_disconnects < 2; ++i) // host and guest gone first
        Sleep(10);
    CHECK(g_disconnects == 2, "released objects disconnect from the server");

    // After a race the game drops its DirectPlay object without Release and
    // creates a new one (LAN test M2). The old server connection must go.
    {
        IUnknown *old = NewDirectPlay();
        CHECK(old && Method<InitializeConnectionFn>(old, 0x98)(old, address.data(), 0) == DP_OK,
              "old object InitializeConnection");
        DPSESSIONDESC2 d = {};
        d.dwSize = sizeof(d);
        d.dwFlags = 0x2064;
        d.guidApplication = GUID_CMR2Application;
        d.dwMaxPlayers = 8;
        char name[] = "Porzucony", password[] = "";
        d.lpszSessionNameA = name;
        d.lpszPasswordA = password;
        CHECK(Method<OpenFn>(old, 0x60)(old, &d, DPOPEN_CREATE) == DP_OK, "old object creates a room");
        int before = g_disconnects;
        IUnknown *fresh = NewDirectPlay(); // no Close, no Release of the old one
        for (int i = 0; i < 200 && g_disconnects == before; ++i)
            Sleep(10);
        CHECK(g_disconnects == before + 1, "new object: the server sees the old connection close");
        CHECK(Method<OpenFn>(old, 0x60)(old, &d, DPOPEN_CREATE) == DPERR_UNINITIALIZED,
              "old object is no longer connected");
        CHECK(fresh && Method<InitializeConnectionFn>(fresh, 0x98)(fresh, address.data(), 0) == DP_OK,
              "new object InitializeConnection");
        CHECK(EnumSessions(fresh, 0x51 | DPENUMSESSIONS_ALL).empty(), "the old room is gone");
        CHECK(old->Release() == 0, "old object released (late)");
        CHECK(fresh->Release() == 0, "new object released");
    }
    CoUninitialize();

    printf("%s\n", g_failures ? "FAILED" : "PASSED");
    return g_failures ? 1 : 0;
}
