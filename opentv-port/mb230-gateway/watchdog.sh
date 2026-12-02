#!/bin/sh
# watchdog.sh — freeze watchdog for the OpenTV launcher (MB230).
#
# The launcher touches $HB (OTV_HEARTBEAT) about once a second from its main
# loop. If that loop blocks (a hang — e.g. a network call after a WiFi toggle,
# or a stuck read), the heartbeat goes stale and this watchdog force-recovers
# the launcher in place.
#
# Started from run-otv.sh in the background. On a stale heartbeat it calls
# recover.sh soft (kill + restart) rather than a full reboot, so aurora and
# the platform stay up and recovery is fast. If recovery keeps failing, it
# escalates to a hard reboot.
#
# Tunables (env):
#   OTV_WATCHDOG_HB        heartbeat file          (default /tmp/otv_heartbeat)
#   OTV_WATCHDOG_STALE     stale threshold, sec    (default 15)
#   OTV_WATCHDOG_INTERVAL  poll interval, sec      (default 5)
#   OTV_WATCHDOG_MAXREC    soft recovers before hard reboot (default 3)

set -u
ROOT=/buffer/opentv-port
HB=${OTV_WATCHDOG_HB:-/tmp/otv_heartbeat}
STALE=${OTV_WATCHDOG_STALE:-15}
INTERVAL=${OTV_WATCHDOG_INTERVAL:-5}
MAXREC=${OTV_WATCHDOG_MAXREC:-3}

log() { echo "[watchdog $(date '+%m%d-%H:%M:%S' 2>/dev/null || echo t)] $*" >> "$ROOT/watchdog.log" 2>&1; }

log "watchdog start hb=$HB stale=${STALE}s interval=${INTERVAL}s maxrec=$MAXREC"

recovers=0
while :; do
  sleep "$INTERVAL"

  # Not up yet (launcher hasn't started or is between restarts): keep waiting.
  if [ ! -e "$HB" ]; then
    continue
  fi

  now=$(date +%s 2>/dev/null || echo 0)
  mtime=$(stat -c %Y "$HB" 2>/dev/null || echo 0)
  age=$((now - mtime))

  if [ "$age" -gt "$STALE" ]; then
    recovers=$((recovers + 1))
    log "FROZEN: heartbeat age ${age}s (pid $(pidof otv-launcher 2>/dev/null || echo none)); recover #$recovers"
    if [ "$recovers" -ge "$MAXREC" ]; then
      log "escalating to hard reboot after $recovers soft recovers"
      "$ROOT/recover.sh" hard
      exit 0
    fi
    "$ROOT/recover.sh" soft
    # give the restart a grace period before the next check
    rm -f "$HB"
    sleep "$STALE"
  fi
done
