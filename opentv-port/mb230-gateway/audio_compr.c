/* mb230-gateway/audio_compr.c — DSP compressed-offload playback (MP3/AAC).
 *
 * The MB230 ships a Novatek audio DSP behind the kernel's ALSA compressed
 * API. libNDAL3.so talks to it through a bundled tinycompress
 * (compress_open/compress_write/compress_wait, "/dev/snd/comprC%uD%u"), and
 * libomxnvtaudiodec.so wraps the same device for the OMX audio decoder.
 * On-device probing (2026-11-17) with SNDRV_COMPRESS_GET_CAPS showed:
 *
 *   /dev/snd/comprC2D1  frag[1024..1024]x[256..256]  codecs: PCM, MP3
 *   /dev/snd/comprC2D3  (same)
 *   /dev/snd/comprC2D5  (same)
 *   /dev/snd/comprC2D7  frag[10240..10240]x[8..8]    codecs: PCM   (SIF)
 *   /dev/snd/comprC2D10 (same)
 *
 * Feeding MP3 here means the A7 never decodes audio: FFmpeg only demuxes,
 * and the DSP does MP3 → PCM. That is the stock music path, and it is the
 * same device the TV's own player uses.
 *
 * The driver is NOT forgiving: a plain write() blocks forever when the DSP
 * does not consume (observed: probe_compr_play hung after the first
 * fragment). So everything here is O_NONBLOCK + poll with a stall watchdog,
 * and the caller is expected to fall back to decode+ALSA PCM when
 * gw_audio_offload_healthy() reports a stall.
 *
 * device.conf:
 *   [audio] offload = on|off        (default off until validated per build)
 *   [audio] compr   = /dev/snd/comprC2D1
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <sound/asound.h>
#include <sound/compress_offload.h>
#include <sound/compress_params.h>
#include "gateway/gateway.h"

#define COMPR_POLL_MS     40
#define COMPR_STALL_MS    1500   /* no DSP progress this long => dead path */
#define COMPR_WRITE_MS    4000   /* give up on a single write after this */

struct offload {
	int fd;
	int codec;          /* SND_AUDIOCODEC_* */
	int rate, chans, bitrate;
	int started;
	unsigned long long written;
	unsigned pcm_frames;    /* last DSP counter */
	int progress_seen;
	double last_progress;   /* monotonic seconds */
	double opened_at;
	int stalled;
};

static struct offload ol = { .fd = -1 };
static int ol_enabled = -1;   /* -1 unknown, 0 off, 1 on */

static double mono_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

static int compr_path(char *buf, size_t n)
{
	const char *p = otv_device_str("audio", "compr",
				       "/dev/snd/comprC2D1");
	snprintf(buf, n, "%s", p);
	return 0;
}

/* enabled in device.conf and the device node exists */
int gw_audio_offload_enabled(void)
{
	if (ol_enabled < 0) {
		const char *v = otv_device_str("audio", "offload", "off");
		char path[64];
		compr_path(path, sizeof path);
		ol_enabled = (!strcmp(v, "on") || !strcmp(v, "1") ||
			      !strcmp(v, "yes")) && access(path, F_OK) == 0;
		if (!ol_enabled)
			fprintf(stderr, "otv: offload: disabled (%s)\n",
				access(path, F_OK) ? "no compr node" : "config");
		else
			fprintf(stderr, "otv: offload: enabled via %s\n", path);
	}
	return ol_enabled;
}

static void ol_close_fd(void)
{
	if (ol.fd >= 0) {
		ioctl(ol.fd, SNDRV_COMPRESS_STOP);
		close(ol.fd);
	}
	memset(&ol, 0, sizeof ol);
	ol.fd = -1;
}

void gw_audio_offload_close(void)
{
	if (ol.fd >= 0) {
		ioctl(ol.fd, SNDRV_COMPRESS_DRAIN);
		/* give the tail a moment, then hard-stop */
		double t0 = mono_s();
		while (mono_s() - t0 < 0.25 && gw_audio_offload_pending() > 0)
			usleep(20000);
	}
	ol_close_fd();
}

/* number of compressed bytes still queued in the ring (0 = drained) */
int gw_audio_offload_pending(void)
{
	if (ol.fd < 0)
		return 0;
	struct snd_compr_avail av;
	memset(&av, 0, sizeof av);
	if (ioctl(ol.fd, SNDRV_COMPRESS_AVAIL, &av) < 0)
		return 0;
	return (int)av.avail;
}

static void ol_tstamp(void)
{
	struct snd_compr_avail av;
	memset(&av, 0, sizeof av);
	if (ioctl(ol.fd, SNDRV_COMPRESS_AVAIL, &av) < 0)
		return;
	if (av.tstamp.pcm_frames != ol.pcm_frames) {
		ol.pcm_frames = av.tstamp.pcm_frames;
		ol.last_progress = mono_s();
		ol.progress_seen = 1;
	}
}

