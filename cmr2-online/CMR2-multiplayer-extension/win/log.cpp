#include "log.h"

#include <cstdarg>
#include <cstdio>
#include <map>
#include <string>
#include <tuple>
#include <unordered_map>

namespace {

CRITICAL_SECTION g_lock;
bool g_lockReady = false;
FILE *g_file = nullptr;
LARGE_INTEGER g_freq, g_start;

struct StatKey {
    char direction;
    bool system;
    DWORD key;
    bool operator<(const StatKey &o) const
    {
        return std::tie(direction, system, key) < std::tie(o.direction, o.system, o.key);
    }
};
struct StatValue {
    unsigned long long count = 0, bytes = 0, guaranteed = 0;
    DWORD minSize = 0xFFFFFFFF, maxSize = 0;
};
std::map<StatKey, StatValue> *g_stats = nullptr;
std::unordered_map<std::string, unsigned long long> *g_allow = nullptr;

struct Lock {
    Lock() { EnterCriticalSection(&g_lock); }
    ~Lock() { LeaveCriticalSection(&g_lock); }
};

void WriteLocked(const char *text)
{
    if (!g_file)
        return;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    double ms = double(now.QuadPart - g_start.QuadPart) * 1000.0 / double(g_freq.QuadPart);
    fprintf(g_file, "%10.1f [%5lu] %s\n", ms, GetCurrentThreadId(), text);
    fflush(g_file);
}

} // namespace

void Log_Init(HMODULE self, const char *prefix, const char *banner)
{
    InitializeCriticalSection(&g_lock);
    g_lockReady = true;
    QueryPerformanceFrequency(&g_freq);
    QueryPerformanceCounter(&g_start);
    g_stats = new std::map<StatKey, StatValue>();
    g_allow = new std::unordered_map<std::string, unsigned long long>();

    // Log next to the game's exe; one file per run (two instances may share a folder).
    char exePath[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, exePath, MAX_PATH);
    std::string dir(exePath);
    size_t slash = dir.find_last_of("\\/");
    dir = slash == std::string::npos ? std::string() : dir.substr(0, slash + 1);

    SYSTEMTIME st;
    GetLocalTime(&st);
    char name[128];
    snprintf(name, sizeof(name), "%s_%04u%02u%02u_%02u%02u%02u_%lu.log", prefix, st.wYear, st.wMonth, st.wDay,
             st.wHour, st.wMinute, st.wSecond, GetCurrentProcessId());
    std::string path = dir + name;
    g_file = fopen(path.c_str(), "w");

    char selfPath[MAX_PATH] = {};
    GetModuleFileNameA(self, selfPath, MAX_PATH);
    Log_Write("%s", banner);
    Log_Write("exe: %s", exePath);
    Log_Write("dll: %s", selfPath);
    Log_Write("time: %04u-%02u-%02u %02u:%02u:%02u, pid %lu", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
              st.wSecond, GetCurrentProcessId());
    Log_Write("columns: ms since start, [thread id], event");
}

void Log_Shutdown()
{
    if (!g_lockReady)
        return;
    {
        Lock lock;
        if (g_file) {
            WriteLocked("process exit");
            fclose(g_file);
            g_file = nullptr;
        }
    }
}

void Log_Write(const char *fmt, ...)
{
    if (!g_lockReady)
        return;
    char buffer[4096];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    Lock lock;
    WriteLocked(buffer);
}

bool Log_Allow(const char *key, unsigned first, unsigned every)
{
    if (!g_lockReady)
        return false;
    Lock lock;
    unsigned long long n = ++(*g_allow)[key];
    return n <= first || (every && n % every == 0);
}

std::string Fmt_Guid(const GUID *g)
{
    if (!g)
        return "(null)";
    char b[64];
    snprintf(b, sizeof(b), "{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", g->Data1, g->Data2, g->Data3,
             g->Data4[0], g->Data4[1], g->Data4[2], g->Data4[3], g->Data4[4], g->Data4[5], g->Data4[6], g->Data4[7]);
    return b;
}

