# Wersja 1.0 — serwer z oknem, aktualizator gry, polski i angielski

Pierwsze wydanie do użytku: serwer na własnym komputerze, aktualizator dla graczy.

## Co się zmieniło

**Układ repozytorium** — trzy katalogi na trzy części projektu plus część wspólna:

| Teraz | Wcześniej |
| --- | --- |
| `common/core`, `common/net`, `common/third_party/enet`, `common/tests` | `src/core`, `src/net`, `third_party/enet`, `tests/core_test`, `tests/net_test` |
| `CMR2-server/src/main_console.cpp` (`cmr2-server-console.exe`) | `src/server/main.cpp` (`cmr2-server.exe`) |
| `CMR2-server/src/main_gui.cpp` (`cmr2-server.exe`, nowe) | — |
| `CMR2-multiplayer-extension/dinput` | `src/cmr2net` |
| `CMR2-multiplayer-extension/win`, `tools/m0-probe`, `tests` | `src/win`, `src/m0`, `tests/cmr2net_test`, `tests/m0_probe_test` |
| `CMR2-multiplayer-extension/updater` (nowe) | — |
| `OpenCMR2-multiplayer-extension` (odsyłacz do `cmr2-online-opencmr2`) | — |

**Serwer z oknem** ([CMR2-server/README.md](../CMR2-server/README.md)): pole portu z
„Uruchom / Zatrzymaj”, klienci z nickami, pokoje i poczekalnia, ping, straty, obciążenie sieci,
rodzaj połączeń, dziennik; chowanie do zasobnika, autostart z Windows. Rdzeń serwera dostał
`Describe()` (stan dla okna), pamięta ostatni nick klienta i rozpoznaje „odcinek w toku” po
stanach aut (wiadomość 0x0B w ostatnich 3 s).

**Połączenia bezpośrednie między graczami.** Gra nie wyrównuje opóźnienia sieci: pokazuje cudze auto
tam, gdzie było, gdy wysłało ostatni stan (pisana pod LAN; sprawdzone w kodzie OpenCMR2,
`NetRace.cpp`). Przez serwer to opóźnienie to suma drogi obu graczy do serwera. Dlatego stany aut
(wiadomości niegwarantowane, 25/s na gracza) idą teraz prosto między graczami, gdy routery na to
pozwalają:

- serwer przedstawia sobie graczy w pokoju: adres, pod którym ich widzi (i adresy w sieci
  lokalnej, gdy obaj są za tym samym routerem), oraz losowy klucz wspólny dla pary;
- gry wysyłają do siebie sondy z gniazda, którego używają do serwera (NAT hole punching) — gracze
  nie przekierowują żadnych portów; po odpowiedzi stany aut idą bezpośrednio, reszta (czat,
  międzyczasy, ustawienia, gracze, gospodarz) dalej przez serwer;
- **wybór szybszej drogi:** bezpośrednia droga nie zawsze jest krótsza (operatorzy graczy mogą
  wymieniać ruch daleko, a serwer stać w dobrze podłączonym miejscu). Co sekundę sonda mierzy
  ping drogi bezpośredniej i jej straty, a każda strona dokłada do sond swój ping i straty do
  serwera, więc obie wiedzą, ile trwa droga przez serwer (ping A + ping B). Droga bezpośrednia
  wyraźnie wolniejsza (o ponad 5 ms) albo z wyraźnie większymi stratami (o ponad 10 punktów
  procentowych) jest odstawiana; wraca, gdy znowu nie jest wolniejsza i 5 sond z rzędu dostało
  odpowiedź;
- sondy, odpowiedzi i pomiary robi **wątek sieciowy** (`common/core/direct_paths.*`), nie wątek
  gry: ping nie zawiera czasu klatki gry, a połączenie trzyma się także wtedy, gdy gra przez
  dłuższą chwilę nie zagląda do sieci (ładowanie odcinka);
- brak odpowiedzi przez 10 s (np. podwójny NAT operatora) albo cisza przez 8 s —
  wszystko przez serwer, jak wcześniej; nowa próba po 30 s;
- pakiety bez właściwego klucza są odrzucane, dane przechodzą przez ten sam filtr wiadomości gry,
  limit 500 datagramów/s od gracza;
- gracze w pokoju poznają wtedy nawzajem swoje adresy IP; wyłączenie: `direct=0` w
  `cmr2-server.ini` (cały serwer), `[net] direct=0` w `cmr2net.ini` (gracz), `[bridge] direct=0`
  (mostek OpenCMR2);
- okno serwera: kolumna „Połączenie” (bezpośrednie / bezpośrednie: 1 z 2 / przez serwer
  (szybciej) / przez serwer); dziennik serwera: zmiany z pingami obu dróg;
- zgodność: protokół 1 z dodatkami na końcu wiadomości i nowymi komunikatami (`DirectHello`,
  `PeerAddress`, `PeerGone`, `DataSkip`, `PeerStatus`); gdy któraś strona ich nie zna, wszystko idzie
  przez serwer.

Sprawdzone: test `direct` (prawdziwe ENet na 127.0.0.1: połączenie w kilka ms, gracz bez połączeń
bezpośrednich dostaje wszystko przez serwer, każdą wiadomość raz, podrobiony pakiet odrzucony,
zerwanie ścieżki → serwer → znowu bezpośrednio, droga bezpośrednia sztucznie wolniejsza o 120 ms →
serwer po ~1 s i z powrotem, gdy znów szybka, 12 s bez odpytywania przez grę → połączenie zostaje,
wyjście z pokoju, serwer z `direct=0`) i trzy prawdziwe gry OpenCMR2 przez mostki: stany aut w
całości bezpośrednio, ping mierzony 0–1 ms (wcześniej, w wątku gry, 25–57 ms). Nie sprawdzone: prawdziwe routery
domowe i NAT operatorów (zależy od sprzętu; przy porażce działa jak wcześniej, przez serwer).

