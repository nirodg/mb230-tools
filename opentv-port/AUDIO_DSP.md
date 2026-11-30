# Native audio: the DSP compressed-offload path (MB230)

Findings and design for using the TV's own audio hardware instead of decoding on
the A7. Everything below is traced to artifacts pulled from the firmware, not to
guesswork; the corresponding probes live next to this file.

## 1. What the stock player actually uses

`/etc/asound.conf` (extracted from the app partition, `usb_backup/fix/Inject/ap0_factory.squashfs`
→ `etc/asound.conf`) is short and decisive:

```
pcm.!default { type plug  slave.pcm dmixer }
pcm.!channel0 { type softvol  slave { pcm "dmixer" }  control { name "channel0_vol" card 0 } }
pcm.!channel1 { ... "channel1_vol" ... }
pcm.!channel2 { ... "channel2_vol" ... }
pcm.dmixer { type dmix  ipc_key 5566  ipc_perm 0666  ipc_gid 200
             slave { pcm "hw:0,1"  period_size 1024  buffer_size 8192
                     rate 48000  format s16_le  channels 2 } }
```

Two consequences:

* The playback route is `plug → dmixer → hw:0,1`. Our previous `default` device
  was correct but incomplete: it skips the softvol stage.
* **The TV volume knob is a userspace ALSA `softvol` element**, not a kernel
  mixer control. `softvol_load_control()` adds `channelN_vol` to the *card's*
  control interface when the PCM is opened — which is why `amixer -c 0` never
  showed it and why we ended up with a software gain in the write path.

`libNDAL_EX.so` confirms the volume half: it exports
`NDAL_SoundExt_OpenDmixChannel`, `NDAL_SoundExt_SetDmixChannelVol`,
`NDAL_SoundExt_DmixSoundOut` and references `hw:0` / `channel2_vol`.

## 2. What the DSP offload looks like

`libNDAL3.so` has **tinycompress compiled in** (`compress_open`, `compress_write`,
`compress_wait`, `compress_drain`, …) and formats `"/dev/snd/comprC%uD%u"`.
`libomxnvtaudiodec.so` (`OMX.NVT.Audio.Decoder.mp3`, `…aac`, `…heaac`) uses the
same device through the OMX layer, so the DSP decoder is the single stock path
for both music and broadcast audio.

Probed with `SNDRV_COMPRESS_GET_CAPS` (`probe_compr.c`, run on the TV
2026-11-17):

| node | fragment geometry | codecs |
|---|---|---|
| `/dev/snd/comprC2D1` | 1024 B × 256 | PCM, MP3 |
| `/dev/snd/comprC2D3` | 1024 B × 256 | PCM, MP3 |
| `/dev/snd/comprC2D5` | 1024 B × 256 | PCM, MP3 |
| `/dev/snd/comprC2D7` | 10240 B × 8 | PCM (SIF/broadcast) |
| `/dev/snd/comprC2D10` | 10240 B × 8 | PCM |

Driver version reports `0x102`, playback direction, so `AVAIL`/`TSTAMP` are
available for flow control.

**ABI trap:** the TV runs Linux 4.9 with the *old* compress UAPI —
`struct snd_compr_params` embeds `struct snd_compressed_buffer buffer`
(`fragment_size`/`fragments`), not the modern flat layout. Building against the
armhf cross toolchain's 4.4-era headers is therefore correct; a modern host
header set produces a silently wrong ioctl payload.

**Open/trigger trap:** the node only opens with `O_WRONLY` (both `O_RDWR` and
`O_RDONLY` fail with `EINVAL`), and the driver blocks forever in `write()` when
the DSP does not consume — `probe_compr_play` hung after the first fragment.
Everything shipped now uses `O_NONBLOCK` + `poll()` + a TSTAMP watchdog.

## 3. Design in the port

`mb230-gateway/audio_compr.c` is an **additive** backend, not a replacement for
`audio_alsa.c`:

* `device.conf [audio] offload = on` enables it; `compr` selects the node.
* `media.c` uses it only for self-framing MP3: FFmpeg demuxes, the DSP decodes,
  the A7 never touches samples (no `avcodec_receive_frame`, no `swresample`).
* A watchdog (`gw_audio_offload_healthy()`) reports a stall when the DSP has not
  advanced `pcm_frames` within 1.5 s of opening. `media.c` then closes the
  offload, seeks back to the audible position, and continues with the software
  decoder + ALSA PCM. **A firmware that never consumes degrades to the previous
  behaviour instead of silence.**
* Pause closes the DSP (the ring holds seconds of audio); resume reopens it with
  the stored params.
* Seeks flush and restart the stream (`gw_audio_offload_reset()`), since the DSP
  has no seek.

Volume stays honest: the DSP has no gain stage we can reach yet, so
`offload_vol_ok()` routes through the mixer path whenever the requested volume
is below 100 %. When the NDAL DSP volume knob is identified (Phase 3), that rule
can be dropped.

The PCM path itself now opens `channel0` (softvol → dmixer) and drives
`channel0_vol` through `snd_ctl`, and a volume set before the PCM was opened is
applied as soon as the device comes up.

## 4. On-device validation

