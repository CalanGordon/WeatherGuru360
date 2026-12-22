#include "shot.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

#include "app_log.h"
#include "stb_image_write.h"
#include "threads.h"
#include "xsdk/gpu.h"
#include "xsdk/present.h"
#include "xsdk/texture.h"

enum {
	FENCE_TIMEOUT_MS = 2000,
	JPEG_QUALITY = 92,
	// The hardware thread a shot is written on, off the drawing thread's core (threads.h).
	WRITER_THREAD = 2,
	// FATX names hold 42 characters; "shot_99.jpg" is 11.
	SHOTS_MAX = 100,
	NAME_MAX_BYTES = 32,
};

typedef struct {
	uint32_t *pixels;
	uint32_t width;
	uint32_t height;
	uint32_t number;
	char why[48];
} Shot;

static pthread_t writer;
static bool writer_started;
static volatile bool writer_busy;
static uint32_t next_number;

static void write_file(void *context, void *data, int size)
{
	FILE *const file = context;
	if (fwrite(data, 1, (size_t)size, file) != (size_t)size)
		clearerr(file);
}

// Turns the frame's words into red, green and blue bytes in place, then writes the JPEG.
static void *write_shot(void *context)
{
	Shot *const shot = context;
	threads_move(WRITER_THREAD, "a screenshot's writing");
	const size_t pixels = (size_t)shot->width * shot->height;
	uint8_t *const rgb = (uint8_t *)shot->pixels;
	for (size_t i = 0; i < pixels; i++) {
		// The front buffer's words hold blue, green, red, then alpha, from the top byte down (xsdk:docs/HARDWARE.md,
		// "A title's buffer on screen"). Three bytes are written where four were read, so nothing unread is lost.
		const uint32_t word = shot->pixels[i];
		rgb[i * 3] = (uint8_t)(word >> 8);
		rgb[i * 3 + 1] = (uint8_t)(word >> 16);
		rgb[i * 3 + 2] = (uint8_t)(word >> 24);
	}
	char name[NAME_MAX_BYTES];
	(void)snprintf(name, sizeof name, "game:\\shot_%02u.jpg", (unsigned)shot->number);
	FILE *const file = fopen(name, "wb");
	bool written = false;
	if (file) {
		written = stbi_write_jpg_to_func(write_file, file, (int)shot->width, (int)shot->height, 3, rgb, JPEG_QUALITY);
		written = fclose(file) == 0 && written;
	}
	// mac/shots.sh reads this line to know which files to fetch.
	if (written)
		app_log("shot: wrote shot_%02u.jpg, %ux%u, %s", (unsigned)shot->number, (unsigned)shot->width,
			(unsigned)shot->height, shot->why);
	else
		app_log("shot: couldn't write %s", name);
	free(shot->pixels);
	free(shot);
	writer_busy = false;
	return NULL;
}

bool shot_take(uint32_t address, uint32_t width, uint32_t height, const char *why)
{
	if (writer_busy || next_number >= SHOTS_MAX)
		return false;
	shot_finish();
	const NTSTATUS status = xsdk_gpu_wait(xsdk_gpu_fence(), FENCE_TIMEOUT_MS);
	if (!NT_SUCCESS(status)) {
		app_log("shot: xsdk_gpu_wait failed: 0x%08X", (unsigned)status);
		return false;
	}
	// The frame lies in memory as a tiled texture does, so a download untiles it.
	XsdkTexture frame;
	const NTSTATUS init = xsdk_texture_init(&frame, XSDK_FORMAT_A8R8G8B8, width, height, 1, true);
	Shot *const shot = calloc(1, sizeof *shot);
	uint32_t *const pixels = malloc((size_t)width * height * sizeof pixels[0]);
	if (!NT_SUCCESS(init) || !shot || !pixels) {
		app_log("shot: no texture or memory for a %ux%u frame: 0x%08X", (unsigned)width, (unsigned)height,
			(unsigned)init);
		free(pixels);
		free(shot);
		return false;
	}
	xsdk_texture_attach(&frame, xsdk_present_pixels(address));
	xsdk_texture_download_rows(&frame, 0, 0, height, pixels, width * (uint32_t)sizeof pixels[0]);
	shot->pixels = pixels;
	shot->width = width;
	shot->height = height;
	shot->number = next_number++;
	(void)snprintf(shot->why, sizeof shot->why, "%s", why);
	writer_busy = true;
	if (pthread_create(&writer, NULL, write_shot, shot) != 0) {
		app_log("shot: pthread_create failed");
		writer_busy = false;
		free(pixels);
		free(shot);
		return false;
	}
	writer_started = true;
	return true;
}

void shot_finish(void)
{
	if (writer_started) {
		pthread_join(writer, NULL);
		writer_started = false;
	}
}
