#include "video.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/cpu.h>
#include <libavutil/frame.h>
#include <libavutil/log.h>
#include <libavutil/pixdesc.h>
#include <libavutil/pixfmt.h>

#include "app_log.h"

enum {
	// A picture comes out up to sixteen units after its own went in, where pictures are shown in another order
	// than they are sent: the times of the last so many units are kept.
	TIMES = 64,
	// The largest access unit taken: more than any picture of a camera's is.
	UNIT_MAX = 8 << 20,
	// FFmpeg's errors go to the log, the first so many whole and then one in so many: a stream joined in its
	// middle, or one that lost a piece, has a line or two for every picture until the next key frame.
	LOGGED_FIRST = 12,
	LOGGED_EVERY = 256,
	SAID_MAX = 200,
	// The tables a picture is made into colours with: what a sample adds to red, green and blue, as 16.16
	// fixed point, for each of the two ranges, and an end to the sum that is 0 to 255 whatever it comes to.
	LIMITED = 0,
	FULL = 1,
	RANGES = 2,
	SAMPLES = 256,
	FIXED = 65536,
	CLIP_BELOW = 320,
	CLIP_COUNT = 1024,
};

struct Video {
	AVCodecContext *context;
	AVPacket *packet;
	AVFrame *frame;
	// The time each unit came with, by its count, which goes through the decoder as the unit's time and comes
	// out with its picture.
	double seconds[TIMES];
	int64_t units;
	// Whether a picture of a kind that can't be shown has been logged.
	bool refused;
};

// FFmpeg is built without threads (deps/ffmpeg.sh), so its own locks do nothing, and the tables it makes the
// first time a decoder opens would be made twice over by two threads at once. The lock is never destroyed.
static pthread_mutex_t open_lock = PTHREAD_MUTEX_INITIALIZER;
static atomic_uint complaints;

static pthread_once_t tables_once = PTHREAD_ONCE_INIT;
static int32_t luma_table[RANGES][SAMPLES];
static int32_t red_table[RANGES][SAMPLES];
static int32_t green_cb_table[RANGES][SAMPLES];
static int32_t green_cr_table[RANGES][SAMPLES];
static int32_t blue_table[RANGES][SAMPLES];
static uint8_t clip_table[CLIP_COUNT];

// FFmpeg's own words. Only its errors are wanted, and not every one of those.
static void log_line(void *context, int level, const char *format, va_list arguments)
{
	(void)context;
	// A level may come with a tint for a terminal in the bits over its lowest eight.
	if (level >= 0)
		level &= 0xFF;
	if (level > AV_LOG_ERROR)
		return;
	const unsigned before = atomic_fetch_add_explicit(&complaints, 1, memory_order_relaxed);
	if (before >= LOGGED_FIRST && before % LOGGED_EVERY != 0)
		return;
	char line[SAID_MAX];
	(void)vsnprintf(line, sizeof line, format, arguments);
	size_t length = strlen(line);
	while (length > 0 && (line[length - 1] == '\n' || line[length - 1] == '\r' || line[length - 1] == ' '))
		line[--length] = '\0';
	if (length > 0)
		app_log("video: FFmpeg's complaint %u: %s", before + 1, line);
}

uint32_t video_complaints(void)
{
	return atomic_load_explicit(&complaints, memory_order_relaxed);
}

Video *video_open(void)
{
	Video *const video = calloc(1, sizeof *video);
	if (!video)
		return NULL;
	pthread_mutex_lock(&open_lock);
	av_log_set_callback(log_line);
	const AVCodec *const codec = avcodec_find_decoder(AV_CODEC_ID_H264);
	if (codec)
		video->context = avcodec_alloc_context3(codec);
	video->packet = av_packet_alloc();
	video->frame = av_frame_alloc();
	bool opened = false;
	if (video->context && video->packet && video->frame) {
		video->context->thread_count = 1;
		opened = avcodec_open2(video->context, codec, NULL) >= 0;
	}
	pthread_mutex_unlock(&open_lock);
	if (!opened) {
		video_close(video);
		return NULL;
	}
	return video;
}

void video_close(Video *video)
{
	if (!video)
		return;
	av_frame_free(&video->frame);
	av_packet_free(&video->packet);
	avcodec_free_context(&video->context);
	free(video);
}

