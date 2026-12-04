// Logging wrapper around the real IDirectPlay4A: every call is forwarded
// unchanged; arguments, results, enumerated items and messages are logged.
#include <string>

#include "probe.h"
#include "log.h"
#include "safe_mem.h"

namespace {

#define LOGCALL(...) Log_Write("DP4 " __VA_ARGS__)

// Logs a DirectPlay address (connection) such as the ones from EnumConnections:
// a sequence of {GUID type, DWORD size, data}. The first element is usually
// DPAID_TotalSize (a DWORD with the size of the whole address).
void LogAddress(const char *what, const void *address, DWORD knownSize)
{
    if (!address) {
        Log_Write("    %s: (null)", what);
        return;
    }
    unsigned char buffer[512];
    DWORD size = knownSize;
    if (size == 0 || size > sizeof(buffer)) {
        size = 0;
        unsigned char head[24];
        if (SafeCopy(head, address, sizeof(head)) && *(DWORD *)(head + 16) == 4) {
            DWORD total = *(DWORD *)(head + 20);
            if (total >= 24 && total <= sizeof(buffer))
                size = total;
        }
    }
    if (size == 0)
        size = 64;
    while (size > 0 && !SafeCopy(buffer, address, size))
        size /= 2;
    Log_Write("    %s: %lu bytes: %s", what, size, Fmt_Hex(buffer, size, size).c_str());
    for (DWORD offset = 0; offset + 20 <= size;) {
        const GUID *type = (const GUID *)(buffer + offset);
        DWORD length = *(const DWORD *)(buffer + offset + 16);
        if (length > size - offset - 20)
            break;
        Log_Write("      element %s size %lu: %s", Fmt_Guid(type).c_str(), length,
                  Fmt_Hex(buffer + offset + 20, length, 64).c_str());
        offset += 20 + length;
    }
}

void LogSystemMessage(const char *prefix, const void *data, DWORD size)
{
    if (!data || size < 4)
        return;
    DWORD type = *(const DWORD *)data;
    Log_Write("    %s SYSTEM %s (0x%04lX), %lu bytes", prefix, Fmt_SysType(type), type, size);
    switch (type) {
    case DPSYS_CREATEPLAYERORGROUP:
        if (size >= sizeof(DPMSG_CREATEPLAYERORGROUP)) {
            const DPMSG_CREATEPLAYERORGROUP *m = (const DPMSG_CREATEPLAYERORGROUP *)data;
            Log_Write("      type=%lu id=0x%08lX current=%lu name=%s parent=0x%lX flags=0x%lX data(%lu)=%s",
                      m->dwPlayerType, m->dpId, m->dwCurrentPlayers, Fmt_Name(&m->dpnName).c_str(), m->dpIdParent,
                      m->dwFlags, m->dwDataSize, Fmt_Hex(m->lpData, m->dwDataSize, 64).c_str());
        }
        break;
    case DPSYS_DESTROYPLAYERORGROUP:
        if (size >= sizeof(DPMSG_DESTROYPLAYERORGROUP)) {
            const DPMSG_DESTROYPLAYERORGROUP *m = (const DPMSG_DESTROYPLAYERORGROUP *)data;
            Log_Write("      type=%lu id=0x%08lX name=%s parent=0x%lX flags=0x%lX local(%lu)=%s remote(%lu)=%s",
                      m->dwPlayerType, m->dpId, Fmt_Name(&m->dpnName).c_str(), m->dpIdParent, m->dwFlags,
                      m->dwLocalDataSize, Fmt_Hex(m->lpLocalData, m->dwLocalDataSize, 32).c_str(),
                      m->dwRemoteDataSize, Fmt_Hex(m->lpRemoteData, m->dwRemoteDataSize, 32).c_str());
        }
        break;
    case DPSYS_SETPLAYERORGROUPDATA:
        if (size >= sizeof(DPMSG_SETPLAYERORGROUPDATA)) {
            const DPMSG_SETPLAYERORGROUPDATA *m = (const DPMSG_SETPLAYERORGROUPDATA *)data;
            Log_Write("      type=%lu id=0x%08lX data(%lu)=%s", m->dwPlayerType, m->dpId, m->dwDataSize,
                      Fmt_Hex(m->lpData, m->dwDataSize, 64).c_str());
        }
        break;
    case DPSYS_SETSESSIONDESC:
        if (size >= sizeof(DPMSG_SETSESSIONDESC))
            Log_Write("      %s", Fmt_Session(&((const DPMSG_SETSESSIONDESC *)data)->dpDesc).c_str());
        break;
    default:
        Log_Write("      raw: %s", Fmt_Hex(data, size, 96).c_str());
        break;
    }
}

DWORD PayloadKey(const void *data, DWORD size)
{
    DWORD key = 0;
    if (data && size)
        SafeCopy(&key, data, size < 4 ? size : 4);
    return key;
}

struct SessionsContext {
    LPDPENUMSESSIONSCALLBACK2 cb;
    LPVOID ctx;
};
BOOL __stdcall SessionsThunk(LPCDPSESSIONDESC2 desc, LPDWORD timeout, DWORD flags, LPVOID ctx)
{
    SessionsContext *c = (SessionsContext *)ctx;
    BOOL result = c->cb(desc, timeout, flags, c->ctx);
    if (Log_Allow("EnumSessions.callback", 40, 200))
        Log_Write("    session: flags=0x%lX%s timeout=%lu -> game returns %d %s", flags,
                  (flags & DPESC_TIMEDOUT) ? " (TIMEDOUT)" : "", timeout ? *timeout : 0, result,
                  desc ? Fmt_Session(desc).c_str() : "");
    return result;
}

struct PlayersContext {
    LPDPENUMPLAYERSCALLBACK2 cb;
    LPVOID ctx;
    const char *what;
};
BOOL __stdcall PlayersThunk(DPID id, DWORD playerType, LPCDPNAME name, DWORD flags, LPVOID ctx)
{
    PlayersContext *c = (PlayersContext *)ctx;
    BOOL result = c->cb(id, playerType, name, flags, c->ctx);
    if (Log_Allow(c->what, 60, 200))
        Log_Write("    %s: id=0x%08lX type=%lu flags=0x%lX name=%s -> game returns %d", c->what, id, playerType, flags,
                  Fmt_Name(name).c_str(), result);
    return result;
}

struct ConnectionsContext {
    LPDPENUMCONNECTIONSCALLBACK cb;
    LPVOID ctx;
};
BOOL __stdcall ConnectionsThunk(const GUID *sp, LPVOID connection, DWORD size, LPCDPNAME name, DWORD flags, LPVOID ctx)
{
    ConnectionsContext *c = (ConnectionsContext *)ctx;
    BOOL result = c->cb(sp, connection, size, name, flags, c->ctx);
    Log_Write("    connection: sp=%s name=%s flags=0x%lX connection=%p size=%lu -> game returns %d", Fmt_Guid(sp).c_str(),
              Fmt_Name(name).c_str(), flags, connection, size, result);
    LogAddress("address", connection, size);
    return result;
}

class ProbeDirectPlay final : public IDirectPlay4A_ {
public:
    explicit ProbeDirectPlay(IDirectPlay4A_ *real) : m_real(real) {}

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override
    {
        if (!out)
            return E_POINTER;
        if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IDirectPlay4A_) ||
            IsEqualGUID(riid, IID_Cmr2NetProbe)) {
            AddRef();
            *out = this;
            LOGCALL("QueryInterface(%s) -> wrapper", Fmt_Guid(&riid).c_str());
            return S_OK;
        }
        HRESULT hr = m_real->QueryInterface(riid, out);
        LOGCALL("QueryInterface(%s) -> %s; WARNING: this interface is NOT logged", Fmt_Guid(&riid).c_str(),
                Fmt_Hr(hr).c_str());
        return hr;
    }
    ULONG STDMETHODCALLTYPE AddRef() override
    {
        ULONG n = (ULONG)InterlockedIncrement(&m_ref);
        LOGCALL("AddRef -> %lu", n);
        return n;
    }
    ULONG STDMETHODCALLTYPE Release() override
    {
        ULONG n = (ULONG)InterlockedDecrement(&m_ref);
        LOGCALL("Release -> %lu", n);
        if (n == 0) {
            ULONG realLeft = m_real->Release();
            LOGCALL("real DirectPlay released (%lu references left)", realLeft);
            Stats_Dump();
            delete this;
        }
        return n;
    }

    // IDirectPlay2
    HRESULT STDMETHODCALLTYPE AddPlayerToGroup(DPID group, DPID player) override
    {
        HRESULT hr = m_real->AddPlayerToGroup(group, player);
        LOGCALL("AddPlayerToGroup(group=0x%lX, player=0x%lX) -> %s", group, player, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE Close() override
    {
        LOGCALL("Close()");
        HRESULT hr = m_real->Close();
        LOGCALL("Close -> %s", Fmt_Hr(hr).c_str());
        Stats_Dump();
        return hr;
    }
    HRESULT STDMETHODCALLTYPE CreateGroup(LPDPID group, LPDPNAME name, LPVOID data, DWORD size, DWORD flags) override
    {
        HRESULT hr = m_real->CreateGroup(group, name, data, size, flags);
        LOGCALL("CreateGroup(name=%s, data(%lu), flags=0x%lX) -> %s id=0x%lX", Fmt_Name(name).c_str(), size, flags,
                Fmt_Hr(hr).c_str(), group ? *group : 0);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE CreatePlayer(LPDPID player, LPDPNAME name, HANDLE event, LPVOID data, DWORD size,
                                           DWORD flags) override
    {
        LOGCALL("CreatePlayer(name=%s, event=%p, data(%lu)=%s, flags=0x%lX)", Fmt_Name(name).c_str(), event, size,
                Fmt_Hex(data, size, 64).c_str(), flags);
        HRESULT hr = m_real->CreatePlayer(player, name, event, data, size, flags);
        LOGCALL("CreatePlayer -> %s id=0x%08lX", Fmt_Hr(hr).c_str(), player ? *player : 0);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE DeletePlayerFromGroup(DPID group, DPID player) override
    {
        HRESULT hr = m_real->DeletePlayerFromGroup(group, player);
        LOGCALL("DeletePlayerFromGroup(group=0x%lX, player=0x%lX) -> %s", group, player, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE DestroyGroup(DPID group) override
    {
        HRESULT hr = m_real->DestroyGroup(group);
        LOGCALL("DestroyGroup(0x%lX) -> %s", group, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE DestroyPlayer(DPID player) override
    {
        LOGCALL("DestroyPlayer(0x%08lX)", player);
        HRESULT hr = m_real->DestroyPlayer(player);
        LOGCALL("DestroyPlayer -> %s", Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE EnumGroupPlayers(DPID group, LPGUID instance, LPDPENUMPLAYERSCALLBACK2 cb, LPVOID ctx,
                                               DWORD flags) override
    {
        PlayersContext c = {cb, ctx, "EnumGroupPlayers.item"};
        HRESULT hr = m_real->EnumGroupPlayers(group, instance, cb ? PlayersThunk : nullptr, cb ? &c : ctx, flags);
        LOGCALL("EnumGroupPlayers(group=0x%lX, flags=0x%lX) -> %s", group, flags, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE EnumGroups(LPGUID instance, LPDPENUMPLAYERSCALLBACK2 cb, LPVOID ctx, DWORD flags) override
    {
        PlayersContext c = {cb, ctx, "EnumGroups.item"};
        HRESULT hr = m_real->EnumGroups(instance, cb ? PlayersThunk : nullptr, cb ? &c : ctx, flags);
        LOGCALL("EnumGroups(instance=%s, flags=0x%lX) -> %s", Fmt_Guid(instance).c_str(), flags, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE EnumPlayers(LPGUID instance, LPDPENUMPLAYERSCALLBACK2 cb, LPVOID ctx, DWORD flags) override
    {
        bool log = Log_Allow("EnumPlayers", 60, 200);
        if (log)
            LOGCALL("EnumPlayers(instance=%s, flags=0x%lX)", Fmt_Guid(instance).c_str(), flags);
        PlayersContext c = {cb, ctx, "EnumPlayers.item"};
        HRESULT hr = m_real->EnumPlayers(instance, cb ? PlayersThunk : nullptr, cb ? &c : ctx, flags);
        if (log || FAILED(hr))
            LOGCALL("EnumPlayers -> %s", Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE EnumSessions(LPDPSESSIONDESC2 desc, DWORD timeout, LPDPENUMSESSIONSCALLBACK2 cb,
                                           LPVOID ctx, DWORD flags) override
    {
        bool log = Log_Allow("EnumSessions", 30, 200);
        if (log)
            LOGCALL("EnumSessions(timeout=%lu, flags=0x%lX%s%s, filter=%s)", timeout, flags,
                    (flags & DPENUMSESSIONS_ASYNC) ? " ASYNC" : "", (flags & DPENUMSESSIONS_STOPASYNC) ? " STOPASYNC" : "",
                    Fmt_Session(desc).c_str());
        SessionsContext c = {cb, ctx};
        HRESULT hr = m_real->EnumSessions(desc, timeout, cb ? SessionsThunk : nullptr, cb ? &c : ctx, flags);
        if (log || FAILED(hr))
            LOGCALL("EnumSessions -> %s", Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetCaps(LPVOID caps, DWORD flags) override
    {
        HRESULT hr = m_real->GetCaps(caps, flags);
        if (Log_Allow("GetCaps"))
            LOGCALL("GetCaps(flags=0x%lX) -> %s caps=%s", flags, Fmt_Hr(hr).c_str(),
                    Fmt_Hex(caps, SUCCEEDED(hr) && caps ? *(DWORD *)caps : 0, 64).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetGroupData(DPID group, LPVOID data, LPDWORD size, DWORD flags) override
    {
        HRESULT hr = m_real->GetGroupData(group, data, size, flags);
        LOGCALL("GetGroupData(0x%lX, flags=0x%lX) -> %s size=%lu", group, flags, Fmt_Hr(hr).c_str(), size ? *size : 0);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetGroupName(DPID group, LPVOID data, LPDWORD size) override
    {
        HRESULT hr = m_real->GetGroupName(group, data, size);
        LOGCALL("GetGroupName(0x%lX) -> %s", group, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetMessageCount(DPID player, LPDWORD count) override
    {
        HRESULT hr = m_real->GetMessageCount(player, count);
        if (Log_Allow("GetMessageCount", 20, 1000))
            LOGCALL("GetMessageCount(0x%08lX) -> %s count=%lu", player, Fmt_Hr(hr).c_str(), count ? *count : 0);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetPlayerAddress(DPID player, LPVOID data, LPDWORD size) override
    {
        HRESULT hr = m_real->GetPlayerAddress(player, data, size);
        LOGCALL("GetPlayerAddress(0x%08lX) -> %s size=%lu", player, Fmt_Hr(hr).c_str(), size ? *size : 0);
        if (SUCCEEDED(hr) && data && size)
            LogAddress("player address", data, *size);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetPlayerCaps(DPID player, LPVOID caps, DWORD flags) override
    {
        HRESULT hr = m_real->GetPlayerCaps(player, caps, flags);
        if (Log_Allow("GetPlayerCaps"))
            LOGCALL("GetPlayerCaps(0x%08lX, flags=0x%lX) -> %s caps=%s", player, flags, Fmt_Hr(hr).c_str(),
                    Fmt_Hex(caps, SUCCEEDED(hr) && caps ? *(DWORD *)caps : 0, 64).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetPlayerData(DPID player, LPVOID data, LPDWORD size, DWORD flags) override
    {
        HRESULT hr = m_real->GetPlayerData(player, data, size, flags);
        if (Log_Allow("GetPlayerData", 60, 200))
            LOGCALL("GetPlayerData(0x%08lX, flags=0x%lX) -> %s size=%lu data=%s", player, flags, Fmt_Hr(hr).c_str(),
                    size ? *size : 0, SUCCEEDED(hr) && size ? Fmt_Hex(data, *size, 64).c_str() : "");
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetPlayerName(DPID player, LPVOID data, LPDWORD size) override
    {
        HRESULT hr = m_real->GetPlayerName(player, data, size);
        if (Log_Allow("GetPlayerName", 60, 200))
            LOGCALL("GetPlayerName(0x%08lX) -> %s %s", player, Fmt_Hr(hr).c_str(),
                    SUCCEEDED(hr) && data ? Fmt_Name((LPCDPNAME)data).c_str() : "");
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetSessionDesc(LPVOID data, LPDWORD size) override
    {
        HRESULT hr = m_real->GetSessionDesc(data, size);
        if (Log_Allow("GetSessionDesc", 30, 500))
            LOGCALL("GetSessionDesc(size in=%s) -> %s %s", data ? "buffer" : "query", Fmt_Hr(hr).c_str(),
                    SUCCEEDED(hr) && data ? Fmt_Session((LPCDPSESSIONDESC2)data).c_str()
                                          : (size ? ("size=" + std::to_string(*size)).c_str() : ""));
        return hr;
    }
    HRESULT STDMETHODCALLTYPE Initialize(LPGUID guid) override
    {
        HRESULT hr = m_real->Initialize(guid);
        LOGCALL("Initialize(%s) -> %s", Fmt_Guid(guid).c_str(), Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE Open(LPDPSESSIONDESC2 desc, DWORD flags) override
    {
        LOGCALL("Open(flags=0x%lX%s%s, %s)", flags, (flags & DPOPEN_CREATE) ? " CREATE" : "",
                (flags & DPOPEN_JOIN) ? " JOIN" : "", Fmt_Session(desc).c_str());
        HRESULT hr = m_real->Open(desc, flags);
        LOGCALL("Open -> %s", Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE Receive(LPDPID from, LPDPID to, DWORD flags, LPVOID data, LPDWORD size) override
    {
        DWORD sizeIn = size ? *size : 0;
        HRESULT hr = m_real->Receive(from, to, flags, data, size);
        if (hr == DPERR_NOMESSAGES) {
            if (Log_Allow("Receive.NOMESSAGES", 5, 5000))
                LOGCALL("Receive(flags=0x%lX) -> DPERR_NOMESSAGES (repeats are counted, not logged)", flags);
            return hr;
        }
        if (FAILED(hr)) {
            LOGCALL("Receive(flags=0x%lX, buffer=%lu) -> %s needed=%lu", flags, sizeIn, Fmt_Hr(hr).c_str(),
                    size ? *size : 0);
            return hr;
        }
        DWORD got = size ? *size : 0;
        DPID src = from ? *from : 0, dst = to ? *to : 0;
        if (src == DPID_SYSMSG) {
            DWORD type = PayloadKey(data, got);
            Stats_Record('R', true, type, got, 0);
            LOGCALL("Receive(flags=0x%lX) from SYSTEM to 0x%08lX", flags, dst);
            LogSystemMessage("R", data, got);
        } else {
            DWORD key = PayloadKey(data, got);
            Stats_Record('R', false, key, got, 0);
            char allowKey[32];
            snprintf(allowKey, sizeof(allowKey), "R:%08lX", key);
            if (Log_Allow(allowKey, 40, 1000))
                LOGCALL("Receive(flags=0x%lX) from 0x%08lX to 0x%08lX, %lu bytes: %s", flags, src, dst, got,
                        Fmt_Hex(data, got, 64).c_str());
        }
        return hr;
    }
    HRESULT STDMETHODCALLTYPE Send(DPID from, DPID to, DWORD flags, LPVOID data, DWORD size) override
    {
        DWORD key = PayloadKey(data, size);
        Stats_Record('S', false, key, size, flags);
        char allowKey[32];
        snprintf(allowKey, sizeof(allowKey), "S:%08lX", key);
        bool log = Log_Allow(allowKey, 40, 1000);
        if (log)
            LOGCALL("Send(from=0x%08lX, to=0x%08lX%s, flags=0x%lX%s, %lu bytes: %s)", from, to,
                    to == DPID_ALLPLAYERS ? " ALL" : "", flags, (flags & DPSEND_GUARANTEED) ? " GUARANTEED" : "", size,
                    Fmt_Hex(data, size, 64).c_str());
        HRESULT hr = m_real->Send(from, to, flags, data, size);
        if (FAILED(hr) || (log && hr != S_OK))
            LOGCALL("Send(key=0x%08lX) -> %s", key, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE SetGroupData(DPID group, LPVOID data, DWORD size, DWORD flags) override
    {
        HRESULT hr = m_real->SetGroupData(group, data, size, flags);
        LOGCALL("SetGroupData(0x%lX, %lu bytes, flags=0x%lX) -> %s", group, size, flags, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE SetGroupName(DPID group, LPDPNAME name, DWORD flags) override
    {
        HRESULT hr = m_real->SetGroupName(group, name, flags);
        LOGCALL("SetGroupName(0x%lX, %s, flags=0x%lX) -> %s", group, Fmt_Name(name).c_str(), flags, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE SetPlayerData(DPID player, LPVOID data, DWORD size, DWORD flags) override
    {
        bool log = Log_Allow("SetPlayerData", 60, 200);
        if (log)
            LOGCALL("SetPlayerData(0x%08lX, flags=0x%lX, %lu bytes: %s)", player, flags, size,
                    Fmt_Hex(data, size, 96).c_str());
        HRESULT hr = m_real->SetPlayerData(player, data, size, flags);
        if (log || FAILED(hr))
            LOGCALL("SetPlayerData -> %s", Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE SetPlayerName(DPID player, LPDPNAME name, DWORD flags) override
    {
        HRESULT hr = m_real->SetPlayerName(player, name, flags);
        LOGCALL("SetPlayerName(0x%08lX, %s, flags=0x%lX) -> %s", player, Fmt_Name(name).c_str(), flags,
                Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE SetSessionDesc(LPDPSESSIONDESC2 desc, DWORD flags) override
    {
        bool log = Log_Allow("SetSessionDesc", 100, 100);
        if (log)
            LOGCALL("SetSessionDesc(flags=0x%lX, %s)", flags, Fmt_Session(desc).c_str());
        HRESULT hr = m_real->SetSessionDesc(desc, flags);
        if (log || FAILED(hr))
            LOGCALL("SetSessionDesc -> %s", Fmt_Hr(hr).c_str());
        return hr;
    }

    // IDirectPlay3
    HRESULT STDMETHODCALLTYPE AddGroupToGroup(DPID parent, DPID group) override
    {
        HRESULT hr = m_real->AddGroupToGroup(parent, group);
        LOGCALL("AddGroupToGroup(0x%lX, 0x%lX) -> %s", parent, group, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE CreateGroupInGroup(DPID parent, LPDPID group, LPDPNAME name, LPVOID data, DWORD size,
                                                 DWORD flags) override
    {
        HRESULT hr = m_real->CreateGroupInGroup(parent, group, name, data, size, flags);
        LOGCALL("CreateGroupInGroup(parent=0x%lX, %s) -> %s", parent, Fmt_Name(name).c_str(), Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE DeleteGroupFromGroup(DPID parent, DPID group) override
    {
        HRESULT hr = m_real->DeleteGroupFromGroup(parent, group);
        LOGCALL("DeleteGroupFromGroup(0x%lX, 0x%lX) -> %s", parent, group, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE EnumConnections(const GUID *application, LPDPENUMCONNECTIONSCALLBACK cb, LPVOID ctx,
                                              DWORD flags) override
    {
        LOGCALL("EnumConnections(app=%s, flags=0x%lX)", Fmt_Guid(application).c_str(), flags);
        ConnectionsContext c = {cb, ctx};
        HRESULT hr = m_real->EnumConnections(application, cb ? ConnectionsThunk : nullptr, cb ? &c : ctx, flags);
        LOGCALL("EnumConnections -> %s", Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE EnumGroupsInGroup(DPID group, LPGUID instance, LPDPENUMPLAYERSCALLBACK2 cb, LPVOID ctx,
                                                DWORD flags) override
    {
        PlayersContext c = {cb, ctx, "EnumGroupsInGroup.item"};
        HRESULT hr = m_real->EnumGroupsInGroup(group, instance, cb ? PlayersThunk : nullptr, cb ? &c : ctx, flags);
        LOGCALL("EnumGroupsInGroup(0x%lX, flags=0x%lX) -> %s", group, flags, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetGroupConnectionSettings(DWORD flags, DPID group, LPVOID data, LPDWORD size) override
    {
        HRESULT hr = m_real->GetGroupConnectionSettings(flags, group, data, size);
        LOGCALL("GetGroupConnectionSettings(0x%lX, 0x%lX) -> %s", flags, group, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE InitializeConnection(LPVOID connection, DWORD flags) override
    {
        LOGCALL("InitializeConnection(connection=%p, flags=0x%lX)", connection, flags);
        LogAddress("connection", connection, 0);
        HRESULT hr = m_real->InitializeConnection(connection, flags);
        LOGCALL("InitializeConnection -> %s", Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE SecureOpen(LPCDPSESSIONDESC2 desc, DWORD flags, LPVOID security, LPVOID credentials) override
    {
        LOGCALL("SecureOpen(flags=0x%lX, security=%p, credentials=%p, %s)", flags, security, credentials,
                Fmt_Session(desc).c_str());
        HRESULT hr = m_real->SecureOpen(desc, flags, security, credentials);
        LOGCALL("SecureOpen -> %s", Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE SendChatMessage(DPID from, DPID to, DWORD flags, LPVOID chat) override
    {
        HRESULT hr = m_real->SendChatMessage(from, to, flags, chat);
        LOGCALL("SendChatMessage(0x%08lX -> 0x%08lX, flags=0x%lX) -> %s", from, to, flags, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE SetGroupConnectionSettings(DWORD flags, DPID group, LPVOID connection) override
    {
        HRESULT hr = m_real->SetGroupConnectionSettings(flags, group, connection);
        LOGCALL("SetGroupConnectionSettings(0x%lX, 0x%lX) -> %s", flags, group, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE StartSession(DWORD flags, DPID group) override
    {
        HRESULT hr = m_real->StartSession(flags, group);
        LOGCALL("StartSession(0x%lX, 0x%lX) -> %s", flags, group, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetGroupFlags(DPID group, LPDWORD flags) override
    {
        HRESULT hr = m_real->GetGroupFlags(group, flags);
        LOGCALL("GetGroupFlags(0x%lX) -> %s", group, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetGroupParent(DPID group, LPDPID parent) override
    {
        HRESULT hr = m_real->GetGroupParent(group, parent);
        LOGCALL("GetGroupParent(0x%lX) -> %s", group, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetPlayerAccount(DPID player, DWORD flags, LPVOID data, LPDWORD size) override
    {
        HRESULT hr = m_real->GetPlayerAccount(player, flags, data, size);
        LOGCALL("GetPlayerAccount(0x%08lX) -> %s", player, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetPlayerFlags(DPID player, LPDWORD flags) override
    {
        HRESULT hr = m_real->GetPlayerFlags(player, flags);
        if (Log_Allow("GetPlayerFlags", 60, 200))
            LOGCALL("GetPlayerFlags(0x%08lX) -> %s flags=0x%lX", player, Fmt_Hr(hr).c_str(),
                    SUCCEEDED(hr) && flags ? *flags : 0);
        return hr;
    }

    // IDirectPlay4
    HRESULT STDMETHODCALLTYPE GetGroupOwner(DPID group, LPDPID owner) override
    {
        HRESULT hr = m_real->GetGroupOwner(group, owner);
        LOGCALL("GetGroupOwner(0x%lX) -> %s", group, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE SetGroupOwner(DPID group, DPID owner) override
    {
        HRESULT hr = m_real->SetGroupOwner(group, owner);
        LOGCALL("SetGroupOwner(0x%lX, 0x%lX) -> %s", group, owner, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE SendEx(DPID from, DPID to, DWORD flags, LPVOID data, DWORD size, DWORD priority,
                                     DWORD timeout, LPVOID context, LPDWORD msgId) override
    {
        DWORD key = PayloadKey(data, size);
        Stats_Record('S', false, key, size, flags);
        char allowKey[32];
        snprintf(allowKey, sizeof(allowKey), "SX:%08lX", key);
        bool log = Log_Allow(allowKey, 40, 1000);
        if (log)
            LOGCALL("SendEx(from=0x%08lX, to=0x%08lX, flags=0x%lX, priority=%lu, timeout=%lu, %lu bytes: %s)", from, to,
                    flags, priority, timeout, size, Fmt_Hex(data, size, 64).c_str());
        HRESULT hr = m_real->SendEx(from, to, flags, data, size, priority, timeout, context, msgId);
        if (log || FAILED(hr))
            LOGCALL("SendEx -> %s", Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetMessageQueue(DPID from, DPID to, DWORD flags, LPDWORD count, LPDWORD bytes) override
    {
        HRESULT hr = m_real->GetMessageQueue(from, to, flags, count, bytes);
        if (Log_Allow("GetMessageQueue", 20, 1000))
            LOGCALL("GetMessageQueue(0x%08lX, 0x%08lX, 0x%lX) -> %s count=%lu bytes=%lu", from, to, flags,
                    Fmt_Hr(hr).c_str(), count ? *count : 0, bytes ? *bytes : 0);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE CancelMessage(DWORD msgId, DWORD flags) override
    {
        HRESULT hr = m_real->CancelMessage(msgId, flags);
        LOGCALL("CancelMessage(%lu, 0x%lX) -> %s", msgId, flags, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE CancelPriority(DWORD minPriority, DWORD maxPriority, DWORD flags) override
    {
        HRESULT hr = m_real->CancelPriority(minPriority, maxPriority, flags);
        LOGCALL("CancelPriority(%lu, %lu, 0x%lX) -> %s", minPriority, maxPriority, flags, Fmt_Hr(hr).c_str());
        return hr;
    }

private:
    IDirectPlay4A_ *m_real;
    volatile LONG m_ref = 1;
};

} // namespace

IUnknown *Probe_WrapDirectPlay(IDirectPlay4A_ *real)
{
    return new ProbeDirectPlay(real);
}
