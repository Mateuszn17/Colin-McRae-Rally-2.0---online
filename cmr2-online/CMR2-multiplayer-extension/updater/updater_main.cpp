// cmr2online-updater.exe: prepares a Colin McRae Rally 2.0 folder for
// CMR2 Online and Windows 10/11 in one go:
//   - CMR2 Online multiplayer extension (dinput.dll, cmr2net.ini),
//   - SilentPatch by Silent (CMR2.exe, SPCMR2.dll, SPCMR2.ini),
//   - dgVoodoo 2 by Dege (DDraw.dll, D3DImm.dll, dgVoodooCpl.exe, dgVoodoo.conf).
// All files are inside this exe (resources). Originals are backed up and can be
// restored (installer.cpp).
//
// Language: Polish or English (field at the top right), default from the Windows
// display language, remembered in HKCU\Software\CMR2 Online (UpdaterLanguage).
// The chosen language also goes to cmr2net.ini for the in-game address window.
//
// Command line: --folder "<game folder>" (used when restarting as administrator).
#include "installer.h"
#include "lang.h"
#include "payload.h"

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shobjidl.h>

#include <algorithm>
#include <string>

using cmr2::Lang;
using cmr2::Tr;

namespace {

enum : int {
    IDC_FOLDER = 100,
    IDC_BROWSE,
    IDC_STATUS,
    IDC_MP,
    IDC_ADDRESS,
    IDC_SP,
    IDC_REGION,
    IDC_DGV,
    IDC_LINKS,
    IDC_LOG,
    IDC_INSTALL,
    IDC_RESTORE,
    IDC_PLAY,
    IDC_CLOSE,
    IDC_LANG,
};

const wchar_t kClass[] = L"CMR2OnlineUpdaterWindow";
const wchar_t kSettingsKey[] = L"Software\\CMR2 Online";
const wchar_t kLanguageValue[] = L"UpdaterLanguage";
#ifndef CMR2_DEFAULT_SERVER
#define CMR2_DEFAULT_SERVER L""
#endif

struct App {
    HINSTANCE inst = nullptr;
    HWND wnd = nullptr;
    HWND title = nullptr, lang = nullptr, intro = nullptr, folderLabel = nullptr, folder = nullptr, browse = nullptr,
         status = nullptr;
    HWND group = nullptr, mp = nullptr, addressLabel = nullptr, address = nullptr, sp = nullptr, regionLabel = nullptr,
         region = nullptr, dgv = nullptr, links = nullptr, log = nullptr;
    HWND install = nullptr, restore = nullptr, play = nullptr, close = nullptr;
    HFONT font = nullptr, titleFont = nullptr;
    UINT dpi = 96;
    std::wstring lastFolder;
} g;

const wchar_t *Title()
{
    return Tr(L"CMR2 Online — aktualizator gry", L"CMR2 Online — game updater");
}

int S(int v)
{
    return MulDiv(v, int(g.dpi), 96);
}

std::wstring Text(HWND w)
{
    int n = GetWindowTextLengthW(w);
    std::wstring s(size_t(n) + 1, L'\0');
    GetWindowTextW(w, &s[0], n + 1);
    s.resize(size_t(n));
    size_t a = s.find_first_not_of(L" \t\""), b = s.find_last_not_of(L" \t\"\\/");
    return a == std::wstring::npos ? std::wstring() : s.substr(a, b - a + 1);
}

void Log(const std::wstring &line)
{
    int length = GetWindowTextLengthW(g.log);
    SendMessageW(g.log, EM_SETSEL, length, length);
    SendMessageW(g.log, EM_REPLACESEL, FALSE, (LPARAM)(line + L"\r\n").c_str());
}

bool Checked(HWND w)
{
    return SendMessageW(w, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

// ---- language ----

Lang SavedLanguage()
{
    wchar_t value[16] = {};
    DWORD size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, kLanguageValue, RRF_RT_REG_SZ, nullptr, value, &size) ==
        ERROR_SUCCESS) {
        if (wcscmp(value, L"pl") == 0)
            return Lang::Polish;
        if (wcscmp(value, L"en") == 0)
            return Lang::English;
    }
    return cmr2::SystemLang();
}

void SaveLanguage(Lang lang)
{
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kSettingsKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) !=
        ERROR_SUCCESS)
        return;
    const wchar_t *code = lang == Lang::Polish ? L"pl" : L"en";
    RegSetValueExW(key, kLanguageValue, 0, REG_SZ, (const BYTE *)code, DWORD((wcslen(code) + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
}

// ---- state ----

void UpdateState()
{
    std::wstring folder = Text(g.folder);
    bool game = updater::IsGameFolder(folder);
    SetWindowTextW(g.status, updater::DescribeFolder(folder).c_str());
    bool any = Checked(g.mp) || Checked(g.sp) || Checked(g.dgv);
    EnableWindow(g.install, game && any);
    EnableWindow(g.restore, game && updater::HasBackup(folder));
    EnableWindow(g.play, game);
    EnableWindow(g.address, Checked(g.mp));
    EnableWindow(g.region, Checked(g.sp));

    if (game && folder != g.lastFolder) {
        g.lastFolder = folder;
        std::wstring region = updater::DetectRegion(folder);
        for (int i = 0; i < 4; ++i)
            if (region == updater::kRegions[i])
                SendMessageW(g.region, CB_SETCURSEL, i, 0);
        std::wstring address = updater::ReadServerAddress(folder);
        if (!address.empty())
            SetWindowTextW(g.address, address.c_str());
    }
}

bool PickFolder()
{
    IFileOpenDialog *dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
        return false;
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dialog->SetTitle(Tr(L"Wskaż folder z grą Colin McRae Rally 2.0 (ten z plikiem CMR2.exe)",
                        L"Choose the Colin McRae Rally 2.0 folder (the one with CMR2.exe)"));
    std::wstring current = Text(g.folder);
    IShellItem *start = nullptr;
    if (!current.empty() && SUCCEEDED(SHCreateItemFromParsingName(current.c_str(), nullptr, IID_PPV_ARGS(&start)))) {
        dialog->SetFolder(start);
        start->Release();
    }
    bool picked = false;
    if (SUCCEEDED(dialog->Show(g.wnd))) {
        IShellItem *item = nullptr;
        if (SUCCEEDED(dialog->GetResult(&item))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                SetWindowTextW(g.folder, path);
                CoTaskMemFree(path);
                picked = true;
            }
            item->Release();
        }
    }
    dialog->Release();
    return picked;
}

std::wstring ExePath()
{
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    return path;
}

// Program Files needs administrator rights: start again elevated with the same folder.
bool OfferElevation(const std::wstring &folder)
{
    std::wstring q = Tr(L"Do folderu\n", L"The folder\n") + folder +
                     Tr(L"\nmożna zapisywać tylko jako administrator (typowe dla „Program Files”).\n\n"
                        L"Uruchomić aktualizator ponownie jako administrator?",
                        L"\ncan only be written to as administrator (typical for “Program Files”).\n\n"
                        L"Restart the updater as administrator?");
    if (MessageBoxW(g.wnd, q.c_str(), Title(), MB_ICONQUESTION | MB_YESNO) != IDYES)
        return false;
    std::wstring exe = ExePath(), args = L"--folder \"" + folder + L"\"";
    SHELLEXECUTEINFOW sei = {sizeof(sei)};
    sei.lpVerb = L"runas";
    sei.lpFile = exe.c_str();
    sei.lpParameters = args.c_str();
    sei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei))
        return false;
    DestroyWindow(g.wnd);
    return true;
}

