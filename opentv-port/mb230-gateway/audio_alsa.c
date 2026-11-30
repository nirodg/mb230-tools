/* mb230-gateway/audio_alsa.c — native ALSA playback backend for the MB230.
 *
 * Uses the TV's OWN alsa-lib (libasound.so.2 at /lib/libs — the same library
 * aurora links; verified 2026-11-17 via aurora's DT_NEEDED + on-device find).
 * The firmware's ALSA_CONFIG_PATH (/vendor/etc/alsa.conf) is inherited from
 * the run.sh environment, so the "default" device routes through the TV's
 * own Novatek scard config — exactly the stock audio path.
 *
 * (History: v1-v4 hand-rolled SNDRV ioctls and failed with EINVAL because
 * the raw kernel refine needs alsa-lib's exact parameter choreography —
 * wide ranges, msbits/rate_num bookkeeping, sw-params. Native lib wins.)
 *
 * device.conf:
 *   [audio] backend  = alsa             (null = no audio)
 *   [audio] device   = default          (or hw:0,0 … — ladder fallbacks)
 *   [audio] rate     = 48000
 *   [audio] channels = 2
 *   [audio] format   = s16le
 */
#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <alsa/asoundlib.h>
#include "gateway/gateway.h"

static snd_pcm_t *g_pcm;
static snd_pcm_format_t g_fmt = SND_PCM_FORMAT_S16_LE;
static unsigned int g_chans = 2;
static int g_sw_gain = 100; /* software attenuation when no mixer knob */
static char g_dev_name[48] = "default";

static snd_pcm_format_t snd_fmt(const char *name)
{
	if (name && !strcmp(name, "s32le"))
		return SND_PCM_FORMAT_S32_LE;
	return SND_PCM_FORMAT_S16_LE;
}

static int softvol_set(const char *name, int pct);
static const char *softvol_name(void);

static int open_device(const char *dev, unsigned int rate, unsigned int chans)
{
	snd_pcm_t *pcm = NULL;
	int rc = snd_pcm_open(&pcm, dev, SND_PCM_STREAM_PLAYBACK, 0);
	if (rc < 0) {
		fprintf(stderr, "otv: audio snd_pcm_open %s: %s\n", dev,
			snd_strerror(rc));
		return -1;
	}
	snd_pcm_hw_params_t *hp;
	snd_pcm_hw_params_alloca(&hp);
	if (snd_pcm_hw_params_any(pcm, hp) < 0 ||
	    snd_pcm_hw_params_set_access(pcm, hp,
					 SND_PCM_ACCESS_RW_INTERLEAVED) < 0 ||
	    snd_pcm_hw_params_set_format(pcm, hp, g_fmt) < 0 ||
	    snd_pcm_hw_params_set_channels(pcm, hp, chans) < 0) {
		fprintf(stderr, "otv: audio params setup failed on %s\n", dev);
		snd_pcm_close(pcm);
		return -1;
	}
	unsigned int r = rate;
	if (snd_pcm_hw_params_set_rate_near(pcm, hp, &r, 0) < 0) {
		fprintf(stderr, "otv: audio set_rate failed on %s\n", dev);
		snd_pcm_close(pcm);
		return -1;
	}
	rc = snd_pcm_hw_params(pcm, hp);
	if (rc < 0) {
		fprintf(stderr, "otv: audio hw_params %s: %s\n", dev,
			snd_strerror(rc));
		snd_pcm_close(pcm);
		return -1;
	}
	/* a generous buffer: the A7's UI thread stalls must not starve the
	 * device (underruns = the "broken radio" symptom) */
	snd_pcm_uframes_t bs = 8192;
	snd_pcm_hw_params_set_buffer_size_near(pcm, hp, &bs);
	snd_pcm_uframes_t ps = 0;
	snd_pcm_hw_params_get_period_size(hp, &ps, NULL);
	snd_pcm_hw_params_get_buffer_size(hp, &bs);
	snd_pcm_sw_params_t *sp;
	snd_pcm_sw_params_alloca(&sp);
	snd_pcm_sw_params_current(pcm, sp);
	snd_pcm_sw_params_set_start_threshold(pcm, sp, 1);
	snd_pcm_sw_params(pcm, sp);
	snd_pcm_prepare(pcm);
	g_pcm = pcm;
	g_chans = chans;
	snprintf(g_dev_name, sizeof g_dev_name, "%s", dev);
	/* a volume the UI set before this PCM existed: push it into the stock
	 * softvol element now that opening the device created one */
	if (g_sw_gain != 100) {
		const char *svn = softvol_name();
		if (svn && softvol_set(svn, g_sw_gain) == 0) {
			fprintf(stderr, "otv: audio volume %s = %d%% (deferred)\n",
				svn, g_sw_gain);
			g_sw_gain = 100;
		}
	}
	fprintf(stderr, "otv: audio open %s %uHz %uch period=%lu buffer=%lu (libasound)\n",
		dev, r, chans, (unsigned long)ps, (unsigned long)bs);
	return 0;
}

