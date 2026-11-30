/* mb230-gateway/probe_compr3.c — what ioctl contract does the Novatek
 * compress driver actually want?
 *
 * probe_compr2 established: SET_PARAMS succeeds and allocates a 128 KiB
 * ring (AVAIL reports it, and it fills), but SNDRV_COMPRESS_START returns
 * -EPERM, which in snd_compr_start() means "state != PREPARED". Meanwhile
 * the vendor's own tinycompress (inside libNDAL3.so) never issues the
 * standard stream-control numbers at all:
 *
 *   compress_start          ioctl(fd, 0x4332)      (_IO('C',0x32))
 *   compress_stop           ioctl(fd, 0x4333)
 *   compress_pause          ioctl(fd, 0x4330)
 *   compress_resume         ioctl(fd, 0x4331)
 *   compress_drain          ioctl(fd, 0x4334)
 *   compress_next_track     ioctl(fd, 0x4335)
 *   compress_partial_drain  ioctl(fd, 0x4336)
 *   compress_get_tstamp     ioctl(fd, 0x4320)
 *   compress_get_hpointer   ioctl(fd, 0x4321)
 *   compress_open           ioctl(fd, 0xC0C44310, buf196)  // -> frag_size @8, frags @20
 *                           ioctl(fd, 0xC0844312, buf132)  // compr_config @+8
 *
 * So this probe walks the candidate sequences and prints the errno of every
 * step, on a fresh fd each time. It also dlopen()s the vendor lib and calls
 * its own compress_open(), which is the definitive ABI.
 *
 * Nothing here writes audio: this only asks whether a stream can be started.
 *
 * usage: probe_compr3 [--dev PATH] [--codec mp3|pcm] [--rate N]
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <sound/asound.h>
#include <sound/compress_offload.h>
#include <sound/compress_params.h>

/* Novatek's private compress ioctls, read out of libNDAL3.so's tinycompress. */
#define V_SETUP   0xC0C44310UL	/* in/out 196 bytes: frag_size @8, frags @20 */
#define V_PARAMS  0xC0844312UL	/* in 132 bytes: compr_config at +8 */
#define V_TSTAMP  0x4320UL
#define V_AVAIL   0x4321UL	/* hpointer */
#define V_PAUSE   0x4330UL
#define V_RESUME  0x4331UL
#define V_START   0x4332UL
#define V_STOP    0x4333UL
#define V_DRAIN   0x4334UL

static const char *dev = "/dev/snd/comprC2D1";
static __u32 codec_id = SND_AUDIOCODEC_MP3;
static __u32 rate = 48000;
static __u32 chans = 2;
static __u32 frag = 1024;
static __u32 frags = 256;

static void fill_params(struct snd_compr_params *p, __u32 id, __u32 r, __u32 ch)
{
	memset(p, 0, sizeof *p);
	p->buffer.fragment_size = frag;
	p->buffer.fragments = frags;
	p->no_wake_mode = 0;
	p->codec.id = id;
	p->codec.ch_in = ch;
	p->codec.ch_out = ch;
	p->codec.sample_rate = r;
	p->codec.bit_rate = (id == SND_AUDIOCODEC_MP3) ? 256000 : r * 16 * ch;
	p->codec.format = 0;
}

/* unaligned-safe word access into the vendor's opaque buffers */
static void put32(unsigned char *b, int off, __u32 v) { memcpy(b + off, &v, 4); }
static __u32 get32(const unsigned char *b, int off)
{
	__u32 v;
	memcpy(&v, b + off, 4);
	return v;
}

static int xi(int fd, unsigned long cmd, void *arg, const char *name)
{
	errno = 0;
	int rc = ioctl(fd, cmd, arg);
	printf("    %-24s 0x%08lx -> %2d  %s\n", name, cmd, rc,
	       rc < 0 ? strerror(errno) : "ok");
	return rc;
}

static void show_counters(int fd)
{
	__u32 av = 0xdeadbeef;
	unsigned long hp = 0xdeadbeef;
	struct snd_compr_params gp;

	errno = 0;
	int r1 = ioctl(fd, SNDRV_COMPRESS_AVAIL, &av);
	int e1 = errno;
	errno = 0;
	int r2 = ioctl(fd, V_AVAIL, &hp);
	int e2 = errno;
	memset(&gp, 0, sizeof gp);
	errno = 0;
	int r3 = ioctl(fd, SNDRV_COMPRESS_GET_PARAMS, &gp);
	int e3 = errno;

	printf("    counters: std_avail rc=%d(%s) val=%u | vendor_hptr rc=%d(%s) val=%lu"
	       " | get_params rc=%d(%s) id=0x%x rate=%u\n",
	       r1, r1 < 0 ? strerror(e1) : "ok", av,
	       r2, r2 < 0 ? strerror(e2) : "ok", hp,
	       r3, r3 < 0 ? strerror(e3) : "ok", gp.codec.id, gp.codec.sample_rate);
}