void ShowResult(updater::Result r, const std::wstring &folder, const std::wstring &error, const wchar_t *okText)
{
    switch (r) {
    case updater::Result::Ok:
        Log(okText);
        MessageBoxW(g.wnd, okText, Title(), MB_ICONINFORMATION);
        break;
    case updater::Result::AccessDenied:
        Log(Tr(L"BŁĄD: ", L"ERROR: ") + error);
        OfferElevation(folder);
        break;
    default:
        Log(Tr(L"BŁĄD: ", L"ERROR: ") + error);
        MessageBoxW(g.wnd, error.c_str(), Title(), MB_ICONWARNING);
        break;
    }
}

void OnInstall()
{
    std::wstring folder = Text(g.folder);
    updater::Options o;
    o.multiplayer = Checked(g.mp);
    o.silentPatch = Checked(g.sp);
    o.dgVoodoo = Checked(g.dgv);
    o.serverAddress = Text(g.address);
    int region = int(SendMessageW(g.region, CB_GETCURSEL, 0, 0));
    o.region = updater::kRegions[region >= 0 && region < 4 ? region : 1];
    o.language = cmr2::CurrentLang() == Lang::Polish ? L"pl" : L"en";
    Log(Tr(L"— Instalacja w: ", L"— Installing in: ") + folder);
    std::wstring error;
    HCURSOR old = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    updater::Result r = updater::Install(folder, o, Log, error);
    SetCursor(old);
    ShowResult(r, folder, error,
               Tr(L"Gotowe. Gra jest przygotowana.\n\nOryginalne pliki są w folderze gry, w „CMR2Online-kopia”. "
                  L"W grze wybierz: Wiele graczy → „Serwer CMR2 Online”.",
                  L"Done. The game is ready.\n\nThe original files are in the game folder, in “CMR2Online-kopia”. "
                  L"In the game choose: Multiplayer → “Serwer CMR2 Online”."));
    if (IsWindow(g.wnd))
        UpdateState();
}

