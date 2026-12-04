# M0 — wyniki testu w LAN (2026-12-02)

Dwa komputery z tą samą kopią gry (CD Projekt PL, SilentPatch, dgVoodoo) i sondą `dinput.dll` z M0.
Połączenie TCP/IP DirectPlay. Logi: `logs/m0/A_*.log` (host), `logs/m0/B_*.log` (gość) — poza
repozytorium.

Przebieg: A zakłada grę „Gra”, B ją znajduje i dołącza, dwa odcinki przejechane razem,
potem host (A) wychodzi, gość (B) dostaje `HOST`, po 12 s też wychodzi.
Zegary: czas B ≈ czas A + 82 s.

**Nie sprawdzone w tym teście:** hasło (gra była bez hasła), złe hasło, wyjście i ponowne
dołączenie gościa, czat. Do powtórzenia w drugim teście (niżej).

## 1. Metody DirectPlay, których gra używa

Pełna lista z obu logów (sonda loguje każdą metodę `IDirectPlay4A` — inne nie wystąpiły):

| Metoda | Jak gra jej używa |
| --- | --- |
| `EnumConnections(app=NULL, 0)` | raz przy wejściu w menu sieci; gra bierze wszystkie pozycje |
| `InitializeConnection(adres, 0)` | po wyborze pozycji; adres = sam GUID dostawcy (80 B, bez IP) |
| `EnumSessions(timeout=0, 0x51)` | **co klatkę** (~60/s), `ASYNC \| AVAILABLE \| PASSWORDREQUIRED` (pokaż też gry z hasłem), filtr = GUID aplikacji CMR2; okno „adres IP” pokazuje DirectPlay przy pierwszym wywołaniu |
| `Open(CREATE)` / `Open(JOIN)` | host / gość; przy JOIN gra podaje tylko `guidInstance` i hasło |
| `CreatePlayer` | zaraz po `Open`; nazwa krótka = długa = nazwa gracza; dane 16 B (śmieci) |
| `DestroyPlayer` + `Close` | przy wyjściu z sesji; przy zamykaniu gry drugi raz `DestroyPlayer` (→ `DPERR_INVALIDPLAYER`, bez znaczenia) |
| `GetSessionDesc` | często, zawsze dwa razy: pytanie o rozmiar (`DPERR_BUFFERTOOSMALL`), potem odczyt |
| `SetSessionDesc(0)` | tylko host: ustawienia gry, nazwa, maks. graczy, flagi |
| `EnumPlayers(NULL, 0)` | co klatkę w menu sesji — tak gość poznaje graczy, którzy byli przed nim |
| `SetPlayerData(id, 16 B, DPSET_GUARANTEED)` | stan gracza w menu (patrz niżej) |
| `Send(from, to=0, flags)` | **zawsze do wszystkich** (`DPID_ALLPLAYERS`), gwarantowane albo nie |
| `Receive(DPRECEIVE_ALL)` | co klatkę do opróżnienia kolejki; przy `DPERR_BUFFERTOOSMALL` powtarza z większym buforem |
| `Release` | przy wyjściu z gry |

**Nieużywane:** grupy, `GetPlayerName/Address/Caps`, `GetMessageCount`, `SendEx`, czat DirectPlay,
`SecureOpen`, `GetPlayerData` (gra pamięta dane z komunikatów systemowych).

**Lobby (`IDirectPlayLobby3A`)** — tylko tworzone i zwalniane, **żadna metoda nie jest wołana**.
Imitacja może zwrócić pusty obiekt.

## 2. Zakładanie gry (host)

1. `Open(CREATE)`: flagi `0x2064` (`JOINDISABLED` ustawione), maks. 8, nazwa pusta, `user1=8`.
2. `CreatePlayer` → `SetSessionDesc` (bez zmian).
3. Gdy gracz zatwierdzi ustawienia (u nas po 16 s) — seria `SetSessionDesc`: `user3`, maks.
   graczy (8 → 6), nazwa („Gra”), na końcu **flagi `0x2044` — `JOINDISABLED` zdjęte**. Od tej
   chwili gra jest widoczna. Zaraz po tym host wysyła wiadomość `0x03` (ustawienia, 452 B).
4. Każdy `SetSessionDesc` wraca też do samego hosta jako `DPSYS_SETSESSIONDESC` — host je czyta.
5. **Start rajdu:** `SetSessionDesc` z flagami `0x2064` — dołączanie znów zablokowane na czas
   rajdu — i wiadomość `0x02` (452 B, start). Dołączyć można więc tylko w menu sesji.

Opis sesji widziany przez gościa w `EnumSessions`: flagi `0x2044`, maks. 6, aktualnie 1,
nazwa, `user1=8` (tryb gry), `user3=0x1E`. Hasło nie jest przekazywane (zgodnie z DirectPlay),
o haśle mówi bit `DPSESSION_PASSWORDREQUIRED` (0x400) — gra sprawdza go
(`Network_IsSessionFlag10Set`) i wtedy pokazuje okno hasła; złe hasło to
`DPERR_INVALIDPASSWORD` z `Open(JOIN)`.

## 3. Dołączanie (gość)

