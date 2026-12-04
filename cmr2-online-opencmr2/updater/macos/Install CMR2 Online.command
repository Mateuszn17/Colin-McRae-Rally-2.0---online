#!/bin/bash
# CMR2 Online for OpenCMR2 - installer / updater for macOS.
#
# Double-click in Finder. It:
#   - copies cmr2online-bridge to ~/Library/Application Support/CMR2 Online,
#   - runs it in the background (a LaunchAgent, started at login); it connects
#     to the CMR2 Online server only while OpenCMR2 uses the network,
#   - adds the bridge (127.0.0.1:28710) to [net] peers in
#     ~/Library/Application Support/OpenCMR2/opencmr2.ini, keeping everything
#     else there (the lobby / relay settings included).
# The game itself and its files are not changed. "Uninstall" undoes all of it.
set -u

HERE="$(cd "$(dirname "$0")" && pwd)"
APP_DIR="$HOME/Library/Application Support/CMR2 Online"
LOG_DIR="$HOME/Library/Logs/CMR2 Online"
AGENT_ID="cmr2online.bridge"
AGENT="$HOME/Library/LaunchAgents/$AGENT_ID.plist"
GAME_DIR="$HOME/Library/Application Support/OpenCMR2"
GAME_INI="$GAME_DIR/opencmr2.ini"
BRIDGE_INI="$APP_DIR/cmr2online-bridge.ini"
BRIDGE_PORT=28710
PEER="127.0.0.1:$BRIDGE_PORT"
TITLE="CMR2 Online — OpenCMR2"

# ---- language: Polish when macOS is in Polish, English otherwise ---------------------------
if defaults read -g AppleLanguages 2>/dev/null | tr -d ' \n"(' | grep -qi '^pl'; then PL=1; else PL=0; fi
t() { if [ "$PL" = 1 ]; then printf '%s' "$1"; else printf '%s' "$2"; fi; }

# AppleScript string literal (quotes and backslashes escaped).
as_text() { printf '"%s"' "$(printf '%s' "$1" | sed -e 's/\\/\\\\/g' -e 's/"/\\"/g')"; }

message() { # text [icon]
    osascript -e "display dialog $(as_text "$1") with title $(as_text "$TITLE") buttons {\"OK\"} default button 1 with icon ${2:-note}" >/dev/null 2>&1
}

fail() {
    message "$1" stop
    exit 1
}