/* ── gateway contract ──────────────────────────────────────────────────── */

int gw_audio_open(int rate, int channels)
{
	const char *backend = otv_device_str("audio", "backend", "null");
	if (strcmp(backend, "alsa") != 0)
		return -1;
	if (g_pcm)
		return 0;

	g_fmt = snd_fmt(otv_device_str("audio", "format", "s16le"));
	unsigned int r = (unsigned int)otv_device_int("audio", "rate", rate);
	unsigned int ch = (unsigned int)otv_device_int("audio", "channels", channels);
	if (ch < 1 || ch > 2)
		ch = 2;

	/* "default" (the TV's own alsa.conf routing) first, then the raw
	 * speaker endpoints in case the default device is misconfigured */
	const char *primary = otv_device_str("audio", "device", "default");
	static const char *ladder[] = {
		NULL,
		"default",
		"channel0", "channel1", "channel2",
		"hw:0,0", "hw:0,1", "hw:0,2", "hw:0,3",
		"hw:3,0", "hw:3,1", "hw:3,2", "hw:3,3",
	};
	ladder[0] = primary;
	for (unsigned int i = 0; i < sizeof ladder / sizeof *ladder; i++)
		if (open_device(ladder[i], r, ch) == 0)
			return 0;
	fprintf(stderr, "otv: audio: no workable PCM endpoint\n");
	return -1;
}

static int write_raw(const int16_t *pcm, int frames);

int gw_audio_write(const int16_t *pcm, int frames)
{
	if (!g_pcm)
		return -1;
	/* software gain (no mixer knob on the scard): scale on the way out */
	if (g_sw_gain < 100) {
		static int16_t gbuf[8192];
		int done = 0;
		while (done < frames) {
			int chunk = frames - done;
			if (chunk > 8192)
				chunk = 8192;
			for (int i = 0; i < chunk; i++)
				gbuf[i] = (int16_t)((int)pcm[done + i] *
						    g_sw_gain / 100);
			if (write_raw(gbuf, chunk) < 0)
				return -1;
			done += chunk;
		}
		return 0;
	}
	return write_raw(pcm, frames);
}

static int write_raw(const int16_t *pcm, int frames)
{
	int n = frames;
	while (n > 0) {
		snd_pcm_sframes_t w = snd_pcm_writei(g_pcm, pcm, (snd_pcm_uframes_t)n);
		if (w < 0) {
			if (w == -EAGAIN)
				continue;
			if (w == -EPIPE || w == -ESTRPIPE) {
				/* underrun: recover and retry */
				snd_pcm_recover(g_pcm, (int)w, 1);
				continue;
			}
			fprintf(stderr, "otv: audio write: %s\n",
				snd_strerror((int)w));
			return -1;
		}
		pcm += (int)w * (int)g_chans;
		n -= (int)w;
	}
	return 0;
}

void gw_audio_close(void)
{
	if (!g_pcm)
		return;
	/* DROP, not DRAIN: pause/exit must stop sound immediately */
	snd_pcm_drop(g_pcm);
	snd_pcm_close(g_pcm);
	g_pcm = NULL;
}

/* ── volume: the scard mixer when exposed, else a software gain ─────────── */

static snd_mixer_t *g_mx;
static snd_mixer_elem_t *g_elem;
static int g_mx_tried;