void OnRestore()
{
    std::wstring folder = Text(g.folder);
    if (MessageBoxW(g.wnd,
                    Tr(L"Przywrócić oryginalne pliki gry sprzed pierwszej instalacji i usunąć pliki dodane przez "
                       L"aktualizator?",
                       L"Restore the original game files from before the first installation and remove the files "
                       L"added by the updater?"),
                    Title(), MB_ICONQUESTION | MB_YESNO) != IDYES)
        return;
    Log(Tr(L"— Przywracanie w: ", L"— Restoring in: ") + folder);
    std::wstring error;
    updater::Result r = updater::Restore(folder, Log, error);
    ShowResult(r, folder, error, Tr(L"Przywrócono oryginalne pliki gry.", L"The original game files are restored."));
    if (IsWindow(g.wnd))
        UpdateState();
}

void OnPlay()
{
    std::wstring folder = Text(g.folder);
    std::wstring exe = folder + L"\\CMR2.exe";
    SHELLEXECUTEINFOW sei = {sizeof(sei)};
    sei.lpFile = exe.c_str();
    sei.lpDirectory = folder.c_str();
    sei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei))
        MessageBoxW(g.wnd, Tr(L"Nie można uruchomić CMR2.exe.", L"Cannot start CMR2.exe."), Title(), MB_ICONWARNING);
}

// ---- window ----

HWND Child(const wchar_t *cls, const wchar_t *text, DWORD style, int id = 0, DWORD exStyle = 0)
{
    return CreateWindowExW(exStyle, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, g.wnd,
                           (HMENU)(INT_PTR)id, g.inst, nullptr);
}

void ApplyFonts()
{
    NONCLIENTMETRICSW ncm = {};
    ncm.cbSize = sizeof(ncm);
    if (!SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, g.dpi))
        SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
    HFONT font = CreateFontIndirectW(&ncm.lfMessageFont);
    LOGFONTW big = ncm.lfMessageFont;
    big.lfHeight = big.lfHeight * 3 / 2;
    big.lfWeight = FW_SEMIBOLD;
    HFONT titleFont = CreateFontIndirectW(&big);
    HWND all[] = {g.lang,      g.intro,  g.folderLabel, g.folder,  g.browse,  g.status, g.group,
                  g.mp,        g.addressLabel, g.address, g.sp,     g.regionLabel, g.region, g.dgv,
                  g.links,     g.log,    g.install,     g.restore, g.play,    g.close};
    for (HWND w : all)
        SendMessageW(w, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageW(g.title, WM_SETFONT, (WPARAM)titleFont, TRUE);
    if (g.font)
        DeleteObject(g.font);
    if (g.titleFont)
        DeleteObject(g.titleFont);
    g.font = font;
    g.titleFont = titleFont;
}