void video_skip(Video *video, int level)
{
	if (!video)
		return;
	video->context->skip_frame = level <= 0 ? AVDISCARD_DEFAULT : level == 1 ? AVDISCARD_NONREF : AVDISCARD_NONKEY;
}

void video_quick(Video *video, bool quick)
{
	if (video)
		video->context->skip_loop_filter = quick ? AVDISCARD_ALL : AVDISCARD_DEFAULT;
}

// The picture the decoder has just given, as the app takes one: 1, or -1 for a kind that can't be shown.
static int picture_of(Video *video, double seconds, VideoPicture *picture)
{
	const AVFrame *const frame = video->frame;
	const bool plain = frame->format == AV_PIX_FMT_YUV420P || frame->format == AV_PIX_FMT_YUVJ420P;
	if (!plain || frame->width <= 0 || frame->height <= 0 || !frame->data[0] || !frame->data[1] || !frame->data[2]) {
		if (!video->refused) {
			const char *const name = av_get_pix_fmt_name((enum AVPixelFormat)frame->format);
			app_log("video: a picture of %dx%d as %s isn't 8 bits a sample and 4:2:0, and can't be shown",
				frame->width, frame->height, name ? name : "nothing FFmpeg has a name for");
			video->refused = true;
		}
		av_frame_unref(video->frame);
		return -1;
	}
	for (int i = 0; i < 3; i++) {
		picture->plane[i] = frame->data[i];
		picture->stride[i] = frame->linesize[i];
	}
	picture->width = frame->width;
	picture->height = frame->height;
	picture->full_range = frame->format == AV_PIX_FMT_YUVJ420P || frame->color_range == AVCOL_RANGE_JPEG;
	// The time of the unit the picture was sent as, if it is one of the last ones.
	picture->seconds = seconds;
	if (frame->pts >= 0 && frame->pts < video->units && video->units - frame->pts <= TIMES)
		picture->seconds = video->seconds[frame->pts % TIMES];
	return 1;
}

int video_decode(Video *video, const uint8_t *bytes, size_t count, double seconds, VideoPicture *picture)
{
	if (!video || !bytes || !picture || count == 0 || count > UNIT_MAX)
		return -1;
	// The last picture's planes end here.
	av_frame_unref(video->frame);
	// FFmpeg reads a little past a unit's end, and wants zeros there, which a packet of its own making has.
	if (av_new_packet(video->packet, (int)count) < 0)
		return -1;
	memcpy(video->packet->data, bytes, count);
	video->packet->pts = video->units;
	video->seconds[video->units % TIMES] = seconds;
	video->units++;
	int sent = avcodec_send_packet(video->context, video->packet);
	if (sent == AVERROR(EAGAIN)) {
		// A picture waits to be taken before anything more goes in: it is this call's, and the unit goes in
		// after it.
		const int waiting = avcodec_receive_frame(video->context, video->frame);
		sent = avcodec_send_packet(video->context, video->packet);
		av_packet_unref(video->packet);
		if (waiting >= 0)
			return picture_of(video, seconds, picture);
		return sent < 0 ? -1 : 0;
	}
	av_packet_unref(video->packet);
	if (sent < 0)
		return -1;
	const int received = avcodec_receive_frame(video->context, video->frame);
	if (received == AVERROR(EAGAIN))
		return 0;
	if (received < 0)
		return -1;
	return picture_of(video, seconds, picture);
}

// The tables: BT.601's sums, for samples of 16 to 235 (Cb and Cr 16 to 240) and for samples of 0 to 255, each
// with half a unit in the luma's part so that the sum is rounded.
static void make_tables(void)
{
	static const double LUMA[RANGES] = { 255.0 / 219.0, 1.0 };
	static const double CHROMA[RANGES] = { 255.0 / 224.0, 1.0 };
	static const int32_t BLACK[RANGES] = { 16, 0 };
	for (int range = 0; range < RANGES; range++) {
		for (int sample = 0; sample < SAMPLES; sample++) {
			const double chroma = (double)(sample - 128) * CHROMA[range] * FIXED;
			luma_table[range][sample] = (int32_t)((double)(sample - BLACK[range]) * LUMA[range] * FIXED) + FIXED / 2;
			red_table[range][sample] = (int32_t)(1.402 * chroma);
			green_cb_table[range][sample] = (int32_t)(-0.344136 * chroma);
			green_cr_table[range][sample] = (int32_t)(-0.714136 * chroma);
			blue_table[range][sample] = (int32_t)(1.772 * chroma);
		}
	}
	for (int i = 0; i < CLIP_COUNT; i++) {
		const int value = i - CLIP_BELOW;
		clip_table[i] = (uint8_t)(value < 0 ? 0 : value > 255 ? 255 : value);
	}
}