std::string Fmt_Hr(HRESULT hr)
{
    struct Entry {
        HRESULT hr;
        const char *name;
    };
    static const Entry table[] = {
        {S_OK, "DP_OK"},
        {S_FALSE, "S_FALSE"},
        {E_NOTIMPL, "DPERR_UNSUPPORTED"},
        {E_NOINTERFACE, "E_NOINTERFACE"},
        {E_OUTOFMEMORY, "DPERR_OUTOFMEMORY"},
        {E_FAIL, "DPERR_GENERIC"},
        {E_INVALIDARG, "DPERR_INVALIDPARAMS"},
        {E_PENDING, "DPERR_PENDING"},
        {MAKE_DPHRESULT(5), "DPERR_ALREADYINITIALIZED"},
        {MAKE_DPHRESULT(10), "DPERR_ACCESSDENIED"},
        {MAKE_DPHRESULT(20), "DPERR_ACTIVEPLAYERS"},
        {MAKE_DPHRESULT(30), "DPERR_BUFFERTOOSMALL"},
        {MAKE_DPHRESULT(40), "DPERR_CANTADDPLAYER"},
        {MAKE_DPHRESULT(60), "DPERR_CANTCREATEPLAYER"},
        {MAKE_DPHRESULT(70), "DPERR_CANTCREATESESSION"},
        {MAKE_DPHRESULT(90), "DPERR_EXCEPTION"},
        {MAKE_DPHRESULT(120), "DPERR_INVALIDFLAGS"},
        {MAKE_DPHRESULT(130), "DPERR_INVALIDOBJECT"},
        {MAKE_DPHRESULT(150), "DPERR_INVALIDPLAYER"},
        {MAKE_DPHRESULT(155), "DPERR_INVALIDGROUP"},
        {MAKE_DPHRESULT(170), "DPERR_NOCONNECTION"},
        {MAKE_DPHRESULT(190), "DPERR_NOMESSAGES"},
        {MAKE_DPHRESULT(200), "DPERR_NONAMESERVERFOUND"},
        {MAKE_DPHRESULT(205), "DPERR_NOPLAYERS"},
        {MAKE_DPHRESULT(210), "DPERR_NOSESSIONS"},
        {MAKE_DPHRESULT(230), "DPERR_SENDTOOBIG"},
        {MAKE_DPHRESULT(240), "DPERR_TIMEOUT"},
        {MAKE_DPHRESULT(250), "DPERR_UNAVAILABLE"},
        {MAKE_DPHRESULT(270), "DPERR_BUSY"},
        {MAKE_DPHRESULT(280), "DPERR_USERCANCEL"},
        {MAKE_DPHRESULT(290), "DPERR_CANNOTCREATESERVER"},
        {MAKE_DPHRESULT(300), "DPERR_PLAYERLOST"},
        {MAKE_DPHRESULT(310), "DPERR_SESSIONLOST"},
        {MAKE_DPHRESULT(320), "DPERR_UNINITIALIZED"},
        {MAKE_DPHRESULT(330), "DPERR_NONEWPLAYERS"},
        {MAKE_DPHRESULT(340), "DPERR_INVALIDPASSWORD"},
        {MAKE_DPHRESULT(350), "DPERR_CONNECTING"},
        {MAKE_DPHRESULT(360), "DPERR_CONNECTIONLOST"},
        {MAKE_DPHRESULT(370), "DPERR_UNKNOWNMESSAGE"},
        {MAKE_DPHRESULT(400), "DPERR_NOTHANDLED"},
        {MAKE_DPHRESULT(410), "DPERR_CANCELLED"},
        {MAKE_DPHRESULT(420), "DPERR_ABORTED"},
        {MAKE_DPHRESULT(1000), "DPERR_BUFFERTOOLARGE"},
        {MAKE_DPHRESULT(1010), "DPERR_CANTCREATEPROCESS"},
        {MAKE_DPHRESULT(1020), "DPERR_APPNOTSTARTED"},
        {MAKE_DPHRESULT(1030), "DPERR_INVALIDINTERFACE"},
        {MAKE_DPHRESULT(1040), "DPERR_NOSERVICEPROVIDER"},
        {MAKE_DPHRESULT(1050), "DPERR_UNKNOWNAPPLICATION"},
        {MAKE_DPHRESULT(1070), "DPERR_NOTLOBBIED"},
        {MAKE_DPHRESULT(1080), "DPERR_SERVICEPROVIDERLOADED"},
        {MAKE_DPHRESULT(1090), "DPERR_ALREADYREGISTERED"},
        {MAKE_DPHRESULT(1100), "DPERR_NOTREGISTERED"},
    };
    for (const Entry &e : table)
        if (e.hr == hr)
            return e.name;
    char b[32];
    snprintf(b, sizeof(b), "0x%08lX", (unsigned long)hr);
    return b;
}

static std::string SafeString(LPCSTR s)
{
    if (!s)
        return "(null)";
    std::string out = "\"";
    for (int i = 0; i < 120 && s[i]; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c < 32 || c == '"') {
            char b[8];
            snprintf(b, sizeof(b), "\\x%02X", c);
            out += b;
        } else {
            out += (char)c;
        }
    }
    return out + "\"";
}

std::string Fmt_Name(LPCDPNAME name)
{
    if (!name)
        return "(null)";
    char b[64];
    snprintf(b, sizeof(b), "{size=%lu flags=0x%lX short=", name->dwSize, name->dwFlags);
    return std::string(b) + SafeString(name->lpszShortNameA) + " long=" + SafeString(name->lpszLongNameA) + "}";
}

