// IDirectPlayLobby3A stand-in. CMR2 creates the lobby object when entering the
// network menu and only releases it (M0), so every method just reports
// DPERR_UNSUPPORTED. No real DirectPlay is needed for it.
#include "cmr2net.h"
#include "log.h"

namespace {

class NetLobby final : public IDirectPlayLobby3A_ {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override
    {
        if (!out)
            return E_POINTER;
        if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IDirectPlayLobby3A_) ||
            IsEqualGUID(riid, IID_Cmr2Net)) {
            *out = this;
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)InterlockedIncrement(&m_refs); }
    ULONG STDMETHODCALLTYPE Release() override
    {
        LONG n = InterlockedDecrement(&m_refs);
        if (n == 0) {
            Log_Write("LOBBY Release -> 0");
            delete this;
        }
        return (ULONG)n;
    }

#define LOBBY_UNSUPPORTED(name, params)                                                                             \
    HRESULT STDMETHODCALLTYPE name params override                                                                   \
    {                                                                                                                \
        Log_Write("LOBBY " #name " -> DPERR_UNSUPPORTED (not used by CMR2 in M0; please report)");                   \
        return DPERR_UNSUPPORTED;                                                                                    \
    }
    LOBBY_UNSUPPORTED(Connect, (DWORD, LPVOID *, IUnknown *))
    LOBBY_UNSUPPORTED(CreateAddress, (REFGUID, REFGUID, LPCVOID, DWORD, LPVOID, LPDWORD))
    LOBBY_UNSUPPORTED(EnumAddress, (LPVOID, LPCVOID, DWORD, LPVOID))
    LOBBY_UNSUPPORTED(EnumAddressTypes, (LPVOID, REFGUID, LPVOID, DWORD))
    LOBBY_UNSUPPORTED(EnumLocalApplications, (LPVOID, LPVOID, DWORD))
    LOBBY_UNSUPPORTED(GetConnectionSettings, (DWORD, LPVOID, LPDWORD))
    LOBBY_UNSUPPORTED(ReceiveLobbyMessage, (DWORD, DWORD, LPDWORD, LPVOID, LPDWORD))
    LOBBY_UNSUPPORTED(RunApplication, (DWORD, LPDWORD, LPVOID, HANDLE))
    LOBBY_UNSUPPORTED(SendLobbyMessage, (DWORD, DWORD, LPVOID, DWORD))
    LOBBY_UNSUPPORTED(SetConnectionSettings, (DWORD, DWORD, LPVOID))
    LOBBY_UNSUPPORTED(SetLobbyMessageEvent, (DWORD, DWORD, HANDLE))
    LOBBY_UNSUPPORTED(CreateCompoundAddress, (LPVOID, DWORD, LPVOID, LPDWORD))
    LOBBY_UNSUPPORTED(ConnectEx, (DWORD, REFIID, LPVOID *, IUnknown *))
    LOBBY_UNSUPPORTED(RegisterApplication, (DWORD, LPVOID))
    LOBBY_UNSUPPORTED(UnregisterApplication, (DWORD, REFGUID))
    LOBBY_UNSUPPORTED(WaitForConnectionSettings, (DWORD))
#undef LOBBY_UNSUPPORTED

private:
    LONG m_refs = 1;
};

} // namespace

IUnknown *NetLobby_Create()
{
    return new NetLobby();
}
