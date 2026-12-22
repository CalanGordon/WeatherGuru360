// Fetches the buildings' tiles on threads of their own and makes their meshes there, so no frame waits for either:
// each tile comes from the cache beside the .xex if it is there, else from OpenFreeMap over HTTPS, gzipped, and is
// then kept in the cache as it unpacked.

#ifndef APP_CITY_LOADER_H
#define APP_CITY_LOADER_H

#include <stdbool.h>
#include <stdint.h>

#include "city.h"

// A tile whose mesh is made: one with no building in it has an empty mesh.
typedef struct {
	uint32_t key;
	CityMesh mesh;
} CityLoaded;

typedef struct {
	uint32_t from_cache;
	uint32_t from_network;
	// Of those, the tiles with no building in them.
	uint32_t empty;
	uint32_t failed;
	// Tiles being fetched or made into meshes now.
	uint32_t busy;
	uint64_t network_bytes;
	// The longest a mesh took to make, seconds, and the buildings the tiles held that their meshes had no room for.
	float slowest_s;
	uint32_t left_out;
	// The tiles whose buildings were made before the land's heights under them were as fine as the ground's.
	uint32_t on_coarse_land;
} CityLoaderCounts;

// Starts the threads. Once, after http_start.
void city_loader_start(void);
// After http_stop: waits a few seconds for the threads to end. False if one is still busy, and so left to the
// title's exit: libcurl must then be left as it is too.
bool city_loader_stop(void);
// The tiles the view wants now, as city_tiles_near gives them, the most wanted first, in place of the last list.
// Drawing thread.
void city_loader_want(const uint32_t *keys, uint32_t count);
// A mesh that has been made, if there is one; city_mesh_free gives it back.
bool city_loader_take(CityLoaded *loaded);
void city_loader_counts(CityLoaderCounts *counts);

#endif
