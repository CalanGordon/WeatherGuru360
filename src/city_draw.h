// The buildings on the GPU: the meshes of the tiles about the place the camera looks at, once it is low enough to
// show them, each in a slot of GPU memory, and their drawing.

#ifndef APP_CITY_DRAW_H
#define APP_CITY_DRAW_H

#include <stdbool.h>
#include <stdint.h>

#include "camera.h"
#include "city.h"
#include "vecmath.h"
#include "xsdk/gpu.h"
#include "xsdk/shader.h"

enum {
	CITY_SLOTS = CITY_NEAR_MAX,
	// Tiles found to hold no building, which need no slot and aren't asked for again.
	CITY_EMPTY_MAX = 96,
};

typedef struct {
	// CITY_NONE for a slot with nothing in it.
	uint32_t key;
	uint32_t vertex_count;
	uint32_t index_count;
	// The tile's middle, radians, and its width there in Earth radii.
	double lat;
	double lon;
	float width;
	float tallest;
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
	// All the slots' vertices and indices, one slot after another.
	volatile uint32_t *memory;
	CitySlot slots[CITY_SLOTS];
	uint32_t empty[CITY_EMPTY_MAX];
	uint32_t empty_next;
	// How much of the buildings shows for the camera's height, 0 to 1, and the place it looks at, radians.
	float shown;
	double near_lat;
	double near_lon;
	// Since the start: the meshes put in slots, their buildings, and the milliseconds the slowest took to write.
	uint32_t meshes_taken;
	uint32_t buildings_taken;
	float slowest_take_ms;
	// The last frame drawn: its tiles, its triangles and the buildings in the slots it drew.
	uint32_t tiles_drawn;
	uint32_t triangles_drawn;
	// The buildings in the tiles the view wants, whether all of those tiles have arrived and their buildings stand
	// whole, and when the last frame was prepared.
	uint32_t buildings_shown;
	bool standing;
	float prepared_at;
} CityDraw;

// Makes the shaders and the slots' memory, and leaves `ready` false, with the reason logged, if it can't.
void city_draw_create(CityDraw *city);
void city_draw_destroy(CityDraw *city);
// Before a frame is drawn, at `now` seconds since the app started: asks for the tiles about the place the camera
// looks at, when it is low enough for buildings to show, puts one mesh that has arrived in a slot, and has the
// buildings that have arrived rise.
void city_draw_prepare(CityDraw *city, const Camera *camera, float now);
// Whether any building would be drawn now.
bool city_draw_any(const CityDraw *city);
// Draws them over the ground, with depth, lit by the sun. The frame's depth must be the ground's.
void city_draw(CityDraw *city, const Camera *camera, Vec3 sun);

#endif
