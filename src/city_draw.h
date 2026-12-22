// The buildings on the GPU: the meshes of the tiles about the place the camera looks at, once it is low enough to
// show them, each in a few blocks of GPU memory, and their drawing.

#ifndef APP_CITY_DRAW_H
#define APP_CITY_DRAW_H

#include <stdbool.h>
#include <stdint.h>

#include "camera.h"
#include "city.h"
#include "city_loader.h"
#include "vecmath.h"
#include "xsdk/gpu.h"
#include "xsdk/shader.h"

enum {
	CITY_SLOTS = CITY_NEAR_MAX,
	// Tiles found to hold no building, which need no slot and aren't asked for again.
	CITY_EMPTY_MAX = 96,
	// The blocks of GPU memory the meshes' parts are held in, a part each: 256 KiB a block, 32 MB in all. The
	// middle of an old city takes eight or so a tile, and a suburb one or two.
	CITY_BLOCKS = 128,
	// They are asked of xsdk so many at a time, as memory in a few pieces is easier found than in one.
	CITY_BLOCKS_TOGETHER = 16,
};

typedef struct {
	// CITY_NONE for a slot with nothing in it.
	uint32_t key;
	// The parts of its mesh that are written: the block each is in, how much of the block it fills, and the part
	// as the mesh has it, for the box its buildings stand in. A mesh is
	// written a part a frame, and drawn once it is whole.
	uint8_t blocks[CITY_PARTS_MAX];
	uint32_t vertex_counts[CITY_PARTS_MAX];
	uint32_t index_counts[CITY_PARTS_MAX];
	CityPart parts[CITY_PARTS_MAX];
	uint32_t part_count;
	bool whole;
	uint32_t triangles;
	// The tile's middle, radians, and its width there in Earth radii.
	double lat;
	double lon;
	float width;
	float tallest;
	// The land's height at the tile's middle, metres, which its buildings' heights are from.
	float ground_m;
	uint32_t buildings;
	// How far its buildings have risen since they arrived, 0 to 1.
	float risen;
	// Whether the view wants it this frame, and the frames since it last did.
	bool wanted;
	uint32_t frames_unwanted;
} CitySlot;

typedef struct {
	// False if the shaders or the memory couldn't be made: nothing is then asked for or drawn.
	bool ready;
	XsdkShader vertex;
	XsdkShader pixel;
	XsdkDepthStencilState depth_on;
	XsdkDepthStencilState depth_off;
	XsdkBlendState opaque;
	// The blocks, CITY_BLOCKS_TOGETHER to an allocation; how many there are, fewer than CITY_BLOCKS if memory ran
	// short; and which of them hold a part.
	volatile uint32_t *memory[CITY_BLOCKS / CITY_BLOCKS_TOGETHER];
	uint32_t blocks;
	bool block_held[CITY_BLOCKS];
	uint32_t blocks_held;
	CitySlot slots[CITY_SLOTS];
	uint32_t empty[CITY_EMPTY_MAX];
	uint32_t empty_next;
	// The mesh that has arrived and is being written, if any, and the slot it goes in, or -1 until it has one.
	bool arriving;
	CityLoaded arrived;
	int32_t arriving_slot;
	// How much of the buildings shows for the camera's height, 0 to 1, and the place it looks at, radians.
	float shown;
	double near_lat;
	double near_lon;
	// Since the start: the meshes put in slots, their buildings and their trees, the milliseconds the slowest part
	// took to write,
	// the most blocks held at once, and the parts no block was free for.
	uint32_t meshes_taken;
	uint32_t buildings_taken;
	uint32_t trees_taken;
	float slowest_take_ms;
	uint32_t blocks_most;
	uint32_t parts_without_room;
	// The last frame drawn: its tiles, its triangles and the buildings in the slots it drew.
	uint32_t tiles_drawn;
	uint32_t triangles_drawn;
	// The buildings in the tiles the view wants, whether all of those tiles have arrived and their buildings stand
	// whole, and when the last frame was prepared.
	uint32_t buildings_shown;
	bool standing;
	float prepared_at;
} CityDraw;

// Makes the shaders and the blocks' memory, and leaves `ready` false, with the reason logged, if it can't.
void city_draw_create(CityDraw *city);
void city_draw_destroy(CityDraw *city);
// Before a frame is drawn, at `now` seconds since the app started: asks for the tiles about the place the camera
// looks at, when it is low enough for buildings to show, writes a part of a mesh that has arrived, and has the
// buildings that have arrived rise.
void city_draw_prepare(CityDraw *city, const Camera *camera, float now);
// Whether any building would be drawn now.
bool city_draw_any(const CityDraw *city);
// Draws them over the ground, with depth, lit by the sun. The frame's depth must be the ground's.
void city_draw(CityDraw *city, const Camera *camera, Vec3 sun);

#endif
