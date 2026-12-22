// Fetches the ground's tiles on threads of their own, so no frame waits for one: each tile comes from the cache
// beside the .xex if it is there, else from EOX over HTTPS, and is then kept in the cache.

#ifndef APP_TILE_LOADER_H
#define APP_TILE_LOADER_H

#include <stdbool.h>
#include <stdint.h>

#include "image.h"
#include "tiles.h"

// A tile that has arrived: its picture, then each smaller copy for the texture's mip levels, 256 pixels a side down
// to 1.
typedef struct {
	TileKey key;
	Image levels[TILE_LEVELS];
} TileLoaded;

typedef struct {
	uint32_t from_cache;
	uint32_t from_network;
	uint32_t failed;
	// Tiles being fetched now.
	uint32_t busy;
	uint64_t network_bytes;
} TileLoaderCounts;

// Starts the threads. Once, after http_start.
void tile_loader_start(void);
// After http_stop: waits a few seconds for the threads to end. False if one is still busy, and so left to the
// title's exit: libcurl must then be left as it is too.
bool tile_loader_stop(void);
// The tiles the view wants now, the most wanted first, in place of the last list. Drawing thread.
void tile_loader_want(const TileKey *keys, uint32_t count);
// A tile that has arrived, if there is one; tile_loader_free gives its pictures back.
bool tile_loader_take(TileLoaded *loaded);
void tile_loader_free(TileLoaded *loaded);
void tile_loader_counts(TileLoaderCounts *counts);

#endif
