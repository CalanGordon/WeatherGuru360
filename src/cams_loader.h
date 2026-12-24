// Fetches the cameras' lists (src/cams.h), one after another on a thread, Australia's first, and on another
// thread the picture of the one camera the app is looking at: its still, asked for again as often as its owner
// makes a new one. Nothing of either is kept on disk.
#ifndef APP_CAMS_LOADER_H
#define APP_CAMS_LOADER_H

#include <stdbool.h>
#include <stdint.h>

#include "cams.h"

typedef struct {
	// Cameras held, and of those the ones with a stream of video.
	uint32_t cameras;
	uint32_t with_video;
	// Lists read, lists that failed, and how many there are.
	uint32_t lists;
	uint32_t lists_failed;
	uint32_t lists_all;
	// Pictures had, and requests for one that came to nothing.
	uint32_t pictures;
	uint32_t pictures_failed;
	// Cameras that were watched.
	uint32_t watched;
} CamsLoaderCounts;

// What is held of the camera watched.
typedef struct {
	// The camera, -1 for none.
	int32_t index;
	// Counts up with every new picture, and when the camera changes.
	uint32_t serial;
	// The picture's size; 0 by 0 while there is none.
	uint32_t width;
	uint32_t height;
	// Asked for and not yet here; and asked for and not to be had.
	bool waiting;
	bool failed;
	// The picture moves: it is of a stream.
	bool video;
	// How long ago the picture arrived, seconds.
	float age;
} CamsFeed;

// The picture's rows of 0xAARRGGBB words, `stride` words apart, `width` of them used in each of `height` rows.
typedef void (*CamsTake)(void *context, const uint32_t *argb, uint32_t stride, uint32_t width, uint32_t height);

void cams_loader_start(void);
// After http_stop. False if a thread was still busy and is left to the exit.
bool cams_loader_stop(void);
// The table, which is only ever added to: its first cams_loader_count() cameras are whole and never change, so
// they are read with no lock. NULL without memory.
const Cams *cams_loader_table(void);
uint32_t cams_loader_count(void);
// Which camera's picture is wanted: one of the first cams_loader_count(), or -1 for none.
void cams_loader_watch(int32_t index);
void cams_loader_feed(CamsFeed *feed);
// Hands over the picture held, if it is another than *serial names, which is then set to it. False if not.
bool cams_loader_take(uint32_t *serial, CamsTake take, void *context);
void cams_loader_counts(CamsLoaderCounts *counts);

#endif
