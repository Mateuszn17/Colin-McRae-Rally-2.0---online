#include "installer.h"
#include "payload.h"
#include "lang.h"

#include <windows.h>

#include <algorithm>
#include <cwctype>
#include <string>
#include <utility>
#include <vector>

namespace updater {

using cmr2::Tr;

const wchar_t *const kBackupDir = L"CMR2Online-kopia";
const wchar_t *const kRegions[4] = {L"POLAND", L"EUROPE", L"AMERICA", L"JAPAN"};

namespace {

const wchar_t kListFile[] = L"lista.txt";
const wchar_t kInfoFile[] = L"CMR2Online-zainstalowano.txt";
const wchar_t kGameKey[] = L"SOFTWARE\\Codemasters\\Colin McRae Rally 2";

using Bytes = std::vector<unsigned char>;

std::wstring Join(const std::wstring &dir, const std::wstring &name)
{
    if (!dir.empty() && (dir.back() == L'\\' || dir.back() == L'/'))
        return dir + name;
    return dir + L"\\" + name;
}

bool FileExists(const std::wstring &path)
{
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

bool DirExists(const std::wstring &path)
{
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

bool ReadAll(const std::wstring &path, Bytes &out)
{
    out.clear();
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER size = {};
    bool ok = GetFileSizeEx(f, &size) && size.QuadPart < 256 * 1024 * 1024;
    if (ok) {
        out.resize(size_t(size.QuadPart));
        DWORD read = 0;
        ok = out.empty() || (ReadFile(f, out.data(), DWORD(out.size()), &read, nullptr) && read == out.size());
    }
    CloseHandle(f);
    return ok;
}

// Writes next to the target and then replaces it, so a failure never leaves half a file.
DWORD WriteAll(const std::wstring &path, const Bytes &data)
{
    std::wstring tmp = path + L".cmr2tmp";
    HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return GetLastError();
    DWORD written = 0;
    bool ok = data.empty() || (WriteFile(f, data.data(), DWORD(data.size()), &written, nullptr) && written == data.size());
    DWORD error = ok ? 0 : GetLastError();
    CloseHandle(f);
    if (ok && !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        ok = false;
        error = GetLastError();
    }
    if (!ok)
        DeleteFileW(tmp.c_str());
    return ok ? 0 : (error ? error : ERROR_WRITE_FAULT);
}

Bytes Payload(int id)
{
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10)); // RT_RCDATA
    if (!r)
        return Bytes();
    HGLOBAL h = LoadResource(nullptr, r);
    auto p = static_cast<const unsigned char *>(h ? LockResource(h) : nullptr);
    DWORD size = SizeofResource(nullptr, r);
    return p ? Bytes(p, p + size) : Bytes();
}

std::wstring ErrorText(DWORD error)
{
    wchar_t *text = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
                   error, 0, (LPWSTR)&text, 0, nullptr);
    std::wstring s = text ? text : L"";
    if (text)
        LocalFree(text);
    while (!s.empty() && (s.back() == L'\n' || s.back() == L'\r' || s.back() == L' ' || s.back() == L'.'))
        s.pop_back();
    return s + std::wstring(Tr(L" (kod ", L" (code ")) + std::to_wstring(error) + L")";
}

std::string ToUtf8(const std::wstring &w)
{
    if (w.empty())
        return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), &s[0], n, nullptr, nullptr);
    return s;
}

std::wstring FromUtf8(const std::string &s)
{
    if (s.empty())
        return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), &w[0], n);
    return w;
}

std::wstring Upper(std::wstring s)
{
    for (wchar_t &c : s)
        c = wchar_t(std::towupper(c));
    return s;
}

bool IsRegion(const std::wstring &s)
{
    for (const wchar_t *r : kRegions)
        if (Upper(s) == r)
            return true;
    return false;
}

std::wstring RegistryValue(const wchar_t *name)
{
    wchar_t value[MAX_PATH] = {};
    DWORD size = sizeof(value);
    // The game is 32-bit: its key is in the 32-bit view (WOW6432Node).
    if (RegGetValueW(HKEY_LOCAL_MACHINE, kGameKey, name, RRF_RT_REG_SZ | RRF_SUBKEY_WOW6432KEY, nullptr, value,
                     &size) == ERROR_SUCCESS)
        return value;
    return std::wstring();
}

// Original files of the game kept before the first change, and files that did not exist.
class BackupList {
public:
    explicit BackupList(const std::wstring &folder) : m_dir(Join(folder, kBackupDir)), m_folder(folder) { Load(); }

