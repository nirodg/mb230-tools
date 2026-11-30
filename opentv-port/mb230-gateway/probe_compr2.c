/* mb230-gateway/probe_compr2.c — instrumented ALSA compressed-offload probe.
 *
 * Unlike probe_compr_play (which blocked in write() and told us nothing), this
 * one is non-blocking and reports the driver's own counters, so we can tell
 * apart the three failure modes:
 *   - routing/power: DSP never consumes ANY bytes (tstamp stays 0)
 *   - codec config: PCM flows, MP3 does not
 *   - buffering: bytes flow but nothing comes out of the speaker
 *
 * usage: probe_compr2 <file> [--dev PATH] [--codec mp3|pcm] [--rate N]
 *                     [--ch N] [--frag N] [--frags N] [--secs N] [--format N]
 *
 * Uses the 4.9-era compress UAPI (nested snd_compressed_buffer) — the armhf
 * cross headers of the 4.4 toolchain match the on-device ABI, verified with
 * probe_compr.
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

static const char *dev = "/dev/snd/comprC2D1";
static __u32 codec_id = SND_AUDIOCODEC_MP3;
static __u32 rate = 44100;
static __u32 chans = 2;
static __u32 frag = 1024;
static __u32 frags = 256;
static double secs = 20.0;
static int fmt;

static double now_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void dump_tstamp(int fd, const char *tag)
{
	struct snd_compr_avail av;
	memset(&av, 0, sizeof av);
	if (ioctl(fd, SNDRV_COMPRESS_AVAIL, &av) < 0) {
		printf("  %-6s AVAIL: %m\n", tag);
		return;
	}
	printf("  %-6s avail=%llu off=%u copied=%u pcm_frames=%u io_frames=%u rate=%u\n",
	       tag, (unsigned long long)av.avail, av.tstamp.byte_offset,
	       av.tstamp.copied_total, av.tstamp.pcm_frames,
	       av.tstamp.pcm_io_frames, av.tstamp.sampling_rate);
}

static void dump_state(int fd)
{
	/* SNDRV_COMPRESS_GET_PARAMS returns the codec actually configured */
	struct snd_codec c;
	memset(&c, 0, sizeof c);
	if (ioctl(fd, SNDRV_COMPRESS_GET_PARAMS, &c) == 0)
		printf("  params: id=0x%x ch_in=%u ch_out=%u rate=%u bitrate=%u\n",
		       c.id, c.ch_in, c.ch_out, c.sample_rate, c.bit_rate);
	else
		printf("  params: GET_PARAMS: %m\n");
}

/* read a whole file into memory: these files are small and it keeps the
 * test loop free of disk jitter (the TV's storage is slow) */
static unsigned char *slurp(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	if (!f) {
		perror("open input");
		return NULL;
	}
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	unsigned char *b = malloc((size_t)n);
	if (!b || fread(b, 1, (size_t)n, f) != (size_t)n) {
		perror("read input");
		fclose(f);
		free(b);
		return NULL;
	}
	fclose(f);
	*len = (size_t)n;
	return b;
}

/* pull the MPEG sample rate out of the first frame header we find */
static __u32 mp3_rate(const unsigned char *b, size_t n)
{
	static const __u32 r0[] = { 44100, 48000, 32000, 0 };
	static const __u32 r1[] = { 22050, 24000, 16000, 0 };
	static const __u32 r2[] = { 11025, 12000, 8000, 0 };
	for (size_t i = 0; i + 4 < n && i < 65536; i++) {
		if (b[i] != 0xFF || (b[i + 1] & 0xE0) != 0xE0)
			continue;
		unsigned ver = (b[i + 1] >> 3) & 3;   /* 3=MPEG1 2=MPEG2 0=MPEG2.5 */
		unsigned sr = (b[i + 2] >> 2) & 3;
		__u32 v = 0;
		if (ver == 3)
			v = r0[sr];
		else if (ver == 2)
			v = r1[sr];
		else if (ver == 0)
			v = r2[sr];
		if (v)
			return v;
	}
	return 0;
}

