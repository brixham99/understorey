#!/bin/sh
# Runs on the game's VT, started by play.sh through "sudo openvt" (so as root).
# Runs the game as the owner of the repo (zen), forwards stop signals to it so it
# can restore the display and text console, and records its exit status.
ROOT=$(cd "$(dirname "$0")/.." && pwd)
GAME=$1
LOG=/tmp/mgs-$GAME.log
RUNDIR=/tmp/mgs-run
STATUS=$RUNDIR/$GAME.status
GPID=$RUNDIR/$GAME.pid
OWNER=$(stat -c %U "$ROOT")
OWNER_HOME=$(getent passwd "$OWNER" | cut -d: -f6)
[ -n "$OWNER_HOME" ] || OWNER_HOME=/home/$OWNER
export HOME="$OWNER_HOME"
export MESA_SHADER_CACHE_DIR="${HOME}/.cache/mesa"

rm -f "$LOG"
mkdir -p "$RUNDIR" "$MESA_SHADER_CACHE_DIR"
chown "$OWNER" "$RUNDIR" 2>/dev/null
chown -R "$OWNER" "$MESA_SHADER_CACHE_DIR" 2>/dev/null
if [ "$(id -un)" = "$OWNER" ]; then RUN=""; else RUN="setpriv --reuid=$OWNER --regid=$OWNER --init-groups"; fi
$RUN "$ROOT/bin/$GAME" > "$LOG" 2>&1 < /dev/null &
pid=$!
echo "$pid" > "$GPID"
trap 'kill -TERM $pid 2>/dev/null' TERM INT HUP
while :; do
    wait $pid; rc=$?
    kill -0 $pid 2>/dev/null || break
done
# a game stopped by SIGTERM/SIGINT/SIGHUP exits 0 itself (clean shutdown path)
echo "$rc" > "$STATUS"
chown "$OWNER" "$STATUS" "$GPID" 2>/dev/null
exit 0