    bool Empty() const { return m_entries.empty(); }
    const std::vector<std::pair<wchar_t, std::wstring>> &Entries() const { return m_entries; }
    std::wstring Dir() const { return m_dir; }

    // Call before changing `name` in the game folder.
    bool Remember(const std::wstring &name, std::wstring &error)
    {
        for (const auto &e : m_entries)
            if (_wcsicmp(e.second.c_str(), name.c_str()) == 0)
                return true;
        if (!DirExists(m_dir) && !CreateDirectoryW(m_dir.c_str(), nullptr)) {
            error = std::wstring(Tr(L"Nie można utworzyć folderu kopii zapasowej: ", L"Cannot create the backup folder: ")) + ErrorText(GetLastError());
            return false;
        }
        std::wstring target = Join(m_folder, name);
        if (FileExists(target)) {
            if (!CopyFileW(target.c_str(), Join(m_dir, name).c_str(), FALSE)) {
                error = std::wstring(Tr(L"Nie można zrobić kopii zapasowej ", L"Cannot back up ")) + name + L": " + ErrorText(GetLastError());
                return false;
            }
            m_entries.push_back({L'B', name});
        } else {
            m_entries.push_back({L'N', name});
        }
        return Save(error);
    }

    bool Save(std::wstring &error) const
    {
        std::string text = "# CMR2 Online: B = kopia oryginalnego pliku w tym folderze, N = plik dodany przez "
                           "aktualizator\r\n";
        for (const auto &e : m_entries)
            text += char(e.first) + std::string(" ") + ToUtf8(e.second) + "\r\n";
        DWORD r = WriteAll(Join(m_dir, kListFile), Bytes(text.begin(), text.end()));
        if (r)
            error = std::wstring(Tr(L"Nie można zapisać listy kopii zapasowej: ", L"Cannot write the backup list: ")) + ErrorText(r);
        return r == 0;
    }

    void Clear()
    {
        for (const auto &e : m_entries)
            if (e.first == L'B')
                DeleteFileW(Join(m_dir, e.second).c_str());
        DeleteFileW(Join(m_dir, kListFile).c_str());
        RemoveDirectoryW(m_dir.c_str());
        m_entries.clear();
    }

private:
    void Load()
    {
        Bytes data;
        if (!ReadAll(Join(m_dir, kListFile), data))
            return;
        std::string text(data.begin(), data.end()), line;
        size_t pos = 0;
        while (pos <= text.size()) {
            size_t end = text.find('\n', pos);
            line = text.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
            pos = end == std::string::npos ? text.size() + 1 : end + 1;
            while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
                line.pop_back();
            if (line.size() > 2 && (line[0] == 'B' || line[0] == 'N') && line[1] == ' ')
                m_entries.push_back({wchar_t(line[0]), FromUtf8(line.substr(2))});
        }
    }

    std::wstring m_dir, m_folder;
    std::vector<std::pair<wchar_t, std::wstring>> m_entries;
};

// A file another program (the running game) holds open cannot be replaced.
bool InUse(const std::wstring &path)
{
    if (!FileExists(path))
        return false;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        CloseHandle(f);
        return false;
    }
    return GetLastError() == ERROR_SHARING_VIOLATION || GetLastError() == ERROR_LOCK_VIOLATION;
}

Bytes WithRegion(Bytes ini, const std::wstring &region)
{
    if (region.empty())
        return ini;
    std::string text(ini.begin(), ini.end());
    std::string value = ToUtf8(Upper(region));
    size_t pos = 0;
    while ((pos = text.find("Region", pos)) != std::string::npos) {
        bool lineStart = pos == 0 || text[pos - 1] == '\n';
        size_t eq = text.find_first_not_of(" \t", pos + 6);
        if (lineStart && eq != std::string::npos && text[eq] == '=') {
            size_t end = text.find_first_of("\r\n", eq);
            text.replace(eq + 1, (end == std::string::npos ? text.size() : end) - (eq + 1), value);
            break;
        }
        pos += 6;
    }
    return Bytes(text.begin(), text.end());
}

struct Item {
    int resource;
    const wchar_t *name;
};

const Item kMultiplayer[] = {{PAY_DINPUT, L"dinput.dll"}};
const Item kSilentPatch[] = {{PAY_SP_EXE, L"CMR2.exe"}, {PAY_SP_DLL, L"SPCMR2.dll"}, {PAY_SP_INI, L"SPCMR2.ini"},
                             {PAY_SP_README, L"SilentPatch-README.TXT"}};
