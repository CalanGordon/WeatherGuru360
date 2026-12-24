// A camera's video made into pictures, with no xsdk call in it: FFmpeg's H.264 decoder (libavcodec, LGPL), which
// the build makes for the console and for the test's machine alike (deps/ffmpeg.sh), behind the few calls the app
// needs. The access units come from src/hls.h. FFmpeg is built without threads of its own, so a decoder works on
// the thread that calls it: a Video is for one thread at a time, and two of them may be on two threads.
#ifndef APP_VIDEO_H
#define APP_VIDEO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// A decoded picture: 8 bits a sample, Cb and Cr half the size each way (4:2:0). Valid until the next video_decode.
typedef struct {
	const uint8_t *plane[3];
	int stride[3];
	int width;
	int height;
	double seconds;
	// Whether its samples use all of 0 to 255, as a camera's often do, and not 16 to 235 (Cb and Cr 16 to 240):
	// the stream says which.
	bool full_range;
} VideoPicture;

typedef struct Video Video;

// NULL if there is no decoder.
Video *video_open(void);
void video_close(Video *video);
// One access unit of H.264 in, Annex B (start codes), with its presentation time. 1 and *picture filled if a
// picture came out, 0 if none yet, -1 if the decoder refused it. Pictures come out in the order they are shown,
// each with the time its own unit came with; none comes before the first unit a decoder can start at.
int video_decode(Video *video, const uint8_t *bytes, size_t count, double seconds, VideoPicture *picture);
// How much the decoder may skip to keep up: 0 nothing, 1 frames nothing refers to, 2 all but key frames.
void video_skip(Video *video, int level);
// Has the decoder leave the blocks' edges unsmoothed, which is a fifth or so of its work: for pictures so large
// that they are shown at half their size, where it doesn't show. The pictures are then not the stream's to
// the last bit.
void video_quick(Video *video, bool quick);
// A picture as 0xAARRGGBB texels, alpha 255, every `step`th sample each way (1, 2 or 4): out_width and out_height
// are the picture's size divided by step, rounded down. BT.601, limited range, or full range for a picture that
// says so. Texels past the picture, should more be asked for, are black. Each texel is stored once and as one
// 32-bit word, so `argb` may be memory the GPU reads.
void video_to_argb(const VideoPicture *picture, int step, uint32_t *argb, int out_width, int out_height);
// A sum over every sample of a picture, carried on from `sum`, which is 0 for the first: the same wherever
// FFmpeg decodes the same stream, so a console can be held to what the build's own machine got.
uint64_t video_sum(uint64_t sum, const VideoPicture *picture);
// That sum over all the pictures of the two seconds of a camera's stream the app has built in
// (tests/video/iowa_segment.mp4, src/assets.h), as the build's own machine gets it: tests/video_test.c holds
// its own decoding to this, and the console its own (src/cams_loader.c).
#define VIDEO_SAMPLE_SUM UINT64_C(0x74D460DF23D1D5A4)
// Opens a decoder and closes it again, and says in the log whether it opened, which FFmpeg it is, under which
// licence, and whether its AltiVec code is in use: true if it opened.
bool video_check(void);
// How many lines of error FFmpeg has had to say since the app started, of which the log has the first few.
uint32_t video_complaints(void);

#endif