/* names that plausibly ARE the TV volume knob (skip DVB/sif junk) */
static int vol_name(const char *n)
{
	const char *hit[] = { "master", "volume", " vol", "pcm", "speaker",
			      "spk", "dac", "gain", "output", "line" };
	if (!n)
		return 0;
	for (unsigned i = 0; i < sizeof hit / sizeof *hit; i++)
		if (strcasestr(n, hit[i]))
			return 1;
	return 0;
}

/* ── the stock volume knob: the softvol element ──────────────────────────
 * /etc/asound.conf defines channel0/1/2 as `type softvol` with controls
 * named "<pcm>_vol" on card 0 (asound.conf ships in the app partition; the
 * stock player uses exactly these). softvol_load_control() adds the element
 * to the CARD's control interface when the PCM is opened, which is why a
 * plain `amixer -c 0` before opening the PCM showed nothing. Access it
 * through snd_ctl directly: no plugin, no heuristic name matching.
 */
static const char *softvol_name(void)
{
	static char buf[64];
	if (!g_dev_name[0] || strchr(g_dev_name, ':') || strchr(g_dev_name, ','))
		return NULL;   /* hw:x,y / default: not a softvol pcm */
	snprintf(buf, sizeof buf, "%s_vol", g_dev_name);
	return buf;
}

static int softvol_pct(const char *name, int *pct)
{
	const char *ctl = otv_device_str("audio", "control", "hw:0");
	snd_ctl_t *c = NULL;
	if (snd_ctl_open(&c, ctl, 0) < 0)
		return -1;

	snd_ctl_elem_info_t *inf = NULL;
	snd_ctl_elem_value_t *val = NULL;
	int rc = -1;
	if (snd_ctl_elem_info_malloc(&inf) < 0 ||
	    snd_ctl_elem_value_malloc(&val) < 0)
		goto out;
	snd_ctl_elem_info_set_interface(inf, SND_CTL_ELEM_IFACE_MIXER);
	snd_ctl_elem_info_set_name(inf, name);
	snd_ctl_elem_value_set_interface(val, SND_CTL_ELEM_IFACE_MIXER);
	snd_ctl_elem_value_set_name(val, name);
	if (snd_ctl_elem_info(c, inf) < 0 || snd_ctl_elem_read(c, val) < 0)
		goto out;
	long min = snd_ctl_elem_info_get_min(inf);
	long max = snd_ctl_elem_info_get_max(inf);
	long v = snd_ctl_elem_value_get_integer(val, 0);
	if (max > min)
		*pct = (int)((v - min) * 100 / (max - min));
	rc = 0;
out:
	if (inf)
		snd_ctl_elem_info_free(inf);
	if (val)
		snd_ctl_elem_value_free(val);
	snd_ctl_close(c);
	return rc;
}

static int softvol_set(const char *name, int pct)
{
	const char *ctl = otv_device_str("audio", "control", "hw:0");
	snd_ctl_t *c = NULL;
	if (snd_ctl_open(&c, ctl, 0) < 0)
		return -1;

	snd_ctl_elem_info_t *inf = NULL;
	snd_ctl_elem_value_t *val = NULL;
	int rc = -1;
	if (snd_ctl_elem_info_malloc(&inf) < 0 ||
	    snd_ctl_elem_value_malloc(&val) < 0)
		goto out;
	snd_ctl_elem_info_set_interface(inf, SND_CTL_ELEM_IFACE_MIXER);
	snd_ctl_elem_info_set_name(inf, name);
	if (snd_ctl_elem_info(c, inf) < 0)
		goto out;
	long min = snd_ctl_elem_info_get_min(inf);
	long max = snd_ctl_elem_info_get_max(inf);
	long v = min + (max - min) * pct / 100;
	unsigned n = snd_ctl_elem_info_get_count(inf);
	if (n < 1)
		n = 1;
	snd_ctl_elem_value_set_interface(val, SND_CTL_ELEM_IFACE_MIXER);
	snd_ctl_elem_value_set_name(val, name);
	for (unsigned i = 0; i < n; i++)
		snd_ctl_elem_value_set_integer(val, i, v);
	rc = snd_ctl_elem_write(c, val);
out:
	if (inf)
		snd_ctl_elem_info_free(inf);
	if (val)
		snd_ctl_elem_value_free(val);
	snd_ctl_close(c);
	return rc;
}