const Item kDgVoodoo[] = {{PAY_DGV_DDRAW, L"DDraw.dll"},
                          {PAY_DGV_D3DIMM, L"D3DImm.dll"},
                          {PAY_DGV_CPL, L"dgVoodooCpl.exe"},
                          {PAY_DGV_CONF, L"dgVoodoo.conf"}};

std::wstring InfoText(const Options &o)
{
    std::wstring t = Tr(L"CMR2 Online — co aktualizator zainstalował w tym folderze\r\n\r\n",
                        L"CMR2 Online — what the updater installed in this folder\r\n\r\n");
    if (o.multiplayer)
        t += Tr(L"* Rozszerzenie multiplayer CMR2 Online: dinput.dll, cmr2net.ini (adres serwera).\r\n"
                L"  W grze: Wiele graczy → „Serwer CMR2 Online”.\r\n",
                L"* CMR2 Online multiplayer extension: dinput.dll, cmr2net.ini (server address).\r\n"
                L"  In the game: Multiplayer → “Serwer CMR2 Online”.\r\n");
    if (o.silentPatch)
        t += std::wstring(Tr(L"* SilentPatch dla Colin McRae Rally 2.0 (autor: Silent / CookiePLMonster): ",
                             L"* SilentPatch for Colin McRae Rally 2.0 (author: Silent / CookiePLMonster): ")) +
             L"CMR2.exe, SPCMR2.dll,\r\n  SPCMR2.ini (Region=" + Upper(o.region) +
             Tr(L", okno bez ramki), SilentPatch-README.TXT.\r\n  Aktualne wersje: ",
                L", borderless window), SilentPatch-README.TXT.\r\n  Current versions: ") +
             L"https://github.com/CookiePLMonster/SilentPatchCMR2\r\n";
    if (o.dgVoodoo)
        t += std::wstring(Tr(L"* dgVoodoo 2.87.5 (autor: Dege): ", L"* dgVoodoo 2.87.5 (author: Dege): ")) +
             L"DDraw.dll, D3DImm.dll, dgVoodooCpl.exe, dgVoodoo.conf.\r\n  " +
             Tr(L"Aktualne wersje: ", L"Current versions: ") +
             L"http://dege.freeweb.hu/ , https://github.com/dege-diosg/dgVoodoo2/releases\r\n";
    t += Tr(L"\r\nOryginalne pliki są w folderze „CMR2Online-kopia”. Aby je przywrócić, uruchom aktualizator\r\n"
            L"i kliknij „Przywróć oryginalne pliki”.\r\n",
            L"\r\nThe original files are in the “CMR2Online-kopia” folder. To restore them, run the updater\r\n"
            L"and click “Restore original files”.\r\n");
    return t;
}

Bytes Utf8Bom(const std::wstring &text)
{
    std::string s = "\xEF\xBB\xBF" + ToUtf8(text);
    return Bytes(s.begin(), s.end());
}

} // namespace

bool IsGameFolder(const std::wstring &folder)
{
    return !folder.empty() && FileExists(Join(folder, L"CMR2.exe"));
}

std::wstring RegistryGameFolder()
{
    std::wstring path = RegistryValue(L"Game_HDPath");
    return IsGameFolder(path) ? path : std::wstring();
}