**Aktualizator** ([CMR2-multiplayer-extension/README.md](../CMR2-multiplayer-extension/README.md)):
rozszerzenie + SilentPatch + dgVoodoo jednym programem, z kopią zapasową i przywracaniem.
SilentPatch i dgVoodoo są w repozytorium z opisem pochodzenia (`third_party/*/SKAD.md`).

**Języki: polski i angielski** — w oknie serwera, w aktualizatorze i w okienku adresu w grze.
Domyślnie polski, gdy Windows ma polski język interfejsu, w każdym innym przypadku angielski.
Zmiana w polu wyboru (prawy górny róg okna):
- serwer zapamiętuje ją w `cmr2-server.ini` (`[ui] language=pl|en`),
- aktualizator w rejestrze użytkownika (`HKCU\Software\CMR2 Online`, `UpdaterLanguage`) i wpisuje
  ją do `cmr2net.ini` gry (`[game] language=`), więc okienko adresu w grze mówi tym samym językiem.

Dziennik serwera (`cmr2-server.log`) i logi rozszerzenia są zawsze po angielsku.

**Bezpieczeństwo serwera z publicznym IP** ([BEZPIECZENSTWO.md](BEZPIECZENSTWO.md)): limity ENet i
wiadomości na klienta, blokady adresów po nadużyciach, limit prób hasła, rozłączanie milczących
klientów, dziennik z limitem rozmiaru, filtr wiadomości gry w serwerze i w `dinput.dll` (luki
oryginalnej gry: indeksy międzyczasów/odcinków, czat), test `security`.

**Serwer dla graczy OpenCMR2** — pokoje „gospodarz sprawdza hasło” dla mostka OpenCMR2 (osobny
projekt `cmr2-online-opencmr2`, macOS). Gdy grę zakłada OpenCMR2, hasło zna tylko ta gra, więc
serwer go nie przechowuje:

- mostek zakłada pokój z opcją `kRoomHostChecks` (dodatkowy bajt na końcu `CreateRoom`);
- gdy ktoś dołącza, serwer wysyła gospodarzowi `JoinCheck` (żeton, klient, podane hasło) i czeka na
  `JoinVerdict` (najwyżej 5 s, potem odmowa); odmowy liczą się do limitu prób hasła jak zwykle;
- gospodarz dostaje `MemberLeft`, gdy maszyna wychodzi, a `PlayerAdded` / `PlayerRemoved` mają na
  końcu numer klienta-właściciela gracza;
- gdy gospodarz takiego pokoju wyjdzie, pokój nie przyjmuje już nowych graczy (nikt inny nie zna
  hasła), a gra trwa dalej dla obecnych.

Nowe pola są na końcu wiadomości, a wersja protokołu się nie zmienia (1): `dinput.dll` ich nie
potrzebuje i je pomija.
Sprawdzone z prawdziwym OpenCMR2 dla Windows (wersja z lobby, [prbartosh/cmr2](https://github.com/prbartosh/cmr2), i oficjalna): dwie i trzy gry
zakładają / znajdują / dołączają przez mostki i ten serwer i jadą odcinek razem
(`cmr2-online-opencmr2/tests/game_check.py`).

**Poprawka z testu M2** — po wyjściu z rajdu do menu gra porzuca obiekt DirectPlay bez
`Release`; rozszerzenie zamyka wtedy jego połączenie z serwerem (wcześniej wisiało do końca gry).

## Testy automatyczne

| Test | Co sprawdza |
| --- | --- |
| `core`, `net` | jak w M2 |
| `cmr2net` | jak w M2 + porzucony obiekt DirectPlay zamyka połączenie |
| `updater` | instalacja na udawanym folderze gry, druga instalacja „bez zmian”, komunikaty po angielsku, plik używany przez grę, przywrócenie oryginałów |
| `security` | limity, blokady, filtr wiadomości gry |
| `host_check` | pokój „gospodarz sprawdza hasło”: złe hasło, brak odpowiedzi gospodarza, dobre hasło, właściciel gracza, wyjście maszyny, pokój po wyjściu gospodarza |
| `direct` | połączenia bezpośrednie między graczami (opis wyżej) |
| `m0_probe` | sonda M0 |

Sprawdzone ręcznie: okno serwera z czterema klientami testowymi (dwa pokoje, poczekalnia,
odcinek w toku), chowanie do zasobnika i przywracanie okna, okno aktualizatora — po polsku i po
angielsku.

## Paczka

`dist/cmr2online-1.0.zip`:
- `server\cmr2-server.exe` (z oknem), `server\cmr2-server-console.exe` — dla serwera,
- `player\cmr2online-updater.exe` — dla każdego gracza (oryginalna gra),
- `INSTRUKCJA.txt` (polski), `INSTRUCTIONS.txt` (angielski), `LICENSE-ENet.txt`.

Nazwy folderów i plików są po angielsku, żeby jedna paczka pasowała dla wszystkich (język programów
wybiera się w ich oknach). Gracze OpenCMR2 (macOS) mają osobną paczkę z projektu `cmr2-online-opencmr2`.
