# Launcher repaint performance on the 17MB230

**Target:** Vestel 17MB230 (Novatek NT72671/NT72673, 4x Cortex-A7, Mali-G51, Linux 4.9 "Kylo"), launcher `otv-launcher` with the `gles2` display backend.

**Symptom that started this:** the launcher "ran at 1.9 FPS". It does not run at 1.9 FPS — it draws *nothing* while idle (the log stops growing). 1.9 FPS was the cost of a **single** repaint (~410 ms) after every key press, which reads as a sluggish UI.

So the goal is: one repaint ≤ ~30 ms, and no work at all when nothing changes.

## 1. Measuring

All numbers below are from the TV itself, read over telnet from `/buffer/opentv-port/launcher.log`.

| Env | What it does |
|---|---|
| `OTV_PROF=1` | Per-section profiler (`screen=… wall= draw= layers= hud= effects= cursor= total=`) plus a per-primitive line: `otv: prim rrect_g2=13.4/11 ring=16.7/28 …` = **ms/calls of the last finished frame**. |
| `OTV_BENCH=1` | Forces a repaint every frame (honest steady-state animation cost). Without it the launcher is idle and prints nothing. |
| `OTV_DEV=0` | Hides the on-screen FPS overlay (it draws into the CPU surface). |
| `OTV_SHOT=<prefix>` | Dumps downscaled `.argb` frames (`os/tools/argb2png.py` reads them). |
| `OTV_SHOT_GL=1` | Dump the **framebuffer** instead of the CPU surface — includes anything the GPU adds (e.g. the tint). |

Pull a dump off the box (the TV cannot reach the PC — wifi client isolation), e.g. chunked `base64` over the telnet shell, then `argb2png.py`.

Example run:

```sh
cd /buffer/opentv-port && OTV_BENCH=1 OTV_PROF=1 OTV_DEV=0 ./run-otv.sh > launcher.log 2>&1 &
grep -E 'otv: (prof|prim|fps)' launcher.log | tail -6
```

## 2. Where the 410 ms went (home screen, before)

```
prof  wall=11  draw=293  effects=74  total=378ms   (upload 26 + swap 5 in present)
prim  ring=266/84  rrect_g2=121/33  rrect=58/66  blit=4/48  fill=211/3
```

`draw` was the screen's own painter, and inside it the **rounded-rect ring**
dominated: every ring scanned its entire bounding box with a per-pixel `sqrtf`,
even though only a ~1 px band is visible.

## 3. What was changed

`os/src/ui/gfx.c` (shared toolkit rasteriser):

1. `sd_rrect`: the `sqrtf` term is only non-zero where *both* `qx` and `qy` are
   positive — i.e. inside the four corner squares. Everything else is
   `max(qx,qy)`. A 392x240 tile has ~3k corner pixels out of 94k.
2. `gfx_ring`: erode the rounded rect by `w/2 + 1` (`erode_span()`) and jump the
   guaranteed-transparent interior per row. ~1300 px touched instead of 94k.
3. `gfx_rrect` / `gfx_rrect_g2`: same interior span; the 135° gradient steps
   incrementally instead of dividing per pixel; the interior writes directly
   when coverage is 1 and alpha is 255.
4. `gfx_fill`: no per-pixel clip test, and the translucent path blends two
   channels per multiply (packed B/R). A full-screen 2 Mpx scrim: 68 → 16 ms.

Gateway (`mb230-gateway/display_gles2.c`):

5. `upload_frame()`: the texture used to be re-uploaded whole (8.3 MB, ~25 ms).
   A shadow copy of the texture is kept and only rows that differ are uploaded
   (word-wise compare — `memcmp` on this libc is byte-wise and ~2x slower).
   A screen switch still takes the async PBO path.
6. `gw_display_tint()`: backlight dim / night light / colour temperature used to
   be a 2 Mpx CPU alpha blend every repaint. It is a uniform `mix()` in the
   present shader now. `gw_display_tint()` returns 1 when the backend took it
   over; drm/null return 0 and keep the CPU path, so the headless dump still
   contains the dim.