/* One full attempt: open -> optional vendor setup/params -> std params ->
 * start with the given command. Returns 0 if start reported success. */
static int attempt(const char *label, int vendor_setup, int vendor_params,
		   unsigned long start_cmd)
{
	printf("  [%s]\n", label);
	int fd = open(dev, O_WRONLY | O_NONBLOCK);
	if (fd < 0) {
		printf("    open -> -1 %s\n", strerror(errno));
		return -1;
	}

	unsigned char b196[196], b132[132];
	memset(b196, 0, sizeof b196);
	memset(b132, 0, sizeof b132);

	if (vendor_setup) {
		if (xi(fd, V_SETUP, b196, "vendor setup(196)") < 0) {
			printf("    (continuing anyway)\n");
		} else {
			printf("      -> frag_size=%u frags=%u\n",
			       get32(b196, 8), get32(b196, 20));
		}
	}

	if (vendor_params) {
		/* struct { u32 unk[2]; struct compr_config cfg; u32 unk2; }
		 * cfg = { frag_size, fragments, snd_codec } */
		put32(b132, 8, frag);
		put32(b132, 12, frags);
		put32(b132, 16, codec_id);
		put32(b132, 20, chans);
		put32(b132, 24, chans);
		put32(b132, 28, rate);
		put32(b132, 32, (codec_id == SND_AUDIOCODEC_MP3) ? 256000 : rate * 32);
		xi(fd, V_PARAMS, b132, "vendor params(132)");
	}

	struct snd_compr_params p;
	fill_params(&p, codec_id, rate, chans);
	if (xi(fd, SNDRV_COMPRESS_SET_PARAMS, &p, "std SET_PARAMS") == 0)
		show_counters(fd);

	int rc = xi(fd, start_cmd, NULL, start_cmd == V_START ? "vendor START" : "std START");
	if (rc == 0) {
		show_counters(fd);
		/* does it actually accept data now? */
		static char buf[4096];
		memset(buf, 0, sizeof buf);
		errno = 0;
		ssize_t w = write(fd, buf, sizeof buf);
		printf("    write(4096) -> %zd %s\n", w, w < 0 ? strerror(errno) : "ok");
		show_counters(fd);
		xi(fd, V_STOP, NULL, "vendor STOP");
	}
	close(fd);
	return rc;
}

/* The definitive test: let the vendor's own tinycompress do the open. */
static void vendor_dlopen(void)
{
	static const char *paths[] = {
		"/mtd_apexe/board/lib/libNDAL3.so",
		"/vendor/lib/libNDAL3.so",
		NULL,
	};
	void *h = NULL;
	for (int i = 0; paths[i] && !h; i++) {
		h = dlopen(paths[i], RTLD_NOW);
		printf("  dlopen(%s) -> %s\n", paths[i], h ? "ok" : dlerror());
	}
	if (!h)
		return;

	void *fo = dlsym(h, "compress_open");
	void *fst = dlsym(h, "compress_start");
	void *fw = dlsym(h, "compress_write");
	void *fhp = dlsym(h, "compress_get_hpointer");
	printf("  dlsym: open=%p start=%p write=%p hpointer=%p\n", fo, fst, fw, fhp);
	if (!fo)
		return;

	/* compress_open(card, device, flags, struct compr_config *)
	 * The lib validates cfg->fragment_size and cfg->fragments at +0/+4 and
	 * memcpy()s 120 bytes out of it, so give it a zeroed superset. */
	static unsigned char cfg[256];
	static const unsigned flags_try[] = { 0x10000000, 0x20000000, 0x30000000,
					      O_WRONLY, O_RDWR, 0 };
	for (unsigned i = 0; i < sizeof flags_try / sizeof *flags_try; i++) {
		memset(cfg, 0, sizeof cfg);
		put32(cfg, 0, frag);
		put32(cfg, 4, frags);
		put32(cfg, 8, codec_id);
		put32(cfg, 12, chans);
		put32(cfg, 16, chans);
		put32(cfg, 20, rate);
		put32(cfg, 24, (codec_id == SND_AUDIOCODEC_MP3) ? 256000 : rate * 32);

		errno = 0;
		void *c = ((void *(*)(unsigned, unsigned, unsigned, void *))fo)
			(2, 1, flags_try[i], cfg);
		printf("  compress_open(2,1,0x%08x) -> %p %s\n", flags_try[i], c,
		       c ? "" : strerror(errno));
		if (!c || c == (void *)-1)
			continue;

		if (fst) {
			errno = 0;
			int rc = ((int (*)(void *))fst)(c);
			printf("    compress_start -> %d %s\n", rc,
			       rc < 0 ? strerror(errno) : "ok");
		}
		if (fhp) {
			unsigned long hp = 0xdeadbeef;
			errno = 0;
			int rc = ((int (*)(void *, unsigned long *))fhp)(c, &hp);
			printf("    compress_get_hpointer -> %d %s val=%lu\n", rc,
			       rc < 0 ? strerror(errno) : "ok", hp);
		}
		break;	/* first successful open is enough */
	}
}

