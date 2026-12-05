# CMR2 Online dla OpenCMR2

Dopięcie [OpenCMR2](https://github.com/pablocpas/OpenCMR2) do serwerów **CMR2 Online**
(projekt `cmr2-online`: serwer dla Windows i rozszerzenie oryginalnej gry). Docelowo macOS;
działa z oficjalnym OpenCMR2 i z wersją dla macOS z lobby i kodami gier
([prbartosh/cmr2](https://github.com/prbartosh/cmr2)), bez zmian w samej grze.

Dzięki temu w jednym pokoju na serwerze mogą grać: oryginalna gra na Windows (z aktualizatorem
CMR2 Online) i OpenCMR2 na Macu.

## Jak to działa

OpenCMR2 ma tryb sieci „Internet / LAN (UDP)”: gospodarzem jest gra jednego z graczy, a gry
szuka się w sieci lokalnej i pod adresami z `[net] peers` w `opencmr2.ini`. Ten projekt to
**mostek** (`cmr2online-bridge`), który działa w tle na komputerze gracza pod `127.0.0.1:28710`
i rozmawia z grą jej własnym protokołem LAN, a z serwerem protokołem CMR2 Online:

| Sytuacja | Co robi mostek |
| --- | --- |
| gra szuka gier | odpowiada pokojami z serwera, jak gry w LAN |
| gra dołącza | dołącza do pokoju na serwerze i dla gry jest gospodarzem sesji LAN; pozostali gracze są „maszynami” tej sesji |
| gra zakłada grę | widzi to (pyta port gry) i otwiera pokój na serwerze; każda maszyna, która dołącza, dostaje osobne połączenie z grą, więc gra widzi zwykłych graczy LAN i sama sprawdza ich hasło |
| gospodarz pokoju wychodzi i serwer wybiera ten komputer | gra przejmuje rolę gospodarza (jej własna migracja), pozostali gracze wracają do niej przez mostek |
| serwer znika | gra dostaje „utratę sesji” |

Wiadomości gry z serwera przechodzą przez ten sam filtr co w `dinput.dll` (`game_messages.cpp`).
Mostek łączy się z serwerem tylko wtedy, gdy gra używa sieci, i rozłącza się minutę później.
Stany aut idą prosto do innych graczy (mostków i gier na Windows), gdy routery na to pozwalają —
połączenia bezpośrednie z `cmr2-online` (`docs/wersja-1.0.md`); `[bridge] direct = 0` wyłącza.

Wymaga serwera CMR2 Online **1.0** (pokoje „gospodarz sprawdza hasło” dla gier zakładanych w
OpenCMR2).

## Zgodność z wersją z lobby ([prbartosh/cmr2](https://github.com/prbartosh/cmr2))

- ten sam protokół LAN (protokół 1) co w oficjalnym OpenCMR2 — sprawdzone w kodzie obu;
- instalator zmienia w `opencmr2.ini` tylko `[net] peers` (dopisuje `127.0.0.1:28710`); ustawienia
  lobby, relay i grafiki zostają;
- port mostka 28710 jest poza portami OpenCMR2 (28620) i lobby (28630–28694);
- kody gier (lobby) działają dalej; obie drogi (kod gry, serwer CMR2 Online) mogą być używane
  na zmianę.

## Katalogi

| Katalog | Co zawiera |
| --- | --- |
| `bridge/` | mostek: protokół LAN OpenCMR2 (`opencmr2_lan.h`), logika (`bridge.cpp`), program (`main.cpp`) |
| `updater/macos/` | `Install CMR2 Online.command` — instalator / aktualizator / deinstalator dla macOS |
| `tests/` | `bridge` (sesje sieciowe OpenCMR2 + prawdziwy serwer), `installer_check.sh` (instalator na atrapach macOS), `game_check.py` (prawdziwe gry OpenCMR2 przez serwer) |
| `third_party/cmr2-online-common/` | kopia `cmr2-online/common` (protokół, sesja klienta, ENet) — [SKAD.md](third_party/cmr2-online-common/SKAD.md) |
| `third_party/opencmr2-net/` | kod sieciowy OpenCMR2 (GPLv3) — **tylko do testów** — [SKAD.md](third_party/opencmr2-net/SKAD.md) |
| `tools/` | `package-macos.sh` (paczka na Macu), `sync-common.ps1` (odświeżenie kopii `common`) |
| `docs/release/` | instrukcje dołączane do paczki |
| `../.github/workflows/macos.yml` | (w katalogu głównym repozytorium) budowanie i testy na Macu w GitHub Actions, paczka do pobrania |

## Budowanie

**macOS** (Xcode Command Line Tools, `brew install cmake ninja`):

```
bash tools/package-macos.sh 1.0
```

daje `dist/cmr2online-opencmr2-macos-1.0.zip` (mostek uniwersalny: Apple silicon + Intel).
Bez Maca: GitHub Actions robi to samo po wypchnięciu repozytorium (Actions → Artifacts; z tagiem
`v1.0` także w Releases).

**Windows** (rozwój i testy; wiersz poleceń „x64 Native Tools” Visual Studio):

```
cmake --preset windows-x64 && cmake --build --preset windows-x64 && ctest --preset windows-x64
```

Mostek działa też na Windows i Linuksie (np. z OpenCMR2 dla Windows), ale paczka i instalator są
na razie tylko dla macOS.

## Testy

`ctest` uruchamia:

**`bridge`** (`tests/bridge_test.cpp`): prawdziwy serwer CMR2 Online, trzy „gry” OpenCMR2 (ich
własny kod sieciowy) z mostkami i „gracze z Windows” jak `dinput.dll`:

1. gracz z Windows zakłada grę z hasłem, OpenCMR2 widzi ją, złe hasło → odmowa, dobre → wchodzi;
   gracze widzą się nawzajem, stany aut i wiadomości przechodzą w obie strony;
2. OpenCMR2 zakłada grę: pokój pojawia się na serwerze z hasłem, gracz z Windows i drugi OpenCMR2
   dołączają (hasło sprawdza gra), wiadomości między wszystkimi;
3. gospodarz z Windows wychodzi: gra OpenCMR2 dostaje NET_SYS_HOST i jest gospodarzem, nowy gracz
   z Windows dołącza do niej;
4. serwer znika: dołączona gra OpenCMR2 dostaje NET_SYS_SESSIONLOST.

**`installer`** (macOS i Linux; `tests/installer_check.sh`): instalator `.command` w zmyślonym
katalogu domowym, z atrapami `osascript` / `launchctl` / `defaults` i świeżo zbudowanym mostkiem —
instalacja (po polsku, z ustawieniami lobby w `opencmr2.ini`), aktualizacja, zły adres,
anulowanie, po angielsku, odinstalowanie (plik jak przed instalacją), brak `opencmr2.ini`. Na Macu
(GitHub Actions) działa na systemowym bash 3.2 i awk / sed z BSD. Ręcznie, także w Git Bash:
`bash tests/installer_check.sh [mostek]`.

**Gra prawdziwego OpenCMR2** (`tests/game_check.py`, ręcznie, bo potrzebuje zbudowanego OpenCMR2 i
danych gry): dwa lub więcej procesów gry (bezekranowa sonda `tests/stage_probe` z OpenCMR2)
przechodzi prawdziwe menu gry sieciowej — pierwsza zakłada grę, pozostałe szukają i dołączają —
a każda zna tylko swój mostek (`peers`, bez rozgłaszania w LAN). Potem jadą 500 klatek odcinka;
test przechodzi, gdy każda gra widzi wszystkie auta i cudze auta się poruszają.

```
python3 tests/game_check.py --probe ../OpenCMR2/build/<preset>/tests/stage_probe     --data "<dane gry>" --bridge build/<preset>/bin/cmr2online-bridge     --server-exe cmr2-server-console.exe        # albo --server ADRES:PORT (np. serwer na PC w LAN)
    [--players 3] [--direct]                    # --direct: ta sama gra przez zwykły LAN, bez mostków
```

Wynik na Windows (3 grudnia 2026, OpenCMR2 dla Windows, polskie dane gry): wersja z lobby — 2 i 3
graczy, oficjalny OpenCMR2 — 2 graczy: wszystkie przeszły; bez serwera test się nie udaje (sprawdzone).

Mostek z `--verbose` (albo `verbose = 1` w `[bridge]`) zapisuje też połączenia gry i ruch co 5 s.

Nie sprawdzone tu: działanie na prawdziwym macOS (brak Maca — sprawdza to GitHub Actions: budowa,
`bridge`, `installer`; okna `osascript` i `launchctl` na żywo tylko na Macu) i gra mieszana z
oryginalną grą na Windows przez menu obu gier (ta sama droga na serwerze sprawdzona w `bridge`).

## Licencja

Kod projektu: GPLv3 ([LICENSE](../LICENSE)). `third_party/opencmr2-net` (tylko testy): GPLv3, autorzy
OpenCMR2; `third_party/cmr2-online-common`: kopia `cmr2-online/common` (ENet: MIT).
