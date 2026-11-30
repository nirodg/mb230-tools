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
* `pcm_frames` stays 0 for PCM **and** MP3 → the DSP needs routing/power that
  only NDAL sets up (`NDAL_SoundExt_*`, a mixer/DAPM switch). Next step is a
  mixer-control diff between idle and stock playback.
* PCM flows but MP3 does not → the codec descriptor; try `--rate` matching the
  frame header, and `--format` (SND_AUDIOSTREAMFORMAT_MP3 = 1).

## 5. Known gaps

* AAC/HE-AAC offload needs ADTS framing (FFmpeg's `aac_adtstoasc` bitstream
  filter) before it can be handed to the device; not wired yet.
* The DSP bypasses `dmixer`, so the offload is unmuted at full scale. Volume
  below 100 % intentionally drops back to the software path.
* Broadcast audio (the `10240 × 8` endpoints) is left to the tuner stack; it is
  Phase 5 (Live TV) work.