// Texts of the controls (called again when the language changes).
void ApplyTexts()
{
    SetWindowTextW(g.wnd, Title());
    SetWindowTextW(g.title, Title());
    SetWindowTextW(g.intro,
                   Tr(L"Przygotowuje Colin McRae Rally 2.0 do gry przez internet na serwerach CMR2 Online "
                      L"i do działania na Windows 10/11. Podmieniane pliki trafiają najpierw do kopii zapasowej.",
                      L"Prepares Colin McRae Rally 2.0 for online play on CMR2 Online servers and for "
                      L"Windows 10/11. Replaced files are backed up first."));
    SetWindowTextW(g.folderLabel, Tr(L"Folder gry:", L"Game folder:"));
    SetWindowTextW(g.browse, Tr(L"Wybierz…", L"Browse…"));
    SetWindowTextW(g.group, Tr(L"Co zainstalować", L"What to install"));
    SetWindowTextW(g.mp, Tr(L"Rozszerzenie multiplayer CMR2 Online — gra przez serwery CMR2 Online",
                            L"CMR2 Online multiplayer extension — play on CMR2 Online servers"));
    SetWindowTextW(g.addressLabel, Tr(L"Adres serwera (opcjonalnie):", L"Server address (optional):"));
    SetWindowTextW(g.sp, Tr(L"SilentPatch (autor: Silent) — Windows 10/11, obraz panoramiczny, okno bez ramki, "
                            L"gra bez płyty",
                            L"SilentPatch (by Silent) — Windows 10/11, widescreen, borderless window, no CD needed"));
    SetWindowTextW(g.regionLabel, Tr(L"Region (wersja gry):", L"Region (game version):"));
    SetWindowTextW(g.dgv, Tr(L"dgVoodoo 2 (autor: Dege) — grafika przez DirectX 11, ustawienia autora projektu",
                             L"dgVoodoo 2 (by Dege) — graphics through DirectX 11, the project author's settings"));
    SetWindowTextW(g.links, Tr(L"Aktualne wersje autorów: "
                               L"<a href=\"https://github.com/CookiePLMonster/SilentPatchCMR2\">SilentPatch CMR2</a>,  "
                               L"<a href=\"http://dege.freeweb.hu/\">dgVoodoo 2</a>",
                               L"Authors' current versions: "
                               L"<a href=\"https://github.com/CookiePLMonster/SilentPatchCMR2\">SilentPatch CMR2</a>,  "
                               L"<a href=\"http://dege.freeweb.hu/\">dgVoodoo 2</a>"));
    SetWindowTextW(g.install, Tr(L"Zainstaluj / aktualizuj", L"Install / update"));
    SetWindowTextW(g.restore, Tr(L"Przywróć oryginalne pliki", L"Restore original files"));
    SetWindowTextW(g.play, Tr(L"Uruchom grę", L"Start the game"));
    SetWindowTextW(g.close, Tr(L"Zamknij", L"Close"));
    if (g.folder)
        SetWindowTextW(g.status, updater::DescribeFolder(Text(g.folder)).c_str());
}

void Layout()
{
    RECT rc;
    GetClientRect(g.wnd, &rc);
    int W = rc.right, H = rc.bottom, m = S(14), row = S(25);
    int y = m;
    int langW = S(110);
    MoveWindow(g.title, m, y, W - 2 * m - langW - S(10), S(30), TRUE);
    MoveWindow(g.lang, W - m - langW, y + S(3), langW, S(200), TRUE);
    y += S(34);
    MoveWindow(g.intro, m, y, W - 2 * m, S(36), TRUE);
    y += S(42);
    MoveWindow(g.folderLabel, m, y + S(4), S(80), S(20), TRUE);
    MoveWindow(g.folder, m + S(84), y, W - 2 * m - S(84) - S(108), row, TRUE);
    MoveWindow(g.browse, W - m - S(100), y, S(100), row, TRUE);
    y += row + S(6);
    MoveWindow(g.status, m, y, W - 2 * m, S(36), TRUE);
    y += S(42);

    int gx = m, gw = W - 2 * m, in = S(14);
    int gy = y;
    y += S(24);
    MoveWindow(g.mp, gx + in, y, gw - 2 * in, S(22), TRUE);
    y += S(26);
    MoveWindow(g.addressLabel, gx + in + S(20), y + S(4), S(170), S(20), TRUE);
    MoveWindow(g.address, gx + in + S(194), y, S(230), row, TRUE);
    y += row + S(8);
    MoveWindow(g.sp, gx + in, y, gw - 2 * in, S(22), TRUE);
    y += S(26);
    MoveWindow(g.regionLabel, gx + in + S(20), y + S(4), S(170), S(20), TRUE);
    MoveWindow(g.region, gx + in + S(194), y, S(130), S(200), TRUE);
    y += row + S(8);
    MoveWindow(g.dgv, gx + in, y, gw - 2 * in, S(22), TRUE);
    y += S(28);
    MoveWindow(g.links, gx + in, y, gw - 2 * in, S(20), TRUE);
    y += S(28);
    MoveWindow(g.group, gx, gy, gw, y - gy, TRUE);
    y += S(10);

    int buttonsY = H - m - row;
    MoveWindow(g.log, m, y, W - 2 * m, std::max<int>(S(40), buttonsY - S(10) - y), TRUE);
    int bw = S(150), x = m;
    MoveWindow(g.install, x, buttonsY, bw, row, TRUE);
    x += bw + S(8);
    MoveWindow(g.restore, x, buttonsY, S(180), row, TRUE);
    x += S(188);
    MoveWindow(g.play, x, buttonsY, S(120), row, TRUE);
    MoveWindow(g.close, W - m - S(100), buttonsY, S(100), row, TRUE);
}