/* Does any compress node accept a start? Walk the whole set. */
static void try_nodes(void)
{
	printf("\n== node sweep: open -> SET_PARAMS -> START ==\n");
	for (int d = 1; d <= 10; d++) {
		char path[64];
		snprintf(path, sizeof path, "/dev/snd/comprC2D%d", d);
		int fd = open(path, O_WRONLY | O_NONBLOCK);
		if (fd < 0) {
			printf("  %-22s open -> %s\n", path, strerror(errno));
			continue;
		}
		struct snd_compr_params p;
		fill_params(&p, SND_AUDIOCODEC_MP3, 48000, 2);
		errno = 0;
		int rp = ioctl(fd, SNDRV_COMPRESS_SET_PARAMS, &p);
		int ep = errno;
		errno = 0;
		int rs = ioctl(fd, SNDRV_COMPRESS_START);
		int es = errno;
		printf("  %-22s SET_PARAMS=%d(%s) START=%d(%s)\n", path, rp,
		       rp < 0 ? strerror(ep) : "ok", rs, rs < 0 ? strerror(es) : "ok");
		close(fd);
	}
}

int main(int argc, char **argv)
{
	int sweep = 0, nodes = 0;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--dev") && i + 1 < argc)
			dev = argv[++i];
		else if (!strcmp(argv[i], "--codec") && i + 1 < argc)
			codec_id = strcmp(argv[++i], "pcm") ? SND_AUDIOCODEC_MP3
							   : SND_AUDIOCODEC_PCM;
		else if (!strcmp(argv[i], "--rate") && i + 1 < argc)
			rate = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--sweep"))
			sweep = 1;
		else if (!strcmp(argv[i], "--nodes"))
			nodes = 1;
	}

	printf("dev=%s codec=%s rate=%u ch=%u frag=%u x %u\n", dev,
	       codec_id == SND_AUDIOCODEC_MP3 ? "mp3" : "pcm", rate, chans, frag, frags);

	if (nodes) {
		try_nodes();
		return 0;
	}

	/* Which numbers does the driver actually implement? An unhandled ioctl
	 * must come back -ENOTTY; anything returning 0 is real. This decides
	 * whether SET_PARAMS ever moved the stream out of OPEN. */
	printf("\n== ioctl sweep (fresh fd each) ==\n");
	struct { unsigned long cmd; const char *name; int needs_arg; } tbl[] = {
		{ 0x40044377UL, "bogus _IOW('C',0x77,4)", 1 },
		{ 0x80044378UL, "bogus _IOR('C',0x78,4)", 1 },
		{ SNDRV_COMPRESS_GET_CAPS,      "old GET_CAPS", 1 },
		{ SNDRV_COMPRESS_SET_PARAMS,    "old SET_PARAMS", 1 },
		{ SNDRV_COMPRESS_GET_PARAMS,    "old GET_PARAMS", 1 },
		{ SNDRV_COMPRESS_TSTAMP,        "old TSTAMP", 1 },
		{ SNDRV_COMPRESS_AVAIL,         "old AVAIL", 1 },
		{ SNDRV_COMPRESS_START,         "old START", 0 },
		{ SNDRV_COMPRESS_STOP,          "old STOP", 0 },
		{ SNDRV_COMPRESS_PAUSE,         "old PAUSE", 1 },
		{ 0xC0444303UL, "new SET_PARAMS", 1 },
		{ 0x80204301UL, "new GET_CAPS", 1 },
		{ 0x80044309UL, "new AVAIL", 1 },
		{ 0x430FUL,     "new START", 0 },
		{ 0x4310UL,     "new STOP", 0 },
	};
	static unsigned char arg[512];
	for (unsigned i = 0; i < sizeof tbl / sizeof *tbl; i++) {
		int fd = open(dev, O_WRONLY | O_NONBLOCK);
		if (fd < 0) {
			printf("  open -> -1 %s\n", strerror(errno));
			break;
		}
		memset(arg, 0, sizeof arg);
		errno = 0;
		int rc = ioctl(fd, tbl[i].cmd, tbl[i].needs_arg ? (void *)arg : NULL);
		printf("  %-26s 0x%08lx -> %2d %s\n", tbl[i].name, tbl[i].cmd, rc,
		       rc < 0 ? strerror(errno) : "HANDLED");
		close(fd);
	}

	if (sweep)
		return 0;

	/* Baseline: exactly what probe_compr2 did. */
	attempt("std params + std START", 0, 0, SNDRV_COMPRESS_START);
	/* Same stream, but start with the number the vendor lib uses. */
	attempt("std params + vendor START", 0, 0, V_START);
	/* Vendor buffer negotiation first. */
	attempt("vendor setup + std params + vendor START", 1, 0, V_START);
	/* Full vendor sequence. */
	attempt("vendor setup + vendor params + vendor START", 1, 1, V_START);

	printf("\n== vendor tinycompress (dlopen) ==\n");
	vendor_dlopen();
	return 0;
}