```sh
# caps (already validated)
/tmp/probe_compr2 "/buffer/opentv-port/media/Trei Dimineata.mp3" \
    --codec pcm --secs 5        # routing/power check: does PCM flow?
/tmp/probe_compr2 "/buffer/opentv-port/media/Trei Dimineata.mp3" \
    --codec mp3 --secs 20       # codec check: watch pcm_frames advance

# the launcher (logs to launcher.log)
cd /buffer/opentv-port && OTV_DEV=0 ./run-otv.sh
grep -E "offload|audio (open|volume)" launcher.log
```

Interpretation:

* `pcm_frames` advances and sound is audible → the offload path is good; look
  for `otv: music: DSP offload active` and no `offload off (…)` line.
* `pcm_frames` stays 0 for PCM **and** MP3 → the DSP never starts. This is the
  current state of affairs; see sections 5-6 for the settled explanation
  (`START` is refused with `EPERM` on every node, so NDAL must bring the
  decoder up first).
* PCM flows but MP3 does not → the codec descriptor; try `--rate` matching the
  frame header, and `--format` (SND_AUDIOSTREAMFORMAT_MP3 = 1).

## 5. The ioctl contract, settled (`probe_compr3`, 2026-11-30)

An earlier note claimed the Novatek kernel used a *private* compress ioctl
numbering, different from our headers. That was wrong, and it cost a round
trip. Disassembling the tinycompress inside `libNDAL3.so` gives 0x4310, 0x4312,
0x4320, 0x4321 and 0x4330–0x4336, which look nothing like the 0x00–0x10 range
of current upstream `compress_offload.h`. They are the **Android-era compress
UAPI**, which this BSP still uses — and the armhf cross headers happen to
define exactly those numbers:

| op | value | definition |
|---|---|---|
| GET_CAPS | `0xC0C44310` | `_IOWR('C',0x10,struct snd_compr_caps)` |
| SET_PARAMS | `0x40844312` | `_IOW('C',0x12,struct snd_compr_params)` |
| GET_PARAMS | `0x80784313` | `_IOR('C',0x13,struct snd_codec)` (snd_codec = 120 B) |
| TSTAMP | `0x80144320` | `_IOR('C',0x20,struct snd_compr_tstamp)` |
| AVAIL | `0x801c4321` | `_IOR('C',0x21,struct snd_compr_avail)` |
| START / STOP | `0x4332` / `0x4333` | `_IO('C',0x32)` / `_IO('C',0x33)` |

Verified on device with `probe_compr3 --sweep`: every value above is handled,
while the modern ones (`0xC0444303`, `0x80044309`, `0x430F`) return `ENOTTY`,
as do bogus `_IO*('C',0x7x)` probes. So the driver is a normal, sane
implementation of the old API and **our headers were correct all along**.
`struct snd_compr_params` is `{ buffer; codec; no_wake_mode }` = 132 bytes,
which is exactly what the vendor's 132-byte SET_PARAMS expects.

## 6. Where it actually stops

`probe_compr3 --nodes`:

```
comprC2D1   SET_PARAMS=0(ok) START=-1(Operation not permitted)
comprC2D3   SET_PARAMS=0(ok) START=-1(Operation not permitted)
comprC2D5   SET_PARAMS=0(ok) START=-1(Operation not permitted)
comprC2D7   SET_PARAMS=0(ok) START=-1(Operation not permitted)
comprC2D10  SET_PARAMS=0(ok) START=-1(Operation not permitted)
```

(D2/D4/D6/D8/D9 refuse `open()` with `EINVAL`; they are the capture-direction
nodes.)

`SET_PARAMS` moves the stream out of OPEN — `AVAIL` stops returning `EBADFD`
and reports the 128 KiB ring — so the state machine does reach SETUP. `START`
is then refused with `-EPERM`, which in `snd_compr_start()` means either
"state != SETUP" or the platform `trigger()` returned it. Since STOP triggers
happily on a never-started stream and the refusal is identical on all five
playback nodes, the DSP decoder is simply not in a state that accepts a start.
The ASoC compress DAIs are registered at boot (`dmesg`: `Compress Main0 Codec
<-> Compress-main0-cpu-dai mapping ok`), but the decoder firmware and its
route are brought up by NDAL, not by the kernel.

So DSP offload is **gated on NDAL audio init** — the same blocker as the
seamless-replacement work (Phase 3). `offload` therefore defaults to `off`, and
the shipping audio path is native ALSA PCM through `channel0` (softvol →
dmixer → hw:0,1), which decodes in-process and needs no second process.

Useful by-product: `libNDAL3.so` has exactly one non-libc undefined symbol,
`gs32Ndp_PQ_fd`, so an `LD_PRELOAD` shim defining that one global makes the
vendor library `dlopen()`-able. That is the cheapest way into `Hal_Audio_*`
(including the exported `Hal_Audio_SetControl` / `Hal_Audio_Mixer_Ctrl_Init`)
when Phase 3 starts.

## 7. Known gaps

* AAC/HE-AAC offload needs ADTS framing (FFmpeg's `aac_adtstoasc` bitstream
  filter) before it can be handed to the device; not wired yet.
* The DSP bypasses `dmixer`, so the offload is unmuted at full scale. Volume
  below 100 % intentionally drops back to the software path.
* Broadcast audio (the `10240 × 8` endpoints) is left to the tuner stack; it is
  Phase 5 (Live TV) work.