void CreateControls()
{
    g.title = Child(L"STATIC", L"", SS_LEFT);
    g.lang = Child(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, IDC_LANG);
    SendMessageW(g.lang, CB_ADDSTRING, 0, (LPARAM)L"Polski");
    SendMessageW(g.lang, CB_ADDSTRING, 0, (LPARAM)L"English");
    SendMessageW(g.lang, CB_SETCURSEL, cmr2::CurrentLang() == Lang::Polish ? 0 : 1, 0);
    g.intro = Child(L"STATIC", L"", SS_LEFT);
    g.folderLabel = Child(L"STATIC", L"", SS_LEFT);
    g.folder = Child(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, IDC_FOLDER, WS_EX_CLIENTEDGE);
    g.browse = Child(L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, IDC_BROWSE);
    g.status = Child(L"STATIC", L"", SS_LEFT | SS_NOPREFIX, IDC_STATUS);
    g.group = Child(L"BUTTON", L"", BS_GROUPBOX);
    g.mp = Child(L"BUTTON", L"", BS_AUTOCHECKBOX | WS_TABSTOP, IDC_MP);
    g.addressLabel = Child(L"STATIC", L"", SS_LEFT);
    g.address = Child(L"EDIT", CMR2_DEFAULT_SERVER, ES_AUTOHSCROLL | WS_TABSTOP, IDC_ADDRESS, WS_EX_CLIENTEDGE);
    g.sp = Child(L"BUTTON", L"", BS_AUTOCHECKBOX | WS_TABSTOP, IDC_SP);
    g.regionLabel = Child(L"STATIC", L"", SS_LEFT);
    g.region = Child(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, IDC_REGION);
    for (const wchar_t *r : updater::kRegions)
        SendMessageW(g.region, CB_ADDSTRING, 0, (LPARAM)r);
    SendMessageW(g.region, CB_SETCURSEL, 1, 0);
    g.dgv = Child(L"BUTTON", L"", BS_AUTOCHECKBOX | WS_TABSTOP, IDC_DGV);
    g.links = Child(WC_LINK, L"", WS_TABSTOP, IDC_LINKS);
    g.log = Child(L"EDIT", L"", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL, IDC_LOG, WS_EX_CLIENTEDGE);
    g.install = Child(L"BUTTON", L"", BS_DEFPUSHBUTTON | WS_TABSTOP, IDC_INSTALL);
    g.restore = Child(L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, IDC_RESTORE);
    g.play = Child(L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, IDC_PLAY);
    g.close = Child(L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, IDC_CLOSE);
    for (HWND c : {g.mp, g.sp, g.dgv})
        SendMessageW(c, BM_SETCHECK, BST_CHECKED, 0);
    ApplyFonts();
    ApplyTexts();
}

void LogHints()
{
    Log(Tr(L"Wskaż folder gry, zaznacz, co zainstalować, i kliknij „Zainstaluj / aktualizuj”.",
           L"Choose the game folder, tick what to install and click “Install / update”."));
    Log(Tr(L"Gra nie może być wtedy uruchomiona. Zmieniane pliki trafią najpierw do „CMR2Online-kopia”.",
           L"The game must not be running. Changed files are first copied to “CMR2Online-kopia”."));
}

