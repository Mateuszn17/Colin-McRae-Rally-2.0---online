// cmr2-server.exe: the CMR2 Online server with a small window.
//
// The server runs in its own thread (ServerRunner); the window shows a copy of
// its state once a second: the server's addresses and protection counters, the
// network load (a small table), rooms with their players and the waiting room,
// and the clients (id, nickname, ping, traffic). Texts that change are drawn by
// the window itself into a bitmap and replaced in one go (no erase-then-draw
// flicker of plain STATIC controls). Closing the window hides it to the
// notification area; the server keeps running until "Exit server" in the tray menu.
//
// Window language: Polish or English (field at the top right), default from the
// Windows display language, remembered in cmr2-server.ini ([ui] language=).
//
// Command line: --tray (start hidden, used by "start with Windows").
#include "enet_link.h"
#include "lang.h"
#include "server_runner.h"
#include "server_settings.h"

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

using namespace cmr2;

namespace {

enum : UINT { WM_TRAY = WM_APP + 1, WM_SHOWME = WM_APP + 2 };
enum : int {
    IDC_PORT = 100,
    IDC_START,
    IDC_TREE,
    IDC_LIST,
    IDC_LOG,
    IDC_LANG,
    IDC_LOAD,
    IDC_LABEL = 150, // owner-drawn texts: IDC_LABEL + Label
    IDM_SHOW = 200,
    IDM_AUTOSTART,
    IDM_FOLDER,
    IDM_SETTINGS,
    IDM_EXIT,
};
const UINT_PTR kTimer = 1;
const int kAppIcon = 1; // resource id (cmr2-server.rc)
const wchar_t kClass[] = L"CMR2OnlineServerWindow";
const wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t kRunValue[] = L"CMR2 Online Server";
const int kColumns = 10;

// Owner-drawn texts (see DrawLabel).
enum Label { kState, kInfo, kTreeLabel, kListLabel, kLogLabel, kLabels };

using Clock = std::chrono::steady_clock;

struct App {
    HINSTANCE inst = nullptr;
    HWND wnd = nullptr;
    HWND portLabel = nullptr, port = nullptr, start = nullptr, lang = nullptr;
    HWND tree = nullptr, list = nullptr, load = nullptr, log = nullptr;
    HWND label[kLabels] = {};
    std::wstring labelText[kLabels];
    HFONT font = nullptr, bold = nullptr;
    UINT dpi = 96;
    HICON bigIcon = nullptr, smallIcon = nullptr;
    NOTIFYICONDATAW tray = {};
    bool trayAdded = false;
    bool hintShown = false;
    UINT taskbarCreated = 0;

    std::string dir;
    ServerSettings settings;
    ServerRunner runner;
    bool running = false;
    Clock::time_point startedAt;
    std::vector<std::string> addresses;

    std::mutex logMutex;
    std::deque<std::string> pendingLog;
    LogFile *logFile = nullptr;

