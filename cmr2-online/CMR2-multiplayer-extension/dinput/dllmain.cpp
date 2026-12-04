// dinput.dll proxy for CMR2.exe (loader, PROJEKT.md 4.1).
//
// The game loads dinput.dll from its own folder before the system one. All
// DirectInput exports are forwarded to the system dinput.dll. On load the
// import of ole32!CoCreateInstance in the game's exe is redirected so that
// DirectPlay and DirectPlayLobby objects are the cmr2net imitations.
#include <windows.h>

#include "cmr2net.h"
#include "log.h"

#include "local_link.h"

#include <mutex>

namespace {

HMODULE g_self = nullptr;
HMODULE g_realDInput = nullptr;

typedef HRESULT(WINAPI *CoCreateInstanceFn)(REFCLSID, LPUNKNOWN, DWORD, REFIID, LPVOID *);
CoCreateInstanceFn g_realCoCreateInstance = nullptr;
CoCreateInstanceFn *g_iatSlot = nullptr;

FARPROC RealDInput(const char *name)
{
    if (!g_realDInput) {
        wchar_t path[MAX_PATH];
        UINT n = GetSystemDirectoryW(path, MAX_PATH);
        if (n == 0 || n > MAX_PATH - 16)
            return nullptr;
        wcscat_s(path, L"\\dinput.dll");
        g_realDInput = LoadLibraryW(path);
        Log_Write("system dinput.dll %s", g_realDInput ? "loaded" : "COULD NOT BE LOADED");
    }
    return g_realDInput ? GetProcAddress(g_realDInput, name) : nullptr;
}

HRESULT WINAPI Hook_CoCreateInstance(REFCLSID clsid, LPUNKNOWN outer, DWORD context, REFIID riid, LPVOID *out)
{
    bool dplay = IsEqualGUID(clsid, CLSID_DirectPlay_) && IsEqualGUID(riid, IID_IDirectPlay4A_);
    bool lobby = IsEqualGUID(clsid, CLSID_DirectPlayLobby_) && IsEqualGUID(riid, IID_IDirectPlayLobby3A_);
    if (!dplay && !lobby)
        return Real_CoCreateInstance(clsid, outer, context, riid, out);
    if (!out)
        return E_POINTER;
    if (outer) {
        *out = nullptr;
        return CLASS_E_NOAGGREGATION;
    }
    *out = dplay ? NetDirectPlay_Create() : NetLobby_Create();
    Log_Write("CoCreateInstance(%s) -> cmr2net imitation", dplay ? "DirectPlay" : "DirectPlayLobby");
    return S_OK;
}

void InstallHook()
{
    HMODULE exe = GetModuleHandleW(nullptr);
    HMODULE ole32 = GetModuleHandleW(L"ole32.dll");
    FARPROC realFn = ole32 ? GetProcAddress(ole32, "CoCreateInstance") : nullptr;
    auto base = (BYTE *)exe;
    auto dos = (IMAGE_DOS_HEADER *)base;
    auto nt = (IMAGE_NT_HEADERS *)(base + dos->e_lfanew);
    const IMAGE_DATA_DIRECTORY &dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) {
        Log_Write("hook: the exe has no import table");
        return;
    }
    for (auto imp = (IMAGE_IMPORT_DESCRIPTOR *)(base + dir.VirtualAddress); imp->Name; ++imp) {
        if (_stricmp((const char *)(base + imp->Name), "ole32.dll") != 0)
            continue;
        auto iat = (IMAGE_THUNK_DATA *)(base + imp->FirstThunk);
        auto names = imp->OriginalFirstThunk ? (IMAGE_THUNK_DATA *)(base + imp->OriginalFirstThunk) : nullptr;
        for (int i = 0; iat[i].u1.Function; ++i) {
            bool match = false;
            if (names && !IMAGE_SNAP_BY_ORDINAL(names[i].u1.Ordinal)) {
                auto byName = (IMAGE_IMPORT_BY_NAME *)(base + names[i].u1.AddressOfData);
                match = strcmp((const char *)byName->Name, "CoCreateInstance") == 0;
            } else if (realFn) {
                match = (FARPROC)iat[i].u1.Function == realFn;
            }
            if (!match)
                continue;
            auto slot = (CoCreateInstanceFn *)&iat[i].u1.Function;
            DWORD old;
            if (!VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &old)) {
                Log_Write("hook: VirtualProtect failed (%lu)", GetLastError());
                return;
            }
            g_realCoCreateInstance = *slot;
            *slot = Hook_CoCreateInstance;
            VirtualProtect(slot, sizeof(*slot), old, &old);
            g_iatSlot = slot;
            Log_Write("hook: ole32!CoCreateInstance redirected (import slot %p)", (void *)slot);
            return;
        }
    }
    Log_Write("hook: WARNING: the exe does not import ole32!CoCreateInstance; the game will use the real DirectPlay");
}

void CheckHook()
{
    if (g_iatSlot && *g_iatSlot != Hook_CoCreateInstance && Log_Allow("hook.lost", 5, 0)) {
        Log_Write("hook: WARNING: the CoCreateInstance import was changed by someone else; re-installing");
        InstallHook();
    }
}

} // namespace

HMODULE Cmr2Net_Module()
{
    return g_self;
}

HRESULT Real_CoCreateInstance(REFCLSID clsid, LPUNKNOWN outer, DWORD context, REFIID riid, LPVOID *out)
{
    if (g_realCoCreateInstance)
        return g_realCoCreateInstance(clsid, outer, context, riid, out);
    return CoCreateInstance(clsid, outer, context, riid, out);
}

