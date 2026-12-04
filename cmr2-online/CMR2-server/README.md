# CMR2 Server

Serwer CMR2 Online: jeden proces, **jeden port UDP** (domyślnie **28700**), wiele pokojów.
Gry łączą się z nim przez rozszerzenie z `CMR2-multiplayer-extension`. Serwer przekazuje dane
między graczami pokoju; stany aut idą prosto między graczami, gdy ich routery na to pozwalają
(połączenia bezpośrednie — serwer przedstawia graczy sobie; `direct=0` wyłącza).

## cmr2-server.exe (okno)

- **Port UDP** — pole u góry. „Zatrzymaj serwer” → wpisz inny port → „Uruchom serwer”; port
  zapisuje się w `cmr2-server.ini`.
- **Stan** obok przycisku: port i czas działania (zielona kropka) albo „zatrzymany”.
- **Adresy w sieci lokalnej** (te wpisują gracze z sieci lokalnej) i **ochrona** (zablokowane
  adresy, rozłączeni za nadużycia).
- **Obciążenie sieci** — tabelka: dane i pakiety na sekundę oraz razem od uruchomienia, odbiór i
  wysyłka w stałych kolumnach.
- Teksty, które się zmieniają, okno rysuje samo w pamięci i podmienia w całości — nie migają.
- **Pokoje i poczekalnia** — drzewo: poczekalnia (połączeni, poza grą) i każdy pokój z nazwą,
  hasłem tak/nie, liczbą graczy, stanem (czeka na graczy / zamknięty dla nowych / odcinek w
  toku) i graczami (z gospodarzem).
- **Podłączeni klienci (razem: N)** — „Połączenie”: bezpośrednie (stany aut prosto do wszystkich
  graczy pokoju), „bezpośrednie: 1 z 2”, „przez serwer (szybciej)” (droga bezpośrednia jest, ale wolniejsza
  albo zawodniejsza od serwera), „przez serwer” albo „—” (poza pokojem). Dalej: id, nick (znany od pierwszego wejścia do gry), gdzie jest, rodzaj
  połączenia, ping, straty pakietów, ruch, czas połączenia, adres.
- **Dziennik** — to samo trafia do `cmr2-server.log` obok programu (menu ikony → „Otwórz folder
  serwera”).
- **Zamknięcie okna (X)** chowa je do zasobnika; serwer działa dalej. Ikona w zasobniku:
  klik — pokaż okno; prawy przycisk — „Uruchamiaj razem z Windows”, ustawienia, folder z logiem,
  „Zakończ serwer”.
- Drugie uruchomienie pokazuje okno już działającego serwera (jeden serwer na komputer).
- **Język** (pole w prawym górnym rogu): polski / English. Domyślnie polski przy polskim Windows,
  angielski przy każdym innym; wybór zapisuje się w `cmr2-server.ini` (`[ui] language=`).
- `--tray` — start od razu w zasobniku (tak uruchamia go Windows przy opcji autostartu).

## cmr2-server-console.exe (bez okna)

Ten sam serwer w konsoli, dla komputerów bez pulpitu (później także Linux):
`cmr2-server-console [--port N] [--bind ADRES] [--config PLIK]`, Ctrl+C kończy.

## cmr2-server.ini

Tworzony przy pierwszym starcie obok programu:

```
[server]
port=28700        ; port UDP
bind=             ; adres karty sieciowej (puste = wszystkie)
max_clients=64    ; ile gier (komputerów) naraz
max_rooms=32      ; ile pokojów naraz
direct=1          ; 1 = stany aut bezpośrednio między graczami (widzą nawzajem swoje IP), 0 = wszystko przez serwer

[ui]
language=         ; pl / en; puste = język Windows
```

## Udostępnienie w internecie

Najpierw przeczytaj [docs/BEZPIECZENSTWO.md](../docs/BEZPIECZENSTWO.md): co serwer chroni (limity,
blokady adresów, filtr wiadomości gry) i jak go bezpiecznie uruchomić (zwykły użytkownik, tylko
port UDP, bez DMZ).

1. Zapora Windows: przy pierwszym starcie zezwól w oknie Windows albo dodaj regułę
   (PowerShell jako administrator):
   `New-NetFirewallRule -DisplayName "CMR2 Online" -Direction Inbound -Protocol UDP -LocalPort 28700 -Action Allow`
2. Router: przekieruj port **UDP 28700** na adres tego komputera w sieci lokalnej.
3. Gracze wpisują publiczny adres routera (albo nazwę domeny), z `:port`, jeśli inny niż 28700.

## Kod

| Plik | Co robi |
| --- | --- |
| `src/main_gui.cpp` | okno, zasobnik, autostart |
| `src/main_console.cpp` | wersja konsolowa |
| `src/server_runner.*` | serwer w osobnym wątku, kopia stanu dla okna co 0,5 s |
| `src/server_settings.*` | `cmr2-server.ini`, adresy komputera |
| `../common/core/server_core.*` | pokoje, gracze, hasła, migracja gospodarza, `Describe()` dla okna |
| `../common/net/enet_server.*` | ENet: połączenia, ping, straty, ruch |
| `res/` | ikona (`common/tools/make_icons.py`), wersja, manifest |
