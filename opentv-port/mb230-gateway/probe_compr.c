/* mb230-gateway/probe_compr.c — enumerate the ALSA compressed-offload
 * endpoints on the MB230 and dump each DSP's codec capabilities.
 * (Built against the cross toolchain's 4.4-era sound UAPI — the TV kernel
 * is 4.9, whose compress struct layout predates the modern one.) */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <sound/asound.h>
#include <sound/compress_offload.h>
#include <sound/compress_params.h>

static const char *codec_name(__u32 id)
{
	switch (id) {
	case SND_AUDIOCODEC_PCM: return "PCM";
	case SND_AUDIOCODEC_MP3: return "MP3";
	case SND_AUDIOCODEC_AAC: return "AAC";
	case 13: return "MP2";
	default: return "?";
	}
}

static void dump_endpoint(const char *path)
{
	int fd = open(path, O_WRONLY);
	if (fd < 0) {
		fd = open(path, O_RDWR);
		if (fd < 0) {
			printf("compr: %s: open: %m\n", path);
			return;
		}
	}
	int ver = 0;
	ioctl(fd, SNDRV_COMPRESS_IOCTL_VERSION, &ver);
	struct snd_compr_caps caps;
	memset(&caps, 0, sizeof caps);
	if (ioctl(fd, SNDRV_COMPRESS_GET_CAPS, &caps) < 0) {
		printf("compr: %s: GET_CAPS: %m\n", path);
		close(fd);
		return;
	}
	printf("compr: %s ver=0x%x dir=%u frag[%u..%u]x[%u..%u] codecs=%u\n",
	       path, ver, caps.direction,
	       caps.min_fragment_size, caps.max_fragment_size,
	       caps.min_fragments, caps.max_fragments, caps.num_codecs);
	for (__u32 c = 0; c < caps.num_codecs && c < MAX_NUM_CODECS; c++) {
		__u32 id = caps.codecs[c];
		struct snd_compr_codec_caps cc;
		memset(&cc, 0, sizeof cc);
		cc.codec = id;
		if (ioctl(fd, SNDRV_COMPRESS_GET_CODEC_CAPS, &cc) < 0) {
			printf("compr: %s: codec %s(0x%x): caps: %m\n", path,
			       codec_name(id), id);
			continue;
		}
		printf("compr: %s: codec %s(0x%x) desc=%u\n", path,
		       codec_name(id), id, cc.num_descriptors);
		for (__u32 d = 0; d < cc.num_descriptors &&
			     d < MAX_NUM_CODEC_DESCRIPTORS; d++) {
			struct snd_codec_desc *ds = &cc.descriptor[d];
			printf("compr:   [%u] ch<=%u rates: ", d, ds->max_ch);
			for (__u32 r = 0; r < ds->num_sample_rates && r < MAX_NUM_SAMPLE_RATES; r++)
				printf("%u ", ds->sample_rates[r]);
			printf("bitrates:");
			for (__u32 b = 0; b < ds->num_bitrates && b < MAX_NUM_BITRATES; b++)
				printf(" %u", ds->bit_rate[b]);
			printf("\n");
		}
	}
	close(fd);
}

int main(void)
{
	char path[48];
	for (int card = 0; card <= 3; card++)
		for (int dev = 0; dev <= 11; dev++) {
			snprintf(path, sizeof path, "/dev/snd/comprC%dD%d",
				 card, dev);
			if (access(path, F_OK) == 0)
				dump_endpoint(path);
		}
	return 0;
}