# ---- opencmr2.ini: [net] peers ------------------------------------------------------------
# $1 = add | remove. Keeps every other line and value as it is.
edit_peers() {
    mkdir -p "$GAME_DIR" || return 1
    [ -f "$GAME_INI" ] || : > "$GAME_INI"
    local tmp="$GAME_INI.cmr2online.$$"
    awk -v peer="$PEER" -v mode="$1" '
        function trim(s) { sub(/^[ \t]+/, "", s); sub(/[ \t\r]+$/, "", s); return s }
        function fix(value,    n, i, parts, out, item, found) {
            n = split(value, parts, /[ ,\t]+/); out = ""; found = 0
            for (i = 1; i <= n; i++) {
                item = parts[i]
                if (item == "") continue
                if (item == peer) { found = 1; if (mode == "remove") continue }
                out = out (out == "" ? "" : ", ") item
            }
            if (mode == "add" && !found) out = out (out == "" ? "" : ", ") peer
            return out
        }
        BEGIN { insec = 0; done = 0; seen = 0 }
        /^[ \t]*\[/ {
            if (insec && !done && mode == "add") { print "peers = " peer; done = 1 }
            insec = (trim($0) == "[net]"); if (insec) seen = 1
            print; next
        }
        insec && /^[ \t]*peers[ \t]*=/ {
            v = $0; sub(/^[^=]*=/, "", v); nv = fix(trim(v))
            if (nv != "") print "peers = " nv
            done = 1; next
        }
        { print }
        END {
            if (mode == "add" && !done) {
                if (!seen) { print ""; print "[net]" }
                print "peers = " peer
            }
        }
    ' "$GAME_INI" > "$tmp" && mv "$tmp" "$GAME_INI"
}

# [net] port of the game (28620 when not set).
game_port() {
    local p=""
    [ -f "$GAME_INI" ] && p="$(awk '
        /^[ \t]*\[/ { insec = ($0 ~ /^[ \t]*\[net\]/); next }
        insec && /^[ \t]*port[ \t]*=/ { v = $0; sub(/^[^=]*=/, "", v); gsub(/[^0-9]/, "", v); print v; exit }
    ' "$GAME_INI")"
    [ -n "$p" ] && echo "$p" || echo 28620
}

current_server() {
    [ -f "$BRIDGE_INI" ] && awk -F= '/^[ \t]*address[ \t]*=/ { v = $2; gsub(/[ \t\r]/, "", v); print v; exit }' "$BRIDGE_INI"
}

stop_agent() {
    launchctl bootout "gui/$(id -u)/$AGENT_ID" >/dev/null 2>&1 || launchctl unload "$AGENT" >/dev/null 2>&1 || true
}

# ---- install / update ---------------------------------------------------------------------
install() {
    [ -f "$HERE/cmr2online-bridge" ] || fail "$(t "Brak pliku cmr2online-bridge obok instalatora." "cmr2online-bridge is missing next to the installer.")"

    local server
    server="$(osascript -e "text returned of (display dialog $(as_text "$(t "Adres serwera CMR2 Online (IP lub nazwa, opcjonalnie :port):" "CMR2 Online server address (IP or name, optionally :port):")") default answer $(as_text "$(current_server)") with title $(as_text "$TITLE") buttons {$(as_text "$(t "Anuluj" "Cancel")"), \"OK\"} default button 2)" 2>/dev/null)" || exit 0
    server="$(printf '%s' "$server" | tr -d ' \t\r\n')"
    [ -n "$server" ] || fail "$(t "Nie podano adresu serwera." "No server address given.")"
    case "$server" in *[!A-Za-z0-9.:-]*) fail "$(t "To nie jest poprawny adres serwera." "This is not a valid server address.")";; esac

    stop_agent
    mkdir -p "$APP_DIR" "$LOG_DIR" "$HOME/Library/LaunchAgents" || fail "$(t "Nie można utworzyć folderów." "Cannot create the folders.")"
    cp -f "$HERE/cmr2online-bridge" "$APP_DIR/cmr2online-bridge" || fail "$(t "Nie można skopiować mostka." "Cannot copy the bridge.")"
    chmod 755 "$APP_DIR/cmr2online-bridge"
    xattr -dr com.apple.quarantine "$APP_DIR/cmr2online-bridge" 2>/dev/null || true

    cat > "$BRIDGE_INI" <<EOF
; CMR2 Online for OpenCMR2 - bridge settings (written by the installer)
[server]
address = $server

[bridge]
; the game finds it at [net] peers = $PEER in opencmr2.ini
port = $BRIDGE_PORT
; the game's own [net] port
game_port = $(game_port)
EOF

    cat > "$AGENT" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>Label</key><string>$AGENT_ID</string>
    <key>ProgramArguments</key>
    <array>
        <string>$APP_DIR/cmr2online-bridge</string>
        <string>--config</string><string>$BRIDGE_INI</string>
        <string>--log</string><string>$LOG_DIR/bridge.log</string>
    </array>
    <key>RunAtLoad</key><true/>
    <key>KeepAlive</key><true/>
    <key>ProcessType</key><string>Background</string>
    <key>StandardOutPath</key><string>/dev/null</string>
    <key>StandardErrorPath</key><string>$LOG_DIR/bridge-errors.log</string>
</dict>
</plist>
EOF
    chmod 644 "$AGENT"

    [ -f "$GAME_INI" ] && [ ! -f "$GAME_INI.before-cmr2online" ] && cp "$GAME_INI" "$GAME_INI.before-cmr2online"
    edit_peers add || fail "$(t "Nie można zmienić opencmr2.ini." "Cannot change opencmr2.ini.")"

    launchctl bootstrap "gui/$(id -u)" "$AGENT" >/dev/null 2>&1 || launchctl load -w "$AGENT" >/dev/null 2>&1
    sleep 1
    if ! launchctl print "gui/$(id -u)/$AGENT_ID" 2>/dev/null | grep -q "state = running"; then
        message "$(t "Mostek nie wystartował. Szczegóły: $LOG_DIR" "The bridge did not start. Details: $LOG_DIR")" caution
        exit 1
    fi
    message "$(t "Gotowe. Uruchom OpenCMR2 jak zwykle i wybierz grę sieciową (Internet / LAN): gry z serwera $server pojawią się na liście, a zakładane przez Ciebie gry będą widoczne na serwerze.

Ustawienia gry: $GAME_INI (dopisane: peers = $PEER).
Dziennik mostka: $LOG_DIR" "Done. Start OpenCMR2 as usual and choose a network game (Internet / LAN): games of the server $server appear in the list, and games you host appear on the server.

Game settings: $GAME_INI (added: peers = $PEER).
Bridge log: $LOG_DIR")"
}

# ---- uninstall ------------------------------------------------------------------------------
uninstall() {
    stop_agent
    rm -f "$AGENT"
    rm -rf "$APP_DIR"
    [ -f "$GAME_INI" ] && edit_peers remove
    message "$(t "CMR2 Online usunięty. Ustawienia OpenCMR2 są jak przed instalacją (bez peers = $PEER)." "CMR2 Online removed. OpenCMR2's settings are as before (without peers = $PEER).")"
}

# ---- main ---------------------------------------------------------------------------------
status="$(t "Nie zainstalowano." "Not installed.")"
[ -f "$AGENT" ] && status="$(t "Zainstalowano, serwer: " "Installed, server: ")$(current_server)"
choice="$(osascript -e "button returned of (display dialog $(as_text "$(t "CMR2 Online dla OpenCMR2 (macOS)

Łączy OpenCMR2 z serwerem CMR2 Online: gry z serwera pojawiają się w grze sieciowej, a Twoje gry są widoczne na serwerze — także dla graczy oryginalnej gry na Windows. Gra i jej pliki nie są zmieniane.

Stan: $status" "CMR2 Online for OpenCMR2 (macOS)

Connects OpenCMR2 to a CMR2 Online server: the server's games show up in the network game, and your games are visible on the server - also to players of the original game on Windows. The game and its files are not changed.

Status: $status")") with title $(as_text "$TITLE") buttons {$(as_text "$(t "Odinstaluj" "Uninstall")"), $(as_text "$(t "Anuluj" "Cancel")"), $(as_text "$(t "Zainstaluj / aktualizuj" "Install / update")")} default button 3)" 2>/dev/null)" || exit 0

case "$choice" in
    "Zainstaluj / aktualizuj"|"Install / update") install ;;
    "Odinstaluj"|"Uninstall") uninstall ;;
    *) exit 0 ;;
esac
