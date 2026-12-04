# Kopia `cmr2-online/common`

Protokół CMR2 Online, sesja klienta, filtr wiadomości gry i transport ENet — skopiowane z
projektu `cmr2-online` (katalog `common`), żeby ten projekt budował się samodzielnie (także na
Macu). Serwer (`ServerCore`, `EnetServer`) jest tu tylko na potrzeby testów.

- `core/`, `net/` — kod projektu CMR2 Online,
- `third_party/enet/` — ENet 1.3.18 (MIT, `third_party/enet/LICENSE`).

Źródło prawdy jest w `cmr2-online/common`. Po zmianach tam odśwież kopię:
`powershell -File tools/sync-common.ps1` (Windows). Wersja protokołu (`proto::kVersion`) musi się
zgadzać z serwerem — inaczej serwer odrzuca połączenie.
