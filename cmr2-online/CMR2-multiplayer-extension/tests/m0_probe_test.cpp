// Loads the M0 dinput.dll the way the game does (from the exe's folder),
// creates DirectPlay through the hooked CoCreateInstance and calls it through
// raw vtable offsets like CMR2.exe. Checks that the probe wrapped the objects,
// forwarded the calls to the real DirectPlay and wrote the log.
// Exit code 77 = skipped (DirectPlay not available on this Windows).
#include <windows.h>
#include <objbase.h>

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

#include "dplay_types.h"

static const GUID IID_IDirectInput7A_ = {0x9A4CB684, 0x236D, 0x11D3, {0x8E, 0x9D, 0x00, 0xC0, 0x4F, 0x68, 0x44, 0xAE}};
static const GUID IID_Cmr2NetProbe_ = {0x6E1C2F3A, 0x9B57, 0x4C1E, {0x8D, 0x2A, 0x3C, 0x4F, 0x5B, 0x6A, 0x7D, 0x80}};

static int g_failures = 0;
#define CHECK(cond, ...)                                                                                               \
    do {                                                                                                               \
        if (cond) {                                                                                                    \
            printf("ok   " __VA_ARGS__);                                                                               \
        } else {                                                                                                       \
            printf("FAIL " __VA_ARGS__);                                                                               \
            ++g_failures;                                                                                              \
        }                                                                                                              \
        printf("\n");                                                                                                  \
    } while (0)

static int g_connections = 0;
static BOOL __stdcall OnConnection(const GUID *, LPVOID connection, DWORD size, LPCDPNAME name, DWORD, LPVOID)
{
    printf("     connection: %s (%lu bytes)\n", name && name->lpszShortNameA ? name->lpszShortNameA : "?", size);
    if (connection && size)
        ++g_connections;
    return TRUE;
}

template <typename Fn> static Fn Method(IUnknown *object, unsigned offset)
{
    return (Fn)(*(void ***)object)[offset / 4];
}

static std::string FindLog()
{
    char exe[MAX_PATH];
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    std::string dir(exe);
    dir = dir.substr(0, dir.find_last_of("\\/") + 1);
    char pattern[64];
    snprintf(pattern, sizeof(pattern), "cmr2net_m0_*_%lu.log", GetCurrentProcessId());
    WIN32_FIND_DATAA found;
    HANDLE h = FindFirstFileA((dir + pattern).c_str(), &found);
    if (h == INVALID_HANDLE_VALUE)
        return {};
    FindClose(h);
    return dir + found.cFileName;
}

