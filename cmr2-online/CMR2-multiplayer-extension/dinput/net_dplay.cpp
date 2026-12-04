// IDirectPlay4A imitation handed to CMR2.exe instead of the real DirectPlay.
//
// The connection list shows "CMR2 Online" first and, when the Windows
// DirectPlay feature is installed, the original connections after it. Picking
// an original connection turns this object into a plain pass-through to the
// real DirectPlay; picking "CMR2 Online" makes it talk to the CMR2 Online
// server through cmr2::ClientSession.
//
// Behaviour copied from the real DirectPlay as recorded in M0
// (docs/M0-wyniki.md): system messages echoed to the sender, no
// CREATEPLAYERORGROUP for players already in a joined session, DESTROY then
// HOST when the host leaves, "buffer too small" protocol of GetSessionDesc
// and Receive.
#include "address_dialog.h"
#include "cmr2net.h"
#include "log.h"
#include "lang.h"
#include "safe_mem.h"

#include "client_session.h"
#include "game_messages.h"
#include "local_link.h"
#include "enet_link.h"

#include <algorithm>
#include <cstddef>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

using namespace cmr2;
using cmr2::Tr;

namespace {

Guid ToGuid(const GUID &g)
{
    Guid out;
    memcpy(out.b, &g, 16);
    return out;
}

GUID FromGuid(const Guid &g)
{
    GUID out;
    memcpy(&out, g.b, 16);
    return out;
}

proto::SessionDesc FromDesc(const DPSESSIONDESC2 &d)
{
    proto::SessionDesc s;
    s.flags = d.dwFlags;
    s.instance = ToGuid(d.guidInstance);
    s.application = ToGuid(d.guidApplication);
    s.maxPlayers = d.dwMaxPlayers;
    s.currentPlayers = d.dwCurrentPlayers;
    s.name = d.lpszSessionNameA ? proto::Clamp(d.lpszSessionNameA, proto::kMaxSessionName) : std::string();
    s.password = d.lpszPasswordA ? proto::Clamp(d.lpszPasswordA, proto::kMaxPassword) : std::string();
    s.user[0] = d.dwUser1;
    s.user[1] = d.dwUser2;
    s.user[2] = d.dwUser3;
    s.user[3] = d.dwUser4;
    return s;
}

// Pointers are left null; the caller points them at its own strings.
DPSESSIONDESC2 ToDesc(const proto::SessionDesc &s)
{
    DPSESSIONDESC2 d = {};
    d.dwSize = sizeof(DPSESSIONDESC2);
    d.dwFlags = s.flags;
    d.guidInstance = FromGuid(s.instance);
    d.guidApplication = FromGuid(s.application);
    d.dwMaxPlayers = s.maxPlayers;
    d.dwCurrentPlayers = s.currentPlayers;
    d.dwUser1 = s.user[0];
    d.dwUser2 = s.user[1];
    d.dwUser3 = s.user[2];
    d.dwUser4 = s.user[3];
    return d;
}

HRESULT FromReject(proto::Reason reason, HRESULT fallback)
{
    switch (reason) {
    case proto::Reason::WrongPassword: return DPERR_INVALIDPASSWORD;
    case proto::Reason::RoomFull:
    case proto::Reason::JoinDisabled: return DPERR_NONEWPLAYERS;
    case proto::Reason::NoSuchRoom: return DPERR_NOSESSIONS;
    case proto::Reason::AlreadyInRoom: return DPERR_ALREADYINITIALIZED;
    case proto::Reason::NotHost: return DPERR_ACCESSDENIED;
    default: return fallback;
    }
}

HRESULT FromResult(Result r, HRESULT rejected)
{
    switch (r) {
    case Result::Ok: return DP_OK;
    case Result::Timeout: return DPERR_TIMEOUT;
    case Result::ConnectionLost: return DPERR_CONNECTIONLOST;
    case Result::Rejected: return rejected;
    }
    return rejected;
}

const DWORD kNull = 0xFFFFFFFF;

// A message waiting for Receive. System messages contain pointers; they are
// kept as offsets and pointed into the caller's buffer when copied out.
struct Msg {
    DPID from = 0;
    DPID to = 0;
    bool system = false;
    bool guaranteed = true;
    std::vector<BYTE> bytes;
    std::vector<std::pair<DWORD, DWORD>> relocs; // (pointer field offset, target offset or kNull)

    DWORD Append(const void *data, size_t size)
    {
        DWORD offset = DWORD(bytes.size());
        const BYTE *p = (const BYTE *)data;
        bytes.insert(bytes.end(), p, p + size);
        return offset;
    }
    DWORD AppendString(const std::string &s) { return Append(s.c_str(), s.size() + 1); }
    void Pointer(size_t field, DWORD target) { relocs.push_back({DWORD(field), target}); }
};

template <typename T> Msg SystemMsg(const T &header)
{
    Msg m;
    m.system = true;
    m.Append(&header, sizeof(T));
    return m;
}

} // namespace

class NetDirectPlay final : public IDirectPlay4A_ {
public:
    NetDirectPlay()
    {
        InitializeCriticalSection(&m_lock);
        AbandonOthers();
        std::lock_guard<std::mutex> lock(LiveMutex());
        Live().push_back(this);
    }
    ~NetDirectPlay()
    {
        {
            std::lock_guard<std::mutex> lock(LiveMutex());
            Live().erase(std::remove(Live().begin(), Live().end(), this), Live().end());
        }
        m_session.reset();
        if (m_real)
            m_real->Release();
        DeleteCriticalSection(&m_lock);
    }

