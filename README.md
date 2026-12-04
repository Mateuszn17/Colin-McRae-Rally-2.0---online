# CMR2 Online

Gra przez internet w **Colin McRae Rally 2.0** — w oryginalną grę na Windows i w
[OpenCMR2](https://github.com/pablocpas/OpenCMR2) na macOS, także razem w jednym pokoju.
Jeden serwer, wiele pokojów; gracze widzą gry w zwykłym menu gry sieciowej i dołączają z hasłem,
tak jak w LAN. Gra nie jest zmieniana — dopinamy się do niej z zewnątrz.

*Online play for Colin McRae Rally 2.0: the original game on Windows and OpenCMR2 on macOS, on one
server with rooms. English instructions are in the packages (`INSTRUCTIONS.txt`).*

## Pobieranie

Gotowe paczki są w **[Releases](../../releases)**:

| Paczka | Dla kogo | Co zawiera |
| --- | --- | --- |
| `cmr2online-<wersja>.zip` | Windows | `server\cmr2-server.exe` — serwer (okno, ikona w zasobniku); `player\cmr2online-updater.exe` — aktualizator oryginalnej gry dla graczy |
| `cmr2online-opencmr2-macos-<wersja>.zip` | macOS + OpenCMR2 | `Install CMR2 Online.command` — instalator mostka dla OpenCMR2 (oficjalnego i wersji z lobby) |

Każda paczka ma instrukcję po polsku i po angielsku. Do gry potrzebna jest własna kopia
Colin McRae Rally 2.0.

## Części repozytorium

| Folder | Co to jest |
| --- | --- |
| [`cmr2-online/`](cmr2-online/README.md) | **Windows**: serwer, rozszerzenie oryginalnej gry (`dinput.dll`, imitacja DirectPlay) i aktualizator gry; wspólny kod protokołu (`common/`) |
| [`cmr2-online-opencmr2/`](cmr2-online-opencmr2/README.md) | **macOS / OpenCMR2**: mostek `cmr2online-bridge` działający w tle przy grze i instalator; osobny projekt z własną paczką, nie zmienia nic w części Windows |
| `.github/workflows/` | GitHub Actions: `windows.yml` i `macos.yml` budują, testują i pakują swoją część |

Serwer jest tylko dla Windows; gracze OpenCMR2 łączą się z tym samym serwerem.

## Wydanie nowej wersji

1. Zmiany wypchnięte do gałęzi `main` — Actions buduje i testuje obie części (zakładka **Actions**).
2. Tag z numerem wersji, np. `git tag v1.0` i `git push origin v1.0` — Actions buduje obie paczki i
   dołącza je do wydania `v1.0` w **Releases**.

## Budowanie u siebie

- Windows: [cmr2-online/README.md](cmr2-online/README.md#budowanie-windows-visual-studio-20222026-z-c-i-cmake)
  (Visual Studio z C++ i CMake).
- macOS: [cmr2-online-opencmr2/README.md](cmr2-online-opencmr2/README.md#budowanie)
  (Xcode Command Line Tools, CMake, Ninja).

## Licencja

Kod projektu jest na licencji **GNU GPL v3** ([LICENSE](LICENSE)). Pliki cudzych projektów mają
licencje swoich autorów — opis pochodzenia i odnośniki do aktualnych wersji są w plikach `SKAD.md`:

- ENet (MIT) — `cmr2-online/common/third_party/enet`,
- SilentPatch dla CMR2 (Silent / CookiePLMonster) i dgVoodoo 2 (Dege) — dołączane przez aktualizator,
  `cmr2-online/CMR2-multiplayer-extension/third_party`,
- kod sieciowy OpenCMR2 (GPLv3, tylko do testów) — `cmr2-online-opencmr2/third_party/opencmr2-net`.

Colin McRae Rally 2.0 jest znakiem i grą Codemasters; ten projekt nie jest z nimi związany.
