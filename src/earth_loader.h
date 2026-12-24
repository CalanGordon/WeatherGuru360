// Fetches Google's Photorealistic 3D Tiles on threads of their own, so no frame waits for the network: the tile
// sets, and the meshes with their pictures, which a thread makes ready for the GPU, the pictures as DXT1.
//
// The tiles come through Cesium ion, with the user's own access token: Cesium answers with the address of Google's
// first tile set and a key for it, and that tile set opens a session with Google which every request then names.
// Nothing of the tiles is written to the drive: Google's terms allow them in memory alone. Neither the token, the
// key nor the session is ever logged, and nor is an address that holds one.
#ifndef APP_EARTH_LOADER_H
#define APP_EARTH_LOADER_H

#include <stdbool.h>
#include <stdint.h>

#include "earth.h"
#include "image.h"

enum {
	EARTH_TOKEN_MAX = 2048,
	EARTH_CREDIT_MAX = 96,
	// Cesium's logo and Google's, which are to show wherever the tiles do.
	EARTH_LOGOS = 2,
};

// A file the view wants: whose it is in the tree, the tree's number, which a tree started again changes, and the
// file's name on the server.
typedef struct {
	uint32_t node;
	uint32_t generation;
	uint8_t content;
	char uri[EARTH_URI_MAX];
} EarthWant;

enum {
	// Google's first tile set, with a new session: every tile held before belongs to the last one.
	EARTH_LOADED_ROOT,
	EARTH_LOADED_SET,
	EARTH_LOADED_MESH,
	// The file was not to be had, for good if `gone`.
	EARTH_LOADED_FAILED,
};

// A part of a mesh as the GPU takes it, all from malloc: vertices of EARTH_VERTEX_FLOATS floats, indices, and the
// part's picture as DXT1 blocks, four words each, or none: `levels` levels of it, each half the one before
// and after it (image_to_dxt1_levels).
typedef struct {
	float *vertices;
	uint16_t *indices;
	uint16_t *blocks;
	uint32_t vertex_count;
	uint32_t index_count;
	uint32_t width;
	uint32_t height;
	uint32_t levels;
	// Its crowns by themselves, for the leaves drawn about them, or none (earth_crown_make).
	EarthCrown crown;
} EarthLoadedPart;

typedef struct {
	uint32_t kind;
	uint32_t node;
	uint32_t generation;
	bool gone;
	// A tile set's tiles.
	EarthTree set;
	// A mesh: its middle in the app's axes and Earth radii, how far from it its vertices reach, how far from the
	// Earth's centre they are on average and at the most, and its parts.
	double origin[3];
	float reach;
	float mean_radius;
	float highest;
	uint32_t part_count;
	EarthLoadedPart parts[EARTH_PARTS_MAX];
	uint32_t triangles;
	// The mesh's heights as a grid, from malloc, if it is fine enough to stand on and there was memory: whoever
	// takes the mesh may take the grid for its own, and leave NULL here.
	EarthGrid *grid;
	// How many of its vertices are of a tree's crown, and so sway (earth_foliage).
	uint32_t leaves;
	// What of it stands on the ground as a low lump, and the ground's grey (earth_lumps).
	EarthLumps lumps;
	// What of it hung in the air and was left out, whether it was looked at for that, and how long the
	// looking took, seconds (earth_adrift).
	EarthAdrift adrift;
	bool adrift_looked;
	float adrift_s;
	// How many triangles its crowns have, which the leaves are drawn of.
	uint32_t crown_triangles;
	// Whose the mesh says its pictures are.
	char copyright[EARTH_COPYRIGHT_MAX];
} EarthLoaded;

typedef struct {
	// Sessions opened with Google since the start: each is one of the month's thousand.
	uint32_t sessions;
	uint32_t sets;
	uint32_t meshes;
	uint32_t failed;
	uint32_t busy;
	uint64_t network_bytes;
	// The longest a mesh took to make ready, seconds, of which its pictures.
	float slowest_s;
	float slowest_pictures_s;
	// The latest reason no session could be opened, or "".
	char trouble[EARTH_WHY_MAX];
} EarthLoaderCounts;

// Reads the access token the user's Mac left beside the .xex. False, with `token` empty, if there is none.
bool earth_loader_token(char token[EARTH_TOKEN_MAX]);
// Starts the threads with the token. Once, after http_start.
void earth_loader_start(const char *token);
// After http_stop: waits a few seconds for the threads to end. False if one is still busy, and so left to the
// title's exit: libcurl must then be left as it is too.
bool earth_loader_stop(void);
// The tree forgot some tiles: `remap` says where each of its `count` is now, EARTH_NONE for one forgotten. What
// is on its way for a tile that stays, asked of the tree numbered `generation`, is its tile's under the new
// number; the rest keeps the old and is dropped when it arrives. Drawing thread.
void earth_loader_moved(const uint32_t *remap, uint32_t count, uint32_t generation, uint32_t new_generation);
// The files the view wants now, the most wanted first, in place of the last list. Drawing thread.
void earth_loader_want(const EarthWant *wants, uint32_t count);
// Something that has arrived, if anything has; earth_loaded_free gives it back.
bool earth_loader_take(EarthLoaded *loaded);
void earth_loaded_free(EarthLoaded *loaded);
// A logo that has arrived and not been taken yet, its colours already multiplied by its cover: image_free gives
// it back.
bool earth_loader_take_logo(uint32_t which, Image *logo);
// What Cesium asks to be shown beside its logo, or "" before a session is open.
void earth_loader_credit(char credit[EARTH_CREDIT_MAX]);
void earth_loader_counts(EarthLoaderCounts *counts);

#endif