    // ---- IUnknown ----
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override
    {
        if (!out)
            return E_POINTER;
        if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IDirectPlay4A_) ||
            IsEqualGUID(riid, IID_Cmr2Net)) {
            *out = this;
            AddRef();
            return S_OK;
        }
        Log_Write("DP QueryInterface(%s) -> E_NOINTERFACE", Fmt_Guid(&riid).c_str());
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)InterlockedIncrement(&m_refs); }
    ULONG STDMETHODCALLTYPE Release() override
    {
        LONG n = InterlockedDecrement(&m_refs);
        if (n == 0) {
            Log_Write("DP Release -> 0 (object destroyed)");
            delete this;
        }
        return (ULONG)n;
    }

    // ---- methods used by CMR2 ----
    HRESULT STDMETHODCALLTYPE EnumConnections(const GUID *app, LPDPENUMCONNECTIONSCALLBACK cb, LPVOID ctx,
                                              DWORD flags) override
    {
        Guard g(this);
        if (m_mode == Mode::Real)
            return m_real->EnumConnections(app, cb, ctx, flags);
        if (!cb)
            return DPERR_INVALIDPARAMS;
        // Address = {TotalSize, 4, 80} {ServiceProvider, 16, guid} {GUID_NULL, 0}: same shape as the
        // addresses of the real service providers (M0 log).
        BYTE address[80] = {};
        DWORD total = sizeof(address), four = 4, sixteen = 16;
        memcpy(address + 0, &DPAID_TotalSize_, 16);
        memcpy(address + 16, &four, 4);
        memcpy(address + 20, &total, 4);
        memcpy(address + 24, &DPAID_ServiceProvider_, 16);
        memcpy(address + 40, &sixteen, 4);
        memcpy(address + 44, &GUID_Cmr2OnlineSP, 16);
        std::string name = Config().connectionName;
        DPNAME dpName = {sizeof(DPNAME), 0, &name[0], nullptr};
        BOOL more = cb(&GUID_Cmr2OnlineSP, address, sizeof(address), &dpName, DPCONNECTION_DIRECTPLAY, ctx);
        Log_Write("DP EnumConnections: \"%s\" listed", name.c_str());
        if (more && Config().showOriginalConnections && EnsureReal()) {
            HRESULT hr = m_real->EnumConnections(app, cb, ctx, flags);
            Log_Write("DP EnumConnections: original DirectPlay connections -> %s", Fmt_Hr(hr).c_str());
        }
        return DP_OK;
    }

    HRESULT STDMETHODCALLTYPE InitializeConnection(LPVOID connection, DWORD flags) override
    {
        Guard g(this);
        if (m_mode != Mode::None)
            return DPERR_ALREADYINITIALIZED;
        GUID sp = {};
        if (!FindServiceProvider(connection, sp)) {
            Log_Write("DP InitializeConnection: unreadable address -> DPERR_INVALIDPARAMS");
            return DPERR_INVALIDPARAMS;
        }
        if (!IsEqualGUID(sp, GUID_Cmr2OnlineSP)) {
            if (!EnsureReal()) {
                Log_Write("DP InitializeConnection(sp=%s): DirectPlay is not installed", Fmt_Guid(&sp).c_str());
                return MAKE_DPHRESULT(250); // DPERR_UNAVAILABLE
            }
            HRESULT hr = m_real->InitializeConnection(connection, flags);
            if (SUCCEEDED(hr))
                m_mode = Mode::Real;
            Log_Write("DP InitializeConnection(sp=%s): original DirectPlay -> %s", Fmt_Guid(&sp).c_str(),
                      Fmt_Hr(hr).c_str());
            return hr;
        }

        // "local": the server built into the DLL (tests, single computer).
        if (Config().serverAddress == "local" && !Config().askAddress) {
            auto session = NewSession(Cmr2Net_Hub().NewLink());
            std::string error;
            if (session->Connect(Config().timeoutMs, error) != Result::Ok) {
                Log_Write("DP InitializeConnection: built-in server: %s", error.c_str());
                return DPERR_NOCONNECTION;
            }
            return Connected(std::move(session));
        }

        // Network server: ask for the address (pre-filled with the last one) until
        // the connection works or the player cancels.
        std::string address = Config().serverAddress == "local" ? std::string() : Config().serverAddress;
        for (;;) {
            if (Config().askAddress || address.empty()) {
                if (!AskServerAddress(Cmr2Net_Module(), address)) {
                    Log_Write("DP InitializeConnection: address window cancelled");
                    return MAKE_DPHRESULT(280); // DPERR_USERCANCEL
                }
                Config_SaveServerAddress(address);
            }
            std::string host;
            uint16_t port = 0;
            if (address == "local") {
                auto session = NewSession(Cmr2Net_Hub().NewLink());
                std::string error;
                if (session->Connect(Config().timeoutMs, error) == Result::Ok)
                    return Connected(std::move(session));
            } else if (!ParseServerAddress(address, host, port)) {
                ShowConnectError(address, Tr("To nie jest poprawny adres. Wpisz adres IP albo nazwę serwera, "
                                             "opcjonalnie z portem po dwukropku.",
                                             "This is not a valid address. Type an IP address or a server name, "
                                             "optionally with a port after a colon."));
            } else {
                auto session = NewSession(NewEnetLink(address));
                std::string error;
                Log_Write("DP InitializeConnection: connecting to %s ...", address.c_str());
                Result r = session->Connect(Config().timeoutMs, error);
                if (r == Result::Ok)
                    return Connected(std::move(session));
                Log_Write("DP InitializeConnection: cannot connect to %s: %s", address.c_str(), error.c_str());
                ShowConnectError(address, ConnectErrorText(r, session->LastReject(), error));
            }
            if (!Config().askAddress)
                return DPERR_NOCONNECTION;
        }
    }

    HRESULT STDMETHODCALLTYPE EnumSessions(LPDPSESSIONDESC2 filter, DWORD timeout, LPDPENUMSESSIONSCALLBACK2 cb,
                                           LPVOID ctx, DWORD flags) override
    {
        Guard g(this);
        if (m_mode == Mode::Real)
            return m_real->EnumSessions(filter, timeout, cb, ctx, flags);
        if (m_mode != Mode::Server)
            return DPERR_UNINITIALIZED;
        if (flags & DPENUMSESSIONS_STOPASYNC)
            return DP_OK;
        if (!cb)
            return DPERR_INVALIDPARAMS;

        DWORD now = GetTickCount();
        if (flags & DPENUMSESSIONS_ASYNC) {
            // Called every frame with timeout 0: answer from the last list and refresh it in the background.
            m_session->Poll();
            if (!m_listRequested || now - m_lastListRequest >= 500) {
                m_session->RequestRooms();
                m_listRequested = true;
                m_lastListRequest = now;
            }
        } else {
            Result r = m_session->WaitForRooms(timeout ? timeout : Config().timeoutMs);
            if (r != Result::Ok)
                Log_Write("DP EnumSessions(sync): no room list (%d)", int(r));
        }

        // Copy first: the callback may call back into DirectPlay.
        std::vector<proto::SessionDesc> rooms = m_session->Rooms();
        GUID app = filter ? filter->guidApplication : GUID_NULL;
        unsigned listed = 0;
        for (const proto::SessionDesc &room : rooms) {
            if (!IsEqualGUID(app, GUID_NULL) && !IsEqualGUID(app, FromGuid(room.application)))
                continue;
            bool passwordRequired = (room.flags & DPSESSION_PASSWORDREQUIRED) != 0;
            if (passwordRequired && !(flags & DPENUMSESSIONS_PASSWORDREQUIRED))
                continue;
            if ((flags & DPENUMSESSIONS_AVAILABLE) && !(flags & DPENUMSESSIONS_ALL)) {
                if (room.flags & (DPSESSION_JOINDISABLED | DPSESSION_NEWPLAYERSDISABLED))
                    continue;
                if (room.currentPlayers >= room.maxPlayers)
                    continue;
            }
            std::string name = room.name;
            DPSESSIONDESC2 desc = ToDesc(room);
            desc.lpszSessionNameA = &name[0];
            desc.lpszPasswordA = nullptr;
            DWORD t = timeout;
            ++listed;
            if (!cb(&desc, &t, 0, ctx))
                break;
        }
        DWORD t = timeout;
        cb(nullptr, &t, DPESC_TIMEDOUT, ctx);
        if (Log_Allow("EnumSessions", 5, 600) || listed != m_lastListed)
            Log_Write("DP EnumSessions(flags=0x%lX): %u of %u rooms listed", flags, listed, unsigned(rooms.size()));
        m_lastListed = listed;
        return DP_OK;
    }

    HRESULT STDMETHODCALLTYPE Open(LPDPSESSIONDESC2 desc, DWORD flags) override
    {
        Guard g(this);
        if (m_mode == Mode::Real)
            return m_real->Open(desc, flags);
        if (m_mode != Mode::Server)
            return DPERR_UNINITIALIZED;
        if (!desc)
            return DPERR_INVALIDPARAMS;
        if (m_session->InRoom())
            return DPERR_ALREADYINITIALIZED;
        m_queue.clear();
        HRESULT hr;
        if (flags & DPOPEN_CREATE) {
            proto::SessionDesc s = FromDesc(*desc);
            Result r = m_session->CreateRoom(s, Config().timeoutMs);
            hr = FromResult(r, FromReject(m_session->LastReject(), DPERR_CANTCREATESESSION));
            Log_Write("DP Open(CREATE, %s) -> %s", Fmt_Session(desc).c_str(), Fmt_Hr(hr).c_str());
        } else if (flags & DPOPEN_JOIN) {
            std::string password = desc->lpszPasswordA ? desc->lpszPasswordA : "";
            Result r = m_session->JoinRoom(ToGuid(desc->guidInstance), password, Config().timeoutMs);
            hr = FromResult(r, FromReject(m_session->LastReject(), DPERR_NOSESSIONS));
            Log_Write("DP Open(JOIN, instance=%s, password %s) -> %s%s%s", Fmt_Guid(&desc->guidInstance).c_str(),
                      password.empty() ? "empty" : "given", Fmt_Hr(hr).c_str(), r == Result::Rejected ? ": " : "",
                      r == Result::Rejected ? proto::ReasonName(m_session->LastReject()) : "");
        } else {
            hr = DPERR_INVALIDFLAGS;
        }
        return hr;
    }

    HRESULT STDMETHODCALLTYPE Close() override
    {
        Guard g(this);
        if (m_mode == Mode::Real)
            return m_real->Close();
        if (m_mode == Mode::Server && m_session->InRoom()) {
            m_session->LeaveRoom();
            Log_Write("DP Close: left the room");
        }
        m_queue.clear();
        return DP_OK;
    }

    HRESULT STDMETHODCALLTYPE CreatePlayer(LPDPID player, LPDPNAME name, HANDLE event, LPVOID data, DWORD size,
                                           DWORD flags) override
    {
        Guard g(this);
        if (m_mode == Mode::Real)
            return m_real->CreatePlayer(player, name, event, data, size, flags);
        if (!InRoom())
            return DPERR_NOCONNECTION;
        if (!player)
            return DPERR_INVALIDPARAMS;
        std::string shortName = name && name->lpszShortNameA ? name->lpszShortNameA : "";
        std::string longName = name && name->lpszLongNameA ? name->lpszLongNameA : "";
        Bytes bytes;
        if (data && size)
            bytes.assign((const BYTE *)data, (const BYTE *)data + size);
        uint32_t id = 0;
        Result r = m_session->CreatePlayer(shortName, longName, bytes, Config().timeoutMs, id);
        HRESULT hr = FromResult(r, DPERR_CANTCREATEPLAYER);
        if (hr == DP_OK)
            *player = id;
        if (event)
            Log_Write("DP CreatePlayer: WARNING: message event handle is not supported");
        Log_Write("DP CreatePlayer(\"%s\", flags=0x%lX, data %lu bytes) -> %s id=0x%08lX", shortName.c_str(), flags,
                  size, Fmt_Hr(hr).c_str(), (unsigned long)id);
        return hr;
    }

    HRESULT STDMETHODCALLTYPE DestroyPlayer(DPID player) override
    {
        Guard g(this);
        if (m_mode == Mode::Real)
            return m_real->DestroyPlayer(player);
        if (!InRoom() || !m_session->DestroyPlayer(player)) {
            Log_Write("DP DestroyPlayer(0x%08lX) -> DPERR_INVALIDPLAYER", player);
            return DPERR_INVALIDPLAYER;
        }
        Log_Write("DP DestroyPlayer(0x%08lX) -> DP_OK", player);
        return DP_OK;
    }

    HRESULT STDMETHODCALLTYPE EnumPlayers(LPGUID instance, LPDPENUMPLAYERSCALLBACK2 cb, LPVOID ctx,
                                          DWORD flags) override
    {
        Guard g(this);
        if (m_mode == Mode::Real)
            return m_real->EnumPlayers(instance, cb, ctx, flags);
        if (instance)
            return Unsupported("EnumPlayers(other session)");
        if (!InRoom())
            return DPERR_NOCONNECTION;
        if (!cb)
            return DPERR_INVALIDPARAMS;
        m_session->Poll();
        const DWORD kLocal = 0x8, kRemote = 0x10, kGroup = 0x20;
        if (flags & kGroup)
            return DP_OK;
        std::vector<proto::Player> players = m_session->Players();
        for (const proto::Player &p : players) {
            bool local = m_session->IsLocalPlayer(p.id);
            if ((flags & kLocal) && !local)
                continue;
            if ((flags & kRemote) && local)
                continue;
            std::string shortName = p.shortName, longName = p.longName;
            DPNAME name = {sizeof(DPNAME), 0, &shortName[0], &longName[0]};
            if (!cb(p.id, DPPLAYERTYPE_PLAYER, &name, 0, ctx))
                break;
        }
        if (Log_Allow("EnumPlayers", 5, 600))
            Log_Write("DP EnumPlayers(flags=0x%lX): %u players", flags, unsigned(players.size()));
        return DP_OK;
    }

    HRESULT STDMETHODCALLTYPE GetSessionDesc(LPVOID data, LPDWORD size) override
    {
        Guard g(this);
        if (m_mode == Mode::Real)
            return m_real->GetSessionDesc(data, size);
        if (!size)
            return DPERR_INVALIDPARAMS;
        if (!InRoom())
            return DPERR_NOCONNECTION;
        m_session->Poll();
        const proto::SessionDesc &s = m_session->Session();
        DWORD need = DWORD(sizeof(DPSESSIONDESC2) + s.name.size() + 1 + s.password.size() + 1);
        if (!data || *size < need) {
            *size = need;
            return DPERR_BUFFERTOOSMALL;
        }
        DPSESSIONDESC2 d = ToDesc(s);
        char *name = (char *)data + sizeof(DPSESSIONDESC2);
        char *password = name + s.name.size() + 1;
        memcpy(name, s.name.c_str(), s.name.size() + 1);
        memcpy(password, s.password.c_str(), s.password.size() + 1);
        d.lpszSessionNameA = name;
        d.lpszPasswordA = password;
        memcpy(data, &d, sizeof(d));
        *size = need;
        return DP_OK;
    }

    HRESULT STDMETHODCALLTYPE SetSessionDesc(LPDPSESSIONDESC2 desc, DWORD flags) override
    {
        Guard g(this);
        if (m_mode == Mode::Real)
            return m_real->SetSessionDesc(desc, flags);
        if (!desc)
            return DPERR_INVALIDPARAMS;
        if (!InRoom())
            return DPERR_NOCONNECTION;
        if (!m_session->SetSessionDesc(FromDesc(*desc))) {
            Log_Write("DP SetSessionDesc -> DPERR_ACCESSDENIED (not the host)");
            return DPERR_ACCESSDENIED;
        }
        Log_Write("DP SetSessionDesc(%s)", Fmt_Session(desc).c_str());
        return DP_OK;
    }

    HRESULT STDMETHODCALLTYPE SetPlayerData(DPID player, LPVOID data, DWORD size, DWORD flags) override
    {
        Guard g(this);
        if (m_mode == Mode::Real)
            return m_real->SetPlayerData(player, data, size, flags);
        if (!InRoom() || !m_session->IsLocalPlayer(player))
            return DPERR_INVALIDPLAYER;
        Bytes bytes;
        if (data && size)
            bytes.assign((const BYTE *)data, (const BYTE *)data + size);
        if (flags & DPSET_LOCAL) {
            m_localData[player] = bytes;
            return DP_OK;
        }
        if (!m_session->SetPlayerData(player, bytes))
            return DPERR_INVALIDPARAMS;
        if (Log_Allow("SetPlayerData", 50, 100))
            Log_Write("DP SetPlayerData(0x%08lX, %s)", player, Fmt_Hex(data, size).c_str());
        return DP_OK;
    }

    HRESULT STDMETHODCALLTYPE GetPlayerData(DPID player, LPVOID data, LPDWORD size, DWORD flags) override
    {
        Guard g(this);
        if (m_mode == Mode::Real)
            return m_real->GetPlayerData(player, data, size, flags);
        if (!size)
            return DPERR_INVALIDPARAMS;
        if (!InRoom())
            return DPERR_NOCONNECTION;
        m_session->Poll();
        Bytes value;
        if (flags & 0x1 /* DPGET_LOCAL */) {
            auto it = m_localData.find(player);
            if (it != m_localData.end())
                value = it->second;
        } else {
            const proto::Player *p = m_session->FindPlayer(player);
            if (!p)
                return DPERR_INVALIDPLAYER;
            value = p->data;
        }
        if (!data || *size < value.size()) {
            *size = DWORD(value.size());
            return DPERR_BUFFERTOOSMALL;
        }
        if (!value.empty())
            memcpy(data, value.data(), value.size());
        *size = DWORD(value.size());
        return DP_OK;
    }

    HRESULT STDMETHODCALLTYPE GetPlayerName(DPID player, LPVOID data, LPDWORD size) override
    {
        Guard g(this);
        if (m_mode == Mode::Real)
            return m_real->GetPlayerName(player, data, size);
        if (!size)
            return DPERR_INVALIDPARAMS;
        if (!InRoom())
            return DPERR_NOCONNECTION;
        const proto::Player *p = m_session->FindPlayer(player);
        if (!p)
            return DPERR_INVALIDPLAYER;
        DWORD need = DWORD(sizeof(DPNAME) + p->shortName.size() + 1 + p->longName.size() + 1);
        if (!data || *size < need) {
            *size = need;
            return DPERR_BUFFERTOOSMALL;
        }
        char *shortName = (char *)data + sizeof(DPNAME);
        char *longName = shortName + p->shortName.size() + 1;
        memcpy(shortName, p->shortName.c_str(), p->shortName.size() + 1);
        memcpy(longName, p->longName.c_str(), p->longName.size() + 1);
        DPNAME name = {sizeof(DPNAME), 0, shortName, longName};
        memcpy(data, &name, sizeof(name));
        *size = need;
        return DP_OK;
    }

    HRESULT STDMETHODCALLTYPE Send(DPID from, DPID to, DWORD flags, LPVOID data, DWORD size) override
    {
        Guard g(this);
        if (m_mode == Mode::Real)
            return m_real->Send(from, to, flags, data, size);
        if (!InRoom())
            return DPERR_NOCONNECTION;
        if (!m_session->IsLocalPlayer(from))
            return DPERR_INVALIDPLAYER;
        if (size > proto::kMaxGameMessage)
            return DPERR_SENDTOOBIG;
        if (!data && size)
            return DPERR_INVALIDPARAMS;
        bool guaranteed = (flags & DPSEND_GUARANTEED) != 0;
        // Players on this machine (DirectPlay delivers locally without the network).
        bool remote = to == DPID_ALLPLAYERS || !m_session->IsLocalPlayer(to);
        for (const proto::Player &p : m_session->Players()) {
            if (!m_session->IsLocalPlayer(p.id) || p.id == from || (to != DPID_ALLPLAYERS && to != p.id))
                continue;
            Msg m;
            m.from = from;
            m.to = p.id;
            m.guaranteed = guaranteed;
            m.Append(data, size);
            m_queue.push_back(std::move(m));
        }
        if (remote)
            m_session->SendData(from, to, guaranteed, (const uint8_t *)data, size);
        LogData('S', from, to, guaranteed, data, size);
        return DP_OK;
    }

    HRESULT STDMETHODCALLTYPE Receive(LPDPID from, LPDPID to, DWORD flags, LPVOID data, LPDWORD size) override
    {
        Guard g(this);
        if (m_mode == Mode::Real)
            return m_real->Receive(from, to, flags, data, size);
        if (!from || !to || !size)
            return DPERR_INVALIDPARAMS;
        if (m_mode != Mode::Server)
            return DPERR_NOMESSAGES;
        Pump();
        for (auto it = m_queue.begin(); it != m_queue.end(); ++it) {
            if ((flags & DPRECEIVE_TOPLAYER) && it->to != *to)
                continue;
            if ((flags & DPRECEIVE_FROMPLAYER) && it->from != *from)
                continue;
            DWORD need = DWORD(it->bytes.size());
            if (!data || *size < need) {
                *size = need;
                return DPERR_BUFFERTOOSMALL;
            }
            BYTE *out = (BYTE *)data;
            memcpy(out, it->bytes.data(), need);
            for (const auto &reloc : it->relocs) {
                DWORD value = reloc.second == kNull ? 0 : DWORD(uintptr_t(out + reloc.second));
                memcpy(out + reloc.first, &value, 4);
            }
            *from = it->from;
            *to = it->to;
            *size = need;
            if (it->system)
                LogSystem(*it);
            else
                LogData('R', it->from, it->to, it->guaranteed, out, need);
            if (!(flags & DPRECEIVE_PEEK))
                m_queue.erase(it);
            return DP_OK;
        }
        return DPERR_NOMESSAGES;
    }

    HRESULT STDMETHODCALLTYPE GetMessageCount(DPID player, LPDWORD count) override
    {
        Guard g(this);
        if (m_mode == Mode::Real)
            return m_real->GetMessageCount(player, count);
        if (!count)
            return DPERR_INVALIDPARAMS;
        Pump();
        *count = DWORD(m_queue.size());
        return DP_OK;
    }

    // ---- not used by CMR2 (M0): pass-through or DPERR_UNSUPPORTED ----