bool RealDirectPlayAvailable()
{
    HKEY key;
    if (RegOpenKeyExW(HKEY_CLASSES_ROOT, L"CLSID\\{D1EB6D20-8923-11D0-9D97-00A0C90A43CB}\\InprocServer32", 0,
                      KEY_READ, &key) != ERROR_SUCCESS)
        return false;
    wchar_t value[MAX_PATH] = {};
    DWORD size = sizeof(value) - sizeof(wchar_t), type = 0;
    LONG rc = RegQueryValueExW(key, nullptr, nullptr, &type, (BYTE *)value, &size);
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS || !value[0])
        return false;
    wchar_t path[MAX_PATH] = {};
    if (!ExpandEnvironmentStringsW(value, path, MAX_PATH))
        return false;
    if (!wcschr(path, L'\\')) { // bare file name: look in the system folder
        wchar_t full[MAX_PATH];
        UINT n = GetSystemDirectoryW(full, MAX_PATH);
        if (n == 0 || n + wcslen(path) + 2 > MAX_PATH)
            return false;
        wcscat_s(full, L"\\");
        wcscat_s(full, path);
        wcscpy_s(path, full);
    }
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

cmr2::LocalHub &Cmr2Net_Hub()
{
    static std::once_flag once;
    std::call_once(once, [] {
        cmr2::LocalHub &hub = cmr2::LocalHub::Process();
        hub.SetLog([](const std::string &line) { Log_Write("server: %s", line.c_str()); });
        if (Config().demoRoom) {
            cmr2::Guid app;
            memcpy(app.b, &GUID_CMR2Application, 16);
            hub.AddDemoRoom(Config().demoRoomName, Config().demoRoomPassword, app);
        }
    });
    return cmr2::LocalHub::Process();
}

// ---- DirectInput exports (stdcall; names exported undecorated) ----

#pragma comment(linker, "/EXPORT:DirectInputCreateA=_Proxy_DirectInputCreateA@16")
#pragma comment(linker, "/EXPORT:DirectInputCreateW=_Proxy_DirectInputCreateW@16")
#pragma comment(linker, "/EXPORT:DirectInputCreateEx=_Proxy_DirectInputCreateEx@20")
#pragma comment(linker, "/EXPORT:DllCanUnloadNow=_Proxy_DllCanUnloadNow@0,PRIVATE")
#pragma comment(linker, "/EXPORT:DllGetClassObject=_Proxy_DllGetClassObject@12,PRIVATE")
#pragma comment(linker, "/EXPORT:DllRegisterServer=_Proxy_DllRegisterServer@0,PRIVATE")
#pragma comment(linker, "/EXPORT:DllUnregisterServer=_Proxy_DllUnregisterServer@0,PRIVATE")

extern "C" {

HRESULT WINAPI Proxy_DirectInputCreateA(HINSTANCE inst, DWORD version, LPVOID *out, LPUNKNOWN outer)
{
    CheckHook();
    auto fn = (HRESULT(WINAPI *)(HINSTANCE, DWORD, LPVOID *, LPUNKNOWN))RealDInput("DirectInputCreateA");
    return fn ? fn(inst, version, out, outer) : E_FAIL;
}

HRESULT WINAPI Proxy_DirectInputCreateW(HINSTANCE inst, DWORD version, LPVOID *out, LPUNKNOWN outer)
{
    CheckHook();
    auto fn = (HRESULT(WINAPI *)(HINSTANCE, DWORD, LPVOID *, LPUNKNOWN))RealDInput("DirectInputCreateW");
    return fn ? fn(inst, version, out, outer) : E_FAIL;
}

HRESULT WINAPI Proxy_DirectInputCreateEx(HINSTANCE inst, DWORD version, REFIID riid, LPVOID *out, LPUNKNOWN outer)
{
    CheckHook();
    auto fn = (HRESULT(WINAPI *)(HINSTANCE, DWORD, REFIID, LPVOID *, LPUNKNOWN))RealDInput("DirectInputCreateEx");
    HRESULT hr = fn ? fn(inst, version, riid, out, outer) : E_FAIL;
    Log_Write("DirectInputCreateEx(version=0x%04lX) -> %s", version, Fmt_Hr(hr).c_str());
    return hr;
}

HRESULT WINAPI Proxy_DllCanUnloadNow()
{
    auto fn = (HRESULT(WINAPI *)())RealDInput("DllCanUnloadNow");
    return fn ? fn() : S_FALSE;
}

HRESULT WINAPI Proxy_DllGetClassObject(REFCLSID clsid, REFIID riid, LPVOID *out)
{
    auto fn = (HRESULT(WINAPI *)(REFCLSID, REFIID, LPVOID *))RealDInput("DllGetClassObject");
    return fn ? fn(clsid, riid, out) : CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI Proxy_DllRegisterServer()
{
    auto fn = (HRESULT(WINAPI *)())RealDInput("DllRegisterServer");
    return fn ? fn() : E_FAIL;
}

HRESULT WINAPI Proxy_DllUnregisterServer()
{
    auto fn = (HRESULT(WINAPI *)())RealDInput("DllUnregisterServer");
    return fn ? fn() : E_FAIL;
}

} // extern "C"

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    switch (reason) {
    case DLL_PROCESS_ATTACH:
        g_self = instance;
        DisableThreadLibraryCalls(instance);
        Log_Init(instance, "cmr2net", "cmr2net 1.0: DirectPlay imitation for CMR2 Online");
        Config_Load();
        InstallHook();
        break;
    case DLL_PROCESS_DETACH:
        Log_Shutdown();
        (void)reserved;
        break;
    }
    return TRUE;
}
