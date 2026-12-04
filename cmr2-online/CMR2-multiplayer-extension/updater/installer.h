// What the updater does to a game folder, without the window (also used by
// updater_test). The files come from the resources of the running exe
// (payload.rc.in).
//
// Every file is written only when its content changes. Before a file of the
// game is replaced for the first time, the original goes to
// "<game>\CMR2Online-kopia\"; files that did not exist are listed there too,
// so Restore() brings the folder back to how it was.
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace updater {

struct Options {
    bool multiplayer = true; // dinput.dll + cmr2net.ini
    bool silentPatch = true; // CMR2.exe + SPCMR2.dll + SPCMR2.ini
    bool dgVoodoo = true;    // DDraw.dll + D3DImm.dll + dgVoodooCpl.exe + dgVoodoo.conf
    std::wstring serverAddress; // empty = leave cmr2net.ini as it is
    std::wstring region;        // SilentPatch Region= (POLAND, EUROPE, AMERICA, JAPAN)
    std::wstring language;      // "pl" / "en" for the in-game window (cmr2net.ini [game] language=); empty = leave
};

enum class Result { Ok, NoGame, AccessDenied, GameRunning, Failed };

using Report = std::function<void(const std::wstring &line)>;

extern const wchar_t *const kBackupDir; // "CMR2Online-kopia"
extern const wchar_t *const kRegions[4];

bool IsGameFolder(const std::wstring &folder); // has CMR2.exe

// One line about what is in the folder now (for the window).
std::wstring DescribeFolder(const std::wstring &folder);

// Region of the installed game: existing SPCMR2.ini, else the only folder in
// CountrySpecific, else the registry (Sku_Type), else EUROPE.
std::wstring DetectRegion(const std::wstring &folder);

// address= from cmr2net.ini in the folder (empty if none).
std::wstring ReadServerAddress(const std::wstring &folder);

// Game folder from the registry (Codemasters\Colin McRae Rally 2\Game_HDPath).
std::wstring RegistryGameFolder();

// Can this process write into the folder? (Program Files needs administrator.)
bool CanWrite(const std::wstring &folder);

bool HasBackup(const std::wstring &folder);

Result Install(const std::wstring &folder, const Options &options, const Report &report, std::wstring &error);
Result Restore(const std::wstring &folder, const Report &report, std::wstring &error);

} // namespace updater
