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
	// Where its camera stood, in the app's axes and Earth radii; how high its ground is, metres; and how far
	// over that ground the camera was.
	double origin[3];
	float ground_m;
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
// Holds a photograph that has arrived, whose ground is `ground_m` over a sphere of radius `radius_m`, in place
// of the one furthest from `towards` if all are taken. False if it can't be held.
bool street_draw_place(StreetDraw *draw, const StreetLoaded *loaded, float ground_m, double radius_m,
	const double towards[3]);
// Forgets every photograph: the app's sphere has changed under them.
void street_draw_clear(StreetDraw *draw);
// The held photograph whose camera stood nearest a place, and how far off, metres; NULL if none is held.
const StreetHeld *street_draw_nearest(const StreetDraw *draw, const double towards[3], double radius_m,
	double *away_m);
// The names of the photographs held, for the loader. Returns how many.
uint32_t street_draw_ids(const StreetDraw *draw, char ids[STREET_SHOWN_MAX][STREET_ID_MAX]);
// Draws the photographs held, those taken nearest the camera over the others: where two show the same wall,
// the nearer's picture of it is the better. Leaves their depth for what is drawn after.
void street_draw(StreetDraw *draw, const Camera *camera, float daylight);

#endif
