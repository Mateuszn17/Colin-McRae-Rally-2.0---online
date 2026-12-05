#!/bin/bash
# Runs "Install CMR2 Online.command" in a made-up home folder, with stand-ins for
# the macOS commands it uses (osascript answers the dialogs from a list,
# launchctl starts the program of the LaunchAgent, defaults gives the language),
# and checks what it leaves behind: install, update, wrong address, cancel,
# English, uninstall, opencmr2.ini with and without lobby settings.
#
#   bash tests/installer_check.sh [BRIDGE]
#
# BRIDGE: a cmr2online-bridge to install (default: a stand-in that only records
# its arguments). Runs on macOS, Linux and Git Bash; touches nothing outside a
# temporary folder.
set -u
cd "$(dirname "$0")/.."
INSTALLER="$PWD/updater/macos/Install CMR2 Online.command"
W="$(mktemp -d "${TMPDIR:-/tmp}/cmr2online-installer-check.XXXXXX")"
FAILS=0
ok()   { printf '  ok    %s\n' "$1"; }
bad()  { printf '  FAIL  %s\n' "$1"; FAILS=$((FAILS + 1)); }
check() { if eval "$2"; then ok "$1"; else bad "$1"; fi; }

# ---- stand-ins for macOS commands ------------------------------------------------------------
mkdir -p "$W/bin" "$W/pkg" "$W/state"
cat > "$W/bin/osascript" <<'EOF'
#!/bin/bash
printf '%s\n----\n' "$2" >> "$SIM/dialogs.log"
case "$2" in
  *"button returned of"*|*"text returned of"*)
    answer="$(head -n 1 "$SIM/answers")"
    tail -n +2 "$SIM/answers" > "$SIM/answers.tmp"; mv "$SIM/answers.tmp" "$SIM/answers"
    [ "$answer" = "<cancel>" ] && exit 1
    printf '%s\n' "$answer" ;;
esac
exit 0
EOF
cat > "$W/bin/defaults" <<'EOF'
#!/bin/bash
printf '(\n    "%s",\n    "en-US"\n)\n' "$SIM_LANG"
EOF
cat > "$W/bin/xattr" <<'EOF'
#!/bin/bash
exit 0
EOF
cat > "$W/bin/launchctl" <<'EOF'
#!/bin/bash
echo "launchctl $*" >> "$SIM/calls.log"
pidfile="$SIM/agent.pid"
case "$1" in
  bootstrap)
    args=()
    while IFS= read -r line; do args+=("$line"); done < <(
      sed -n '/<key>ProgramArguments<\/key>/,/<\/array>/p' "$3" | grep -o '<string>[^<]*</string>' |
      sed 's/<string>\(.*\)<\/string>/\1/')
    "${args[@]}" > /dev/null 2>&1 &
    echo $! > "$pidfile" ;;
  bootout)
    [ -f "$pidfile" ] || exit 3
    kill "$(cat "$pidfile")" 2>/dev/null; rm -f "$pidfile" ;;
  print)
    [ -f "$pidfile" ] && kill -0 "$(cat "$pidfile")" 2>/dev/null && { echo "	state = running"; exit 0; }
    exit 113 ;;