void video_to_argb(const VideoPicture *picture, int step, uint32_t *argb, int out_width, int out_height)
{
	if (!picture || !argb || out_width <= 0 || out_height <= 0)
		return;
	(void)pthread_once(&tables_once, make_tables);
	if (step < 1)
		step = 1;
	const bool sound = picture->plane[0] && picture->plane[1] && picture->plane[2] && picture->width > 0 &&
		picture->height > 0;
	const int across = !sound ? 0 : picture->width / step < out_width ? picture->width / step : out_width;
	const int down = !sound ? 0 : picture->height / step < out_height ? picture->height / step : out_height;
	const int range = picture->full_range ? FULL : LIMITED;
	const int32_t *const luma = luma_table[range];
	const int32_t *const red = red_table[range];
	const int32_t *const green_cb = green_cb_table[range];
	const int32_t *const green_cr = green_cr_table[range];
	const int32_t *const blue = blue_table[range];
	const uint8_t *const clip = clip_table + CLIP_BELOW;
	for (int row = 0; row < out_height; row++) {
		// One store a texel, a word each: the GPU's memory takes no other kind (xsdk:docs/PITFALLS.md, "Plain
		// stores to GPU memory").
		volatile uint32_t *const out = argb + (size_t)row * (size_t)out_width;
		int column = 0;
		if (row < down) {
			const int y = row * step;
			const uint8_t *const luma_row = picture->plane[0] + (ptrdiff_t)y * picture->stride[0];
			const uint8_t *const cb_row = picture->plane[1] + (ptrdiff_t)(y / 2) * picture->stride[1];
			const uint8_t *const cr_row = picture->plane[2] + (ptrdiff_t)(y / 2) * picture->stride[2];
			for (; column < across; column++) {
				const int x = column * step;
				const int32_t light = luma[luma_row[x]];
				const uint8_t cb = cb_row[x / 2];
				const uint8_t cr = cr_row[x / 2];
				const uint32_t r = clip[(light + red[cr]) >> 16];
				const uint32_t g = clip[(light + green_cb[cb] + green_cr[cr]) >> 16];
				const uint32_t b = clip[(light + blue[cb]) >> 16];
				out[column] = 0xFF000000u | r << 16 | g << 8 | b;
			}
		}
		for (; column < out_width; column++)
			out[column] = 0xFF000000u;
	}
}

static uint64_t sum_rows(uint64_t sum, const uint8_t *plane, int stride, int width, int height)
{
	for (int y = 0; y < height; y++) {
		const uint8_t *const row = plane + (ptrdiff_t)y * stride;
		for (int x = 0; x < width; x++)
			sum = (sum ^ row[x]) * 0x100000001B3u;
	}
	return sum;
}

uint64_t video_sum(uint64_t sum, const VideoPicture *picture)
{
	if (!picture || !picture->plane[0] || !picture->plane[1] || !picture->plane[2])
		return sum;
	const int half_width = (picture->width + 1) / 2;
	const int half_height = (picture->height + 1) / 2;
	sum = sum_rows(sum, picture->plane[0], picture->stride[0], picture->width, picture->height);
	sum = sum_rows(sum, picture->plane[1], picture->stride[1], half_width, half_height);
	return sum_rows(sum, picture->plane[2], picture->stride[2], half_width, half_height);
}

bool video_check(void)
{
	Video *const video = video_open();
	const unsigned version = avcodec_version();
	// On the console's kind of CPU FFmpeg has routines written with AltiVec, taken when its own word of the CPU
	// says so.
#if defined(__powerpc__) || defined(__PPC__)
	const char *const how = (av_get_cpu_flags() & AV_CPU_FLAG_ALTIVEC) ? ", with its AltiVec code" : ", as plain C";
#else
	const char *const how = "";
#endif
	app_log("video: FFmpeg's H.264 decoder %s: FFmpeg %s, libavcodec %u.%u.%u, %s%s", video ? "opened" : "didn't open",
		av_version_info(), version >> 16, version >> 8 & 0xFFu, version & 0xFFu, avcodec_license(), how);
	video_close(video);
	return video != NULL;
}