#define NET_UNSUPPORTED(name, params, args)                                                                         \
    HRESULT STDMETHODCALLTYPE name params override                                                                   \
    {                                                                                                                \
        Guard g(this);                                                                                               \
        if (m_mode == Mode::Real)                                                                                    \
            return m_real->name args;                                                                                \
        return Unsupported(#name);                                                                                   \
    }
    NET_UNSUPPORTED(AddPlayerToGroup, (DPID a, DPID b), (a, b))
    NET_UNSUPPORTED(CreateGroup, (LPDPID a, LPDPNAME b, LPVOID c, DWORD d, DWORD e), (a, b, c, d, e))
    NET_UNSUPPORTED(DeletePlayerFromGroup, (DPID a, DPID b), (a, b))
    NET_UNSUPPORTED(DestroyGroup, (DPID a), (a))
    NET_UNSUPPORTED(EnumGroupPlayers, (DPID a, LPGUID b, LPDPENUMPLAYERSCALLBACK2 c, LPVOID d, DWORD e), (a, b, c, d, e))
    NET_UNSUPPORTED(EnumGroups, (LPGUID a, LPDPENUMPLAYERSCALLBACK2 b, LPVOID c, DWORD d), (a, b, c, d))
    NET_UNSUPPORTED(GetCaps, (LPVOID a, DWORD b), (a, b))
    NET_UNSUPPORTED(GetGroupData, (DPID a, LPVOID b, LPDWORD c, DWORD d), (a, b, c, d))
    NET_UNSUPPORTED(GetGroupName, (DPID a, LPVOID b, LPDWORD c), (a, b, c))
    NET_UNSUPPORTED(GetPlayerAddress, (DPID a, LPVOID b, LPDWORD c), (a, b, c))
    NET_UNSUPPORTED(GetPlayerCaps, (DPID a, LPVOID b, DWORD c), (a, b, c))
    NET_UNSUPPORTED(Initialize, (LPGUID a), (a))
    NET_UNSUPPORTED(SetGroupData, (DPID a, LPVOID b, DWORD c, DWORD d), (a, b, c, d))
    NET_UNSUPPORTED(SetGroupName, (DPID a, LPDPNAME b, DWORD c), (a, b, c))
    NET_UNSUPPORTED(SetPlayerName, (DPID a, LPDPNAME b, DWORD c), (a, b, c))
    NET_UNSUPPORTED(AddGroupToGroup, (DPID a, DPID b), (a, b))
    NET_UNSUPPORTED(CreateGroupInGroup, (DPID a, LPDPID b, LPDPNAME c, LPVOID d, DWORD e, DWORD f), (a, b, c, d, e, f))
    NET_UNSUPPORTED(DeleteGroupFromGroup, (DPID a, DPID b), (a, b))
    NET_UNSUPPORTED(EnumGroupsInGroup, (DPID a, LPGUID b, LPDPENUMPLAYERSCALLBACK2 c, LPVOID d, DWORD e), (a, b, c, d, e))
    NET_UNSUPPORTED(GetGroupConnectionSettings, (DWORD a, DPID b, LPVOID c, LPDWORD d), (a, b, c, d))
    NET_UNSUPPORTED(SecureOpen, (LPCDPSESSIONDESC2 a, DWORD b, LPVOID c, LPVOID d), (a, b, c, d))
    NET_UNSUPPORTED(SendChatMessage, (DPID a, DPID b, DWORD c, LPVOID d), (a, b, c, d))
    NET_UNSUPPORTED(SetGroupConnectionSettings, (DWORD a, DPID b, LPVOID c), (a, b, c))
    NET_UNSUPPORTED(StartSession, (DWORD a, DPID b), (a, b))
    NET_UNSUPPORTED(GetGroupFlags, (DPID a, LPDWORD b), (a, b))
    NET_UNSUPPORTED(GetGroupParent, (DPID a, LPDPID b), (a, b))
    NET_UNSUPPORTED(GetPlayerAccount, (DPID a, DWORD b, LPVOID c, LPDWORD d), (a, b, c, d))
    NET_UNSUPPORTED(GetPlayerFlags, (DPID a, LPDWORD b), (a, b))
    NET_UNSUPPORTED(GetGroupOwner, (DPID a, LPDPID b), (a, b))
    NET_UNSUPPORTED(SetGroupOwner, (DPID a, DPID b), (a, b))
    NET_UNSUPPORTED(SendEx, (DPID a, DPID b, DWORD c, LPVOID d, DWORD e, DWORD f, DWORD h, LPVOID i, LPDWORD j),
                    (a, b, c, d, e, f, h, i, j))
    NET_UNSUPPORTED(GetMessageQueue, (DPID a, DPID b, DWORD c, LPDWORD d, LPDWORD e), (a, b, c, d, e))
    NET_UNSUPPORTED(CancelMessage, (DWORD a, DWORD b), (a, b))
    NET_UNSUPPORTED(CancelPriority, (DWORD a, DWORD b, DWORD c), (a, b, c))
#undef NET_UNSUPPORTED

private:
    enum class Mode { None, Server, Real };

    struct Guard {
        explicit Guard(NetDirectPlay *dp) : m_dp(dp) { EnterCriticalSection(&dp->m_lock); }
        ~Guard() { LeaveCriticalSection(&m_dp->m_lock); }
        NetDirectPlay *m_dp;
    };

    bool InRoom() const { return m_mode == Mode::Server && m_session && m_session->InRoom(); }

    // CMR2 keeps one DirectPlay object at a time, but after a race it drops the
    // old one without Release (LAN test M2). A new object therefore means the old
    // ones are abandoned: their server connections are closed here, otherwise they
    // would stay connected until the game exits.
    static std::vector<NetDirectPlay *> &Live()
    {
        static std::vector<NetDirectPlay *> live;
        return live;
    }
    static std::mutex &LiveMutex()
    {
        static std::mutex mutex;
        return mutex;
    }
    static void AbandonOthers()
    {
        std::lock_guard<std::mutex> lock(LiveMutex());
        for (NetDirectPlay *old : Live())
            old->Abandon();
    }
    void Abandon()
    {
        Guard g(this);
        if (m_mode != Mode::Server || !m_session)
            return;
        Log_Write("DP: the game dropped its previous DirectPlay object without Release%s; closing its server "
                  "connection",
                  m_session->InRoom() ? " (still in a room)" : "");
        m_session.reset(); // leaves the room on the server and disconnects
        m_queue.clear();
        m_mode = Mode::None;
    }

    static std::unique_ptr<ClientSession> NewSession(std::unique_ptr<Link> link)
    {
        auto session = std::make_unique<ClientSession>(std::move(link), proto::ClientKind::OriginalGame,
                                                       ToGuid(GUID_CMR2Application));
        // Car states straight to the other players when the routers allow it.
        session->EnableDirect(Config().directConnections);
        session->SetLog([](const std::string &line) { Log_Write("net: %s", line.c_str()); });
        return session;
    }

    HRESULT Connected(std::unique_ptr<ClientSession> session)
    {
        Log_Write("DP InitializeConnection: connected to %s", session->GetLink().Describe().c_str());
        m_session = std::move(session);
        m_mode = Mode::Server;
        return DP_OK;
    }

    static std::string ConnectErrorText(Result r, proto::Reason reason, const std::string &detail)
    {
        switch (r) {
        case Result::Timeout:
            return Tr("Serwer nie odpowiada. Sprawdź adres i port, czy serwer jest uruchomiony i czy jego port UDP "
                      "jest otwarty (zapora Windows, przekierowanie portu na routerze).",
                      "The server does not answer. Check the address and port, whether the server is running and "
                      "whether its UDP port is open (Windows firewall, port forwarding on the router).");
        case Result::Rejected:
            if (reason == proto::Reason::BadVersion)
                return Tr("Serwer ma inną wersję protokołu. Zaktualizuj dinput.dll albo serwer.",
                          "The server uses a different protocol version. Update dinput.dll or the server.");
            return std::string(Tr("Serwer odmówił połączenia: ", "The server refused the connection: ")) +
                   proto::ReasonName(reason) + ".";
        case Result::ConnectionLost:
        default:
            if (detail.find("cannot find the address") != std::string::npos)
                return Tr("Nie można znaleźć takiego adresu. Sprawdź pisownię.",
                          "This address cannot be found. Check the spelling.");
            return std::string(Tr("Połączenie zostało przerwane albo serwer odmówił (np. jest pełny).",
                                  "The connection was interrupted or the server refused it (e.g. it is full).")) +
                   "\n(" + detail + ")";
        }
    }

    HRESULT Unsupported(const char *name)
    {
        if (m_mode == Mode::None)
            return DPERR_UNINITIALIZED;
        if (Log_Allow(name, 5, 0))
            Log_Write("DP %s -> DPERR_UNSUPPORTED (not used by CMR2 in M0; please report)", name);
        return DPERR_UNSUPPORTED;
    }

    bool EnsureReal()
    {
        if (m_real)
            return true;
        if (m_realTried)
            return false;
        m_realTried = true;
        if (!RealDirectPlayAvailable()) {
            Log_Write("DP: the Windows DirectPlay feature is not installed; original connections hidden");
            return false;
        }
        HRESULT hr = Real_CoCreateInstance(CLSID_DirectPlay_, nullptr, CLSCTX_INPROC_SERVER, IID_IDirectPlay4A_,
                                           (LPVOID *)&m_real);
        if (FAILED(hr))
            m_real = nullptr;
        Log_Write("DP: original DirectPlay object -> %s", Fmt_Hr(hr).c_str());
        return m_real != nullptr;
    }

    static bool FindServiceProvider(LPVOID connection, GUID &sp)
    {
        BYTE head[24];
        if (!connection || !SafeCopy(head, connection, sizeof(head)))
            return false;
        DWORD total = 0;
        if (memcmp(head, &DPAID_TotalSize_, 16) == 0 && *(DWORD *)(head + 16) == 4)
            total = *(DWORD *)(head + 20);
        if (total < 24 || total > 4096)
            return false;
        std::vector<BYTE> address(total);
        if (!SafeCopy(address.data(), connection, total))
            return false;
        for (DWORD pos = 0; pos + 20 <= total;) {
            DWORD size;
            memcpy(&size, &address[pos + 16], 4);
            if (pos + 20 + size > total)
                return false;
            if (memcmp(&address[pos], &DPAID_ServiceProvider_, 16) == 0 && size == 16) {
                memcpy(&sp, &address[pos + 20], 16);
                return true;
            }
            pos += 20 + size;
        }
        return false;
    }

    // Moves what the server sent into the Receive queue, as DirectPlay messages.
    void Pump()
    {
        if (!m_session)
            return;
        m_session->Poll();
        while (m_session->HasEvents()) {
            Render(m_session->FrontEvent());
            m_session->PopEvent();
        }
    }

    void Render(const Event &e)
    {
        DPID local = m_session->FirstLocalPlayer();
        switch (e.type) {
        case Event::PlayerAdded: {
            DPMSG_CREATEPLAYERORGROUP h = {};
            h.dwType = DPSYS_CREATEPLAYERORGROUP;
            h.dwPlayerType = DPPLAYERTYPE_PLAYER;
            h.dpId = e.player.id;
            h.dwCurrentPlayers = e.currentPlayers;
            Bytes playerData = ForGame(e.player.data);
            h.dwDataSize = DWORD(playerData.size());
            h.dpnName.dwSize = sizeof(DPNAME);
            Msg m = SystemMsg(h);
            DWORD shortName = m.AppendString(e.player.shortName);
            DWORD longName = m.AppendString(e.player.longName);
            DWORD data = m.Append(playerData.data(), playerData.size());
            m.Pointer(offsetof(DPMSG_CREATEPLAYERORGROUP, lpData), data);
            m.Pointer(offsetof(DPMSG_CREATEPLAYERORGROUP, dpnName) + offsetof(DPNAME, lpszShortNameA), shortName);
            m.Pointer(offsetof(DPMSG_CREATEPLAYERORGROUP, dpnName) + offsetof(DPNAME, lpszLongNameA), longName);
            Queue(std::move(m), local);
            break;
        }
        case Event::PlayerRemoved: {
            DPMSG_DESTROYPLAYERORGROUP h = {};
            h.dwType = DPSYS_DESTROYPLAYERORGROUP;
            h.dwPlayerType = DPPLAYERTYPE_PLAYER;
            h.dpId = e.player.id;
            h.dwRemoteDataSize = DWORD(e.player.data.size());
            h.dpnName.dwSize = sizeof(DPNAME);
            Msg m = SystemMsg(h);
            DWORD shortName = m.AppendString(e.player.shortName);
            DWORD longName = m.AppendString(e.player.longName);
            DWORD data = e.player.data.empty() ? kNull : m.Append(e.player.data.data(), e.player.data.size());
            m.Pointer(offsetof(DPMSG_DESTROYPLAYERORGROUP, lpLocalData), kNull);
            m.Pointer(offsetof(DPMSG_DESTROYPLAYERORGROUP, lpRemoteData), data);
            m.Pointer(offsetof(DPMSG_DESTROYPLAYERORGROUP, dpnName) + offsetof(DPNAME, lpszShortNameA), shortName);
            m.Pointer(offsetof(DPMSG_DESTROYPLAYERORGROUP, dpnName) + offsetof(DPNAME, lpszLongNameA), longName);
            Queue(std::move(m), local);
            break;
        }
        case Event::PlayerData: {
            DPMSG_SETPLAYERORGROUPDATA h = {};
            h.dwType = DPSYS_SETPLAYERORGROUPDATA;
            h.dwPlayerType = DPPLAYERTYPE_PLAYER;
            h.dpId = e.from;
            Bytes playerData = ForGame(e.data);
            h.dwDataSize = DWORD(playerData.size());
            Msg m = SystemMsg(h);
            DWORD data = m.Append(playerData.data(), playerData.size());
            m.Pointer(offsetof(DPMSG_SETPLAYERORGROUPDATA, lpData), data);
            Queue(std::move(m), local);
            break;
        }
        case Event::SessionDesc: {
            DPMSG_SETSESSIONDESC h = {};
            h.dwType = DPSYS_SETSESSIONDESC;
            h.dpDesc = ToDesc(e.desc);
            Msg m = SystemMsg(h);
            DWORD name = m.AppendString(e.desc.name);
            DWORD password = m.AppendString(e.desc.password);
            m.Pointer(offsetof(DPMSG_SETSESSIONDESC, dpDesc) + offsetof(DPSESSIONDESC2, lpszSessionNameA), name);
            m.Pointer(offsetof(DPMSG_SETSESSIONDESC, dpDesc) + offsetof(DPSESSIONDESC2, lpszPasswordA), password);
            Queue(std::move(m), local);
            break;
        }
        case Event::Host: {
            DPMSG_HOST h = {DPSYS_HOST};
            Queue(SystemMsg(h), local);
            break;
        }
        case Event::SessionLost: {
            DWORD type = DPSYS_SESSIONLOST;
            Queue(SystemMsg(type), local);
            break;
        }
        case Event::JoinCheck:  // only in "host checks" rooms (OpenCMR2 bridge), never made by this DLL
        case Event::MemberLeft:
            break;
        case Event::Data: {
            // The game trusts these bytes (indices, string lengths): only the
            // formats it sends itself get through (game_messages.cpp).
            if (const char *why = CheckGameMessage(e.data.data(), e.data.size(), m_session->Session().user[0])) {
                if (Log_Allow("refused", 10, 0))
                    Log_Write("DP: game message from 0x%08lX refused (type 0x%02X, %u bytes): %s", e.from,
                              e.data.empty() ? 0u : unsigned(e.data[0]), unsigned(e.data.size()), why);
                break;
            }
            Msg m;
            m.from = e.from;
            m.to = e.to ? e.to : local;
            m.guaranteed = e.guaranteed;
            m.Append(e.data.data(), e.data.size());
            m_queue.push_back(std::move(m));
            break;
        }
        }
    }

    // Player data as the game reads it: it copies 16 bytes (NetPlayerInfo) from
    // the pointer without checking the size, so it gets at least that many.
    static Bytes ForGame(const Bytes &data)
    {
        Bytes out = data;
        if (out.size() < kGamePlayerDataSize)
            out.resize(kGamePlayerDataSize, 0);
        return out;
    }

    void Queue(Msg &&m, DPID to)
    {
        m.from = DPID_SYSMSG;
        m.to = to;
        m_queue.push_back(std::move(m));
    }

    void LogSystem(const Msg &m)
    {
        DWORD type = 0;
        memcpy(&type, m.bytes.data(), 4);
        if (Config().logLevel >= 1)
            Log_Write("DP Receive: system %s (0x%04lX), %u bytes", Fmt_SysType(type), type, unsigned(m.bytes.size()));
    }

    void LogData(char direction, DPID from, DPID to, bool guaranteed, const void *data, DWORD size)
    {
        unsigned type = size ? *(const BYTE *)data : 0x100;
        char key[16];
        snprintf(key, sizeof(key), "%c:%03X", direction, type);
        bool log = Config().logLevel >= 2 || (Config().logLevel >= 1 && Log_Allow(key, 3, 1000));
        if (log)
            Log_Write("DP %s 0x%08lX -> 0x%08lX%s, %lu bytes: %s", direction == 'S' ? "Send" : "Receive", from, to,
                      guaranteed ? " guaranteed" : "", size, Fmt_Hex(data, size, 32).c_str());
    }

    CRITICAL_SECTION m_lock;
    LONG m_refs = 1;
    Mode m_mode = Mode::None;
    IDirectPlay4A_ *m_real = nullptr;
    bool m_realTried = false;
    std::unique_ptr<ClientSession> m_session;
    std::deque<Msg> m_queue;
    std::map<DPID, Bytes> m_localData;
    bool m_listRequested = false;
    DWORD m_lastListRequest = 0;
    unsigned m_lastListed = ~0u;
};

IUnknown *NetDirectPlay_Create()
{
    return new NetDirectPlay();
}