std::wstring DetectRegion(const std::wstring &folder)
{
    wchar_t value[64] = {};
    GetPrivateProfileStringW(L"SilentPatch", L"Region", L"", value, 64, Join(folder, L"SPCMR2.ini").c_str());
    if (IsRegion(value))
        return Upper(value);

    std::vector<std::wstring> found;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(Join(Join(folder, L"CountrySpecific"), L"*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && IsRegion(fd.cFileName))
                found.push_back(Upper(fd.cFileName));
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    if (found.size() == 1)
        return found[0];

    std::wstring sku = RegistryValue(L"Sku_Type");
    if (IsRegion(sku))
        return Upper(sku);
    return L"EUROPE";
}

std::wstring ReadServerAddress(const std::wstring &folder)
{
    wchar_t value[256] = {};
    GetPrivateProfileStringW(L"server", L"address", L"", value, 256, Join(folder, L"cmr2net.ini").c_str());
    std::wstring s = value;
    size_t comment = s.find(L';');
    if (comment != std::wstring::npos)
        s.resize(comment);
    while (!s.empty() && (s.back() == L' ' || s.back() == L'\t'))
        s.pop_back();
    return s == L"local" ? std::wstring() : s;
}

bool CanWrite(const std::wstring &folder)
{
    HANDLE f = CreateFileW(Join(folder, L"cmr2online-test.tmp").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    CloseHandle(f);
    return true;
}

bool HasBackup(const std::wstring &folder)
{
    return !BackupList(folder).Empty();
}

std::wstring DescribeFolder(const std::wstring &folder)
{
    if (folder.empty())
        return std::wstring(Tr(L"Wskaż folder, w którym jest zainstalowana gra (ten z plikiem CMR2.exe).", L"Choose the folder where the game is installed (the one with CMR2.exe)."));
    if (!DirExists(folder))
        return std::wstring(Tr(L"Taki folder nie istnieje.", L"This folder does not exist."));
    if (!IsGameFolder(folder))
        return std::wstring(Tr(L"W tym folderze nie ma CMR2.exe — wskaż folder, w którym jest zainstalowana gra.", L"There is no CMR2.exe in this folder — choose the folder where the game is installed."));
    auto state = [&](const wchar_t *name, int resource) -> std::wstring {
        Bytes have;
        if (!ReadAll(Join(folder, name), have))
            return std::wstring(Tr(L"brak", L"missing"));
        return have == Payload(resource) ? Tr(L"aktualne", L"up to date") : Tr(L"inna wersja", L"other version");
    };
    Bytes exe;
    ReadAll(Join(folder, L"CMR2.exe"), exe);
    std::wstring t = std::wstring(Tr(L"Znaleziono grę.  CMR2.exe: ", L"Game found.  CMR2.exe: "));
    t += exe == Payload(PAY_SP_EXE) ? Tr(L"z SilentPatchem", L"with SilentPatch") : Tr(L"oryginalny", L"original");
    t += std::wstring(Tr(L"   ·   rozszerzenie CMR2 Online: ", L"   ·   CMR2 Online extension: ")) + state(L"dinput.dll", PAY_DINPUT);
    t += L"   ·   dgVoodoo: " + state(L"DDraw.dll", PAY_DGV_DDRAW);
    if (HasBackup(folder))
        t += std::wstring(Tr(L"   ·   kopia zapasowa: jest", L"   ·   backup: present"));
    return t;
}

Result Install(const std::wstring &folder, const Options &options, const Report &report, std::wstring &error)
{
    if (!IsGameFolder(folder)) {
        error = std::wstring(Tr(L"W tym folderze nie ma CMR2.exe.", L"There is no CMR2.exe in this folder."));
        return Result::NoGame;
    }
    if (!CanWrite(folder)) {
        error = std::wstring(Tr(L"Brak uprawnień do zapisu w folderze gry.", L"No permission to write to the game folder."));
        return Result::AccessDenied;
    }
    std::vector<Item> items;
    if (options.multiplayer)
        items.insert(items.end(), std::begin(kMultiplayer), std::end(kMultiplayer));
    if (options.silentPatch)
        items.insert(items.end(), std::begin(kSilentPatch), std::end(kSilentPatch));
    if (options.dgVoodoo)
        items.insert(items.end(), std::begin(kDgVoodoo), std::end(kDgVoodoo));
    for (const Item &item : items) {
        if (InUse(Join(folder, item.name))) {
            error = std::wstring(Tr(L"Plik ", L"The file ")) + std::wstring(item.name) + std::wstring(Tr(L" jest używany — zamknij grę i spróbuj ponownie.", L" is in use — close the game and try again."));
            return Result::GameRunning;
        }
    }

    BackupList backup(folder);
    for (const Item &item : items) {
        Bytes data = Payload(item.resource);
        if (data.empty()) {
            error = std::wstring(Tr(L"W aktualizatorze brakuje pliku ", L"The updater is missing the file ")) + std::wstring(item.name) + L".";
            return Result::Failed;
        }
        if (item.resource == PAY_SP_INI)
            data = WithRegion(std::move(data), options.region);
        std::wstring target = Join(folder, item.name);
        Bytes old;
        if (ReadAll(target, old) && old == data) {
            report(std::wstring(Tr(L"bez zmian:  ", L"unchanged:  ")) + std::wstring(item.name));
            continue;
        }
        if (!backup.Remember(item.name, error))
            return Result::Failed;
        DWORD r = WriteAll(target, data);
        if (r) {
            error = std::wstring(Tr(L"Nie można zapisać ", L"Cannot write ")) + std::wstring(item.name) + L": " + ErrorText(r);
            return r == ERROR_ACCESS_DENIED ? Result::AccessDenied : Result::Failed;
        }
        report((old.empty() ? Tr(L"dodano:  ", L"added:  ") : Tr(L"zaktualizowano:  ", L"updated:  ")) + std::wstring(item.name));
    }

    if (options.multiplayer) {
        // cmr2net.ini keeps the player's settings (last server address); only
        // created when missing, and the address set when one is given.
        std::wstring ini = Join(folder, L"cmr2net.ini");
        if (!FileExists(ini)) {
            if (!backup.Remember(L"cmr2net.ini", error))
                return Result::Failed;
            DWORD r = WriteAll(ini, Payload(PAY_CMR2NET_INI));
            if (r) {
                error = std::wstring(Tr(L"Nie można zapisać cmr2net.ini: ", L"Cannot write cmr2net.ini: ")) + ErrorText(r);
                return Result::Failed;
            }
            report(std::wstring(Tr(L"dodano:  cmr2net.ini", L"added:  cmr2net.ini")));
        }
        if (!options.serverAddress.empty() && options.serverAddress != ReadServerAddress(folder)) {
            if (!backup.Remember(L"cmr2net.ini", error))
                return Result::Failed;
            if (!WritePrivateProfileStringW(L"server", L"address", options.serverAddress.c_str(), ini.c_str())) {
                error = std::wstring(Tr(L"Nie można zapisać adresu serwera w cmr2net.ini: ", L"Cannot write the server address to cmr2net.ini: ")) + ErrorText(GetLastError());
                return Result::Failed;
            }
            report(std::wstring(Tr(L"adres serwera w cmr2net.ini:  ", L"server address in cmr2net.ini:  ")) + options.serverAddress);
        }
        // Language of the "server address" window in the game.
        if (!options.language.empty()) {
            wchar_t current[16] = {};
            GetPrivateProfileStringW(L"game", L"language", L"", current, 16, ini.c_str());
            if (options.language != current) {
                if (!backup.Remember(L"cmr2net.ini", error))
                    return Result::Failed;
                WritePrivateProfileStringW(L"game", L"language", options.language.c_str(), ini.c_str());
                report(std::wstring(Tr(L"język okienka w grze:  ", L"in-game window language:  ")) + options.language);
            }
        }
    }

    if (options.multiplayer || options.silentPatch || options.dgVoodoo) {
        std::wstring info = Join(folder, kInfoFile);
        Bytes text = Utf8Bom(InfoText(options)), old;
        if (!ReadAll(info, old) || old != text) {
            if (!backup.Remember(kInfoFile, error))
                return Result::Failed;
            WriteAll(info, text);
        }
    }
    return Result::Ok;
}

Result Restore(const std::wstring &folder, const Report &report, std::wstring &error)
{
    BackupList backup(folder);
    if (backup.Empty()) {
        error = std::wstring(Tr(L"Nie ma kopii zapasowej — aktualizator niczego tu jeszcze nie zmieniał.", L"There is no backup — the updater has not changed anything here yet."));
        return Result::Failed;
    }
    if (!CanWrite(folder)) {
        error = std::wstring(Tr(L"Brak uprawnień do zapisu w folderze gry.", L"No permission to write to the game folder."));
        return Result::AccessDenied;
    }
    for (const auto &e : backup.Entries()) {
        if (InUse(Join(folder, e.second))) {
            error = std::wstring(Tr(L"Plik ", L"The file ")) + e.second + std::wstring(Tr(L" jest używany — zamknij grę i spróbuj ponownie.", L" is in use — close the game and try again."));
            return Result::GameRunning;
        }
    }
    const auto entries = backup.Entries();
    for (auto it = entries.rbegin(); it != entries.rend(); ++it) {
        std::wstring target = Join(folder, it->second);
        if (it->first == L'B') {
            if (!CopyFileW(Join(backup.Dir(), it->second).c_str(), target.c_str(), FALSE)) {
                error = std::wstring(Tr(L"Nie można przywrócić ", L"Cannot restore ")) + it->second + L": " + ErrorText(GetLastError());
                return Result::Failed;
            }
            report(std::wstring(Tr(L"przywrócono:  ", L"restored:  ")) + it->second);
        } else if (FileExists(target)) {
            if (!DeleteFileW(target.c_str())) {
                error = std::wstring(Tr(L"Nie można usunąć ", L"Cannot remove ")) + it->second + L": " + ErrorText(GetLastError());
                return Result::Failed;
            }
            report(std::wstring(Tr(L"usunięto:  ", L"removed:  ")) + it->second);
        }
    }
    backup.Clear();
    return Result::Ok;
}

} // namespace updater
