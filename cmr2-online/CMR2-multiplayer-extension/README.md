# CMR2 multiplayer extension

Wszystko, co trafia do folderu oryginalnej gry (32-bit, jak `CMR2.exe`).

## cmr2online-updater.exe (dla graczy)

Jeden plik, wszystko w środku. Gracz go uruchamia, wskazuje folder gry i klika
„Zainstaluj / aktualizuj”. Do wyboru:

| Składnik | Pliki | Po co |
| --- | --- | --- |
| Rozszerzenie multiplayer CMR2 Online | `dinput.dll`, `cmr2net.ini` | gra przez serwery CMR2 Online (w grze: Wiele graczy → „Serwer CMR2 Online”) |
| SilentPatch (Silent) | `CMR2.exe`, `SPCMR2.dll`, `SPCMR2.ini`, `SilentPatch-README.TXT` | działanie na Windows 10/11, obraz panoramiczny, okno bez ramki, gra bez płyty |
| dgVoodoo 2 (Dege) | `DDraw.dll`, `D3DImm.dll`, `dgVoodooCpl.exe`, `dgVoodoo.conf` | grafika przez DirectX 11, ustawienia jak u autora projektu |

- Podpowiada folder: z rejestru instalacji gry albo folder, w którym leży aktualizator.
- Region SilentPatcha wykrywa z `CountrySpecific` / istniejącego `SPCMR2.ini` / rejestru.
- Adres serwera (opcjonalnie) wpisuje do `cmr2net.ini`; istniejący `cmr2net.ini` zostaje.
- Zmieniane pliki najpierw kopiuje do `<gra>\CMR2Online-kopia\`; „Przywróć oryginalne pliki”
  cofa wszystko (także usuwa pliki dodane).
- Zapisuje tylko to, co się zmienia (drugie uruchomienie: „bez zmian”).
- Gdy gra jest uruchomiona — prosi o jej zamknięcie. „Program Files” — proponuje ponowne
  uruchomienie jako administrator.
- **Język** (pole w prawym górnym rogu): polski / English, domyślnie według języka Windows; wybór
  zapamiętany w `HKCU\Software\CMR2 Online` i wpisywany do `cmr2net.ini` (`[game] language=`) —
  w tym języku mówi też okienko adresu serwera w grze.
- `--folder "<folder gry>"` — folder podany z wiersza poleceń.

Adres serwera wpisany na stałe w okno (np. dla swojej paczki dla znajomych):
`cmake --preset windows-x86 -DCMR2_DEFAULT_SERVER=serwer.example.com`.

## Katalogi

| Katalog | Co zawiera |
| --- | --- |
| `dinput/` | `dinput.dll`: przekierowuje `ole32!CoCreateInstance` gry i podaje jej imitację DirectPlay, która rozmawia z `cmr2-server`; okienko „Adres serwera”; szablon `cmr2net.ini` |
| `updater/` | aktualizator: okno (`updater_main.cpp`), instalacja i przywracanie (`installer.cpp`), pliki w zasobach (`payload.rc.in`) |
| `third_party/silentpatch-cmr2/` | SilentPatch dla CMR2 — skąd i gdzie nowsze wersje: [SKAD.md](third_party/silentpatch-cmr2/SKAD.md) |
| `third_party/dgvoodoo2/` | dgVoodoo 2.87.5 (x86) — skąd i gdzie nowsze wersje: [SKAD.md](third_party/dgvoodoo2/SKAD.md) |
| `win/` | deklaracje DirectPlay, log, bezpieczny odczyt pamięci (wspólne dla DLL-i) |
| `tools/m0-probe/` | sonda z etapu M0 (loguje wywołania DirectPlay gry) |
| `tests/` | `cmr2net` (DLL jak w grze, przez prawdziwy serwer), `updater` (instalacja i przywracanie na udawanym folderze gry), `m0_probe` |

Nowa wersja SilentPatcha lub dgVoodoo: podmień pliki w `third_party/...` (opis w `SKAD.md`)
i zbuduj ponownie — trafią do aktualizatora.
