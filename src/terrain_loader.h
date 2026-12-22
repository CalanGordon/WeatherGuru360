// The land's heights for the app: the tiles of them (terrain.h) fetched on threads of their own, so no frame waits
// for one, each from the cache beside the .xex if it is there, else from Amazon over HTTPS and then kept in the
// cache; and what is made of them, for the threads that draw the ground and make the buildings. The whole Earth's
// tile is built into the .xex, so every place has a height before anything arrives.
#ifndef APP_TERRAIN_LOADER_H
#define APP_TERRAIN_LOADER_H

#include <stdbool.h>
#include <stdint.h>

#include "terrain.h"

typedef struct {
	uint32_t from_cache;
	uint32_t from_network;
	uint32_t failed;
	// Tiles being fetched now, and tiles held.
	uint32_t busy;
	uint32_t held;
	uint64_t network_bytes;
} TerrainLoaderCounts;

// Holds the built-in tile and starts the threads. Once, after http_start.
void terrain_loader_start(void);
// After http_stop: waits a few seconds for the threads to end. False if one is still busy, and so left to the
// title's exit: libcurl must then be left as it is too.
bool terrain_loader_stop(void);
// The tiles the view's ground is made of, the most wanted first, in place of the last list. Drawing thread.
void terrain_loader_want(const TerrainKey *keys, uint32_t count);
void terrain_loader_counts(TerrainLoaderCounts *counts);

// What terrain.h makes of the tiles held, for any thread: the land's height at a place, in metres, from the finest
// tile held there; a patch's relief; the coarsest zoom a patch's relief would now come from; one more for every
// tile that has arrived; and the ground's own heights at the corners of its finest cells (terrain_ground).
float terrain_loader_height(double lat, double lon);
void terrain_loader_relief(TileKey patch, uint32_t *words, TerrainPatch *made);
uint32_t terrain_loader_coarsest(TileKey patch);
uint32_t terrain_loader_generation(void);
uint32_t terrain_loader_ground(
	int64_t first_row, int64_t first_column, uint32_t rows, uint32_t columns, float *heights);
// Asks for tiles besides those the view wants, which are fetched before them: what a thread needs to stand
// buildings on. A few are remembered, each until it is held. Any thread.
void terrain_loader_need(const TerrainKey *keys, uint32_t count);

#endif
