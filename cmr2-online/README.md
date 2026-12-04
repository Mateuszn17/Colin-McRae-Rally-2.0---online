# CMR2 Online (nazwa robocza)

Serwer gier sieciowych dla Colin McRae Rally 2.0 — oryginalnej gry (PC, 2000) i portu
[OpenCMR2](https://github.com/pablocpas/OpenCMR2). Jeden serwer z jednym portem UDP, wiele pokojów;
gracze widzą gry w oryginalnym menu i dołączają z hasłem, tak jak w LAN.

Stan: **wersja 1.0** — serwer z oknem, aktualizator gry dla graczy (Windows); polski i angielski.
Gracze OpenCMR2 (macOS) dołączają przez osobny projekt `cmr2-online-opencmr2` (w tym samym repozytorium, obok `cmr2-online`).

## Katalogi

| Katalog | Co zawiera |
| --- | --- |
| [CMR2-server](CMR2-server/README.md) | `cmr2-server.exe` — serwer z oknem i ikoną w zasobniku; `cmr2-server-console.exe` — ten sam bez okna |
| [CMR2-multiplayer-extension](CMR2-multiplayer-extension/README.md) | rozszerzenie oryginalnej gry (`dinput.dll`) i `cmr2online-updater.exe` (rozszerzenie + SilentPatch + dgVoodoo jednym programem) |
| [OpenCMR2-multiplayer-extension](OpenCMR2-multiplayer-extension/README.md) | odsyłacz: OpenCMR2 / macOS jest w osobnym projekcie `cmr2-online-opencmr2` |
| `common` | wspólne dla wszystkich: protokół, logika pokojów, sesja klienta (`core`), transport ENet (`net`), języki (`ui/lang.h`), ENet 1.3.18 (MIT) |
| `docs` | wyniki i opisy etapów; `docs/release` — instrukcje i licencje dołączane do paczki |

- [PROJEKT.md](PROJEKT.md) — dokument projektowy: cel, architektura, protokół, etapy.
- [docs/BEZPIECZENSTWO.md](docs/BEZPIECZENSTWO.md) — bezpieczeństwo serwera z publicznym IP i graczy.
- [docs/wersja-1.0.md](docs/wersja-1.0.md) — co jest w wersji 1.0 (także serwer dla OpenCMR2).
- [docs/M0-wyniki.md](docs/M0-wyniki.md) — co gra robi z DirectPlay (test w LAN); dalej
  [M0](docs/M0.md), [M1](docs/M1.md), [M2](docs/M2.md).

## Budowanie (Windows, Visual Studio 2022/2026 z C++ i CMake)

```
cmake --preset windows-x86 && cmake --build --preset windows-x86 && ctest --preset windows-x86
cmake --preset windows-x64 && cmake --build --preset windows-x64 && ctest --preset windows-x64
```

Pierwsze w wierszu poleceń „x64_x86 Cross Tools” (rozszerzenie gry, aktualizator, wszystkie
testy), drugie w „x64 Native Tools” (64-bitowy serwer). Wyniki w `build/<preset>/bin`.
W Visual Studio: „Otwórz folder” i wybór konfiguracji `windows-x86` / `windows-x64`.

Paczka wydania: `powershell -File tools\package-windows.ps1 -Version 1.0` (po zbudowaniu obu
konfiguracji) daje `dist/cmr2online-<wersja>.zip`: `server\` (cmr2-server.exe,
cmr2-server-console.exe), `player\` (cmr2online-updater.exe), instrukcje z `docs/release`, licencje.
To samo robi GitHub Actions (`.github/workflows/windows.yml` w katalogu głównym repozytorium) przy
każdej zmianie; z tagiem `v1.0` paczka trafia do wydania na GitHubie.

Do gry potrzebna jest własna kopia Colin McRae Rally 2.0.

## Licencja

Kod projektu: GPLv3 ([LICENSE](../LICENSE)). Pliki w `third_party/` i `common/third_party/` mają
licencje swoich autorów (ENet: MIT; SilentPatch i dgVoodoo: patrz `SKAD.md` w ich katalogach).
