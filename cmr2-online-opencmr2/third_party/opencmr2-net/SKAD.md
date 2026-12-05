# Kod sieciowy OpenCMR2 (tylko testy)

Pliki z [OpenCMR2](https://github.com/pablocpas/OpenCMR2) (autor: pablocpas i współtwórcy),
commit `47667cb07964f0cbe1fdee46fbbfa26b8cb28e6e` (ten sam, na którym opiera się wersja z lobby, [prbartosh/cmr2](https://github.com/prbartosh/cmr2)):

| Plik | W OpenCMR2 |
| --- | --- |
| `net/net_session.cpp`, `net/net_session.h`, `net/net_wire.h`, `net/enet_platform.h` | `src/net/` |
| `port/net.h`, `port/types.h` | `src/port/` |

Licencja: **GNU GPL v3** (`LICENSE-GPLv3.txt`).

Służą wyłącznie testom (`tests/bridge_test.cpp`): ich `net::Session` gra rolę gry OpenCMR2, z którą
rozmawia mostek. Do mostka (`cmr2online-bridge`) i do paczki dla graczy **nie** trafiają — mostek
mówi protokołem LAN OpenCMR2 przez własną implementację (`bridge/opencmr2_lan.h`).

Aktualne wersje: <https://github.com/pablocpas/OpenCMR2> (`src/net`, `src/port`).
