# Recovery — frozen / stuck OpenTV launcher (MB230)

## The failure mode

The launcher is a single-threaded loop (`main.c`): `poll input → tick → draw → present`.
If any step blocks — most commonly a **network call** in the settings/backend
path (e.g. after toggling WiFi on/off to measure FPS), or a stuck read — the
whole UI freezes while the process **stays alive**. That is a *hang*, not a
crash, so the supervisor's crash-restart never fires.

## Automatic recovery (installed by default)

- The launcher touches `/tmp/otv_heartbeat` ~once/sec from its main loop
  (`OTV_HEARTBEAT=/tmp/otv_heartbeat`, set in `run-otv.sh`).
- `watchdog.sh` (started from `run-otv.sh`) polls that file every 5 s. If it
  is stale (> 15 s) it runs `recover.sh soft` (kill + restart in place).
- If it stalls 3 times in a row, it escalates to `recover.sh hard` (reboot).
- Logs: `/buffer/opentv-port/watchdog.log` and `recover.log`.

## Manual recovery (when you notice it frozen)

From a machine on the TV's network (root):

```sh
# soft: force-restart the launcher in place (aurora + platform stay up) — fastest
echo 'recover.sh soft' | nc 192.168.0.177 2323

# or over telnet
#   telnet 192.168.0.177
#   recover.sh soft
```

If the shell/network is also wedged:

```sh
echo 'recover.sh hard' | nc 192.168.0.177 2323      # sync + reboot -f (~90 s)
```

What `recover.sh soft` does: `kill -9 $(pidof otv-launcher)`, then re-runs
`/buffer/opentv-port/run-otv.sh` in the background. `aurora.elf` keeps holding
the display and the `[PLAT_WDT]` watchdog, so the TV never reboots during the
restart.

## Last-resort recovery (no network / no shell)

- **Power-cycle**: unplug/replug the TV. The crash-guard (`/conf/opentv_boot.count`)
  self-heals boot loops (after N failed boots it falls back to stock aurora).
- **U-Boot USB recovery**: hold **OK** on the remote while powering on, with a
  recovery USB (see `stage1/uboot/*.scr`). This reflashes/restores the ap0 image.
- **Disable OpenTV entirely** (boot straight to stock): `touch /conf/opentv-port/disabled`
  (or `/buffer/opentv-port/disabled`) and reboot.

## Why the WiFi freeze happens

The FPS test toggles WiFi via the settings path; the launcher's network backend
(or a synchronous call behind the toggle) blocks the main loop instead of
returning to `poll`. The heartbeat/watchdog above is the safety net for that
whole class of bug; the fix for the specific WiFi hang is in the network backend
(making it non-blocking) — tracked separately.

## Files

| File | Purpose |
|---|---|
| `mb230-gateway/run-otv.sh` | sets `OTV_HEARTBEAT`, starts `watchdog.sh` |
| `mb230-gateway/watchdog.sh` | polls heartbeat, recovers on stall |
| `mb230-gateway/recover.sh` | `soft` (restart) / `hard` (reboot) |
| `open-tv-launcher/os/src/launcher/main.c` | heartbeat touch in the main loop |