std::string Fmt_Session(LPCDPSESSIONDESC2 d)
{
    if (!d)
        return "(null)";
    // The password itself is not logged: logs may be attached to bug reports.
    std::string password = d->lpszPasswordA ? (d->lpszPasswordA[0] ? "<set, " + std::to_string(strlen(d->lpszPasswordA)) + " chars>" : "\"\"") : "(null)";
    char b[512];
    snprintf(b, sizeof(b),
             "{size=%lu flags=0x%08lX instance=%s app=%s%s max=%lu current=%lu name=%s password=%s "
             "res1=0x%lX res2=0x%lX user1=0x%08lX user2=0x%08lX user3=0x%08lX user4=0x%08lX}",
             d->dwSize, d->dwFlags, Fmt_Guid(&d->guidInstance).c_str(), Fmt_Guid(&d->guidApplication).c_str(),
             IsEqualGUID(d->guidApplication, GUID_CMR2Application) ? "(CMR2)" : "", d->dwMaxPlayers,
             d->dwCurrentPlayers, SafeString(d->lpszSessionNameA).c_str(), password.c_str(), d->dwReserved1,
             d->dwReserved2, d->dwUser1, d->dwUser2, d->dwUser3, d->dwUser4);
    return b;
}

std::string Fmt_Hex(const void *data, DWORD size, DWORD max)
{
    if (!data)
        return "(null)";
    const unsigned char *p = (const unsigned char *)data;
    std::string out;
    DWORD n = size < max ? size : max;
    char b[4];
    for (DWORD i = 0; i < n; ++i) {
        snprintf(b, sizeof(b), "%02X", p[i]);
        if (i)
            out += (i % 4 == 0) ? "  " : " ";
        out += b;
    }
    if (size > max)
        out += " ...";
    return out;
}

const char *Fmt_SysType(DWORD type)
{
    switch (type) {
    case DPSYS_CREATEPLAYERORGROUP: return "CREATEPLAYERORGROUP";
    case DPSYS_DESTROYPLAYERORGROUP: return "DESTROYPLAYERORGROUP";
    case DPSYS_ADDPLAYERTOGROUP: return "ADDPLAYERTOGROUP";
    case DPSYS_DELETEPLAYERFROMGROUP: return "DELETEPLAYERFROMGROUP";
    case DPSYS_SESSIONLOST: return "SESSIONLOST";
    case DPSYS_HOST: return "HOST";
    case DPSYS_SETPLAYERORGROUPDATA: return "SETPLAYERORGROUPDATA";
    case DPSYS_SETPLAYERORGROUPNAME: return "SETPLAYERORGROUPNAME";
    case DPSYS_SETSESSIONDESC: return "SETSESSIONDESC";
    case DPSYS_ADDGROUPTOGROUP: return "ADDGROUPTOGROUP";
    case DPSYS_DELETEGROUPFROMGROUP: return "DELETEGROUPFROMGROUP";
    case DPSYS_SECUREMESSAGE: return "SECUREMESSAGE";
    case DPSYS_STARTSESSION: return "STARTSESSION";
    case DPSYS_CHAT: return "CHAT";
    case DPSYS_SETGROUPOWNER: return "SETGROUPOWNER";
    case DPSYS_SENDCOMPLETE: return "SENDCOMPLETE";
    default: return "UNKNOWN";
    }
}

void Stats_Record(char direction, bool system, DWORD key, DWORD size, DWORD flags)
{
    if (!g_lockReady)
        return;
    Lock lock;
    StatValue &v = (*g_stats)[StatKey{direction, system, key}];
    v.count++;
    v.bytes += size;
    if (flags & DPSEND_GUARANTEED)
        v.guaranteed++;
    if (size < v.minSize)
        v.minSize = size;
    if (size > v.maxSize)
        v.maxSize = size;
}

void Stats_Dump()
{
    if (!g_lockReady)
        return;
    Lock lock;
    if (!g_stats || g_stats->empty())
        return;
    WriteLocked("===== message statistics (S = Send by the game, R = Receive by the game) =====");
    WriteLocked("dir kind  key(first DWORD)      count      bytes  min  max  guaranteed");
    for (const auto &entry : *g_stats) {
        char line[256];
        const StatKey &k = entry.first;
        const StatValue &v = entry.second;
        snprintf(line, sizeof(line), " %c  %-4s  0x%08lX %-10s %8llu %10llu %4lu %4lu  %llu", k.direction,
                 k.system ? "SYS" : "DATA", k.key, k.system ? Fmt_SysType(k.key) : "", v.count, v.bytes, v.minSize,
                 v.maxSize, v.guaranteed);
        WriteLocked(line);
    }
}