    ServerState last;
    bool haveLast = false;
    Clock::time_point lastAt;
    double inRate = 0, outRate = 0, inPackets = 0, outPackets = 0;
    std::wstring treeSignature;
    size_t listRows = 0;
} g;

const wchar_t *Title()
{
    return Tr(L"CMR2 Online — serwer", L"CMR2 Online — server");
}

// ---- text helpers ----

std::wstring Widen(const std::string &s, UINT codePage)
{
    if (s.empty())
        return std::wstring();
    int n = MultiByteToWideChar(codePage, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(codePage, 0, s.data(), int(s.size()), &w[0], n);
    return w;
}

// Names typed in the game: ANSI text of the Polish edition (code page 1250).
std::wstring FromGame(const std::string &s)
{
    return Widen(s, 1250);
}

std::wstring Num(double v, int decimals)
{
    wchar_t b[64];
    swprintf(b, 64, L"%.*f", decimals, v);
    if (CurrentLang() == Lang::Polish)
        for (wchar_t *p = b; *p; ++p)
            if (*p == L'.')
                *p = L',';
    return b;
}

std::wstring Size(double bytes)
{
    if (bytes < 1024)
        return Num(bytes, 0) + L" B";
    if (bytes < 1024.0 * 1024)
        return Num(bytes / 1024, 1) + L" kB";
    if (bytes < 1024.0 * 1024 * 1024)
        return Num(bytes / 1024 / 1024, 1) + L" MB";
    return Num(bytes / 1024 / 1024 / 1024, 2) + L" GB";
}

std::wstring Duration(uint64_t s)
{
    wchar_t b[64];
    if (s < 60)
        swprintf(b, 64, L"%llu s", (unsigned long long)s);
    else if (s < 3600)
        swprintf(b, 64, L"%llu min %02llu s", (unsigned long long)(s / 60), (unsigned long long)(s % 60));
    else
        swprintf(b, 64, L"%llu h %02llu min", (unsigned long long)(s / 3600), (unsigned long long)(s / 60 % 60));
    return b;
}

std::wstring Quote(const std::wstring &s)
{
    return CurrentLang() == Lang::Polish ? L"„" + s + L"”" : L"“" + s + L"”";
}

std::wstring PortSuffix()
{
    return g.settings.port == kDefaultServerPort ? std::wstring() : L":" + std::to_wstring(g.settings.port);
}

int S(int v)
{
    return MulDiv(v, int(g.dpi), 96);
}

// ---- log: file + window ----

void AddLog(const std::string &text)
{
    std::string line = NowText() + "  " + text;
    std::lock_guard<std::mutex> lock(g.logMutex);
    if (g.logFile)
        g.logFile->Write(line);
    g.pendingLog.push_back(line);
}

void DrainLog()
{
    std::deque<std::string> lines;
    {
        std::lock_guard<std::mutex> lock(g.logMutex);
        lines.swap(g.pendingLog);
    }
    if (lines.empty() || !g.log)
        return;
    std::wstring text;
    for (const std::string &line : lines)
        text += FromGame(line) + L"\r\n";
    int length = GetWindowTextLengthW(g.log);
    if (length > 200000) { // keep the window light: drop the older half
        SendMessageW(g.log, EM_SETSEL, 0, length / 2);
        SendMessageW(g.log, EM_REPLACESEL, FALSE, (LPARAM)L"");
        length = GetWindowTextLengthW(g.log);
    }
    SendMessageW(g.log, EM_SETSEL, length, length);
    SendMessageW(g.log, EM_REPLACESEL, FALSE, (LPARAM)text.c_str());
}

// ---- autostart (HKCU Run) ----

std::wstring ExePathW()
{
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    return path;
}

bool AutostartEnabled()
{
    wchar_t value[1024] = {};
    DWORD size = sizeof(value);
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, RRF_RT_REG_SZ, nullptr, value, &size) == ERROR_SUCCESS;
}

void SetAutostart(bool on)
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS)
        return;
    if (on) {
        std::wstring command = L"\"" + ExePathW() + L"\" --tray";
        RegSetValueExW(key, kRunValue, 0, REG_SZ, (const BYTE *)command.c_str(),
                       DWORD((command.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(key, kRunValue);
    }
    RegCloseKey(key);
}

// ---- tray ----

void UpdateTrayTip(const ServerState *state)
{
    if (!g.trayAdded)
        return;
    std::wstring tip = Title();
    if (!g.running)
        tip += Tr(L"\nzatrzymany", L"\nstopped");
    else if (state)
        tip += Tr(L"\nKlienci: ", L"\nClients: ") + std::to_wstring(state->clients.size()) +
               Tr(L", pokoje: ", L", rooms: ") + std::to_wstring(state->rooms.size());
    wcsncpy_s(g.tray.szTip, tip.c_str(), _TRUNCATE);
    g.tray.uFlags = NIF_TIP;
    Shell_NotifyIconW(NIM_MODIFY, &g.tray);
}

void AddTray()
{
    g.tray = {};
    g.tray.cbSize = sizeof(g.tray);
    g.tray.hWnd = g.wnd;
    g.tray.uID = 1;
    g.tray.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g.tray.uCallbackMessage = WM_TRAY;
    g.tray.hIcon = g.smallIcon;
    wcsncpy_s(g.tray.szTip, Title(), _TRUNCATE);
    g.trayAdded = Shell_NotifyIconW(NIM_ADD, &g.tray) != FALSE;
}

void ShowBalloon(const wchar_t *title, const wchar_t *text)
{
    if (!g.trayAdded)
        return;
    g.tray.uFlags = NIF_INFO;
    g.tray.dwInfoFlags = NIIF_INFO;
    wcsncpy_s(g.tray.szInfoTitle, title, _TRUNCATE);
    wcsncpy_s(g.tray.szInfo, text, _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &g.tray);
}

void ShowMain()
{
    ShowWindow(g.wnd, IsIconic(g.wnd) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(g.wnd);
}

void TrayMenu()
{
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, IDM_SHOW, Tr(L"Pokaż okno", L"Show window"));
    AppendMenuW(menu, MF_STRING | (AutostartEnabled() ? MF_CHECKED : 0), IDM_AUTOSTART,
                Tr(L"Uruchamiaj razem z Windows", L"Start with Windows"));
    AppendMenuW(menu, MF_STRING, IDM_SETTINGS, Tr(L"Ustawienia (cmr2-server.ini)", L"Settings (cmr2-server.ini)"));
    AppendMenuW(menu, MF_STRING, IDM_FOLDER, Tr(L"Otwórz folder serwera (log)", L"Open server folder (log)"));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_EXIT, Tr(L"Zakończ serwer", L"Exit server"));
    SetMenuDefaultItem(menu, IDM_SHOW, FALSE);
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(g.wnd); // so the menu closes when clicking elsewhere
    TrackPopupMenu(menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, g.wnd, nullptr);
    PostMessageW(g.wnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

// ---- server start / stop ----

// A text of the window: redrawn only when it changes, without erasing first.
void SetLabel(Label which, const std::wstring &text)
{
    if (g.labelText[which] == text)
        return;
    g.labelText[which] = text;
    if (g.label[which]) // (a null window would mean: every window)
        InvalidateRect(g.label[which], nullptr, FALSE);
}

void UpdateControls()
{
    SetWindowTextW(g.start, g.running ? Tr(L"Zatrzymaj serwer", L"Stop server") : Tr(L"Uruchom serwer", L"Start server"));
    SendMessageW(g.port, EM_SETREADONLY, g.running, 0);
    if (!g.running)
        SetLabel(kState, Tr(L"Serwer zatrzymany. Wpisz port i kliknij „Uruchom serwer”.",
                            L"Server stopped. Enter a port and click “Start server”."));
}

bool StartServer()
{
    g.settings = LoadServerSettings(g.dir + "cmr2-server.ini");
    SetWindowTextW(g.port, std::to_wstring(g.settings.port).c_str());
    AddLog(std::string("cmr2-server ") + kServerVersion + ", protocol " + std::to_string(proto::kVersion));
    AddLog("settings: " + g.settings.iniPath + (g.settings.iniCreated ? " (created with defaults)" : ""));
    std::string error;
    if (!g.runner.Start(g.settings, AddLog, error)) {
        AddLog("ERROR: " + error);
        g.running = false;
        UpdateControls();
        DrainLog();
        std::wstring text = Tr(L"Nie można uruchomić serwera na porcie UDP ", L"Cannot start the server on UDP port ") +
                            std::to_wstring(g.settings.port) + L".\n\n" + Widen(error, CP_UTF8) + L"\n\n" +
                            Tr(L"Port może być zajęty przez inny program albo drugą kopię serwera. "
                               L"Wpisz inny port i kliknij „Uruchom serwer”.",
                               L"The port may be used by another program or another copy of the server. "
                               L"Enter another port and click “Start server”.");
        ShowMain();
        MessageBoxW(g.wnd, text.c_str(), Title(), MB_ICONWARNING);
        return false;
    }
    g.running = true;
    g.startedAt = Clock::now();
    g.haveLast = false;
    std::string port = std::to_string(g.settings.port);
    AddLog("listening on UDP port " + port + (g.settings.bind.empty() ? "" : ", address " + g.settings.bind) +
           "; up to " + std::to_string(g.settings.config.maxClients) + " clients, " +
           std::to_string(g.settings.config.maxRooms) + " rooms; direct connections between players " +
           (g.settings.config.directConnections ? "on" : "off"));
    g.addresses = g.settings.bind.empty() ? LocalAddresses() : std::vector<std::string>{g.settings.bind};
    for (const std::string &ip : g.addresses)
        AddLog("  this computer: " + ip + "  -> players type: " + ip +
               (g.settings.port == kDefaultServerPort ? "" : ":" + port));
    UpdateControls();
    UpdateTrayTip(nullptr);
    return true;
}

void StopServer()
{
    g.runner.Stop();
    g.running = false;
    g.last = ServerState();
    g.treeSignature = L"\x1"; // differs from the empty tree: the next refresh clears it
    UpdateControls();
    UpdateTrayTip(nullptr);
}

std::wstring ClientsWillDrop(size_t clients, bool exit)
{
    return Tr(L"Podłączonych klientów: ", L"Connected clients: ") + std::to_wstring(clients) + L".\n" +
           (exit ? Tr(L"Zakończenie serwera przerwie ich gry. Zakończyć?",
                      L"Exiting the server will end their games. Exit?")
                 : Tr(L"Zatrzymanie serwera przerwie ich gry. Zatrzymać?",
                      L"Stopping the server will end their games. Stop?"));
}

void OnStartButton()
{
    if (g.running) {
        if (!g.last.clients.empty() &&
            MessageBoxW(g.wnd, ClientsWillDrop(g.last.clients.size(), false).c_str(), Title(),
                        MB_ICONQUESTION | MB_YESNO) != IDYES)
            return;
        StopServer();
        DrainLog();
        return;
    }
    wchar_t text[16] = {};
    GetWindowTextW(g.port, text, 16);
    long port = wcstol(text, nullptr, 10);
    if (port < 1 || port > 65535) {
        MessageBoxW(g.wnd,
                    Tr(L"Port musi być liczbą od 1 do 65535 (domyślnie 28700).",
                       L"The port must be a number from 1 to 65535 (default 28700)."),
                    Title(), MB_ICONWARNING);
        SetFocus(g.port);
        return;
    }
    SaveServerPort(g.dir + "cmr2-server.ini", uint16_t(port));
    StartServer();
    DrainLog();
}

// ---- state view ----

std::wstring RoomTitle(const ServerState::Room &r)
{
    std::wstring t = Tr(L"Pokój ", L"Room ") + std::to_wstring(r.id) + L"  " + Quote(FromGame(r.name));
    if (r.password)
        t += Tr(L"  · hasło", L"  · password");
    t += L"  · " + std::to_wstring(r.players.size()) + L"/" + std::to_wstring(r.maxPlayers);
    if (r.racing)
        t += Tr(L"  · odcinek w toku", L"  · stage in progress");
    else if (r.joinable)
        t += Tr(L"  · czeka na graczy", L"  · waiting for players");
    else
        t += Tr(L"  · zamknięty dla nowych (ustawienia lub start)", L"  · closed to new players (setup or start)");
    if (r.demo)
        t += Tr(L"  · pokój testowy", L"  · test room");
    return t;
}

std::wstring ClientNick(const ServerState::Client &c)
{
    if (!c.players.empty()) {
        std::wstring s;
        for (const std::string &p : c.players)
            s += (s.empty() ? L"" : L", ") + FromGame(p);
        return s;
    }
    return c.nick.empty() ? Tr(L"(jeszcze nieznany)", L"(not known yet)") : FromGame(c.nick);
}

const ServerState::Room *FindRoom(const ServerState &s, uint32_t id)
{
    for (const ServerState::Room &r : s.rooms)
        if (r.id == id)
            return &r;
    return nullptr;
}

void RefreshTree(const ServerState &s)
{
    struct Node {
        std::wstring text;
        std::vector<std::wstring> children;
    };
    std::vector<Node> nodes;
    Node lobby;
    for (const ServerState::Client &c : s.clients)
        if (c.room == 0)
            lobby.children.push_back(L"#" + std::to_wstring(c.id) + L"  " + ClientNick(c) + L"  · " +
                                     Widen(c.address, CP_UTF8));
    lobby.text = Tr(L"Poczekalnia (połączeni, poza grą): ", L"Waiting room (connected, not in a game): ") +
                 std::to_wstring(lobby.children.size());
    nodes.push_back(lobby);
    for (const ServerState::Room &r : s.rooms) {
        Node n;
        n.text = RoomTitle(r);
        for (const ServerState::Player &p : r.players)
            n.children.push_back(FromGame(p.name) + (p.owner == r.host ? Tr(L"  — gospodarz", L"  — host") : L"") +
                                 Tr(L"  · klient #", L"  · client #") + std::to_wstring(p.owner));
        for (uint32_t member : r.members) {
            bool hasPlayer = false;
            for (const ServerState::Player &p : r.players)
                hasPlayer |= p.owner == member;
            if (!hasPlayer)
                n.children.push_back(Tr(L"klient #", L"client #") + std::to_wstring(member) +
                                     Tr(L" (dołącza…)", L" (joining…)"));
        }
        nodes.push_back(n);
    }
    if (!g.running)
        nodes.clear();

    std::wstring signature;
    for (const Node &n : nodes) {
        signature += n.text + L"\n";
        for (const std::wstring &c : n.children)
            signature += L"\t" + c + L"\n";
    }
    if (signature == g.treeSignature)
        return;
    g.treeSignature = signature;
    SendMessageW(g.tree, WM_SETREDRAW, FALSE, 0);
    TreeView_DeleteAllItems(g.tree);
    for (const Node &n : nodes) {
        TVINSERTSTRUCTW ins = {};
        ins.hParent = TVI_ROOT;
        ins.hInsertAfter = TVI_LAST;
        ins.item.mask = TVIF_TEXT;
        ins.item.pszText = const_cast<wchar_t *>(n.text.c_str());
        HTREEITEM parent = TreeView_InsertItem(g.tree, &ins);
        for (const std::wstring &c : n.children) {
            ins.hParent = parent;
            ins.item.pszText = const_cast<wchar_t *>(c.c_str());
            TreeView_InsertItem(g.tree, &ins);
        }
        TreeView_Expand(g.tree, parent, TVE_EXPAND);
    }
    SendMessageW(g.tree, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g.tree, nullptr, TRUE);
}

void SetCell(int row, int col, const std::wstring &text, bool insert)
{
    if (insert && col == 0) {
        LVITEMW item = {};
        item.mask = LVIF_TEXT;
        item.iItem = row;
        item.pszText = const_cast<wchar_t *>(text.c_str());
        ListView_InsertItem(g.list, &item);
        return;
    }
    wchar_t old[256] = {};
    ListView_GetItemText(g.list, row, col, old, 256);
    if (text != old)
        ListView_SetItemText(g.list, row, col, const_cast<wchar_t *>(text.c_str()));
}

void RefreshList(const ServerState &s)
{
    const std::vector<ServerState::Client> empty;
    const auto &clients = g.running ? s.clients : empty;
    bool rebuild = clients.size() != g.listRows;
    if (rebuild) {
        SendMessageW(g.list, WM_SETREDRAW, FALSE, 0);
        ListView_DeleteAllItems(g.list);
    }
    for (size_t i = 0; i < clients.size(); ++i) {
        const ServerState::Client &c = clients[i];
        std::wstring where = Tr(L"poczekalnia", L"waiting room");
        if (const ServerState::Room *r = FindRoom(s, c.room))
            where = Tr(L"pokój ", L"room ") + std::to_wstring(r->id) + L" " + Quote(FromGame(r->name)) +
                    (r->host == c.id ? Tr(L" (gospodarz)", L" (host)") : L"");
        int row = int(i);
        SetCell(row, 0, L"#" + std::to_wstring(c.id), rebuild);
        SetCell(row, 1, ClientNick(c), false);
        SetCell(row, 2, where, false);
        std::wstring link = L"—";
        if (c.roomPeers && c.directPeers == c.roomPeers)
            link = Tr(L"bezpośrednie", L"direct");
        else if (c.directPeers)
            link = Tr(L"bezpośrednie: ", L"direct: ") + std::to_wstring(c.directPeers) + Tr(L" z ", L" of ") +
                   std::to_wstring(c.roomPeers);
        else if (c.roomPeers && c.fasterViaServer)
            link = Tr(L"przez serwer (szybciej)", L"via server (faster)");
        else if (c.roomPeers)
            link = Tr(L"przez serwer", L"via server");
        SetCell(row, 3, link, false);
        SetCell(row, 4, std::to_wstring(c.rttMs) + L" ms", false);
        SetCell(row, 5, std::to_wstring(c.lossPercent) + L" %", false);
        SetCell(row, 6, Size(double(c.bytesIn)), false);
        SetCell(row, 7, Size(double(c.bytesOut)), false);
        SetCell(row, 8, Duration(c.connectedSeconds), false);
        SetCell(row, 9, Widen(c.address, CP_UTF8), false);
    }
    g.listRows = clients.size();
    SetLabel(kListLabel, Tr(L"Podłączeni klienci (razem: ", L"Connected clients (total: ") +
                             std::to_wstring(clients.size()) + L")");
    if (rebuild) {
        SendMessageW(g.list, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(g.list, nullptr, TRUE);
    }
}

void SetLoadCell(int row, int col, const std::wstring &text)
{
    wchar_t old[128] = {};
    ListView_GetItemText(g.load, row, col, old, 128);
    if (text != old)
        ListView_SetItemText(g.load, row, col, const_cast<wchar_t *>(text.c_str()));
}

void RefreshInfo(const ServerState &s)
{
    if (!g.running) {
        SetLabel(kInfo, L"");
        for (int row = 0; row < 3; ++row)
            for (int col = 1; col < 3; ++col)
                SetLoadCell(row, col, L"—");
        return;
    }
    uint64_t up = uint64_t(std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - g.startedAt).count());
    SetLabel(kState, Tr(L"Serwer działa na porcie UDP ", L"Server running on UDP port ") +
                         std::to_wstring(g.settings.port) + Tr(L"  ·  od ", L"  ·  for ") + Duration(up));

    std::wstring lan;
    for (const std::string &ip : g.addresses)
        lan += (lan.empty() ? L"" : L",  ") + Widen(ip, CP_UTF8) + PortSuffix();
    if (lan.empty())
        lan = Tr(L"(brak)", L"(none)");
    SetLabel(kInfo, (g.settings.bind.empty() ? Tr(L"Adresy w sieci lokalnej:  ", L"Local network addresses:  ")
                                             : Tr(L"Adres (bind w ini):  ", L"Address (bind in ini):  ")) +
                        lan + L"\n" + Tr(L"Ochrona:  zablokowane adresy ", L"Protection:  blocked addresses ") +
                        std::to_wstring(s.blockedAddresses) +
                        Tr(L",  rozłączeni za nadużycia ", L",  dropped for abuse ") +
                        std::to_wstring(s.droppedClients));

    SetLoadCell(0, 1, Size(g.inRate) + L"/s");
    SetLoadCell(0, 2, Size(g.outRate) + L"/s");
    SetLoadCell(1, 1, Num(g.inPackets, 0) + L"/s");
    SetLoadCell(1, 2, Num(g.outPackets, 0) + L"/s");
    SetLoadCell(2, 1, Size(double(s.udpBytesIn)));
    SetLoadCell(2, 2, Size(double(s.udpBytesOut)));
}

void Refresh()
{
    ServerState s = g.running ? g.runner.Snapshot() : ServerState();
    Clock::time_point now = Clock::now();
    if (g.running && g.haveLast) {
        double dt = std::chrono::duration<double>(now - g.lastAt).count();
        if (dt > 0.2) {
            auto rate = [dt](uint64_t a, uint64_t b) { return a >= b ? double(a - b) / dt : 0.0; };
            // smoothed so that the numbers do not jump every second
            g.inRate = 0.5 * g.inRate + 0.5 * rate(s.udpBytesIn, g.last.udpBytesIn);
            g.outRate = 0.5 * g.outRate + 0.5 * rate(s.udpBytesOut, g.last.udpBytesOut);
            g.inPackets = 0.5 * g.inPackets + 0.5 * rate(s.udpPacketsIn, g.last.udpPacketsIn);
            g.outPackets = 0.5 * g.outPackets + 0.5 * rate(s.udpPacketsOut, g.last.udpPacketsOut);
        }
    } else {
        g.inRate = g.outRate = g.inPackets = g.outPackets = 0;
    }
    g.last = s;
    g.lastAt = now;
    g.haveLast = g.running;
    UpdateTrayTip(&s);
    if (!IsWindowVisible(g.wnd) || IsIconic(g.wnd))
        return;
    RefreshInfo(s);
    RefreshTree(s);
    RefreshList(s);
}

// ---- window ----

void ApplyFont()
{
    NONCLIENTMETRICSW ncm = {};
    ncm.cbSize = sizeof(ncm);
    if (!SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, g.dpi))
        SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
    HFONT font = CreateFontIndirectW(&ncm.lfMessageFont);
    LOGFONTW boldFont = ncm.lfMessageFont;
    boldFont.lfWeight = FW_SEMIBOLD;
    HFONT bold = CreateFontIndirectW(&boldFont);
    HWND controls[] = {g.portLabel, g.port, g.start, g.lang, g.tree, g.list, g.load, g.log};
    for (HWND c : controls)
        SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
    if (g.font)
        DeleteObject(g.font);
    if (g.bold)
        DeleteObject(g.bold);
    g.font = font;
    g.bold = bold;
    for (HWND l : g.label)
        InvalidateRect(l, nullptr, FALSE);
}

void SetColumns()
{
    struct Column {
        const wchar_t *name;
        int width;
    };
    const Column columns[kColumns] = {
        {L"ID", 50},
        {Tr(L"Nick", L"Nickname"), 110},
        {Tr(L"Gdzie", L"Where"), 230},
        {Tr(L"Połączenie", L"Connection"), 135},
        {L"Ping", 60},
        {Tr(L"Straty", L"Loss"), 55},
        {Tr(L"Odebrano", L"Received"), 75},
        {Tr(L"Wysłano", L"Sent"), 75},
        {Tr(L"Połączony od", L"Connected for"), 95},
        {Tr(L"Adres", L"Address"), 140},
    };
    bool create = ListView_GetColumnWidth(g.list, 0) == 0;
    for (int i = 0; i < kColumns; ++i) {
        LVCOLUMNW col = {};
        col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        col.pszText = const_cast<wchar_t *>(columns[i].name);
        col.cx = S(columns[i].width);
        col.iSubItem = i;
        if (create)
            ListView_InsertColumn(g.list, i, &col);
        else
            ListView_SetColumn(g.list, i, &col);
    }

    // Network load: fixed columns, numbers aligned right, so nothing moves around.
    const Column load[3] = {
        {Tr(L"Obciążenie sieci", L"Network load"), 175},
        {Tr(L"Odbiór", L"Received"), 105},
        {Tr(L"Wysyłka", L"Sent"), 105},
    };
    bool createLoad = ListView_GetColumnWidth(g.load, 0) == 0;
    for (int i = 0; i < 3; ++i) {
        LVCOLUMNW col = {};
        col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM | LVCF_FMT;
        col.fmt = i == 0 ? LVCFMT_LEFT : LVCFMT_RIGHT;
        col.pszText = const_cast<wchar_t *>(load[i].name);
        col.cx = S(load[i].width);
        col.iSubItem = i;
        if (createLoad)
            ListView_InsertColumn(g.load, i, &col);
        else
            ListView_SetColumn(g.load, i, &col);
    }
    const wchar_t *rows[3] = {Tr(L"Dane na sekundę", L"Data per second"),
                              Tr(L"Pakiety na sekundę", L"Packets per second"),
                              Tr(L"Razem od uruchomienia", L"Total since start")};
    for (int r = 0; r < 3; ++r) {
        if (ListView_GetItemCount(g.load) <= r) {
            LVITEMW item = {};
            item.mask = LVIF_TEXT;
            item.iItem = r;
            item.pszText = const_cast<wchar_t *>(L"");
            ListView_InsertItem(g.load, &item);
        }
        ListView_SetItemText(g.load, r, 0, const_cast<wchar_t *>(rows[r]));
    }
}

// Texts of the fixed controls (called again when the language changes).
void ApplyTexts()
{
    SetWindowTextW(g.wnd, Title());
    SetWindowTextW(g.portLabel, Tr(L"Port UDP:", L"UDP port:"));
    SetLabel(kTreeLabel, Tr(L"Pokoje i poczekalnia", L"Rooms and waiting room"));
    SetLabel(kListLabel, Tr(L"Podłączeni klienci (razem: 0)", L"Connected clients (total: 0)"));
    SetLabel(kLogLabel, Tr(L"Dziennik", L"Log"));
    SetColumns();
    UpdateControls();
    g.treeSignature.clear();
    g.listRows = size_t(-1); // rebuild the rows
}

// Height of the network load table: header and three rows.
int LoadHeight()
{
    RECT header = {}, item = {};
    GetWindowRect(ListView_GetHeader(g.load), &header);
    if (!ListView_GetItemRect(g.load, 0, &item, LVIR_BOUNDS) || item.bottom <= item.top)
        item.bottom = item.top + S(22);
    return (header.bottom - header.top) + 3 * (item.bottom - item.top) +
           2 * GetSystemMetricsForDpi(SM_CYEDGE, g.dpi);
}

void Layout()
{
    RECT rc;
    GetClientRect(g.wnd, &rc);
    int W = rc.right, H = rc.bottom;
    int m = S(10), row = S(25);
    int y = m;
    int langW = S(110);
    MoveWindow(g.portLabel, m, y + S(5), S(62), S(20), TRUE);
    MoveWindow(g.port, m + S(64), y, S(70), row, TRUE);
    MoveWindow(g.start, m + S(142), y, S(150), row, TRUE);
    MoveWindow(g.label[kState], m + S(306), y, W - m - langW - S(10) - (m + S(306)), row, TRUE);
    MoveWindow(g.lang, W - m - langW, y, langW, S(200), TRUE);
    y += row + S(10);

    // Server information on the left, the network load table on the right.
    int loadW = S(175 + 105 + 105) + 2 * GetSystemMetricsForDpi(SM_CXEDGE, g.dpi) + S(2);
    int loadH = LoadHeight();
    MoveWindow(g.label[kInfo], m, y, W - 3 * m - loadW, loadH, TRUE);
    MoveWindow(g.load, W - m - loadW, y, loadW, loadH, TRUE);
    y += loadH + S(10);

    int logH = std::max(S(80), (H - y) / 4);
    int labelH = S(22);
    int midBottom = H - m - logH - labelH - S(6);
    int leftW = (W - 3 * m) * 36 / 100;
    MoveWindow(g.label[kTreeLabel], m, y, leftW, labelH, TRUE);
    MoveWindow(g.label[kListLabel], 2 * m + leftW, y, W - leftW - 3 * m, labelH, TRUE);
    y += labelH;
    MoveWindow(g.tree, m, y, leftW, std::max(S(40), midBottom - y), TRUE);
    MoveWindow(g.list, 2 * m + leftW, y, W - leftW - 3 * m, std::max(S(40), midBottom - y), TRUE);
    MoveWindow(g.label[kLogLabel], m, midBottom + S(6), W - 2 * m, labelH, TRUE);
    MoveWindow(g.log, m, midBottom + S(6) + labelH, W - 2 * m, logH, TRUE);
}

// Draws an owner-drawn text into a bitmap and copies it at once: no flicker.
void DrawLabel(const DRAWITEMSTRUCT *d)
{
    int which = int(d->CtlID) - IDC_LABEL;
    if (which < 0 || which >= kLabels)
        return;
    RECT r = d->rcItem;
    int w = r.right - r.left, h = r.bottom - r.top;
    if (w <= 0 || h <= 0)
        return;
    HDC mem = CreateCompatibleDC(d->hDC);
    HBITMAP bmp = CreateCompatibleBitmap(d->hDC, w, h);
    HGDIOBJ oldBmp = SelectObject(mem, bmp);
    RECT box = {0, 0, w, h};
    FillRect(mem, &box, GetSysColorBrush(COLOR_BTNFACE));
    SetBkMode(mem, TRANSPARENT);
    const std::wstring &text = g.labelText[which];
    bool section = which == kTreeLabel || which == kListLabel || which == kLogLabel;
    HGDIOBJ oldFont = SelectObject(mem, section ? g.bold : g.font);
    SetTextColor(mem, GetSysColor(COLOR_WINDOWTEXT));
    if (which == kState) {
        // a coloured dot: green while running, grey when stopped
        SIZE dot = {};
        GetTextExtentPoint32W(mem, L"●", 1, &dot);
        RECT dr = box;
        SetTextColor(mem, g.running ? RGB(0x1a, 0x9e, 0x3a) : GetSysColor(COLOR_GRAYTEXT));
        DrawTextW(mem, L"●", 1, &dr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SetTextColor(mem, GetSysColor(COLOR_WINDOWTEXT));
        RECT tr = box;
        tr.left += dot.cx + S(6);
        DrawTextW(mem, text.c_str(), int(text.size()), &tr,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    } else if (which == kInfo) {
        RECT tr = box;
        tr.top += S(4);
        DrawTextW(mem, text.c_str(), int(text.size()), &tr, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
    } else {
        RECT tr = box;
        DrawTextW(mem, text.c_str(), int(text.size()), &tr,
                  DT_LEFT | DT_BOTTOM | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    }
    BitBlt(d->hDC, r.left, r.top, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldFont);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

HWND Child(const wchar_t *cls, const wchar_t *text, DWORD style, int id = 0, DWORD exStyle = 0)
{
    return CreateWindowExW(exStyle, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, g.wnd,
                           (HMENU)(INT_PTR)id, g.inst, nullptr);
}

void CreateControls()
{
    g.portLabel = Child(L"STATIC", L"", SS_LEFT);
    g.port = Child(L"EDIT", L"", ES_NUMBER | ES_LEFT | WS_TABSTOP, IDC_PORT, WS_EX_CLIENTEDGE);
    SendMessageW(g.port, EM_LIMITTEXT, 5, 0);
    g.start = Child(L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, IDC_START);
    for (int i = 0; i < kLabels; ++i)
        g.label[i] = Child(L"STATIC", L"", SS_OWNERDRAW, IDC_LABEL + i);
    g.lang = Child(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, IDC_LANG);
    SendMessageW(g.lang, CB_ADDSTRING, 0, (LPARAM)L"Polski");
    SendMessageW(g.lang, CB_ADDSTRING, 0, (LPARAM)L"English");
    SendMessageW(g.lang, CB_SETCURSEL, CurrentLang() == Lang::Polish ? 0 : 1, 0);
    g.load = Child(WC_LISTVIEWW, L"", LVS_REPORT | LVS_NOSORTHEADER | LVS_SINGLESEL, IDC_LOAD, WS_EX_CLIENTEDGE);
    ListView_SetExtendedListViewStyle(g.load, LVS_EX_DOUBLEBUFFER | LVS_EX_GRIDLINES);
    g.tree = Child(WC_TREEVIEWW, L"", TVS_HASLINES | TVS_HASBUTTONS | TVS_LINESATROOT | TVS_SHOWSELALWAYS | WS_TABSTOP,
                   IDC_TREE, WS_EX_CLIENTEDGE);
    TreeView_SetExtendedStyle(g.tree, TVS_EX_DOUBLEBUFFER, TVS_EX_DOUBLEBUFFER);
    g.list = Child(WC_LISTVIEWW, L"", LVS_REPORT | LVS_SHOWSELALWAYS | LVS_SINGLESEL | WS_TABSTOP, IDC_LIST,
                   WS_EX_CLIENTEDGE);
    ListView_SetExtendedListViewStyle(g.list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_GRIDLINES);
    g.log = Child(L"EDIT", L"", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL | WS_TABSTOP, IDC_LOG,
                  WS_EX_CLIENTEDGE);
    SendMessageW(g.log, EM_LIMITTEXT, 0, 0);
    ApplyFont();
    ApplyTexts();
}

void OnLanguage()
{
    Lang lang = SendMessageW(g.lang, CB_GETCURSEL, 0, 0) == 0 ? Lang::Polish : Lang::English;
    if (lang == CurrentLang())
        return;
    SetLang(lang);
    SaveIniValue(g.dir + "cmr2-server.ini", "ui", "language", LangCode(lang));
    ApplyTexts();
    Refresh();
}

void OpenPath(const std::string &path)
{
    ShellExecuteW(g.wnd, L"open", Widen(path, CP_ACP).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

bool ConfirmExit()
{
    if (!g.running || g.last.clients.empty())
        return true;
    ShowMain();
    return MessageBoxW(g.wnd, ClientsWillDrop(g.last.clients.size(), true).c_str(), Title(),
                       MB_ICONQUESTION | MB_YESNO) == IDYES;
}

LRESULT CALLBACK WndProc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == g.taskbarCreated && g.taskbarCreated) { // Explorer restarted: the tray icon is gone
        AddTray();
        return 0;
    }
    switch (msg) {
    case WM_CREATE:
        g.wnd = wnd;
        g.dpi = GetDpiForWindow(wnd);
        CreateControls();
        AddTray();
        return 0;
    case WM_SIZE:
        if (wp != SIZE_MINIMIZED)
            Layout();
        return 0;
    case WM_GETMINMAXINFO: {
        auto mm = reinterpret_cast<MINMAXINFO *>(lp);
        mm->ptMinTrackSize.x = S(760);
        mm->ptMinTrackSize.y = S(460);
        return 0;
    }
    case WM_DPICHANGED: {
        g.dpi = HIWORD(wp);
        ApplyFont();
        SetColumns();
        Layout();
        auto r = reinterpret_cast<RECT *>(lp);
        SetWindowPos(wnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_DRAWITEM:
        if (wp >= IDC_LABEL && wp < IDC_LABEL + kLabels) {
            DrawLabel(reinterpret_cast<const DRAWITEMSTRUCT *>(lp));
            return TRUE;
        }
        break;
    case WM_CTLCOLORSTATIC:
        if ((HWND)lp == g.log) { // read-only edit: keep the white background
            SetBkColor((HDC)wp, GetSysColor(COLOR_WINDOW));
            return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
        }
        break;
    case WM_TIMER:
        DrainLog();
        Refresh();
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDOK: // Enter in the port field
            if (g.running)
                return 0;
            OnStartButton();
            Refresh();
            return 0;
        case IDC_START:
            OnStartButton();
            Refresh();
            return 0;
        case IDC_LANG:
            if (HIWORD(wp) == CBN_SELCHANGE)
                OnLanguage();
            return 0;
        case IDM_SHOW:
            ShowMain();
            return 0;
        case IDM_AUTOSTART:
            SetAutostart(!AutostartEnabled());
            return 0;
        case IDM_SETTINGS:
            OpenPath(g.dir + "cmr2-server.ini");
            return 0;
        case IDM_FOLDER:
            OpenPath(g.dir);
            return 0;
        case IDM_EXIT:
            if (ConfirmExit())
                DestroyWindow(wnd);
            return 0;
        }
        break;
    case WM_TRAY:
        switch (LOWORD(lp)) {
        case WM_LBUTTONUP:
        case WM_LBUTTONDBLCLK:
            ShowMain();
            break;
        case WM_RBUTTONUP:
        case WM_CONTEXTMENU:
            TrayMenu();
            break;
        }
        return 0;
    case WM_SHOWME:
        ShowMain();
        return 0;
    case WM_CLOSE: // the X button: keep running in the notification area
        ShowWindow(wnd, SW_HIDE);
        if (!g.hintShown) {
            g.hintShown = true;
            ShowBalloon(Tr(L"Serwer CMR2 Online działa dalej", L"The CMR2 Online server keeps running"),
                        Tr(L"Okno jest schowane w zasobniku. Kliknij ikonę, aby je pokazać; "
                           L"prawy przycisk → „Zakończ serwer”, aby wyłączyć.",
                           L"The window is hidden in the notification area. Click the icon to show it; "
                           L"right-click → “Exit server” to turn it off."));
        }
        return 0;
    case WM_QUERYENDSESSION:
        return TRUE;
    case WM_ENDSESSION:
        if (wp) {
            AddLog("Windows is shutting down");
            StopServer();
        }
        return 0;
    case WM_DESTROY:
        KillTimer(wnd, kTimer);
        if (g.trayAdded)
            Shell_NotifyIconW(NIM_DELETE, &g.tray);
        StopServer();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int show)
{
    bool startHidden = false;
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; argv && i < argc; ++i)
        if (wcscmp(argv[i], L"--tray") == 0)
            startHidden = true;
    LocalFree(argv);

    // One server per computer: a second start shows the running one.
    HANDLE single = CreateMutexW(nullptr, TRUE, L"CMR2OnlineServer.SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND other = FindWindowW(kClass, nullptr))
            PostMessageW(other, WM_SHOWME, 0, 0);
        return 0;
    }

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    INITCOMMONCONTROLSEX icc = {sizeof(icc), ICC_TREEVIEW_CLASSES | ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    g.inst = inst;
    g.dir = ExeDir();
    g.logFile = new LogFile(g.dir + "cmr2-server.log");
    g.taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    g.settings = LoadServerSettings(g.dir + "cmr2-server.ini");
    SetLang(LangFromCode(g.settings.language));
    LoadIconMetric(inst, MAKEINTRESOURCEW(kAppIcon), LIM_LARGE, &g.bigIcon);
    LoadIconMetric(inst, MAKEINTRESOURCEW(kAppIcon), LIM_SMALL, &g.smallIcon);

    WNDCLASSEXW wc = {sizeof(wc)};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hIcon = g.bigIcon;
    wc.hIconSm = g.smallIcon;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    wc.lpszClassName = kClass;
    RegisterClassExW(&wc);

    HWND wnd = CreateWindowExW(0, kClass, Title(), WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, 10, 10, nullptr,
                               nullptr, inst, nullptr);
    if (!wnd)
        return 1;
    // Initial size in the window's DPI.
    SetWindowPos(wnd, nullptr, 0, 0, S(1000), S(660), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    Layout();
    if (!startHidden)
        ShowWindow(wnd, show == SW_SHOWMINIMIZED || show == SW_MINIMIZE ? SW_SHOWMINIMIZED : SW_SHOWNORMAL);

    StartServer();
    DrainLog();
    Refresh();
    SetTimer(wnd, kTimer, 1000, nullptr);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (IsDialogMessageW(wnd, &msg))
            continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    {
        std::lock_guard<std::mutex> lock(g.logMutex);
        delete g.logFile;
        g.logFile = nullptr;
    }
    if (single)
        CloseHandle(single);
    return 0;
}