int main()
{
    setvbuf(stdout, nullptr, _IONBF, 0);

    HMODULE probe = LoadLibraryW(L"dinput.dll");
    char path[MAX_PATH] = {};
    if (probe)
        GetModuleFileNameA(probe, path, MAX_PATH);
    CHECK(probe && strstr(path, "\\bin\\m0\\dinput.dll"), "probe dinput.dll loaded from the exe folder (%s)", path);
    if (!probe)
        return 1;

    const char *exports[] = {"DirectInputCreateA", "DirectInputCreateW", "DirectInputCreateEx", "DllCanUnloadNow",
                             "DllGetClassObject", "DllRegisterServer", "DllUnregisterServer"};
    for (const char *name : exports)
        CHECK(GetProcAddress(probe, name) != nullptr, "export %s", name);

    // DirectInput is forwarded to the system DLL (CMR2.exe imports only DirectInputCreateEx).
    typedef HRESULT(WINAPI * CreateEx)(HINSTANCE, DWORD, REFIID, LPVOID *, LPUNKNOWN);
    IUnknown *input = nullptr;
    HRESULT hr = ((CreateEx)GetProcAddress(probe, "DirectInputCreateEx"))(GetModuleHandleW(nullptr), 0x0700,
                                                                         IID_IDirectInput7A_, (LPVOID *)&input, nullptr);
    CHECK(hr == S_OK && input, "DirectInputCreateEx forwarded to system DirectInput (hr=0x%08lX)", (unsigned long)hr);
    if (input)
        input->Release();

    CoInitialize(nullptr);
    IUnknown *dp = nullptr;
    hr = CoCreateInstance(CLSID_DirectPlay_, nullptr, CLSCTX_INPROC_SERVER, IID_IDirectPlay4A_, (LPVOID *)&dp);
    // Not installed, or a disabled Windows feature (E_ACCESSDENIED, e.g. on
    // GitHub's Windows machines): the probe needs the real DirectPlay.
    if (hr == REGDB_E_CLASSNOTREG || hr == E_ACCESSDENIED) {
        printf("SKIP DirectPlay is not available (hr=0x%08lX; enable the Windows feature 'DirectPlay')\n",
               (unsigned long)hr);
        return 77;
    }
    CHECK(hr == S_OK && dp, "CoCreateInstance(CLSID_DirectPlay, IID_IDirectPlay4A) (hr=0x%08lX)", (unsigned long)hr);
    if (!dp)
        return 1;

    IUnknown *marker = nullptr;
    CHECK(dp->QueryInterface(IID_Cmr2NetProbe_, (void **)&marker) == S_OK && marker == dp,
          "the DirectPlay object is the probe wrapper");
    if (marker)
        marker->Release();

    // EnumConnections at vtable offset 0x8c, exactly like CMR2.exe (Game.cpp).
    typedef HRESULT(__stdcall * EnumConnectionsFn)(IUnknown *, const GUID *, LPDPENUMCONNECTIONSCALLBACK, LPVOID, DWORD);
    hr = Method<EnumConnectionsFn>(dp, 0x8c)(dp, &GUID_CMR2Application, OnConnection, nullptr, 0);
    CHECK(hr == S_OK && g_connections > 0, "EnumConnections through offset 0x8c: %d connections (hr=0x%08lX)",
          g_connections, (unsigned long)hr);

    // GetSessionDesc at 0x58 without an open session must fail cleanly.
    typedef HRESULT(__stdcall * GetSessionDescFn)(IUnknown *, LPVOID, LPDWORD);
    DWORD size = 0;
    hr = Method<GetSessionDescFn>(dp, 0x58)(dp, nullptr, &size);
    CHECK(FAILED(hr), "GetSessionDesc through offset 0x58 without a session fails (hr=0x%08lX)", (unsigned long)hr);

    IUnknown *lobby = nullptr;
    hr = CoCreateInstance(CLSID_DirectPlayLobby_, nullptr, CLSCTX_INPROC_SERVER, IID_IDirectPlayLobby3A_,
                          (LPVOID *)&lobby);
    CHECK(hr == S_OK && lobby, "CoCreateInstance(CLSID_DirectPlayLobby, IID_IDirectPlayLobby3A) (hr=0x%08lX)",
          (unsigned long)hr);
    if (lobby) {
        marker = nullptr;
        CHECK(lobby->QueryInterface(IID_Cmr2NetProbe_, (void **)&marker) == S_OK && marker == lobby,
              "the lobby object is the probe wrapper");
        if (marker)
            marker->Release();
        CHECK(lobby->Release() == 0, "lobby released");
    }
    CHECK(dp->Release() == 0, "DirectPlay released");
    CoUninitialize();

    std::string logPath = FindLog();
    CHECK(!logPath.empty(), "log file written next to the exe (%s)", logPath.c_str());
    std::ifstream file(logPath);
    std::stringstream text;
    text << file.rdbuf();
    const std::string log = text.str();
    const char *expected[] = {"hook: ole32!CoCreateInstance redirected", "IDirectPlay4A wrapped by the probe",
                              "DP4 EnumConnections -> DP_OK", "    connection: sp=", "DP4 GetSessionDesc(",
                              "IDirectPlayLobby3A wrapped by the probe", "DP4 Release -> 0",
                              "DirectInputCreateEx(version=0x0700"};
    for (const char *line : expected)
        CHECK(log.find(line) != std::string::npos, "log contains \"%s\"", line);

    printf("%s\n", g_failures ? "FAILED" : "PASSED");
    return g_failures ? 1 : 0;
}