void OnLanguage()
{
    Lang lang = SendMessageW(g.lang, CB_GETCURSEL, 0, 0) == 0 ? Lang::Polish : Lang::English;
    if (lang == cmr2::CurrentLang())
        return;
    cmr2::SetLang(lang);
    SaveLanguage(lang);
    ApplyTexts();
    SetWindowTextW(g.log, L"");
    LogHints();
    Layout();
}

LRESULT CALLBACK WndProc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE:
        g.wnd = wnd;
        g.dpi = GetDpiForWindow(wnd);
        CreateControls();
        return 0;
    case WM_SIZE:
        Layout();
        return 0;
    case WM_GETMINMAXINFO: {
        auto mm = reinterpret_cast<MINMAXINFO *>(lp);
        mm->ptMinTrackSize.x = S(720);
        mm->ptMinTrackSize.y = S(560);
        return 0;
    }
    case WM_DPICHANGED: {
        g.dpi = HIWORD(wp);
        ApplyFonts();
        auto r = reinterpret_cast<RECT *>(lp);
        SetWindowPos(wnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_CTLCOLORSTATIC:
        if ((HWND)lp == g.log) {
            SetBkColor((HDC)wp, GetSysColor(COLOR_WINDOW));
            return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
        }
        break;
    case WM_NOTIFY: {
        auto hdr = reinterpret_cast<NMHDR *>(lp);
        if (hdr->idFrom == IDC_LINKS && (hdr->code == NM_CLICK || hdr->code == NM_RETURN)) {
            auto link = reinterpret_cast<NMLINK *>(lp);
            ShellExecuteW(wnd, L"open", link->item.szUrl, nullptr, nullptr, SW_SHOWNORMAL);
            return 0;
        }
        break;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_FOLDER:
            if (HIWORD(wp) == EN_CHANGE)
                UpdateState();
            return 0;
        case IDC_BROWSE:
            if (PickFolder())
                UpdateState();
            return 0;
        case IDC_MP:
        case IDC_SP:
        case IDC_DGV:
            UpdateState();
            return 0;
        case IDC_LANG:
            if (HIWORD(wp) == CBN_SELCHANGE)
                OnLanguage();
            return 0;
        case IDOK:
        case IDC_INSTALL:
            if (IsWindowEnabled(g.install))
                OnInstall();
            return 0;
        case IDC_RESTORE:
            OnRestore();
            return 0;
        case IDC_PLAY:
            OnPlay();
            return 0;
        case IDCANCEL:
        case IDC_CLOSE:
            DestroyWindow(wnd);
            return 0;
        }
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

std::wstring InitialFolder()
{
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring folder;
    for (int i = 1; argv && i + 1 < argc; ++i)
        if (wcscmp(argv[i], L"--folder") == 0)
            folder = argv[i + 1];
    LocalFree(argv);
    if (!folder.empty())
        return folder;
    // Next to the game (the updater copied into the game folder)?
    std::wstring exe = ExePath();
    std::wstring dir = exe.substr(0, exe.find_last_of(L"\\/"));
    if (updater::IsGameFolder(dir))
        return dir;
    return updater::RegistryGameFolder();
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int show)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX icc = {sizeof(icc), ICC_STANDARD_CLASSES | ICC_LINK_CLASS};
    InitCommonControlsEx(&icc);
    g.inst = inst;
    cmr2::SetLang(SavedLanguage());

    WNDCLASSEXW wc = {sizeof(wc)};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    LoadIconMetric(inst, MAKEINTRESOURCEW(IDI_UPDATER), LIM_LARGE, &wc.hIcon);
    LoadIconMetric(inst, MAKEINTRESOURCEW(IDI_UPDATER), LIM_SMALL, &wc.hIconSm);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    wc.lpszClassName = kClass;
    RegisterClassExW(&wc);

    HWND wnd = CreateWindowExW(0, kClass, Title(), WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 10, 10, nullptr,
                               nullptr, inst, nullptr);
    if (!wnd)
        return 1;
    SetWindowPos(wnd, nullptr, 0, 0, S(760), S(640), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowTextW(g.folder, InitialFolder().c_str());
    UpdateState();
    LogHints();
    ShowWindow(wnd, show);
    SetFocus(g.install);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (IsDialogMessageW(wnd, &msg))
            continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    CoUninitialize();
    return 0;
}
