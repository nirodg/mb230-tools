#!/bin/sh
# recover.sh — recover a frozen/crashed OpenTV launcher on the MB230.
#
# The launcher's main loop can block (e.g. a network call after toggling WiFi
# for FPS tests) while the process stays alive — a hang, not a crash. This
# script force-restarts it in place (aurora + the platform stay up), or does
# a clean reboot if asked.
#
#   recover.sh          soft (default): SIGKILL the launcher, restart in place
#   recover.sh soft     same
#   recover.sh hard     sync + reboot -f  (deterministic, ~90 s)
#
# Soft recovery relies on aurora still holding the display/WDT while the
# launcher restarts. It is safe to run from a root telnet one-shot:
#   echo 'recover.sh soft' | nc <TV> 2323
#   echo 'recover.sh hard' | nc <TV> 2323

ROOT=/buffer/opentv-port
MODE=${1:-soft}

log() { echo "[recover $(date '+%m%d-%H:%M:%S' 2>/dev/null || echo t)] $*" >> "$ROOT/recover.log" 2>&1; }

log "recover mode=$MODE pid=$(pidof otv-launcher 2>/dev/null || echo none)"

case "$MODE" in
  hard)
    log "hard reboot requested"
    sync
    sleep 1
    reboot -f
    ;;
  *)
    # Soft: SIGKILL (bypasses any stuck signal handling), then restart the
    # launcher in place via run-otv.sh (sets env + USB watcher + launcher).
    if [ -n "$(pidof otv-launcher 2>/dev/null)" ]; then
      kill -9 "$(pidof otv-launcher)" 2>/dev/null
      log "killed launcher; waiting 2s"
      sleep 2
    else
      log "launcher not running; just (re)starting"
    fi
    if [ -x "$ROOT/run-otv.sh" ]; then
      ( cd "$ROOT" && nohup "$ROOT/run-otv.sh" >> "$ROOT/launcher.log" 2>&1 & )
      log "restart issued"
    else
      log "ERROR: $ROOT/run-otv.sh missing"
    fi
    ;;
esac
