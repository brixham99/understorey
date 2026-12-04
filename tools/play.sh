#!/bin/sh
# Launch a Modern Game Studio game on its own virtual terminal (tty7) so it can
# own the screen (DRM master), block until the game has exited, then ALWAYS
# switch back to the return VT (tty1 = Zen Station) - on every exit path,
# including game crashes and signals sent to play.sh itself.
# Needs no terminal: the game's output is logged to /tmp/mgs-<game>.log and
# echoed here once the game has finished.
#
# Exit status:
#   0        normal quit (Xbox Back, Guide, Back+Start, keyboard Esc, or a stop signal
#            such as SIGTERM sent to play.sh or the game)
#   non-zero real failure (not built, already running, sudo/openvt failure,
#            display failure, crash)
#
# Usage: tools/play.sh [game]        e.g. tools/play.sh vale
# Env:   MGS_VT=7          VT the game runs on
#        MGS_RETURN_VT=1   VT to return to afterwards
#
# sudo (always -n, never prompts): exactly
#   sudo -n /usr/bin/openvt -f -c 7 -s -w -- /home/zen/modern-game-studio/tools/run-on-vt.sh vale
#   sudo -n /usr/bin/chvt 1
ROOT=$(cd "$(dirname "$0")/.." && pwd)
GAME=${1:-vale}; [ $# -gt 0 ] && shift
[ $# -gt 0 ] && { echo "play.sh: usage: tools/play.sh [game]" >&2; exit 2; }
VT=${MGS_VT:-7}
BACK=${MGS_RETURN_VT:-1}
LOG=/tmp/mgs-$GAME.log
RUNDIR=/tmp/mgs-run          # status/pid/lock files; made by play.sh as zen, wrapper chowns to zen
STATUS=$RUNDIR/$GAME.status
GPID=$RUNDIR/$GAME.pid
LOCK=$RUNDIR/$GAME.lock
OPENVT=/usr/bin/openvt
CHVT=/usr/bin/chvt
WRAPPER=$ROOT/tools/run-on-vt.sh

case "$GAME" in *[!A-Za-z0-9_-]*|'') echo "play.sh: bad game name '$GAME'" >&2; exit 2;; esac
if [ "$(id -u)" = 0 ]; then SUDO=""; else SUDO="sudo -n"; fi

finish() {
    trap - EXIT
    $SUDO "$CHVT" "$BACK" >/dev/null 2>&1          # always: back to the menu VT
    st=1
    [ -f "$STATUS" ] && st=$(cat "$STATUS")
    case "$st" in ''|*[!0-9]*) st=1;; esac
    [ -f "$LOG" ] && cat "$LOG"
    active=$(cat /sys/class/tty/tty0/active 2>/dev/null)
    echo "play.sh: $GAME exited with status $st; active console is $active (wanted tty$BACK)"
    rm -f "$STATUS" "$GPID"
    [ -n "$LOCKFD" ] && rm -f "$LOCK"
    exit "$st"
}

stop_game() {                                       # ask the game to shut down cleanly
    g=$(cat "$GPID" 2>/dev/null)
    [ -n "$g" ] && kill -TERM "$g" 2>/dev/null
    return 0
}

if [ ! -x "$ROOT/bin/$GAME" ]; then echo "play.sh: $ROOT/bin/$GAME not built (run make)" >&2; exit 2; fi

mkdir -p "$RUNDIR"
# one instance at a time
if command -v flock >/dev/null 2>&1; then
    exec 9>"$LOCK"; LOCKFD=9
    if ! flock -n 9; then echo "play.sh: $GAME is already running" >&2; LOCKFD=""; exit 3; fi
fi
rm -f "$STATUS" "$GPID"

trap finish EXIT
trap stop_game TERM INT HUP      # forward, keep waiting for the game to exit

echo "play.sh: starting $GAME on tty$VT (log: $LOG)" >&2
$SUDO "$OPENVT" -f -c "$VT" -s -w -- "$WRAPPER" "$GAME" 9>&- &
ov=$!
while :; do
    wait "$ov"; rc=$?
    kill -0 "$ov" 2>/dev/null || break
done
if [ ! -f "$STATUS" ]; then
    [ "$rc" = 0 ] && rc=1
    echo "$rc" > "$STATUS"
    echo "play.sh: openvt did not start the game (rc $rc); is 'sudo -n $OPENVT' allowed?" >&2
fi
