<div align="center">

<img src="docs/images/logo.png" width="96" alt="CMR2 Online">

# CMR2 Online

**Gra przez internet w Colin McRae Rally 2.0** · **Online play for Colin McRae Rally 2.0**

Oryginalna gra na Windows i [OpenCMR2](https://github.com/pablocpas/OpenCMR2) na macOS — razem, na jednym serwerze.<br>
The original game on Windows and [OpenCMR2](https://github.com/pablocpas/OpenCMR2) on macOS — together, on one server.

[![Najnowsza wersja / Latest release](https://img.shields.io/github/v/release/Mateuszn17/Colin-McRae-Rally-2.0---online?label=najnowsza%20wersja%20%2F%20latest&style=flat-square&color=be232d)](https://github.com/Mateuszn17/Colin-McRae-Rally-2.0---online/releases/latest)
[![Windows](https://github.com/Mateuszn17/Colin-McRae-Rally-2.0---online/actions/workflows/windows.yml/badge.svg)](https://github.com/Mateuszn17/Colin-McRae-Rally-2.0---online/actions/workflows/windows.yml)
[![macOS](https://github.com/Mateuszn17/Colin-McRae-Rally-2.0---online/actions/workflows/macos.yml/badge.svg)](https://github.com/Mateuszn17/Colin-McRae-Rally-2.0---online/actions/workflows/macos.yml)
[![Licencja / License: GPLv3](https://img.shields.io/badge/licencja%20%2F%20license-GPLv3-555?style=flat-square)](LICENSE)

**[Polski](#polski)** · **[English](#english)**

</div>

## Pobieranie · Download

<table>
<tr>
<td align="center" width="50%">
<img src="docs/images/server.png" width="56" alt=""> <img src="docs/images/updater.png" width="56" alt=""><br>
<b>Windows</b> — oryginalna gra / original game<br>
<sub>serwer + aktualizator gry · server + game updater</sub><br><br>
<a href="https://github.com/Mateuszn17/Colin-McRae-Rally-2.0---online/releases/latest/download/CMR2-Online-Windows.zip"><img src="https://img.shields.io/badge/Pobierz%20%2F%20Download-Windows-1e5aaa?style=for-the-badge" alt="Pobierz dla Windows / Download for Windows"></a>
</td>
<td align="center" width="50%">
<img src="docs/images/bridge.png" width="56" alt=""><br>
<b>macOS</b> — OpenCMR2<br>
<sub>mostek + instalator · bridge + installer</sub><br><br>
<a href="https://github.com/Mateuszn17/Colin-McRae-Rally-2.0---online/releases/latest/download/CMR2-Online-macOS-OpenCMR2.zip"><img src="https://img.shields.io/badge/Pobierz%20%2F%20Download-macOS-148c7d?style=for-the-badge" alt="Pobierz dla macOS / Download for macOS"></a>
</td>
</tr>
<tr>
<td colspan="2" align="center">
<sub>Zawsze najnowsza wersja · Always the latest version — <a href="https://github.com/Mateuszn17/Colin-McRae-Rally-2.0---online/releases">wszystkie wydania / all releases</a> ·
Potrzebna własna kopia gry · You need your own copy of the game</sub>
</td>
</tr>
</table>

---

<a id="polski"></a>

## Polski

### Co to jest

Colin McRae Rally 2.0 (2000) miał grę sieciową tylko przez DirectPlay — w praktyce w sieci lokalnej.
CMR2 Online pozwala grać przez internet bez VPN-ów i bez zmian w samej grze:

- **jeden serwer, wiele pokojów** — gracze widzą gry z serwera w zwykłym menu gry sieciowej, zakładają
  własne i dołączają z hasłem, tak jak w LAN;
- **oryginalna gra (Windows) i OpenCMR2 (macOS) w jednym pokoju**;
- **stany aut prosto między graczami**, gdy routery na to pozwalają — mniejsze opóźnienie aut
  przeciwników; gdy się nie da albo serwer jest szybszy, wszystko idzie przez serwer;
- polski i angielski w każdym programie.

### Jak to działa

```mermaid
flowchart LR
    subgraph W["Windows"]
        G1["CMR2.exe"] --- D1["dinput.dll<br>(rozszerzenie)"]
    end
    subgraph M["macOS"]
        G2["OpenCMR2"] --- B2["cmr2online-bridge<br>(mostek)"]
    end
    S["cmr2-server.exe<br>pokoje, gracze, hasła"]
    D1 <-->|"UDP"| S
    B2 <-->|"UDP"| S
    D1 <-.->|"stany aut, bezpośrednio"| B2
```

- **Rozszerzenie oryginalnej gry** (`dinput.dll` obok `CMR2.exe`) udaje DirectPlay, z którego gra
  korzysta w trybie wielu graczy. W menu pojawia się połączenie **„Serwer CMR2 Online”**: gra pyta o
  adres serwera, a dalej działa jak w LAN — lista gier, hasło, ustawienia rajdu, start. Instaluje je
  **aktualizator** (`cmr2online-updater.exe`), razem z opcjonalnymi SilentPatchem i dgVoodoo 2, z kopią
  zapasową oryginalnych plików.
- **Serwer** (`cmr2-server.exe`) trzyma pokoje, graczy i hasła, przekazuje wiadomości gry i wybiera
  nowego gospodarza, gdy obecny wyjdzie. Ma okno z pokojami, klientami (ping, straty, rodzaj
  połączenia), obciążeniem sieci i dziennikiem; chowa się do zasobnika. Jeden port UDP (domyślnie
  28700), zabezpieczenia do pracy z publicznym IP ([BEZPIECZENSTWO.md](cmr2-online/docs/BEZPIECZENSTWO.md)).
- **Połączenia bezpośrednie.** Gra pokazuje auta przeciwników tam, gdzie były przy ostatnim
  odebranym stanie (pisana pod LAN, nie wyrównuje opóźnienia). Dlatego serwer przedstawia sobie
  graczy z pokoju, a ich gry przebijają się przez routery (bez przekierowywania portów) i wysyłają
  stany aut prosto do siebie. Co sekundę mierzą ping drogi bezpośredniej i przez serwer i używają
  szybszej. Czat, międzyczasy i ustawienia zawsze idą przez serwer. Gracze w jednym pokoju widzą wtedy
  nawzajem swoje adresy IP — można to wyłączyć (`direct=0`).
- **OpenCMR2 na macOS** dostaje **mostek**: mały program w tle, który dla gry wygląda jak gra w sieci
  lokalnej (`peers` w `opencmr2.ini`), a z serwerem rozmawia jak rozszerzenie z Windows. Działa z
  oficjalnym OpenCMR2 i z wersją z lobby; samej gry nie zmienia.

### Szybki start

1. **Serwer** (jeden komputer z Windows): rozpakuj paczkę Windows, uruchom `server\cmr2-server.exe`,
   zezwól w zaporze. Z internetu: przekieruj na routerze port **UDP 28700** na ten komputer.
2. **Gracz z Windows:** uruchom `player\cmr2online-updater.exe`, wskaż folder gry, zainstaluj.
   W grze: *Wiele graczy → Serwer CMR2 Online* → adres serwera.
3. **Gracz z macOS:** rozpakuj paczkę macOS, uruchom `Install CMR2 Online.command`, wpisz adres serwera.
   W OpenCMR2: gra sieciowa *Internet / LAN*.

Szczegóły: `INSTRUKCJA.txt` w każdej paczce.

### Zawartość repozytorium

| | Folder | Co to jest |
| --- | --- | --- |
| <img src="docs/images/server.png" width="28" alt=""> <img src="docs/images/updater.png" width="28" alt=""> | [`cmr2-online/`](cmr2-online/README.md) | **Windows**: serwer, rozszerzenie oryginalnej gry, aktualizator; wspólny kod protokołu (`common/`) |
| <img src="docs/images/bridge.png" width="28" alt=""> | [`cmr2-online-opencmr2/`](cmr2-online-opencmr2/README.md) | **macOS / OpenCMR2**: mostek i instalator — osobny projekt z własną paczką |
| | `.github/workflows/` | GitHub Actions: budowa, testy i paczki obu części |

Budowanie: Windows — Visual Studio z C++ i CMake ([opis](cmr2-online/README.md)); macOS — Xcode Command
Line Tools, CMake, Ninja ([opis](cmr2-online-opencmr2/README.md)). Nowe wydanie powstaje z tagu `vX.Y`:
GitHub Actions buduje, testuje i dołącza obie paczki do Releases.

### Licencja

Kod projektu: **GNU GPL v3** ([LICENSE](LICENSE)). Cudze składniki mają licencje swoich autorów (opis
pochodzenia i aktualne wersje w plikach `SKAD.md`): ENet (MIT), SilentPatch dla CMR2 (Silent /
CookiePLMonster) i dgVoodoo 2 (Dege) dołączane przez aktualizator, kod sieciowy OpenCMR2 (GPLv3, tylko
testy). Colin McRae Rally 2.0 jest grą i znakiem Codemasters; projekt nie jest z nimi związany.

---

<a id="english"></a>

## English

### What it is

Colin McRae Rally 2.0 (2000) offered network play only through DirectPlay — in practice on a local
network. CMR2 Online lets you play over the internet, with no VPN and no changes to the game itself:

- **one server, many rooms** — players see the server's games in the game's usual network menu, host
  their own and join with a password, just like on a LAN;
- **the original game (Windows) and OpenCMR2 (macOS) in one room**;
- **car states go straight between players** when their routers allow it — less delay on the other
  cars; when that is not possible, or the server is faster, everything goes through the server;
- Polish and English in every program.

### How it works

```mermaid
flowchart LR
    subgraph W["Windows"]
        G1["CMR2.exe"] --- D1["dinput.dll<br>(extension)"]
    end
    subgraph M["macOS"]
        G2["OpenCMR2"] --- B2["cmr2online-bridge<br>(bridge)"]
    end
    S["cmr2-server.exe<br>rooms, players, passwords"]
    D1 <-->|"UDP"| S
    B2 <-->|"UDP"| S
    D1 <-.->|"car states, direct"| B2
```

- **The original game's extension** (`dinput.dll` next to `CMR2.exe`) imitates DirectPlay, which the
  game uses for multiplayer. A **"Serwer CMR2 Online"** connection appears in the menu: the game asks
  for the server address, and from there on it works as on a LAN — game list, password, rally settings,
  start. The **updater** (`cmr2online-updater.exe`) installs it, together with the optional SilentPatch
  and dgVoodoo 2, keeping a backup of the original files.
- **The server** (`cmr2-server.exe`) keeps the rooms, players and passwords, relays the game's messages
  and picks a new host when the current one leaves. Its window shows the rooms, the clients (ping,
  loss, connection type), the network load and a log; it hides to the notification area. One UDP port
  (28700 by default), protections for running on a public IP
  ([BEZPIECZENSTWO.md](cmr2-online/docs/BEZPIECZENSTWO.md), in Polish).
- **Direct connections.** The game shows the other cars where they were in the last state it received
  (written for a LAN, it does not compensate for delay). So the server introduces the players of a
  room to each other, and their games punch through their routers (no port forwarding) and send car
  states straight to each other. Every second they measure the round trip directly and through the
  server, and use the faster one. Chat, split times and settings always go through the server. Players
  of one room then learn each other's IP addresses — this can be turned off (`direct=0`).
- **OpenCMR2 on macOS** gets a **bridge**: a small background program that looks like a LAN game to
  OpenCMR2 (`peers` in `opencmr2.ini`) and talks to the server like the Windows extension. It works with
  the official OpenCMR2 and with the lobby fork, and does not change the game.

### Quick start

1. **Server** (one Windows computer): unpack the Windows package, run `server\cmr2-server.exe`, allow
   it in the firewall. From the internet: forward **UDP port 28700** on the router to this computer.
2. **Windows player:** run `player\cmr2online-updater.exe`, choose the game folder, install. In the
   game: *Multiplayer → "Serwer CMR2 Online"* → server address.
3. **macOS player:** unpack the macOS package, run `Install CMR2 Online.command`, type the server
   address. In OpenCMR2: network game *Internet / LAN*.

Details: `INSTRUCTIONS.txt` in each package.

### What is in this repository

| | Folder | What it is |
| --- | --- | --- |
| <img src="docs/images/server.png" width="28" alt=""> <img src="docs/images/updater.png" width="28" alt=""> | [`cmr2-online/`](cmr2-online/README.md) | **Windows**: server, original-game extension, updater; shared protocol code (`common/`) |
| <img src="docs/images/bridge.png" width="28" alt=""> | [`cmr2-online-opencmr2/`](cmr2-online-opencmr2/README.md) | **macOS / OpenCMR2**: bridge and installer — a separate project with its own package |
| | `.github/workflows/` | GitHub Actions: builds, tests and packages of both parts |

Building: Windows — Visual Studio with C++ and CMake ([details](cmr2-online/README.md), in Polish);
macOS — Xcode Command Line Tools, CMake, Ninja ([details](cmr2-online-opencmr2/README.md), in Polish).
A new release comes from a `vX.Y` tag: GitHub Actions builds, tests and attaches both packages to
Releases.

### License

Project code: **GNU GPL v3** ([LICENSE](LICENSE)). Third-party parts keep their authors' licenses (origin
and current versions in the `SKAD.md` files): ENet (MIT), SilentPatch for CMR2 (Silent /
CookiePLMonster) and dgVoodoo 2 (Dege) shipped by the updater, OpenCMR2's network code (GPLv3, tests
only). Colin McRae Rally 2.0 is a game and trademark of Codemasters; this project is not affiliated
with them.
