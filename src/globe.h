// The globe on the GPU: the Earth's maps as textures, the ground as patches that show satellite tiles as they
// arrive, the stars behind it and the air around it.

#ifndef APP_GLOBE_H
#define APP_GLOBE_H

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#include "camera.h"
#include "image.h"
#include "tiles.h"
#include "xsdk/gpu.h"

enum {
	// The tile textures' memory comes in a few large blocks (xsdk:docs/GUIDE.md, "Allocate few, large blocks").
	GLOBE_TILE_BLOCK_SLOTS = 32,
	GLOBE_TILE_BLOCKS = TILE_SLOTS / GLOBE_TILE_BLOCK_SLOTS,
};

typedef struct {
	XsdkShader tile_vertex;
	XsdkShader globe_pixel;
	XsdkShader atmo_vertex;
	XsdkShader atmo_pixel;
	XsdkShader star_vertex;
	XsdkShader star_pixel;
	XsdkTexture day;
	XsdkTexture night;
	XsdkTexture clouds;
	XsdkSamplerState map_sampler;
	XsdkSamplerState tile_sampler;
	XsdkDepthStencilState depth_on;
	XsdkDepthStencilState depth_off;
	XsdkBlendState blend_add;
	// Each level's patch mesh, then the indices they share.
	volatile uint32_t *tile_meshes;
	volatile uint32_t *star_vertices;
	volatile uint32_t *quad_vertices;
	// The tiles held as textures: tile_textures[i] is the cache's slot i.
	volatile uint32_t *tile_memory[GLOBE_TILE_BLOCKS];
	XsdkTexture tile_textures[TILE_SLOTS];
	TileCache cache;
	// What the frame's ground is drawn as, from globe_prepare.
	TilePatch patches[TILE_PATCHES_MAX];
	uint32_t patch_count;
	// How many of the frame's patches show their own tile, and the finest level of the textures on them, 0 while they
	// all show the built-in map.
	uint32_t patches_sharp;
	uint32_t finest_shown;
	// Tiles made into textures since the start, and the seconds that took.
	uint32_t tiles_taken;
	double take_seconds;
	// A small copy of the day map, for the app's check of what it drew.
	Image day_small;
	// How much of the clouds shows, 0 until a clouds map arrives, then rising to 1.
	float cloud_amount;
	bool has_clouds;
} Globe;

// What one frame shows.
typedef struct {
	// The moment drawn, which puts the sun and the stars where they are then.
	time_t utc;
	// The day map alone, as it is, with no sun, sky, air or tiles: what the check compares with the map.
	bool plain;
	// The frame's number, the seconds since the app started, and the frame's height in pixels.
	uint32_t number;
	float seconds;
	float height;
} GlobeFrame;

// Loads the shaders, builds the meshes and decodes the maps built into the .xex into textures. The GPU open; drawing
// thread. False, with the reason logged, if anything fails.
bool globe_create(Globe *globe);
// Before a frame is drawn: chooses the patches of ground the camera sees, makes textures of the tiles that have
// arrived, and asks for the tiles still wanted. Drawing thread.
void globe_prepare(Globe *globe, const Camera *camera, const GlobeFrame *frame);
// Draws the frame into the target that's set: the stars, the ground, then the air. Drawing thread. It leaves blending
// adding and the depth test off.
void globe_draw(const Globe *globe, const Camera *camera, const GlobeFrame *frame);
// Takes a new clouds map: a picture of the whole Earth, brighter the higher the cloud. Drawing thread; it waits for the
// GPU to finish with the old one.
bool globe_set_clouds(Globe *globe, const Gray *clouds);
// Moves on by seconds: the clouds fade in once they have arrived.
void globe_advance(Globe *globe, float seconds);
void globe_destroy(Globe *globe);

#endif
