// The street on the GPU (src/street.h): the photographs held, each with its mesh and its picture in memory of
// its own, and a frame's drawing of them.
#ifndef APP_STREET_DRAW_H
#define APP_STREET_DRAW_H

#include <stdbool.h>
#include <stdint.h>

#include "camera.h"
#include "street.h"
#include "street_loader.h"
#include "xsdk/gpu.h"
#include "xsdk/texture.h"

enum {
	// The most a held mesh has; one with more isn't shown. A panorama's has three vertices a triangle.
	STREET_HELD_VERTICES = 12288,
	STREET_HELD_INDICES = 36864,
};

typedef struct {
	bool used;
	StreetPhoto photo;
	// Where its camera stood, in the app's axes and Earth radii, and how far over its ground the camera was,
	// metres, by its mesh.
	double origin[3];
	float camera_m;
	uint32_t vertex_count;
	uint32_t index_count;
	// The share of its texture the picture takes.
	float across;
	float down;
	XsdkTexture picture;
} StreetHeld;

typedef struct {
	bool ready;
	XsdkShader vertex;
	XsdkShader pixel;
	XsdkSamplerState sampler;
	XsdkBlendState opaque;
	XsdkBlendState cover;
	XsdkDepthStencilState depth_on;
	XsdkDepthStencilState depth_off;
	// Each held photograph's vertices, then its indices.
	volatile uint32_t *memory;
	uint32_t memory_address;
	StreetHeld held[STREET_SHOWN_MAX];
	// Counts: photographs placed, those too large to hold, the frames that drew any, and what the last drew.
	uint32_t placed;
	uint32_t too_large;
	uint32_t frames_drawn;
	uint32_t drawn;
	uint32_t triangles;
} StreetDraw;

// Without its shaders or its memory there is no street, and the reason is logged.
void street_draw_create(StreetDraw *draw);
void street_draw_destroy(StreetDraw *draw);
// Holds a photograph that has arrived, its camera `eye_m` over a sphere of radius `radius_m`, in place of the
// one taken furthest from `towards` of those not named in `keep`, if all are taken. False if it can't be held.
bool street_draw_place(StreetDraw *draw, const StreetLoaded *loaded, float eye_m, double radius_m,
	const char keep[][STREET_ID_MAX], uint32_t keep_count, const double towards[3]);
// Forgets every photograph: the app's sphere has changed under them.
void street_draw_clear(StreetDraw *draw);
// The held photograph of this name, or NULL.
const StreetHeld *street_draw_find(const StreetDraw *draw, const char *id);
// Puts every held photograph's camera `eye_m` over the sphere: the road they stand on is taken to be level.
void street_draw_level(StreetDraw *draw, float eye_m, double radius_m);
// Draws the view from the street: the photograph the camera is at or leaving, with its mates of the same
// spot, and over it, `arrived` of the way in, 0 to 1, the one it is on its way to with its mates. Each on
// its own mesh from wherever the camera is between the two, so the street's walls and ground shift as the
// camera moves, and at either end the frame is that photograph as it was taken. Their depth is behind
// whatever is drawn after within some 20 m.
void street_draw(StreetDraw *draw, const Camera *camera, float daylight, const StreetPhoto *from,
	const StreetPhoto *to, float arrived);

#endif
