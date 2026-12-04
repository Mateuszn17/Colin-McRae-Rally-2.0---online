# Bezpieczeństwo

Dla osób, które uruchamiają `cmr2-server` na komputerze z publicznym adresem IP (albo z
przekierowanym portem), i dla graczy.

## Co serwer robi, a czego nie

- Słucha na **jednym porcie UDP** (domyślnie 28700). Nie otwiera innych portów, nie łączy się
  sam z internetem, nie pobiera niczego.
- Nie czyta ani nie zapisuje plików na życzenie klientów. Zapisuje tylko własne
  `cmr2-server.ini` i `cmr2-server.log` obok programu.
- Nie wykonuje poleceń z sieci. Wiadomości od klientów to wyłącznie: lista pokojów, utworzenie /
  dołączenie / wyjście, gracze, opis sesji i dane gry do przekazania innym graczom pokoju.
- **Nie potrzebuje uprawnień administratora.** Uruchamiaj go jako zwykły użytkownik.
- Adresy IP graczy widzi właściciel serwera (okno, `cmr2-server.log`). Przy **połączeniach
  bezpośrednich** (domyślnie włączone) gracze w jednym pokoju poznają też nawzajem swoje adresy:
  stany aut idą wtedy prosto między nimi. Wyłączenie: `direct=0` w `cmr2-server.ini` (dla
  wszystkich) albo `[net] direct=0` w `cmr2net.ini` gracza — wtedy wszystko przez serwer.

## Zabezpieczenia serwera

| Zagrożenie | Ochrona |
| --- | --- |
| Uszkodzone / złośliwe pakiety | każda wiadomość czytana z kontrolą długości (`common/core/wire.h`); niepoprawna jest odrzucana |
| Ogromne pakiety, zapchanie pamięci | ENet: pakiet najwyżej 16 kB (domyślnie 32 MB), najwyżej 256 kB buforowanych danych na klienta |
| Zalewanie wiadomościami | na klienta: średnio 200 pakietów/s i 64 kB/s (gracz w trakcie jazdy wysyła ok. 30/s i 1–2 kB/s); przekroczenie → rozłączenie i blokada adresu na 10 min |
| Wiele połączeń z jednego adresu | najwyżej 8 (kilku graczy za jednym routerem) |
| Skanery portów, inne programy | połączenie bez „magicznego numeru” CMR2 Online odrzucane od razu; adres ignorowany przez 1 min |
| Połączenie bez przywitania | rozłączenie po 10 s |
| Zgadywanie haseł pokojów | 5 błędnych haseł w ciągu minuty → rozłączenie i blokada adresu na 10 min |
| Złośliwe wiadomości gry (niżej) | filtr; po 20 odrzuconych → rozłączenie i blokada |
| Za dużo graczy / pokojów | limity z `cmr2-server.ini` (`max_clients`, `max_rooms`), najwyżej 8 graczy w pokoju, 2 na klienta, 1 pokój na klienta |
| Nazwy z „dziwnymi” znakami | przycinane do długości bezpiecznych dla gry, bez znaków sterujących (nie podrobią linii dziennika) |
| Zapchanie dysku dziennikiem | `cmr2-server.log` najwyżej 20 MB, potem `cmr2-server.log.1` |

Okno serwera pokazuje liczbę zablokowanych adresów i klientów rozłączonych za nadużycia;
szczegóły są w dzienniku.

## Połączenia bezpośrednie

- Serwer przedstawia sobie tylko graczy **jednego pokoju**, którzy obaj o to poprosili, i daje
  parze losowy 64-bitowy klucz. Gra przyjmuje datagram bezpośredni tylko z tym kluczem, tylko od
  gracza z pokoju i tylko w imieniu jego własnych graczy; dane przechodzą przez ten sam filtr
  wiadomości gry co z serwera; najwyżej 500 datagramów/s od gracza.
- Bezpośrednio idą wyłącznie wiadomości niegwarantowane (stany aut). Gracze, pokoje, hasła,
  gospodarz i wiadomości gwarantowane — tylko przez serwer.
- Gracze nie otwierają żadnych portów: datagramy wychodzą z gniazda, którego gra używa do
  serwera, a router przepuszcza odpowiedzi jak przy każdym połączeniu wychodzącym.
- Ruch bezpośredni też nie jest szyfrowany (jak cały ruch gry).

## Ochrona graczy (filtr wiadomości gry)