1. `EnumSessions` co klatkę; pierwsza sesja po ~11,5 s (czas okienka adresu IP i odpowiedzi).
2. `Open(JOIN)` → `DP_OK` w 17 ms. `CreatePlayer` → `SetPlayerData`.
3. Gość **nie dostaje** `CREATEPLAYERORGROUP` dla graczy, którzy już byli — poznaje ich przez
   `EnumPlayers`. Dostaje natomiast ich bieżące `SETPLAYERORGROUPDATA` (host wysyła je ponownie,
   gdy zobaczy nowego gracza).
4. Host dostaje `CREATEPLAYERORGROUP` (72 B: nazwa + dane gracza) i odsyła `0x03` z ustawieniami.

## 4. Komunikaty systemowe (widziane)

| Typ | Rozmiar | Kiedy |
| --- | --- | --- |
| `SETSESSIONDESC` 0x0104 | 86–89 B | po każdym `SetSessionDesc` hosta (u hosta i gości) |
| `SETPLAYERORGROUPDATA` 0x0102 | 36 B | po każdym `SetPlayerData` (także u nadawcy) |
| `CREATEPLAYERORGROUP` 0x0003 | 72 B | u hosta, gdy dołączył gość |
| `DESTROYPLAYERORGROUP` 0x0005 | 76 B | u gościa, gdy host wyszedł |
| `HOST` 0x0101 | 4 B | u gościa, zaraz po `DESTROYPLAYERORGROUP` hosta — migracja hosta |

`SESSIONLOST` nie wystąpił. Kolejność przy wyjściu hosta: najpierw `DESTROYPLAYERORGROUP`,
potem `HOST`, w tym samym odczycie.

**Dane gracza (`SetPlayerData`)**, 16 B: `DPID gracza`, `DWORD stan`, 8 B zer. Stan zmienia się w
menu (wartości `0xA0`, `0xC0`, `0xE0`–`0xE6`, `0xF4`, `0xF5`) — wybór auta / gotowość.

## 5. Wiadomości gry

Pierwszy bajt = typ (dyspozytor `NetRace_DispatchRacePacket`, 0x004276c0). Wszystkie do
wszystkich graczy.

| Typ | Rozmiar | Gwar. | Znaczenie (dekompilacja) | Ile w teście |
| --- | --- | --- | --- | --- |
| `0x02` | 452 | tak | start rajdu: ustawienia, host → wszyscy | 1 |
| `0x03` | 452 | tak | ustawienia sesji, host → wszyscy (po zmianie i po dołączeniu gracza) | 3 |
| `0x06` | 2 | tak | klasa samochodu | 6–7 na gracza |
| `0x07` | 1 | tak | gotowy na starcie odcinka | 1 na odcinek |
| `0x08` | 8 | **nie** | międzyczas (`index`, `czas`) | 9–16 |
| `0x0A` | 12 | tak | meta: czas odcinka i łączny | 1 na odcinek |
| `0x0B` | 32 | **nie** | stan auta | **25/s** na gracza w czasie jazdy |
| `0x0D` | 1 | tak | „dalej” po wynikach | 1 |

Inne typy znane z dekompilacji, niewidziane w teście: `0x00` czat, `0x09` czas odcinka,
`0x0C`/`0x10` wyjście z wyników, `0x0E` zamknięcie, `0x0F` restart, `0x11` tabela wyników.

Ruch: w jeździe ~25 wiadomości/s × 32 B od każdego gracza (≈ 0,8 kB/s danych gry,
z nagłówkami UDP ok. 2 kB/s). Dla 8 graczy przez serwer: na gracza ok. 175 wiadomości/s
przychodzących — mało.

**Straty:** A odebrał ~90% niegwarantowanych wiadomości B (9 077 z 10 109 stanów aut, 12 z 16
międzyczasów), B odebrał wszystkie od A. Gra to znosi. Przyczyna nieznana (Wi-Fi po jednej
stronie?). Uwaga: międzyczasy też idą bez gwarancji.

## 6. Wnioski dla M1 (imitacja)

- Zakres jest mały: 13 metod, 5 komunikatów systemowych, `Send` tylko do wszystkich.
  Lobby — pusty obiekt.
- `EnumSessions` i `EnumPlayers` są wołane co klatkę z `timeout=0` — **muszą odpowiadać
  natychmiast z pamięci podręcznej**; lista pokojów odświeżana w tle.
- Zachowania DirectPlay, które trzeba odtworzyć:
  - echo `SETSESSIONDESC` i `SETPLAYERORGROUPDATA` do nadawcy,
  - brak `CREATEPLAYERORGROUP` dla istniejących graczy przy dołączeniu (gra używa `EnumPlayers`),
  - `JOINDISABLED` ukrywa pokój i odrzuca dołączenie (`DPERR_NONEWPLAYERS`),
  - `DPSESSION_PASSWORDREQUIRED` w liście pokojów + `DPERR_INVALIDPASSWORD`,
  - wyjście hosta: `DESTROYPLAYERORGROUP`, potem `HOST` do nowego hosta,
  - `GetSessionDesc` / `Receive` z protokołem „za mały bufor → podaj rozmiar”.
- Dwa kanały: niezawodny (gwarantowane) i zawodny (`0x08`, `0x0B`).

## 7. Drugi test (do zrobienia)

Krótszy, bez jazdy:
1. A zakłada grę **z hasłem**.
2. B wpisuje złe hasło, potem dobre.
3. B wychodzi z menu sesji i dołącza ponownie.
4. Napisać coś na czacie.
5. A (host) wychodzi w menu sesji, przed startem — opisać, co widzi B.
