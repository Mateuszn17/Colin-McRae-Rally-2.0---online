// dinput.dll proxy: the game loads it from its own folder instead of the system
// one. All DirectInput exports are forwarded to the system dinput.dll; on load
// the import of ole32!CoCreateInstance in the game's exe is redirected so that
// DirectPlay objects can be wrapped by the logging probes.
#include <windows.h>

#include "probe.h"
#include "log.h"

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
    HRESULT hr = g_realCoCreateInstance(clsid, outer, context, riid, out);
    bool dplay = IsEqualGUID(clsid, CLSID_DirectPlay_);
    bool lobby = IsEqualGUID(clsid, CLSID_DirectPlayLobby_);
    if (!dplay && !lobby) {
        if (Log_Allow("CoCreateInstance.other", 50, 0))
            Log_Write("CoCreateInstance(clsid=%s, iid=%s) -> %s (not DirectPlay, passed through)",
                      Fmt_Guid(&clsid).c_str(), Fmt_Guid(&riid).c_str(), Fmt_Hr(hr).c_str());
        return hr;
    }
    Log_Write("CoCreateInstance(%s, iid=%s, context=0x%lX) -> %s", dplay ? "CLSID_DirectPlay" : "CLSID_DirectPlayLobby",
              Fmt_Guid(&riid).c_str(), context, Fmt_Hr(hr).c_str());
    if (FAILED(hr) || !out || !*out)
        return hr;
    if (dplay && IsEqualGUID(riid, IID_IDirectPlay4A_)) {
        *out = Probe_WrapDirectPlay((IDirectPlay4A_ *)*out);
        Log_Write("  -> IDirectPlay4A wrapped by the probe");
    } else if (lobby && IsEqualGUID(riid, IID_IDirectPlayLobby3A_)) {
        *out = Probe_WrapLobby((IDirectPlayLobby3A_ *)*out);
        Log_Write("  -> IDirectPlayLobby3A wrapped by the probe");
    } else {
        Log_Write("  WARNING: interface not wrapped, its calls will NOT be logged");
    }
    return hr;
}

// Redirects ole32!CoCreateInstance in the import table of the main exe.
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
            Log_Write("hook: ole32!CoCreateInstance redirected (import slot %p, original %p)", (void *)slot,
                      (void *)g_realCoCreateInstance);
            return;
        }
    }
    Log_Write("hook: WARNING: the exe does not import ole32!CoCreateInstance; DirectPlay will NOT be logged");
}

// The game calls DirectInputCreateEx early; make sure nothing undid the hook.
void CheckHook()
{
    if (g_iatSlot && *g_iatSlot != Hook_CoCreateInstance && Log_Allow("hook.lost", 5, 0)) {
        Log_Write("hook: WARNING: the CoCreateInstance import was changed by someone else (now %p); re-installing",
                  (void *)*g_iatSlot);
        InstallHook();
    }
}

} // namespace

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
    HRESULT hr = fn ? fn(inst, version, out, outer) : E_FAIL;
    Log_Write("DirectInputCreateA(version=0x%04lX) -> %s", version, Fmt_Hr(hr).c_str());
    return hr;
}

HRESULT WINAPI Proxy_DirectInputCreateW(HINSTANCE inst, DWORD version, LPVOID *out, LPUNKNOWN outer)
{
    CheckHook();
    auto fn = (HRESULT(WINAPI *)(HINSTANCE, DWORD, LPVOID *, LPUNKNOWN))RealDInput("DirectInputCreateW");
    HRESULT hr = fn ? fn(inst, version, out, outer) : E_FAIL;
    Log_Write("DirectInputCreateW(version=0x%04lX) -> %s", version, Fmt_Hr(hr).c_str());
    return hr;
}

HRESULT WINAPI Proxy_DirectInputCreateEx(HINSTANCE inst, DWORD version, REFIID riid, LPVOID *out, LPUNKNOWN outer)
{
    CheckHook();
    auto fn = (HRESULT(WINAPI *)(HINSTANCE, DWORD, REFIID, LPVOID *, LPUNKNOWN))RealDInput("DirectInputCreateEx");
    HRESULT hr = fn ? fn(inst, version, riid, out, outer) : E_FAIL;
    Log_Write("DirectInputCreateEx(version=0x%04lX, iid=%s) -> %s", version, Fmt_Guid(&riid).c_str(),
              Fmt_Hr(hr).c_str());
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
        Log_Init(instance, "cmr2net_m0",
                 "cmr2net M0 probe: logs DirectPlay calls of the game and forwards them to the real DirectPlay");
        InstallHook();
        break;
    case DLL_PROCESS_DETACH:
        Stats_Dump();
        Log_Shutdown();
        (void)reserved;
        break;
    }
    return TRUE;
}