Gra z 2000 roku ufa temu, co dostaje od innych graczy. W dekompilacji (CMR2Decomp) widać, że:
- numer międzyczasu (`0x08`) i odcinka (`0x09`) z wiadomości służy bez sprawdzenia jako indeks
  tablicy, do której gra zapisuje — złośliwy gracz mógłby nadpisać pamięć gry u innych;
- czat (`0x00`) trafia przez `sprintf` do 256-bajtowego bufora — za długi tekst by go przepełnił;
- ustawienia (`0x02`/`0x03`) wybierają tryb gry i odcinek;
- dane gracza gra kopiuje zawsze jako 16 bajtów, niezależnie od ich długości.

Dlatego **i serwer, i `dinput.dll` u każdego gracza** przepuszczają tylko wiadomości w formatach,
które gra sama wysyła (`common/core/game_messages.cpp`): znany typ, dokładny rozmiar, indeksy w
zakresie tablic gry, czat zakończony w granicach bufora, tryb gry 8–12. Dane graczy `dinput.dll`
uzupełnia do 16 bajtów. Filtr w `dinput.dll` chroni gracza także wtedy, gdyby serwer był
zmieniony albo złośliwy.

## Co zostaje ryzykiem

- **Atak przeciążeniowy (DDoS).** Zalew z wielu adresów naraz może zapchać łącze serwera albo
  zająć miejsca na połączenia na czas trwania ataku — tego żaden program po stronie serwera nie
  zatrzyma. Serwer się nie wyłącza i wraca do pracy, gdy atak ustanie. Rozwiązanie po stronie
  łącza (operator, router).
- **Gra nie jest w pełni sprawdzona.** Filtr zna rozmiary i najważniejsze pola, ale nie każde
  pole wiadomości ustawień (np. tablice kierowców). **Ustawiaj hasło na pokój i graj z osobami,
  które znasz.** Pokój bez hasła może otworzyć każdy, kto zna adres serwera.
- **Ruch nie jest szyfrowany** (tak jak w oryginalnym DirectPlay). Hasła pokojów idą otwartym
  tekstem — nie używaj haseł, których używasz gdzie indziej.
- **ENet 1.3.18** (biblioteka sieciowa) to cudzy kod; jest dojrzały i szeroko używany, ale
  aktualizacje warto śledzić.

## Zalecenia dla uruchamiającego serwer

1. Uruchamiaj `cmr2-server.exe` jako **zwykły użytkownik**, nie jako administrator.
2. W zaporze Windows zezwól tylko na **UDP 28700** (albo swój port), na routerze przekieruj
   tylko ten port. **Nie** wystawiaj komputera w strefie DMZ routera.
3. Trzymaj Windows zaktualizowany; najlepiej osobny komputer albo konto tylko do serwera.
4. Pobieraj wydania tylko z repozytorium projektu na GitHubie i sprawdzaj sumy z
   `SHA256SUMS.txt` (PowerShell: `Get-FileHash .\server\cmr2-server.exe`).
5. `cmr2-server.log` zawiera adresy IP graczy — nie publikuj go.
6. Podejrzane wpisy w dzienniku: `dropped`, `blocked`, `refused`. Pojedyncze `refused: not a CMR2
   Online client` to zwykle skanery internetu — normalne dla każdego otwartego portu.

## Zalecenia dla graczy

- Aktualizator i `dinput.dll` pobieraj tylko z wydań projektu.
- Grając na cudzych serwerach: pokój z hasłem, gra ze znajomymi.
- Twój adres IP zna właściciel serwera, a przy połączeniach bezpośrednich także gracze z Twojego
  pokoju. Jeśli tego nie chcesz: `[net] direct=0` w `cmr2net.ini` (wszystko przez serwer, trochę
  większe opóźnienie aut innych graczy).

## Testy

`ctest` uruchamia test `security` (`common/tests/security_test.cpp`): filtr wiadomości gry,
odrzucenie obcego programu i blokada jego adresu, rozłączenie milczącego klienta, zalewanie,
zgadywanie haseł, limit graczy na klienta, usuwanie znaków sterujących z nazw, nieprzekazanie
złośliwej wiadomości gry, pakiet 200 kB ponad limit — za każdym razem na prawdziwym serwerze ENet.
Test `direct` sprawdza m.in. odrzucenie podrobionego datagramu bezpośredniego (zły klucz).

## Zgłaszanie problemów

Luki bezpieczeństwa zgłaszaj właścicielowi repozytorium prywatnie (np. przez „Security →
Report a vulnerability” na GitHubie), nie w publicznym zgłoszeniu.