esac
exit 0
EOF
chmod +x "$W/bin/"*
if [ $# -ge 1 ]; then
    cp "$1" "$W/pkg/cmr2online-bridge"
else
    cat > "$W/pkg/cmr2online-bridge" <<'EOF'
#!/bin/bash
printf '%s\n' "$@" > "$SIM/bridge-args"
exec sleep 600
EOF
fi
chmod +x "$W/pkg/cmr2online-bridge"
cp "$INSTALLER" "$W/pkg/"

HOME_DIR="$W/home"
GAME_INI="$HOME_DIR/Library/Application Support/OpenCMR2/opencmr2.ini"
APP_DIR="$HOME_DIR/Library/Application Support/CMR2 Online"
AGENT="$HOME_DIR/Library/LaunchAgents/cmr2online.bridge.plist"

# run LANG ANSWER... -> $RC; dialogs in $W/state/dialogs.log
run() {
    local lang="$1"; shift
    printf '%s\n' "$@" > "$W/state/answers"
    : > "$W/state/dialogs.log"
    SIM="$W/state" SIM_LANG="$lang" HOME="$HOME_DIR" PATH="$W/bin:$PATH" \
        bash "$W/pkg/Install CMR2 Online.command"
    RC=$?
}
dialogs() { grep -c . "$W/state/dialogs.log" >/dev/null; grep -F -- "$1" "$W/state/dialogs.log" >/dev/null; }
peers() { grep -E '^[[:space:]]*peers[[:space:]]*=' "$GAME_INI"; }

# ---- 1: Polish, lobby settings in opencmr2.ini -------------------------------------------------
echo "1. install (Polish), opencmr2.ini with peers and lobby"
mkdir -p "$(dirname "$GAME_INI")"
cat > "$GAME_INI" <<'EOF'
[video]
visual_overhaul = 1

[net]
; More hosts to look for games at
port = 28621
; peers =
peers = 203.0.113.7, friend.example.org
lobby = lobby.example.org:28630
relay = auto
EOF
cp "$GAME_INI" "$W/original.ini"
run pl-PL "Zainstaluj / aktualizuj" "192.0.2.10:28700"
check "exit 0" '[ "$RC" = 0 ]'
check "Polish dialogs" 'dialogs "Stan: Nie zainstalowano." && dialogs "Gotowe."'
check "peers: the bridge added, the others kept" '[ "$(peers)" = "peers = 203.0.113.7, friend.example.org, 127.0.0.1:28710" ]'
check "the rest of opencmr2.ini unchanged" '[ "$(grep -v "^peers" "$GAME_INI")" = "$(grep -v "^peers" "$W/original.ini")" ]'
check "backup = the original" 'cmp -s "$W/original.ini" "$GAME_INI.before-cmr2online"'
check "bridge settings: server and the game's port" 'grep -q "^address = 192.0.2.10:28700" "$APP_DIR/cmr2online-bridge.ini" && grep -q "^game_port = 28621" "$APP_DIR/cmr2online-bridge.ini"'
check "LaunchAgent written" '[ -f "$AGENT" ] && grep -q "<string>cmr2online.bridge</string>" "$AGENT"'
PY=""
for p in python3 python; do "$p" -c pass >/dev/null 2>&1 && { PY="$p"; break; }; done
if [ -n "$PY" ]; then
    check "LaunchAgent is a valid plist" '"$PY" -c "import plistlib,sys; d=plistlib.load(open(sys.argv[1],\"rb\")); assert d[\"RunAtLoad\"] and d[\"KeepAlive\"] and d[\"ProgramArguments\"][1]==\"--config\"" "$AGENT"'
fi
check "the bridge runs" '[ -f "$W/state/agent.pid" ] && kill -0 "$(cat "$W/state/agent.pid")" 2>/dev/null'
if [ $# -eq 0 ]; then
    sleep 1
    check "the bridge got --config and --log" 'grep -qx -- "--config" "$W/state/bridge-args" && grep -qx -- "--log" "$W/state/bridge-args"'
fi

# ---- 2: again: update -------------------------------------------------------------------------
echo "2. update (Polish), another server"
run pl-PL "Zainstaluj / aktualizuj" "  cmr2.example.org  "
check "exit 0" '[ "$RC" = 0 ]'
check "status shows the installed server" 'dialogs "Stan: Zainstalowano, serwer: 192.0.2.10:28700"'
check "the address field starts with the current server" 'dialogs "default answer \"192.0.2.10:28700\""'
check "new server, spaces removed" 'grep -q "^address = cmr2.example.org$" "$APP_DIR/cmr2online-bridge.ini"'
check "peers not doubled" '[ "$(peers)" = "peers = 203.0.113.7, friend.example.org, 127.0.0.1:28710" ]'
check "the backup kept from before the first install" 'cmp -s "$W/original.ini" "$GAME_INI.before-cmr2online"'
check "one bridge running" '[ "$(grep -c "bootstrap" "$W/state/calls.log")" = 2 ] && [ -f "$W/state/agent.pid" ]'

# ---- 3: a wrong address changes nothing ---------------------------------------------------------
echo "3. wrong address (English)"
cp "$APP_DIR/cmr2online-bridge.ini" "$W/bridge-before.ini"
run en-US "Install / update" 'evil"host;rm -rf ~'
check "exit 1" '[ "$RC" = 1 ]'
check "English dialogs, the error shown" 'dialogs "This is not a valid server address." && dialogs "Status: Installed, server: cmr2.example.org"'
check "bridge settings unchanged" 'cmp -s "$W/bridge-before.ini" "$APP_DIR/cmr2online-bridge.ini"'

# ---- 4: cancel --------------------------------------------------------------------------------
echo "4. cancel"
cp "$GAME_INI" "$W/before-cancel.ini"
run pl-PL "<cancel>"
check "exit 0, nothing changed" '[ "$RC" = 0 ] && cmp -s "$W/before-cancel.ini" "$GAME_INI"'
run pl-PL "Zainstaluj / aktualizuj" "<cancel>"
check "cancel at the address: nothing changed" '[ "$RC" = 0 ] && cmp -s "$W/before-cancel.ini" "$GAME_INI" && cmp -s "$W/bridge-before.ini" "$APP_DIR/cmr2online-bridge.ini"'

# ---- 5: uninstall -----------------------------------------------------------------------------
echo "5. uninstall"
run en-US "Uninstall"
check "exit 0" '[ "$RC" = 0 ]'
check "opencmr2.ini as before the install" 'cmp -s "$W/original.ini" "$GAME_INI"'
check "bridge, settings and LaunchAgent removed" '[ ! -e "$APP_DIR" ] && [ ! -e "$AGENT" ]'
check "the bridge stopped" '[ ! -f "$W/state/agent.pid" ]'

# ---- 6: no opencmr2.ini yet, and [net] followed by another section ---------------------------------
echo "6. no opencmr2.ini; [net] before another section"
rm -f "$GAME_INI" "$GAME_INI.before-cmr2online"
run pl-PL "Zainstaluj / aktualizuj" "192.0.2.10"
check "opencmr2.ini created with [net] peers" '[ "$(cat "$GAME_INI")" = "$(printf "\n[net]\npeers = 127.0.0.1:28710")" ]'
check "the game's port: 28620 when not set" 'grep -q "^game_port = 28620" "$APP_DIR/cmr2online-bridge.ini"'
run pl-PL "Odinstaluj"
printf '[net]\nport = 28620\n\n[input]\nkey_repeat_delay = 750\n' > "$GAME_INI"
cp "$GAME_INI" "$W/original2.ini"
run pl-PL "Zainstaluj / aktualizuj" "192.0.2.10"
check "peers at the end of [net], [input] untouched" '[ "$(cat "$GAME_INI")" = "$(printf "[net]\nport = 28620\n\npeers = 127.0.0.1:28710\n[input]\nkey_repeat_delay = 750")" ]'
run pl-PL "Odinstaluj"
check "uninstall restores it" 'cmp -s "$W/original2.ini" "$GAME_INI"'

[ -f "$W/state/agent.pid" ] && kill "$(cat "$W/state/agent.pid")" 2>/dev/null
if [ "$FAILS" = 0 ]; then
    echo "installer check: all passed"
    rm -rf "$W"
    exit 0
fi
echo "installer check: $FAILS failed (files: $W)"
exit 1
