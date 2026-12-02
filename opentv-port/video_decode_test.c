/* video_decode_test.c — verify the vendor ffmpeg 4.0 decode path on the MB230.
 *
 * Opens a media file, finds the video stream, opens the decoder, and decodes a
 * handful of frames. Prints codec/resolution/frame count. This proves the
 * launcher's media.c decode path (libavcodec.so.58 etc. from /lib/opera) works
 * on-device — the display/audio layers are already verified separately.
 *
 * Build (dynamic, against the vendor ffmpeg in /tmp/opencode/vendor-ffmpeg):
 *   arm-linux-gnueabihf-gcc -O2 -marm -mfloat-abi=hard \
 *     -I/tmp/opencode/vendor-ffmpeg/include video_decode_test.c \
 *     -L/tmp/opencode/vendor-ffmpeg/lib -lavformat -lavcodec -lavutil \
 *     -Wl,-rpath,/vendor/lib/opera -o video_decode_test
 */
#include <stdio.h>
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>

int main(int argc, char **argv)
{
	const char *path = argc > 1 ? argv[1] : "/buffer/opentv-port/media/promo.mp4";
	AVFormatContext *ic = NULL;
	if (avformat_open_input(&ic, path, NULL, NULL) != 0) {
		fprintf(stderr, "FAIL: avformat_open_input(%s)\n", path);
		return 1;
	}
	if (avformat_find_stream_info(ic, NULL) < 0) {
		fprintf(stderr, "FAIL: avformat_find_stream_info\n");
		return 1;
	}
	int vi = av_find_best_stream(ic, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
	if (vi < 0) {
		fprintf(stderr, "FAIL: no video stream\n");
		return 1;
	}
	AVCodecParameters *par = ic->streams[vi]->codecpar;
	const AVCodec *codec = avcodec_find_decoder(par->codec_id);
	if (!codec) {
		fprintf(stderr, "FAIL: no decoder for codec_id=%d\n", par->codec_id);
		return 1;
	}
	AVCodecContext *cdc = avcodec_alloc_context3(codec);
	if (avcodec_parameters_to_context(cdc, par) < 0 ||
	    avcodec_open2(cdc, codec, NULL) < 0) {
		fprintf(stderr, "FAIL: avcodec_open2 (%s)\n", codec->name);
		return 1;
	}
	printf("codec=%s %dx%d duration=%llds\n",
	       codec->name, cdc->width, cdc->height,
	       (long long)(ic->duration / AV_TIME_BASE));

	AVPacket *pkt = av_packet_alloc();
	AVFrame *frame = av_frame_alloc();
	int nframes = 0;
	while (av_read_frame(ic, pkt) >= 0 && nframes < 5) {
		if (pkt->stream_index == vi) {
			if (avcodec_send_packet(cdc, pkt) == 0) {
				while (avcodec_receive_frame(cdc, frame) == 0)
					nframes++;
			}
		}
		av_packet_unref(pkt);
	}
	printf("DECODE %s (%d frames, %dx%d)\n",
	       nframes > 0 ? "OK" : "FAIL", nframes,
	       frame->width, frame->height);
	return nframes > 0 ? 0 : 1;
}