static snd_mixer_elem_t *mixer_elem(void)
{	if (g_mx_tried)
		return g_elem;
	g_mx_tried = 1;
	/* the Novatek scard cards expose the volume knob on one of their
	 * control devices — try the configured one, then the card ladder */
	const char *cfg = otv_device_str("audio", "control", "hw:0");
	static const char *ctls[] = { NULL, "hw:2", "hw:3", NULL };
	ctls[0] = cfg;
	for (int c = 0; ctls[c]; c++) {
		if (snd_mixer_open(&g_mx, 0) < 0)
			continue;
		int rc = snd_mixer_attach(g_mx, ctls[c]);
		if (rc < 0 ||
		    snd_mixer_selem_register(g_mx, NULL, NULL) < 0 ||
		    snd_mixer_load(g_mx) < 0) {
			fprintf(stderr, "otv: audio mixer %s: %s\n", ctls[c],
				snd_strerror(rc < 0 ? rc : -EIO));
			snd_mixer_close(g_mx);
			g_mx = NULL;
			continue;
		}
		/* pick the first volume-plausible element with playback volume */
		for (g_elem = snd_mixer_first_elem(g_mx); g_elem;
		     g_elem = snd_mixer_elem_next(g_elem)) {
			const char *nm = snd_mixer_selem_get_name(g_elem);
			fprintf(stderr, "otv: audio mixer %s elem %s%s%s\n",
				ctls[c], nm,
				snd_mixer_selem_has_playback_volume(g_elem)
					? " (vol)" : "",
				vol_name(nm) ? " [candidate]" : "");
			if (vol_name(nm) &&
			    snd_mixer_selem_has_playback_volume(g_elem)) {
				fprintf(stderr, "otv: audio volume knob: %s @ %s\n",
					nm, ctls[c]);
				return g_elem;
			}
		}
		snd_mixer_close(g_mx);
		g_mx = NULL;
		g_elem = NULL;
	}
	fprintf(stderr, "otv: audio: no mixer volume knob; software gain\n");
	return NULL;
}

int gw_audio_volume_get(void)
{
	/* the stock knob first (channel0_vol and friends) */
	const char *sv = softvol_name();
	int pct = -1;
	if (sv && softvol_pct(sv, &pct) == 0) {
		if (g_sw_gain != 100)
			g_sw_gain = 100;
		return pct < 0 ? 0 : (pct > 100 ? 100 : pct);
	}
	snd_mixer_elem_t *elem = mixer_elem();
	if (elem) {
		long min = 0, max = 100, v = 0;
		snd_mixer_selem_get_playback_volume_range(elem, &min, &max);
		if (snd_mixer_selem_get_playback_volume(elem,
				SND_MIXER_SCHN_FRONT_LEFT, &v) == 0 && max > min) {
			int pct = (int)((v - min) * 100 / (max - min));
			g_sw_gain = 100;
			return pct < 0 ? 0 : (pct > 100 ? 100 : pct);
		}
		return -1;
	}
	return -1; /* no hardware knob: the UI state drives the software gain */
}

/* the attenuation actually applied in the write path (100 = none) */
int gw_audio_volume_gain(void)
{
	return g_sw_gain;
}

void gw_audio_volume_set(int pct)
{
	if (pct < 0) pct = 0;
	if (pct > 100) pct = 100;
	const char *sv = softvol_name();
	if (sv && softvol_set(sv, pct) == 0) {
		g_sw_gain = 100;
		fprintf(stderr, "otv: audio volume: %s = %d%% (softvol)\n",
			sv, pct);
		return;
	}
	snd_mixer_elem_t *elem = mixer_elem();
	if (elem) {
		g_sw_gain = 100;
		long min = 0, max = 100;
		snd_mixer_selem_get_playback_volume_range(elem, &min, &max);
		long v = min + (max - min) * pct / 100;
		snd_mixer_selem_set_playback_volume_all(elem, v);
		return;
	}
	g_sw_gain = pct; /* software attenuation in the write path */
}