7. `main.c` no longer sits in the 16 ms input poll while an animation runs.

## 4. Result (measured)

Steady repaint, `OTV_BENCH=1`, home screen:

| | before | after |
|---|---|---|
| wall (wallpaper memcpy) | 11 ms | 13 ms |
| draw (screen painter) | 293 ms | 40–45 ms |
| effects (dim) | 74 ms | 0 ms (GPU) |
| upload (CPU→GPU) | 25 ms | 15–17 ms |
| swap | 5 ms | 1 ms |
| **frame** | **~410 ms (2.4 fps)** | **~70–78 ms (13–15 fps)** |
| first home paint (idle run) | 378 ms | ~55 ms |

Primitives now: `rrect_g2=12/11`, `ring=16/28`, `rrect=5/22`, `blit=2/16`.
Ring no longer dominates; the remaining cost is bandwidth-bound (the surface is
8.3 MB and the SoC's effective DDR throughput measured here is ~700 MB/s–1 GB/s).

Visual verification: `OTV_SHOT_GL=1` read-back of the home screen is unchanged
apart from the intended effect, and the GPU tint was confirmed numerically — the
GPU frame is exactly `0.87x` the CPU surface for the default `backlight = 80`
(i.e. `(100-80) * 0.65 = 13 %` black), which is what the old CPU blend produced.

## 5. What is left (next steps, in order of expected win)

1. **Dirty-rect repaint.** Everything above still repaints the whole 8.3 MB
   surface. The toolkit already clips every primitive (`gfx_clip`), so a small
   damage rect makes all drawing nearly free, and `gw_display_damage()` exists
   as a hint the gles2 backend currently ignores. Feed it the union of the
   animating node rects (focus animation is the common case) with a full-screen
   fallback. Expected: navigation animations ~10 ms instead of ~70 ms.
2. **Wallpaper**: 13 ms of the frame is an unconditional 8.3 MB memcpy of an
   unchanging image; it only needs to be restored where widgets are drawn.
3. **Ring/cache**: rings now touch few pixels but stride across the frame, so
   they are cache-miss bound (~0.5 ms per tile-sized ring). Fusing the 1 px
   border into the companion `gfx_rrect*` fill (same rect, pixels already in
   cache) should remove most of the remaining 16 ms.
4. Upload scan: 15 ms even when nothing changed; it exists only because the
   toolkit cannot say "this frame is identical". A dirty rect (step 1) removes
   the need to scan at all.

## 6. Measured on-device (2026-12-02) — 25 FPS breakthrough

Rebuilt `otv-launcher` with the damage-rect upload + `eglSwapInterval(1)` and
deployed it. On-device result: **~25 FPS** in navigation (up from 13–15 FPS
idle/full-repaint), with `vsync on (native rate)` and `page flip OK (Mali-G51
EGL)`. The remaining gap to the 50 Hz budget is the CPU rasterizer still
costing ~40 ms per animated frame (focus ring + glow + upload) — the next
lever is render-resolution (render the UI at 1280×720 or 960×540 and let the
Mali upscale), see §5.

## 7. Done since the last measurement — native-rate pacing + damage-upload

- **`gw_display_damage()` is now honoured by the gles2 backend.** The upload
  scan is confined to the damage rect's columns/rows (`row_same_range`), and a
  full-frame damage short-circuits straight to the async PBO upload with no
  scan. A focus animation now scans only the ~animating band instead of the
  whole 1080 rows, so the per-frame upload/scan cost collapses toward the
  actual changed pixels.
- **`eglSwapInterval(1)` is set after context creation** so `eglSwapBuffers`
  paces to the panel's native vsync (50 Hz PAL / 60 Hz NTSC) instead of
  free-running. `OTV_VSYNC=0` disables it if a DDK ignores/misbehaves with the
  swap interval.
- Together these target the **native 50 fps** (20 ms) budget: cheap
  dirty-rect draws + tiny upload + one vsync-wait per animated frame, with zero
  work when idle.