int gw_audio_offload_open(int codec, int rate, int chans, int bitrate)
{
	if (!gw_audio_offload_enabled())
		return -1;
	if (ol.fd >= 0)
		ol_close_fd();

	char path[64];
	compr_path(path, sizeof path);
	ol.fd = open(path, O_WRONLY | O_NONBLOCK);
	if (ol.fd < 0) {
		fprintf(stderr, "otv: offload: open %s: %m\n", path);
		return -1;
	}

	struct snd_compr_params p;
	memset(&p, 0, sizeof p);
	/* the driver advertises exactly one legal geometry */
	p.buffer.fragment_size = 1024;
	p.buffer.fragments = 256;
	p.no_wake_mode = 0;
	p.codec.id = (unsigned)codec;
	p.codec.ch_in = (unsigned)(chans > 0 ? chans : 2);
	p.codec.ch_out = (unsigned)(chans > 0 ? chans : 2);
	p.codec.sample_rate = (unsigned)(rate > 0 ? rate : 48000);
	p.codec.bit_rate = (unsigned)(bitrate > 0 ? bitrate : 192000);
	p.codec.rate_control = 0;   /* CBR */
	p.codec.profile = 0;
	p.codec.level = 0;
	p.codec.ch_mode = 0;
	p.codec.format = 0;
	p.codec.align = 0;
	if (ioctl(ol.fd, SNDRV_COMPRESS_SET_PARAMS, &p) < 0) {
		fprintf(stderr, "otv: offload: SET_PARAMS(%d,%d,%d,%d): %m\n",
			codec, rate, chans, bitrate);
		ol_close_fd();
		return -1;
	}
	int rc = ioctl(ol.fd, SNDRV_COMPRESS_START);
	/* EBUSY on old kernels: the first write starts the stream itself */
	if (rc < 0 && errno != EBUSY)
		fprintf(stderr, "otv: offload: START: %m\n");
	ol.started = 1;
	ol.codec = codec;
	ol.rate = p.codec.sample_rate;
	ol.chans = (int)p.codec.ch_out;
	ol.bitrate = (int)p.codec.bit_rate;
	ol.opened_at = mono_s();
	ol.last_progress = ol.opened_at;
	fprintf(stderr, "otv: offload: open %s codec=%d %uHz %uch %ubps\n",
		path, codec, p.codec.sample_rate, p.codec.ch_out,
		p.codec.bit_rate);
	return 0;
}

/* write one compressed packet; blocks (in poll) while the ring is full and
 * returns the bytes accepted, or -1 when the path has stalled */
int gw_audio_offload_write(const void *buf, size_t n)
{
	if (ol.fd < 0)
		return -1;
	const unsigned char *p = buf;
	size_t off = 0;
	while (off < n) {
		struct pollfd pf = { .fd = ol.fd, .events = POLLOUT };
		int pr = poll(&pf, 1, COMPR_POLL_MS);
		if (pr < 0) {
			if (errno == EINTR)
				continue;
			ol.stalled = 1;
			return -1;
		}
		if (pr == 0) {
			/* no room: is the DSP actually consuming? */
			ol_tstamp();
			if (!ol.progress_seen &&
			    (mono_s() - ol.opened_at) * 1000.0 > COMPR_STALL_MS) {
				fprintf(stderr,
					"otv: offload: DSP never consumed; "
					"stall after %llu bytes\n", ol.written);
				ol.stalled = 1;
				return -1;
			}
			if (ol.progress_seen &&
			    (mono_s() - ol.last_progress) * 1000.0 >
				    COMPR_WRITE_MS) {
				fprintf(stderr,
					"otv: offload: DSP stopped consuming\n");
				ol.stalled = 1;
				return -1;
			}
			continue;
		}
		ssize_t w = write(ol.fd, p + off, n - off);
		if (w > 0) {
			off += (size_t)w;
			ol.written += (unsigned long long)w;
			ol_tstamp();
			continue;
		}
		if (w < 0 && (errno == EAGAIN || errno == EINTR))
			continue;
		if (w < 0) {
			fprintf(stderr, "otv: offload: write: %m\n");
			ol.stalled = 1;
			return -1;
		}
	}
	return (int)n;
}

/* seconds of audio the DSP has actually produced */
double gw_audio_offload_pos(void)
{
	if (ol.fd < 0)
		return 0;
	ol_tstamp();
	if (!ol.rate)
		return 0;
	return (double)ol.pcm_frames / (double)ol.rate;
}

/* 1 while the path looks alive; 0 once it has stalled (watchdog fired or
 * no progress within the grace window) */
int gw_audio_offload_healthy(void)
{
	if (ol.fd < 0)
		return 0;
	if (ol.stalled)
		return 0;
	if (!ol.progress_seen &&
	    (mono_s() - ol.opened_at) * 1000.0 > COMPR_STALL_MS)
		return 0;
	return 1;
}

/* 1 while the DSP device is open (paused/closed otherwise) */
int gw_audio_offload_active(void)
{
	return ol.fd >= 0;
}

/* drop whatever is queued and restart the stream at the same params
 * (used by seeks: the DSP has no seek, only stop/start) */
int gw_audio_offload_reset(void)
{
	if (ol.fd < 0)
		return -1;
	int codec = ol.codec, rate = ol.rate, ch = ol.chans, br = ol.bitrate;
	ol_close_fd();
	return gw_audio_offload_open(codec, rate, ch, br);
}
