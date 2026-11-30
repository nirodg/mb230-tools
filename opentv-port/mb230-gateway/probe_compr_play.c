/* mb230-gateway/probe_compr_play.c — stream an MP3 to the ALSA compressed
 * endpoint (DSP decode) and play it. Usage: probe_compr_play <mp3> [dev]
 * (4.9-kernel compress UAPI layout, built with the armhf-cross headers). */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <sound/asound.h>
#include <sound/compress_offload.h>
#include <sound/compress_params.h>

int main(int argc, char **argv)
{
	const char *file = argc > 1 ? argv[1] : NULL;
	const char *dev = argc > 2 ? argv[2] : "/dev/snd/comprC2D1";
	if (!file) {
		fprintf(stderr, "usage: %s <mp3> [dev]\n", argv[0]);
		return 2;
	}
	int in = open(file, O_RDONLY);
	if (in < 0) {
		perror("open mp3");
		return 2;
	}
	int fd = open(dev, O_WRONLY);
	if (fd < 0) {
		perror("open compr");
		return 2;
	}

	struct snd_compr_params p;
	memset(&p, 0, sizeof p);
	p.buffer.fragment_size = 1024;
	p.buffer.fragments = 256;
	p.no_wake_mode = 0;
	p.codec.id = SND_AUDIOCODEC_MP3;
	p.codec.ch_in = 2;
	p.codec.ch_out = 2;
	p.codec.sample_rate = 48000;
	p.codec.bit_rate = 256000;
	p.codec.rate_control = 0; /* CBR */
	p.codec.profile = 0;
	p.codec.level = 0;
	p.codec.ch_mode = 0;
	p.codec.format = 0;
	p.codec.align = 0;
	if (ioctl(fd, SNDRV_COMPRESS_SET_PARAMS, &p) < 0) {
		perror("SET_PARAMS");
		return 1;
	}
	printf("params ok; streaming %s -> %s\n", file, dev);

	unsigned char buf[1024];
	ssize_t n;
	int started = 0;
	long total = 0;
	while ((n = read(in, buf, sizeof buf)) > 0) {
		ssize_t off = 0;
		while (off < n) {
			ssize_t w = write(fd, buf + off, (size_t)(n - off));
			if (w < 0) {
				perror("write");
				ioctl(fd, SNDRV_COMPRESS_STOP);
				close(fd);
				close(in);
				return 1;
			}
			off += w;
		}
		total += n;
		if (!started) {
			ioctl(fd, SNDRV_COMPRESS_START);
			started = 1;
			printf("started (first %ld bytes in)\n", total);
		}
	}
	if (!started)
		ioctl(fd, SNDRV_COMPRESS_START);
	printf("streamed %ld bytes; draining\n", total);
	ioctl(fd, SNDRV_COMPRESS_DRAIN);
	ioctl(fd, SNDRV_COMPRESS_STOP);
	close(fd);
	close(in);
	printf("done\n");
	return 0;
}
