// Logging wrapper around the real IDirectPlayLobby3A. The game creates the
// lobby object when entering the network menu; which methods it calls (if any)
// is what M0 has to find out.
#include "probe.h"
#include "log.h"

namespace {

#define LOGCALL(...) Log_Write("LOBBY " __VA_ARGS__)

class ProbeLobby final : public IDirectPlayLobby3A_ {
public:
    explicit ProbeLobby(IDirectPlayLobby3A_ *real) : m_real(real) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override
    {
        if (!out)
            return E_POINTER;
        if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IDirectPlayLobby3A_) ||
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
            m_real->Release();
            delete this;
        }
        return n;
    }

    HRESULT STDMETHODCALLTYPE Connect(DWORD flags, LPVOID *directPlay, IUnknown *outer) override
    {
        HRESULT hr = m_real->Connect(flags, directPlay, outer);
        LOGCALL("Connect(0x%lX) -> %s; WARNING: the returned DirectPlay object is NOT logged", flags, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE CreateAddress(REFGUID sp, REFGUID dataType, LPCVOID data, DWORD dataSize, LPVOID address,
                                            LPDWORD addressSize) override
    {
        HRESULT hr = m_real->CreateAddress(sp, dataType, data, dataSize, address, addressSize);
        LOGCALL("CreateAddress(sp=%s, type=%s, data(%lu)=%s) -> %s size=%lu", Fmt_Guid(&sp).c_str(),
                Fmt_Guid(&dataType).c_str(), dataSize, Fmt_Hex(data, dataSize, 64).c_str(), Fmt_Hr(hr).c_str(),
                addressSize ? *addressSize : 0);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE EnumAddress(LPVOID cb, LPCVOID address, DWORD size, LPVOID ctx) override
    {
        LOGCALL("EnumAddress(%lu bytes: %s)", size, Fmt_Hex(address, size, 128).c_str());
        HRESULT hr = m_real->EnumAddress(cb, address, size, ctx);
        LOGCALL("EnumAddress -> %s", Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE EnumAddressTypes(LPVOID cb, REFGUID sp, LPVOID ctx, DWORD flags) override
    {
        HRESULT hr = m_real->EnumAddressTypes(cb, sp, ctx, flags);
        LOGCALL("EnumAddressTypes(sp=%s, flags=0x%lX) -> %s", Fmt_Guid(&sp).c_str(), flags, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE EnumLocalApplications(LPVOID cb, LPVOID ctx, DWORD flags) override
    {
        HRESULT hr = m_real->EnumLocalApplications(cb, ctx, flags);
        LOGCALL("EnumLocalApplications(0x%lX) -> %s", flags, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetConnectionSettings(DWORD appId, LPVOID data, LPDWORD size) override
    {
        HRESULT hr = m_real->GetConnectionSettings(appId, data, size);
        LOGCALL("GetConnectionSettings(app=%lu) -> %s size=%lu", appId, Fmt_Hr(hr).c_str(), size ? *size : 0);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE ReceiveLobbyMessage(DWORD flags, DWORD appId, LPDWORD messageFlags, LPVOID data,
                                                  LPDWORD size) override
    {
        HRESULT hr = m_real->ReceiveLobbyMessage(flags, appId, messageFlags, data, size);
        if (Log_Allow("ReceiveLobbyMessage", 20, 1000))
            LOGCALL("ReceiveLobbyMessage(0x%lX, app=%lu) -> %s", flags, appId, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE RunApplication(DWORD flags, LPDWORD appId, LPVOID connection, HANDLE event) override
    {
        HRESULT hr = m_real->RunApplication(flags, appId, connection, event);
        LOGCALL("RunApplication(0x%lX) -> %s", flags, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE SendLobbyMessage(DWORD flags, DWORD appId, LPVOID data, DWORD size) override
    {
        HRESULT hr = m_real->SendLobbyMessage(flags, appId, data, size);
        LOGCALL("SendLobbyMessage(0x%lX, app=%lu, %lu bytes) -> %s", flags, appId, size, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE SetConnectionSettings(DWORD flags, DWORD appId, LPVOID connection) override
    {
        HRESULT hr = m_real->SetConnectionSettings(flags, appId, connection);
        LOGCALL("SetConnectionSettings(0x%lX, app=%lu) -> %s", flags, appId, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE SetLobbyMessageEvent(DWORD flags, DWORD appId, HANDLE event) override
    {
        HRESULT hr = m_real->SetLobbyMessageEvent(flags, appId, event);
        LOGCALL("SetLobbyMessageEvent(0x%lX, app=%lu, %p) -> %s", flags, appId, event, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE CreateCompoundAddress(LPVOID elements, DWORD count, LPVOID address, LPDWORD size) override
    {
        HRESULT hr = m_real->CreateCompoundAddress(elements, count, address, size);
        LOGCALL("CreateCompoundAddress(%lu elements) -> %s size=%lu", count, Fmt_Hr(hr).c_str(), size ? *size : 0);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE ConnectEx(DWORD flags, REFIID riid, LPVOID *directPlay, IUnknown *outer) override
    {
        HRESULT hr = m_real->ConnectEx(flags, riid, directPlay, outer);
        LOGCALL("ConnectEx(0x%lX, %s) -> %s; WARNING: the returned DirectPlay object is NOT logged", flags,
                Fmt_Guid(&riid).c_str(), Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE RegisterApplication(DWORD flags, LPVOID desc) override
    {
        HRESULT hr = m_real->RegisterApplication(flags, desc);
        LOGCALL("RegisterApplication(0x%lX) -> %s", flags, Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE UnregisterApplication(DWORD flags, REFGUID application) override
    {
        HRESULT hr = m_real->UnregisterApplication(flags, application);
        LOGCALL("UnregisterApplication(0x%lX, %s) -> %s", flags, Fmt_Guid(&application).c_str(), Fmt_Hr(hr).c_str());
        return hr;
    }
    HRESULT STDMETHODCALLTYPE WaitForConnectionSettings(DWORD flags) override
    {
        HRESULT hr = m_real->WaitForConnectionSettings(flags);
        LOGCALL("WaitForConnectionSettings(0x%lX) -> %s", flags, Fmt_Hr(hr).c_str());
        return hr;
    }

private:
    IDirectPlayLobby3A_ *m_real;
    volatile LONG m_ref = 1;
};

} // namespace

IUnknown *Probe_WrapLobby(IDirectPlayLobby3A_ *real)
{
    return new ProbeLobby(real);
}
