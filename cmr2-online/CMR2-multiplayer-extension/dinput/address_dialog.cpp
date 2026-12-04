// "Server address" window shown when the player picks "Serwer CMR2 Online",
// like the IP address window of DirectPlay's own TCP/IP connection.
// Built from an in-memory dialog template (no resource file).
#include "address_dialog.h"
#include "lang.h"

#include <string>
#include <vector>

namespace {

const int kIdText = 100;
const int kIdEdit = 101;

struct State {
    std::wstring title;
    std::wstring prompt;
    std::wstring value;
};

class Template {
public:
    void Word(WORD w) { m_words.push_back(w); }
    void Dword(DWORD d)
    {
        Word(LOWORD(d));
        Word(HIWORD(d));
    }
    void Text(const std::wstring &s)
    {
        for (wchar_t c : s)
            Word(WORD(c));
        Word(0);
    }
    void Align() // dialog items start on DWORD boundaries
    {
        if (m_words.size() % 2)
            Word(0);
    }
    void Item(DWORD style, short x, short y, short cx, short cy, WORD id, WORD classAtom, const std::wstring &text)
    {
        Align();
        Dword(style | WS_CHILD | WS_VISIBLE);
        Dword(0);
        Word(WORD(x));
        Word(WORD(y));
        Word(WORD(cx));
        Word(WORD(cy));
        Word(id);
        Word(0xFFFF);
        Word(classAtom);
        Text(text);
        Word(0); // no creation data
    }
    const DLGTEMPLATE *Get() const { return reinterpret_cast<const DLGTEMPLATE *>(m_words.data()); }

private:
    std::vector<WORD> m_words;
};

INT_PTR CALLBACK DialogProc(HWND dlg, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg) {
    case WM_INITDIALOG: {
        auto state = reinterpret_cast<State *>(lparam);
        SetWindowLongPtrW(dlg, DWLP_USER, (LONG_PTR)state);
        SetWindowTextW(dlg, state->title.c_str());
        SetDlgItemTextW(dlg, kIdText, state->prompt.c_str());
        SetDlgItemTextW(dlg, kIdEdit, state->value.c_str());
        SendDlgItemMessageW(dlg, kIdEdit, EM_LIMITTEXT, 255, 0);
        // Centre on the screen and keep above the (borderless, topmost) game window.
        RECT r;
        GetWindowRect(dlg, &r);
        int w = r.right - r.left, h = r.bottom - r.top;
        SetWindowPos(dlg, HWND_TOPMOST, (GetSystemMetrics(SM_CXSCREEN) - w) / 2,
                     (GetSystemMetrics(SM_CYSCREEN) - h) / 2, 0, 0, SWP_NOSIZE);
        SetForegroundWindow(dlg);
        HWND edit = GetDlgItem(dlg, kIdEdit);
        SetFocus(edit);
        SendMessageW(edit, EM_SETSEL, 0, -1);
        return FALSE; // focus set by hand
    }
    case WM_COMMAND:
        if (LOWORD(wparam) == IDOK) {
            auto state = reinterpret_cast<State *>(GetWindowLongPtrW(dlg, DWLP_USER));
            wchar_t buffer[256] = {};
            GetDlgItemTextW(dlg, kIdEdit, buffer, 256);
            state->value = buffer;
            EndDialog(dlg, IDOK);
            return TRUE;
        }
        if (LOWORD(wparam) == IDCANCEL) {
            EndDialog(dlg, IDCANCEL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

std::wstring Widen(const std::string &s, UINT codePage = CP_ACP)
{
    if (s.empty())
        return {};
    int n = MultiByteToWideChar(codePage, 0, s.c_str(), -1, nullptr, 0);
    if (n <= 0)
        return {};
    std::wstring out(n, L'\0');
    MultiByteToWideChar(codePage, 0, s.c_str(), -1, &out[0], n);
    out.resize(n - 1);
    return out;
}

std::string Narrow(const std::wstring &s)
{
    if (s.empty())
        return {};
    int n = WideCharToMultiByte(CP_ACP, 0, s.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string out(n, '\0');
    WideCharToMultiByte(CP_ACP, 0, s.c_str(), -1, &out[0], n, nullptr, nullptr);
    out.resize(n - 1);
    return out;
}

struct FindWindowState {
    DWORD pid;
    HWND found;
};

BOOL CALLBACK FindGameWindow(HWND hwnd, LPARAM lparam)
{
    auto state = reinterpret_cast<FindWindowState *>(lparam);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == state->pid && IsWindowVisible(hwnd) && !GetWindow(hwnd, GW_OWNER)) {
        state->found = hwnd;
        return FALSE;
    }
    return TRUE;
}

// The mouse pointer is hidden by the game; show it while a window is up.
class CursorShown {
public:
    CursorShown()
    {
        while (ShowCursor(TRUE) < 0)
            ++m_count;
        ++m_count;
    }
    ~CursorShown()
    {
        for (int i = 0; i < m_count; ++i)
            ShowCursor(FALSE);
    }

private:
    int m_count = 0;
};

} // namespace

HWND GameWindow()
{
    FindWindowState state = {GetCurrentProcessId(), nullptr};
    EnumWindows(FindGameWindow, (LPARAM)&state);
    return state.found;
}

bool AskServerAddress(HMODULE module, std::string &address)
{
    State state;
    state.title = L"CMR2 Online";
    state.prompt = cmr2::Tr(L"Adres serwera CMR2 Online (IP lub nazwa, opcjonalnie z portem, np. 192.168.1.10 "
                            L"albo serwer.example.com:28700):",
                            L"CMR2 Online server address (IP or name, optionally with a port, e.g. 192.168.1.10 "
                            L"or server.example.com:28700):");
    state.value = Widen(address);

    Template t;
    t.Dword(DS_MODALFRAME | DS_SETFONT | DS_CENTER | WS_POPUP | WS_CAPTION | WS_SYSMENU);
    t.Dword(WS_EX_TOPMOST);
    t.Word(4); // items
    t.Word(0);
    t.Word(0);
    t.Word(260); // dialog units
    t.Word(78);
    t.Word(0);         // no menu
    t.Word(0);         // default class
    t.Text(L"CMR2 Online");
    t.Word(9);
    t.Text(L"Segoe UI");
    t.Item(SS_LEFT, 8, 8, 244, 20, kIdText, 0x0082, L"");
    t.Item(ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 8, 32, 244, 13, kIdEdit, 0x0081, L"");
    t.Item(BS_DEFPUSHBUTTON | WS_TABSTOP, 142, 56, 52, 15, IDOK, 0x0080, cmr2::Tr(L"Połącz", L"Connect"));
    t.Item(BS_PUSHBUTTON | WS_TABSTOP, 200, 56, 52, 15, IDCANCEL, 0x0080, cmr2::Tr(L"Anuluj", L"Cancel"));

    CursorShown cursor;
    INT_PTR r = DialogBoxIndirectParamW(module, t.Get(), GameWindow(), DialogProc, (LPARAM)&state);
    if (r != IDOK)
        return false;
    address = Narrow(state.value);
    return true;
}

void ShowConnectError(const std::string &address, const std::string &reason)
{
    std::wstring text = cmr2::Tr(L"Nie udało się połączyć z serwerem ", L"Could not connect to the server ") +
                        Widen(address) + L".\n\n" + Widen(reason, CP_UTF8);
    CursorShown cursor;
    MessageBoxW(GameWindow(), text.c_str(), L"CMR2 Online", MB_OK | MB_ICONWARNING | MB_TOPMOST | MB_SETFOREGROUND);
}
