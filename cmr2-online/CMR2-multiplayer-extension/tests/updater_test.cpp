// The updater's install / restore on a made-up game folder (the files come from
// the same resources as in cmr2online-updater.exe).
#include "installer.h"
#include "lang.h"
#include "payload.h"

#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

static int g_failures = 0;
#define CHECK(cond, ...)                                                                                               \
    do {                                                                                                               \
        bool checkOk_ = (cond);                                                                                        \
        printf(checkOk_ ? "ok   " : "FAIL ");                                                                          \
        printf(__VA_ARGS__);                                                                                           \
        printf("\n");                                                                                                  \
        if (!checkOk_)                                                                                                 \
            ++g_failures;                                                                                              \
    } while (0)

static std::string Read(const std::wstring &path)
{
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return "<missing>";
    std::string s(GetFileSize(f, nullptr), '\0');
    DWORD n = 0;
    if (!s.empty())
        ReadFile(f, &s[0], DWORD(s.size()), &n, nullptr);
    CloseHandle(f);
    return s;
}

static void Write(const std::wstring &path, const std::string &text)
{
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD n = 0;
    WriteFile(f, text.data(), DWORD(text.size()), &n, nullptr);
    CloseHandle(f);
}

static std::string Resource(int id)
{
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10));
    HGLOBAL h = r ? LoadResource(nullptr, r) : nullptr;
    const char *p = h ? (const char *)LockResource(h) : nullptr;
    return p ? std::string(p, SizeofResource(nullptr, r)) : std::string();
}

static bool Exists(const std::wstring &path)
{
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

static void RemoveTree(const std::wstring &dir)
{
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            std::wstring name = fd.cFileName;
            if (name == L"." || name == L"..")
                continue;
            std::wstring p = dir + L"\\" + name;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                RemoveTree(p);
            else
                DeleteFileW(p.c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir.c_str());
}

int main()
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    cmr2::SetLang(cmr2::Lang::Polish); // the checks below look for Polish report lines
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    std::wstring game = std::wstring(tmp) + L"cmr2online-updater-test";
    RemoveTree(game);
    CreateDirectoryW(game.c_str(), nullptr);
    CreateDirectoryW((game + L"\\CountrySpecific").c_str(), nullptr);
    CreateDirectoryW((game + L"\\CountrySpecific\\POLAND").c_str(), nullptr);
    std::vector<std::wstring> lines;
    auto report = [&](const std::wstring &line) {
        lines.push_back(line);
        wprintf(L"     %ls\n", line.c_str());
    };
    std::wstring error;
    const std::string originalIni = "[server]\r\naddress=1.2.3.4\r\n[log]\r\nlevel=2\r\n";

    CHECK(!updater::IsGameFolder(game), "empty folder is not a game folder");
    CHECK(updater::Install(game, updater::Options(), report, error) == updater::Result::NoGame, "install refused");

    Write(game + L"\\CMR2.exe", "original game exe");
    Write(game + L"\\cmr2net.ini", originalIni);
    CHECK(updater::IsGameFolder(game) && updater::CanWrite(game), "game folder found, writable");
    CHECK(updater::DetectRegion(game) == L"POLAND", "region from CountrySpecific: POLAND");
    CHECK(updater::ReadServerAddress(game) == L"1.2.3.4", "server address read from cmr2net.ini");

    updater::Options o;
    o.serverAddress = L"serwer.example.com:28700";
    o.region = L"POLAND";
    o.language = L"en";
    CHECK(updater::Install(game, o, report, error) == updater::Result::Ok, "install everything (%ls)", error.c_str());
    CHECK(Read(game + L"\\dinput.dll") == Resource(PAY_DINPUT) && Resource(PAY_DINPUT).size() > 100000,
          "dinput.dll installed");
    CHECK(Read(game + L"\\CMR2.exe") == Resource(PAY_SP_EXE), "CMR2.exe replaced by SilentPatch's");
    CHECK(Read(game + L"\\DDraw.dll") == Resource(PAY_DGV_DDRAW) && Exists(game + L"\\D3DImm.dll") &&
              Exists(game + L"\\dgVoodooCpl.exe") && Exists(game + L"\\dgVoodoo.conf"),
          "dgVoodoo installed");
    CHECK(Read(game + L"\\SPCMR2.ini").find("Region=POLAND") != std::string::npos, "SPCMR2.ini: Region=POLAND");
    std::string ini = Read(game + L"\\cmr2net.ini");
    CHECK(ini.find("address=serwer.example.com:28700") != std::string::npos && ini.find("level=2") != std::string::npos,
          "cmr2net.ini kept, only the address changed");
    CHECK(ini.find("language=en") != std::string::npos, "cmr2net.ini: language of the in-game window");
    CHECK(Read(game + L"\\CMR2Online-kopia\\CMR2.exe") == "original game exe", "original CMR2.exe backed up");
    CHECK(updater::HasBackup(game), "backup list present");
    wprintf(L"     %ls\n", updater::DescribeFolder(game).c_str());

    lines.clear();
    o.region = L"EUROPE";
    CHECK(updater::Install(game, o, report, error) == updater::Result::Ok, "install again");
    size_t unchanged = 0;
    for (const std::wstring &l : lines)
        unchanged += l.rfind(L"bez zmian", 0) == 0;
    CHECK(unchanged + 1 == lines.size() && Read(game + L"\\SPCMR2.ini").find("Region=EUROPE") != std::string::npos,
          "second run: only SPCMR2.ini (region) changes, %zu files unchanged", unchanged);

    cmr2::SetLang(cmr2::Lang::English);
    lines.clear();
    CHECK(updater::Install(game, o, report, error) == updater::Result::Ok && !lines.empty() &&
              lines[0].rfind(L"unchanged:", 0) == 0 && updater::DescribeFolder(game).rfind(L"Game found.", 0) == 0,
          "English: report and folder description in English");
    cmr2::SetLang(cmr2::Lang::Polish);

    {
        // The running game holds its files: nothing changes, clear message.
        HANDLE busy = CreateFileW((game + L"\\dinput.dll").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                  OPEN_EXISTING, 0, nullptr);
        CHECK(updater::Install(game, o, report, error) == updater::Result::GameRunning,
              "file in use -> close the game (%ls)", error.c_str());
        CloseHandle(busy);
    }

    lines.clear();
    CHECK(updater::Restore(game, report, error) == updater::Result::Ok, "restore (%ls)", error.c_str());
    CHECK(Read(game + L"\\CMR2.exe") == "original game exe", "original CMR2.exe back");
    CHECK(Read(game + L"\\cmr2net.ini") == originalIni, "original cmr2net.ini back");
    CHECK(!Exists(game + L"\\dinput.dll") && !Exists(game + L"\\DDraw.dll") && !Exists(game + L"\\SPCMR2.dll") &&
              !Exists(game + L"\\CMR2Online-zainstalowano.txt"),
          "added files removed");
    CHECK(!Exists(game + L"\\CMR2Online-kopia") && !updater::HasBackup(game), "backup folder removed");
    CHECK(updater::Restore(game, report, error) == updater::Result::Failed, "nothing more to restore");

    RemoveTree(game);
    printf("%s\n", g_failures ? "FAILED" : "PASSED");
    return g_failures ? 1 : 0;
}
