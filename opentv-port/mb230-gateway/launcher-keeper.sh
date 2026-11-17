#!/bin/sh
# launcher-keeper.sh — boot-time Open TV keeper for the MB230 (v0.2).
#
# Started from /conf/opentv_payload (after the full run.sh env is restored
# and before aurora is exec'd). It waits for the stock idtv app to be FULLY
# up (pid + settle time), then runs the Open TV launcher fullscreen on top.
# aurora stays alive behind the opaque EGL window: it keeps kicking the
# MCU/STBC watchdog and satisfies the appmgr/privserver contracts, but its
# input is suppressed by the mempatch (applied by the launcher) so the
# stock UI never acts. Long-press Exit in the launcher writes a handback
# marker and returns control to stock until the next reboot.
#
# v0.2 hardening (after the boot-loop incident):
#  - settle 45 s after aurora's pid appears (was 20 s): the launcher's EGL
#    init must never race aurora's own display/Mali bring-up.
#  - crash backoff: 3 launcher deaths inside 10 s -> 60 s pause, so a
#    boot-time fault cannot hot-loop EGL re-init against a live aurora.
#  - if aurora dies while we run, stop the launcher and wait for aurora to
#    return before retrying (never run the UI over a resetting platform).
#  - kill switches live in BOTH /conf and /buffer:
#      touch /conf/opentv-port/disabled   (persistent, mounted earliest)
#      touch /buffer/opentv-port/disabled
#    and the handback marker (long-press Exit) returns to stock for the
#    rest of the session.
set -u

ROOT=/buffer/opentv-port
DISABLE_CONF=/conf/opentv-port/disabled
DISABLE_BUF=$ROOT/disabled
SETTLE_AFTER_AURORA=45

log() { echo "[launcher-keeper $(date '+%m%d-%H:%M:%S' 2>/dev/null || echo t)] $*" >> "$ROOT/keeper.log" 2>&1; }

disabled() {
    [ -f "$DISABLE_CONF" ] || [ -f "$DISABLE_BUF" ]
}

rm -f "$ROOT/handback"      # fresh boot: start in Open TV again
if disabled; then
    log "disabled at boot; staying out"
    exit 0
fi

# 1. wait for aurora (bounded: if it never comes up, do nothing)
i=0
while [ -z "$(pidof aurora.elf)" ] && [ $i -lt 180 ]; do
    sleep 1; i=$((i+1))
done
if [ -z "$(pidof aurora.elf)" ]; then
    log "aurora never appeared; staying out"
    exit 0
fi
log "aurora up (pid $(pidof aurora.elf)); settling ${SETTLE_AFTER_AURORA}s"

# 2. let the stock UI fully bring the display up (EGL window stacks on top)
sleep $SETTLE_AFTER_AURORA

# 3. run the launcher; restart if it dies, with backoff and aurora-liveness
#    guards, unless the user handed back to stock or the keeper is disabled.
crash_n=0
while :; do
    if disabled; then
        log "disabled; exiting"
        exit 0
    fi
    # never run the UI over a resetting platform: if aurora went away,
    # wait for it to come back first
    while [ -z "$(pidof aurora.elf)" ]; do
        log "aurora gone; waiting for it to return"
        sleep 5
        if disabled; then log "disabled; exiting"; exit 0; fi
    done
    log "starting launcher"
    t0=$(awk '{print int($1)}' /proc/uptime 2>/dev/null || echo 0)
    cd "$ROOT" && OTV_DEV=0 ./run-otv.sh
    if [ -f "$ROOT/handback" ]; then
        log "handback marker: user returned to stock; staying out"
        exit 0
    fi
    t1=$(awk '{print int($1)}' /proc/uptime 2>/dev/null || echo 0)
    if [ $((t1 - t0)) -lt 10 ]; then
        crash_n=$((crash_n + 1))
        log "launcher died fast (#$crash_n); pausing 10s"
        sleep 10
        if [ $crash_n -ge 3 ]; then
            log "3 fast crashes; backing off 60s"
            sleep 60
            crash_n=0
        fi
    else
        crash_n=0
        log "launcher exited after $((t1 - t0))s; restarting in 3s"
        sleep 3
    fi
done
