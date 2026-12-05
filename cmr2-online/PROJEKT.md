# CMR2 Online — serwer gier sieciowych dla Colin McRae Rally 2.0

> Dokument projektowy, wersja robocza. Nazwa projektu jest robocza.

## 1. Cel

Jeden publiczny serwer, na którym gracze **zakładają i znajdują gry** w Colin McRae Rally 2.0,
bez VPN-ów, przekierowywania portów u graczy i bez zmieniania pliku `CMR2.exe`.

- Działa z **oryginalną grą** (PC, 2000; m.in. wydanie CD Projekt) — przez podrzucony do folderu
  gry plik DLL.
- Działa z **[OpenCMR2](https://github.com/pablocpas/OpenCMR2)** — przez dodatkowy tryb jego
  warstwy sieciowej, tak aby port mógł być dalej rozwijany i przenoszony na kolejne platformy.
- Jeden serwer obsługuje **wiele gier (pokojów) i wielu graczy naraz**.
- Na serwerze otwarty jest **jeden port UDP**; gracze nie otwierają niczego.
- Serwer to **skompilowany program dla Windowsa** (`cmr2-server.exe`), uruchamiany na dowolnym
  komputerze z Windowsem. Wersja na Linuksa/Dockera później.
- Modyfikację klienta instaluje **mały skrypt**, który pokazuje okno wyboru folderu gry i sam
  rozpoznaje, czy to oryginalny Colin, czy OpenCMR2.

### Poza zakresem (na razie)

- Serwer nie gra i nie liczy fizyki. Każdy samochód jest liczony u swojego gracza, jak w oryginale.
- Brak kont, rankingów i ochrony przed oszustwami.
- Brak pośredniczenia w grze między różnymi wersjami danych gry (np. różne łatki) — wszyscy w
  pokoju muszą mieć zgodną wersję.

## 2. Scenariusz

Trzech graczy (A, B, C) i jeden serwer `rally.example.org`.

1. **A zakłada grę.** W menu sieci gry wybiera połączenie **„Serwer CMR2”**, wpisuje adres
   serwera, wybiera „Utwórz grę”, podaje nazwę i hasło, ustawia rajd — dokładnie te same ekrany
   co w oryginale. Pokój powstaje na serwerze. Dla gry A jest hostem.
2. **B i C dołączają.** Wybierają to samo połączenie i wpisują ten sam adres. Widzą **listę gier
   z serwera** w oryginalnym menu, wybierają grę A, wpisują hasło.
3. **Gra.** Wiadomości gry idą przez serwer do pozostałych graczy w pokoju; stany aut — prosto
   między graczami, gdy routery na to pozwalają (połączenia bezpośrednie, od wersji 1.0). A dalej
   prowadzi grę (wybór etapów, start), jak w oryginale.
4. **Ktoś wychodzi.** Gdy wyjdzie gracz — pozostali dostają standardowy komunikat. Gdy wyjdzie
   host — serwer wskazuje nowego hosta (najdłużej obecny gracz), a gra obsługuje to sama, bo
   oryginał ma migrację hosta wbudowaną.

Równolegle na tym samym serwerze mogą istnieć inne pokoje innych graczy.

## 3. Jak to działa w oryginale (z dekompilacji)

Źródło: [CMR2Decomp](https://github.com/pablocpas/CMR2Decomp) (adresy funkcji z `CMR2.exe`).

- Sieć to **DirectPlay 4** (DirectX 6/7), tworzony przez COM:
  `CoCreateInstance(CLSID_DirectPlay, …, IID_IDirectPlay4A)` w `CGame::CreateDirectPlay`
  (0x004aaaf0) oraz `CLSID_DirectPlayLobby` / `IID_IDirectPlayLobby3A` w
  `CGame::CreateDirectPlayLobby` (0x004aab60). `CMR2.exe` **nie importuje `dplayx.dll`** —
  z `ole32.dll` importuje `CoInitialize`, `CoCreateInstance`, `CoUninitialize`.
- Menu połączeń w grze to lista z `EnumConnections` (do 10 pozycji, `CGame::m_connections`).
  Każda pozycja to „service provider” DirectPlay (TCP/IP, IPX, modem, …).
- Sesja zakładana jest w `Network_HostNamedSession` (0x004a0ec0) z flagami `0x2064`
  (`DIRECTPLAYPROTOCOL | KEEPALIVE | JOINDISABLED | MIGRATEHOST`) — model **peer-to-peer
  z hostem i migracją hosta**. Sesja powstaje z zablokowanym dołączaniem; host zdejmuje
  `JOINDISABLED` przez `SetSessionDesc` po zatwierdzeniu ustawień i zakłada je z powrotem
  na start rajdu (potwierdzone w M0).
  W opisie sesji (`DPSESSIONDESC2`) gra trzyma nazwę, hasło, liczbę graczy i ustawienia gry
  w polach `dwUser1..4`.
- Każdy samochód jest symulowany lokalnie; przez sieć idą m.in. stany aut, gotowość, międzyczasy,
  czasy etapów (`NetPlayers.cpp`, `NetRace.cpp`).

### Używane metody `IDirectPlay4A`

Wywołania przez tablicę metod znalezione w dekompilacji:

| Offset | Metoda | Gdzie |
| --- | --- | --- |
| 0x10 | `Close` | zamknięcie sesji |
| 0x30 | `EnumPlayers` | lista graczy |
| 0x34 | `EnumSessions` | lista gier (asynchronicznie) |
| 0x58 | `GetSessionDesc` | odczyt opisu sesji |
| 0x60 | `Open` | `DPOPEN_CREATE` (załóż) / `DPOPEN_JOIN` (dołącz) |
| 0x68 | `Send` | wysyłanie wiadomości |
| 0x74 | `SetPlayerData` | dane gracza |
| 0x7c | `SetSessionDesc` | zmiana opisu sesji (np. ustawień) |
| 0x8c | `EnumConnections` | menu połączeń |
| 0x98 | `InitializeConnection` | wybór połączenia |

Do tego `CreatePlayer`, `DestroyPlayer`, `Receive` i `Release`. **M0 potwierdził, że to
pełna lista** (13 metod); `Send` idzie zawsze do wszystkich graczy. Szczegóły, kolejność
wywołań i rodzaje wiadomości gry: [docs/M0-wyniki.md](docs/M0-wyniki.md).

Komunikaty systemowe DirectPlay, które gra obsługuje (według `src/port/net.h` w repozytorium OpenCMR2):
`CREATEPLAYERORGROUP` (0x0003), `DESTROYPLAYERORGROUP` (0x0005), `SESSIONLOST` (0x0031),
`HOST` (0x0101), `SETPLAYERORGROUPDATA` (0x0102), `SETSESSIONDESC` (0x0104).

Lobby (`IDirectPlayLobby3A`) jest tworzone przy wejściu do menu sieci i tylko zwalniane —
M0 potwierdził, że gra nie woła na nim żadnej metody.

## 4. Architektura

```
 Oryginalna gra (Windows, 32-bit)               OpenCMR2 (Windows/Linux/macOS/Android…)
 ┌──────────────────────────────┐               ┌──────────────────────────────┐
 │ CMR2.exe (bez zmian)         │               │ kod gry z dekompilacji       │
 │   CoCreateInstance(DirectPlay)│               │   Net_* (src/port/net.h)     │
 │        │ przechwycone         │               │        │                     │
 │ ┌──────▼──────────────────┐  │               │ ┌──────▼──────────────────┐  │
 │ │ cmr2net: imitacja        │  │               │ │ backend „serwer”        │  │
 │ │ IDirectPlay4A / Lobby3A  │  │               │ │ (obok obecnego ENet/LAN)│  │
 │ └──────┬──────────────────┘  │               │ └──────┬──────────────────┘  │
 └────────┼─────────────────────┘               └────────┼─────────────────────┘
          │        wspólna biblioteka klienta (C++, ENet)│
          └────────────────────┐   ┌─────────────────────┘
                               ▼   ▼
                    ┌────────────────────────────┐
                    │ cmr2-server.exe            │  jeden port UDP
                    │  pokoje, listy graczy,     │  Windows (później Linux)
                    │  hasła, przekazywanie,     │
                    │  migracja hosta            │
                    └────────────────────────────┘
```

### 4.1 Ładowanie do oryginalnej gry (loader)

- Plik DLL-pośrednik kładziony do folderu gry, udający bibliotekę, którą gra ładuje z
  własnego folderu. Kandydaci z importów `CMR2.exe`: **`dinput.dll`** (pierwszy wybór),
  `winmm.dll`, `msacm32.dll`. Pośrednik przekazuje wszystkie wywołania do systemowej wersji
  biblioteki.
- Po załadowaniu podmienia w tablicy importów `CMR2.exe` wpis `ole32!CoCreateInstance`.
  Przechwytywane są tylko `CLSID_DirectPlay` i `CLSID_DirectPlayLobby`; wszystko inne idzie do
  systemu bez zmian.
- `CMR2.exe` nie jest modyfikowany. Musi współpracować z typowym zestawem graczy:
  **dgVoodoo** (`DDraw.dll`, `D3DImm.dll`) i **SilentPatch** (`SPCMR2.dll`).
- Efekt uboczny: Windows 10/11 nie wymaga już włączania składnika „DirectPlay”.

### 4.2 Imitacja DirectPlay (`cmr2net`)

- Implementuje tylko metody, których gra używa (sekcja 3); pozostałe zwracają
  `DPERR_UNSUPPORTED` i zapisują to w logu.
- **`EnumConnections`** zwraca pozycję „Serwer CMR2 Online” z własnym GUID-em, a pod nią
  oryginalne połączenia, jeśli Windows ma DirectPlay. Wybór oryginalnego przełącza obiekt w
  przekazywanie do prawdziwego DirectPlay (zrobione w M1, `show_original_connections`).
- **`InitializeConnection`** / pierwsze **`EnumSessions`** pyta o adres serwera okienkiem
  podobnym do oryginalnego okna DirectPlay „adres IP”; adres zapamiętywany w `cmr2net.ini`
  (można go też tam wpisać ręcznie).
- **`Open(CREATE)`** → „załóż pokój” na serwerze (opis sesji z `dwUser1..4`, hasło,
  maks. graczy). **`EnumSessions`** → lista pokojów z serwera, z tymi samymi polami.
  **`Open(JOIN)`** → dołączenie; złe hasło i pełny pokój zwracają te same kody błędów
  (`DPERR_INVALIDPASSWORD`, `DPERR_NONEWPLAYERS`), które gra już obsługuje.
- **`Send` / `Receive`** — wiadomości gwarantowane po kanale niezawodnym i uporządkowanym,
  niegwarantowane (stany aut) po kanale zawodnym. Komunikaty systemowe budowane w układzie
  pamięci DirectPlay, tak jak robi to OpenCMR2.
- Wątek obsługi sieci jak w DirectPlay: połączenie żyje, gdy gra wczytuje etap.

### 4.3 Serwer (`cmr2-server`)

- Jeden proces, **jeden port UDP**, domyślnie **28700** (nie 28620 z OpenCMR2 ani
  28630–28694 z lobby wersji [prbartosh/cmr2](https://github.com/prbartosh/cmr2), żeby mogły działać obok siebie).
- Trzyma pokoje: opis sesji, hasło (przechowywane i porównywane tylko na serwerze),
  listę maszyn i graczy, kto jest hostem.
- **Przekazuje** wiadomości między graczami pokoju (gwiazda: każdy klient ↔ serwer).
  Koszt: jedno dodatkowe przejście przez serwer; dla stanów aut po ~32 bajty to pomijalne.
- **Migracja hosta:** gdy host wyjdzie lub zniknie, serwer wybiera najdłużej obecną maszynę
  i wysyła wszystkim `HOST`. Pokój znika, gdy wyjdzie ostatni gracz.
- **Kontrola:** wersja protokołu, rozmiary, limity (pokoje, gracze, wiadomości/s),
  maszyna może mówić tylko w imieniu własnych graczy. Treści wiadomości gry nie są
  interpretowane.
- **Na start: Windows.** `cmr2-server.exe` (x64, bez instalacji, bez zależności poza systemem;
  ENet wkompilowany): lekkie okno z polem portu, listą klientów (id, nick, adres, ping, straty,
  ruch), drzewem pokojów i poczekalni, obciążeniem sieci i dziennikiem. Zamknięcie okna chowa
  serwer do zasobnika; opcja „Uruchamiaj razem z Windows”. Ten sam serwer bez okna:
  `cmr2-server-console.exe`. Konfiguracja w `cmr2-server.ini` obok exe (port, limity); log do
  pliku `cmr2-server.log`.
  - Przy pierwszym uruchomieniu Windows zapyta o zgodę zapory; instrukcja opisuje też ręczne
    dodanie reguły i przekierowanie portu UDP na routerze.
  - Stany aut idą bezpośrednio między graczami, gdy się uda (serwer przedstawia graczy sobie,
    NAT hole punching), reszta przez serwer; okno pokazuje to w kolumnie „Połączenie”.
    Opis: [docs/wersja-1.0.md](docs/wersja-1.0.md).
- Kod serwera pisany przenośnie (bez API wyłącznie windowsowego w logice pokojów), żeby
  później zbudować go też na Linuksa (Docker, systemd) — w przeciwieństwie do obecnego
  `opencmr2-lobby`, który jest tylko POSIX.

### 4.4 Protokół (szkic)

ENet po UDP, little-endian, numer wersji w powitaniu. Kanał 0 niezawodny, kanał 1 zawodny.
Wzorowany na protokole sesji OpenCMR2 (`docs/NETWORK.md`), z tą różnicą, że rolę „węzła”
pełni serwer, a nie host gry.

| Wiadomość | Kierunek | Zawartość |
| --- | --- | --- |
| HELLO / WELCOME | klient ↔ serwer | wersja protokołu, rodzaj klienta (oryginał / OpenCMR2), GUID aplikacji |
| LIST → ROOMS | klient ↔ serwer | pokoje: id, opis sesji, czy hasło, liczba graczy |
| CREATE → CREATED | klient ↔ serwer | opis sesji, hasło, maks. graczy → id pokoju, numer maszyny |
| JOIN → ACCEPT / REJECT | klient ↔ serwer | id pokoju, hasło → lista maszyn i graczy / kod błędu DirectPlay |
| PLAYER_ADD / PLAYER_REMOVE / PLAYER_DATA | oba kierunki | gracz; serwer rozsyła |
| SESSION_DESC | host → serwer → wszyscy | nowy opis sesji |
| HOST | serwer → wszyscy | numer maszyny nowego hosta |
| DATA | oba kierunki | od, do (0 = wszyscy), gwarantowana?, treść |
| LEAVE, PING | oba kierunki | wyjście, podtrzymanie |

### 4.5 OpenCMR2

- Nowy tryb w `src/net` obok obecnego (LAN/ENet z hostem-graczem) i obok kodów gier (lobby):
  pozycja „Serwer CMR2” w menu połączeń, adres serwera w `[net]` pliku `opencmr2.ini`.
- Wspólna biblioteka klienta z `cmr2net`, żeby protokół był w jednym miejscu.
- **Gra mieszana (oryginał + OpenCMR2 w jednym pokoju):** możliwa, jeśli OpenCMR2 wysyła
  wiadomości gry w identycznym formacie co oryginał (zachowuje kod sieciowy gry, więc
  powinien). Do sprawdzenia testem; do tego czasu serwer może rozdzielać pokoje według
  rodzaju klienta.

### 4.6 Aktualizator gry (klient, Windows)

Jeden plik `cmr2online-updater.exe` (32-bit, okno, wszystkie pliki w środku jako zasoby;
`CMR2-multiplayer-extension/updater`). Gracz go uruchamia, wskazuje folder gry (okno wyboru
folderu; podpowiedź z rejestru instalacji albo folder, w którym leży aktualizator) i zaznacza:

1. **Rozszerzenie multiplayer CMR2 Online** — `dinput.dll` i `cmr2net.ini` (istniejący plik
   zostaje, zmienia się tylko adres serwera, jeśli go wpisano).
2. **SilentPatch** (Silent) — `CMR2.exe` z paczki SilentPatcha, `SPCMR2.dll`, `SPCMR2.ini`
   z regionem wykrytym z `CountrySpecific` / rejestru (do zmiany w oknie).
3. **dgVoodoo 2** (Dege) — `DDraw.dll`, `D3DImm.dll`, `dgVoodooCpl.exe`, `dgVoodoo.conf`
   z ustawieniami autora projektu.

Każdy podmieniany plik najpierw trafia do `<gra>\CMR2Online-kopia\` (lista w `lista.txt`, także
pliki dodane); „Przywróć oryginalne pliki” cofa wszystko. Pliki zapisywane są tylko, gdy się
zmieniają; plik używany przez uruchomioną grę → komunikat „zamknij grę”. Folder w
„Program Files” → propozycja ponownego uruchomienia jako administrator.

**OpenCMR2 i inne platformy** — później (katalog `OpenCMR2-multiplayer-extension`).
Oryginał przez Wine/Proton wymaga `WINEDLLOVERRIDES="dinput=n,b"`.

## 5. Bezpieczeństwo

Szczegóły i zalecenia: [docs/BEZPIECZENSTWO.md](docs/BEZPIECZENSTWO.md). W skrócie:
- serwer: odczyt wiadomości z kontrolą długości, limity ENet (rozmiar pakietu, bufor), limity
  wiadomości/s i kB/s na klienta, najwyżej 8 połączeń z adresu, rozłączanie milczących klientów,
  blokada adresu po zalewaniu, zgadywaniu haseł lub złośliwych wiadomościach gry, dziennik z
  limitem rozmiaru, praca bez uprawnień administratora;
- gracze: gra ufa wiadomościom innych graczy (indeksy tablic, `sprintf` czatu), więc serwer i
  `dinput.dll` przepuszczają tylko formaty, które gra sama wysyła (`game_messages.cpp`);
- ryzyko zostaje: DDoS łącza, nie w pełni sprawdzone pola ustawień gry, brak szyfrowania —
  hasło na pokój i gra ze znajomymi.

## 6. Licencja i dystrybucja

- Jeżeli wykorzystamy kod OpenCMR2 (GPLv3), projekt musi być na **GPLv3**.
- Repozytorium nie zawiera danych gry. Gracz potrzebuje własnej kopii gry.
- Dodatki innych autorów w `CMR2-multiplayer-extension/third_party` (opis pochodzenia i adresy
  aktualnych wersji w `SKAD.md` każdego katalogu):
  - SilentPatch CMR2 (Silent, kod na GitHubie) — razem z jego `CMR2.exe`,
  - dgVoodoo 2 (Dege, freeware; autor pozwala dołączać pojedyncze pliki do gier).
- ENet (MIT) w `common/third_party/enet`.

## 7. Etapy

| Etap | Wynik | Jak sprawdzić |
| --- | --- | --- |
| **M0 Rozpoznanie** | DLL, który przechwytuje DirectPlay, przekazuje do prawdziwego i **loguje każde wywołanie i wiadomość** | pełna lista metod, komunikatów i rozmiarów wiadomości z prawdziwej gry LAN |
| **M1 Loader + imitacja** | gra widzi „Serwer CMR2” w menu; serwer-atrapa w pamięci | gra przechodzi przez menu tworzenia/dołączania bez awarii |
| **M2 Serwer, jeden pokój** | `cmr2-server.exe` (Windows), tworzenie, lista, dołączanie, hasło | dwie kopie gry przejeżdżają etap razem |
| **M3 Wiele pokojów** | równoległe pokoje, limity | kilka par gier naraz na jednym serwerze |
| **M4 Odporność** | wyjścia, zniknięcia, migracja hosta, utrata sesji | host wychodzi w trakcie rajdu, reszta gra dalej |
| **M5 OpenCMR2** | backend „serwer” w OpenCMR2 | OpenCMR2 ↔ OpenCMR2, potem test gry mieszanej |
| **M6 Wydanie** | paczka klienta z instalatorem (`zainstaluj.bat` / `zainstaluj.sh`), `cmr2-server.exe`, instrukcja | instalacja i odinstalowanie na czystym Windows według instrukcji |
| **M7 Serwer na Linuksa** | ten sam serwer zbudowany na Linuksa, obraz Docker, systemd | serwer w kontenerze obsługuje grę z M2 |

Stan (wersja 1.0): M0–M2 zrobione. M5 (OpenCMR2) — mostek w osobnym projekcie `cmr2-online-opencmr2` (OpenCMR2 ↔ OpenCMR2 przez serwer sprawdzone na Windows),
pokoje „gospodarz sprawdza hasło” w serwerze ([docs/wersja-1.0.md](docs/wersja-1.0.md)). Z M3/M4: wiele pokojów, migracja hosta i utrata sesji są w
serwerze (testy automatyczne), do sprawdzenia w prawdziwej grze. Z M6: serwer z oknem i
aktualizator gry (Windows), polski i angielski — [docs/wersja-1.0.md](docs/wersja-1.0.md).

## 8. Otwarte pytania i ryzyka

- Czy pośrednik `dinput.dll` ładuje się poprawnie razem z dgVoodoo i SilentPatch
  (kolejność ładowania, inne wersje gry).
- ~~Pełna lista używanych metod DirectPlay i lobby~~ — rozstrzygnięte w M0.
- Zachowania DirectPlay, na których polega gra, spisane w [docs/M0-wyniki.md](docs/M0-wyniki.md)
  (echo komunikatów do nadawcy, brak `CREATEPLAYERORGROUP` dla istniejących graczy,
  `EnumSessions` i `EnumPlayers` co klatkę). Hasło, ponowne dołączenie i wyjście hosta
  w menu — do sprawdzenia drugim testem.
- ~~Dodatkowe opóźnienie przez serwer przy graczach daleko od serwera~~ — stany aut idą
  bezpośrednio między graczami (wersja 1.0); przez serwer tylko, gdy routery na to nie pozwalają.
- IPv6 i gracze za podwójnym NAT-em — przy gwieździe przez serwer wystarczy ruch wychodzący,
  więc nie powinno być problemu.
- Zgodność wersji gry (różne wydania i łatki) w jednym pokoju — serwer może porównywać
  GUID aplikacji i wersję klienta.
- Instalator: lista skrótów SHA-256 znanych wydań `CMR2.exe` (PL/CD Projekt, EU, US, łatki,
  wersje z SilentPatch) — do zebrania od graczy.
- Programy antywirusowe bywają podejrzliwe wobec DLL-i podmieniających funkcje w procesie
  gry i wobec skryptów uruchamianych z `-ExecutionPolicy Bypass` — rozważyć podpisywanie
  wydań i opisać to w instrukcji.
- OpenCMR2 na innych platformach: dopóki backend nie trafi do samego OpenCMR2, potrzebujemy
  własnych kompilacji dla każdej platformy — to argument, żeby zgłosić go do projektu wcześnie.
