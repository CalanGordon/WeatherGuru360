// Keeps the little map's roads about the car on a thread of its own, so no frame waits for them: the tiles under
// the car from the cache the buildings' tiles are kept in, or from OpenFreeMap, read as minimap.h reads them, and
// the window of them about the car made again as the car goes on.

#ifndef APP_MAP_LOADER_H
#define APP_MAP_LOADER_H

#include <stdbool.h>
#include <stdint.h>

#include "minimap.h"

typedef struct {
	// Tiles read, from the cache or the network, tiles that didn't read, and windows made.
	uint32_t read;
	uint32_t failed;
	uint32_t windows;
	// The last window's pieces of road, its names, and the pieces it had no room for.
	uint32_t pieces;
	uint32_t names;
	uint32_t left_out;
} MapLoaderCounts;

// Starts the thread. Once, after http_start. `fetches` says whether it asks OpenFreeMap itself for a tile the
// cache lacks: it does where no buildings are fetched, over Google's ground; else it waits for the buildings'
// loader, which fetches the same tiles, to have kept the tile.
void map_loader_start(bool fetches);
// After http_stop: waits a little for the thread to end. False if it is still busy, and so left to the exit.
bool map_loader_stop(void);
// Whether a map is wanted, and the place it is wanted about, as a map has it. Drawing thread.
void map_loader_want(bool wanted, double lat, double lon);
// The window about the car, if one newer than number `*number` has been made: copied, with its number.
bool map_loader_window(MinimapWindow *window, uint32_t *number);
void map_loader_counts(MapLoaderCounts *counts);

#endif