int main(int argc, char **argv)
{
	const char *file = NULL;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--dev") && i + 1 < argc)
			dev = argv[++i];
		else if (!strcmp(argv[i], "--codec") && i + 1 < argc)
			codec_id = !strcmp(argv[++i], "pcm") ? SND_AUDIOCODEC_PCM
							     : SND_AUDIOCODEC_MP3;
		else if (!strcmp(argv[i], "--rate") && i + 1 < argc)
			rate = (__u32)atoi(argv[++i]);
		else if (!strcmp(argv[i], "--ch") && i + 1 < argc)
			chans = (__u32)atoi(argv[++i]);
		else if (!strcmp(argv[i], "--frag") && i + 1 < argc)
			frag = (__u32)atoi(argv[++i]);
		else if (!strcmp(argv[i], "--frags") && i + 1 < argc)
			frags = (__u32)atoi(argv[++i]);
		else if (!strcmp(argv[i], "--secs") && i + 1 < argc)
			secs = atof(argv[++i]);
		else if (!strcmp(argv[i], "--format") && i + 1 < argc)
			fmt = atoi(argv[++i]);
		else if (argv[i][0] != '-')
			file = argv[i];
	}
	if (!file) {
		fprintf(stderr, "usage: %s <file> [--dev ..] [--codec mp3|pcm] "
			"[--rate N] [--secs N]\n", argv[0]);
		return 2;
	}

	size_t len = 0;
	unsigned char *data = slurp(file, &len);
	if (!data)
		return 2;
	if (codec_id == SND_AUDIOCODEC_MP3 && rate == 44100) {
		__u32 r = mp3_rate(data, len);
		if (r) {
			rate = r;
			printf("detected MP3 sample rate = %u\n", r);
		}
	}
	printf("file=%s %zu bytes; dev=%s codec=%s rate=%u ch=%u frag=%u x %u\n",
	       file, len, dev, codec_id == SND_AUDIOCODEC_MP3 ? "mp3" : "pcm",
	       rate, chans, frag, frags);

	int fd = open(dev, O_WRONLY | O_NONBLOCK);
	if (fd < 0) {
		perror("open compr (O_WRONLY|O_NONBLOCK)");
		return 2;
	}
	printf("open ok\n");
	dump_state(fd);

	struct snd_compr_params p;
	memset(&p, 0, sizeof p);
	p.buffer.fragment_size = frag;
	p.buffer.fragments = frags;
	p.no_wake_mode = 0;
	p.codec.id = codec_id;
	p.codec.ch_in = chans;
	p.codec.ch_out = chans;
	p.codec.sample_rate = rate;
	p.codec.bit_rate = codec_id == SND_AUDIOCODEC_MP3 ? 256000 : rate * 16 * chans;
	p.codec.rate_control = 0;
	p.codec.profile = 0;
	p.codec.level = 0;
	p.codec.ch_mode = 0;
	p.codec.format = (__u32)fmt;
	p.codec.align = 0;
	if (ioctl(fd, SNDRV_COMPRESS_SET_PARAMS, &p) < 0) {
		printf("SET_PARAMS: %m\n");
		close(fd);
		return 1;
	}
	printf("SET_PARAMS ok\n");
	dump_state(fd);
	dump_tstamp(fd, "post");

	/* old kernels start the stream implicitly on the first write when the
	 * state is PREPARED; older still need an explicit START. Do the
	 * explicit one and ignore EBUSY. */
	int rc = ioctl(fd, SNDRV_COMPRESS_START);
	printf("START -> %d (%s)\n", rc, rc ? strerror(errno) : "ok");
	dump_tstamp(fd, "after");

	double t0 = now_s(), last_log = t0;
	size_t off = 0;
	unsigned long long written = 0;
	int pollouts = 0, timeouts = 0;
	char chunk[4096];

	while (now_s() - t0 < secs) {
		if (off >= len) {
			/* loop the file so the test keeps making sound */
			off = 0;
			if (codec_id == SND_AUDIOCODEC_MP3) {
				__u32 r = mp3_rate(data, len);
				if (r && r != rate)
					break;
			}
		}
		size_t n = len - off;
		if (n > sizeof chunk)
			n = sizeof chunk;
		memcpy(chunk, data + off, n);

		struct pollfd pf = { .fd = fd, .events = POLLOUT };
		int pr = poll(&pf, 1, 200);
		if (pr == 0) {
			timeouts++;
		} else if (pr > 0) {
			ssize_t w = write(fd, chunk, n);
			if (w > 0) {
				off += (size_t)w;
				written += (unsigned long long)w;
				pollouts++;
			} else if (w < 0 && errno != EAGAIN && errno != EPIPE) {
				printf("write: %m\n");
				break;
			}
		}
		double t = now_s();
		if (t - last_log >= 2.0) {
			last_log = t;
			printf("t=%.1fs written=%llu (%zu/%zu) polls=%d timeouts=%d\n",
			       t - t0, written, off, len, pollouts, timeouts);
			dump_tstamp(fd, "live");
		}
		usleep(2000);
	}

	printf("stream phase done: written=%llu polls=%d timeouts=%d\n",
	       written, pollouts, timeouts);
	dump_tstamp(fd, "final");
	printf("DRAIN -> %d\n", ioctl(fd, SNDRV_COMPRESS_DRAIN));
	dump_tstamp(fd, "drain");
	usleep(300000);
	dump_tstamp(fd, "post-drain");
	printf("STOP -> %d\n", ioctl(fd, SNDRV_COMPRESS_STOP));
	close(fd);
	free(data);
	return 0;
}
