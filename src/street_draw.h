// The street on the GPU (src/street.h): the photographs held, each with its mesh and its picture in memory of
// its own, the floor under them, and a frame's drawing of them.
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
	// Their memory is taken a few photographs' at a time: a block of them all would be 19 MB in one piece.
	STREET_HELD_TOGETHER = 8,
	STREET_HELD_BLOCKS = (STREET_SHOWN_MAX + STREET_HELD_TOGETHER - 1) / STREET_HELD_TOGETHER,
};

typedef struct {
	bool used;
	StreetPhoto photo;
	// Where its camera stood, in the app's axes and Earth radii; the way it looked, radians from north; and how
	// far over its ground the camera was, metres, by its mesh.
	double origin[3];
	double facing;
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
	// Each held photograph's vertices, then its indices, a few photographs to a block; and the floor's.
	volatile uint32_t *memory[STREET_HELD_BLOCKS];
	uint32_t memory_address[STREET_HELD_BLOCKS];
	volatile uint32_t *floor_memory;
	uint32_t floor_address;
	StreetHeld held[STREET_SHOWN_MAX];
	// The floor: whether it is made, the place it is about, its height, and where its vertices are from.
	bool floor_made;
	double floor_towards[3];
	float floor_m;
	double floor_origin[3];
	// Counts: photographs placed, those too large to hold, the frames that drew any, what the last drew, how many
	// of those were photographs about the one the view is from, and the most that any frame drew of those.
	uint32_t placed;
	uint32_t too_large;
	uint32_t frames_drawn;
	uint32_t drawn;
	uint32_t triangles;
	uint32_t about;
	uint32_t about_most;
} StreetDraw;

// Without its shaders or its memory there is no street, and the reason is logged.
void street_draw_create(StreetDraw *draw);
void street_draw_destroy(StreetDraw *draw);
// Holds a photograph that has arrived, its camera `eye_m` over a sphere of radius `radius_m`, in place of the
// one taken furthest from `towards` of those not among `keep`, if all are taken. False if it can't be held.
bool street_draw_place(StreetDraw *draw, const StreetLoaded *loaded, float eye_m, double radius_m,
	const StreetPhoto *keep, uint32_t keep_count, const double towards[3]);
// Forgets every photograph: the app's sphere has changed under them.
void street_draw_clear(StreetDraw *draw);
// The held photograph of this name, or NULL.
const StreetHeld *street_draw_find(const StreetDraw *draw, const char *id);
// Puts every held photograph's camera `eye_m` over the sphere: the road they stand on is taken to be level.
void street_draw_level(StreetDraw *draw, float eye_m, double radius_m);
// Lays the floor about a place, a unit vector from the Earth's centre, `ground_m` over the sphere. Each frame
// the street is drawn: the floor is only made again when the place has moved on or the height has changed.
void street_draw_floor(StreetDraw *draw, const double towards[3], float ground_m, double radius_m);
// Draws the view from the street: the photograph the camera is at or leaving, with its mates of the same
// spot; behind it, so that there is something all round, the photographs taken about it that looked other
// ways, then those taken behind it, whose pictures have in them what is beside it, and the floor; and over
// it all, `arrived` of the way in, 0 to 1, the one the camera is on its way to with its mates. Each
// on its own mesh from wherever the camera is, so the street's walls and ground shift as the camera moves, and
// where a photograph was taken the frame is that photograph. Their depth is behind whatever is drawn after
// within some 25 m.
void street_draw(StreetDraw *draw, const Camera *camera, float daylight, const StreetPhoto *from,
	const StreetPhoto *to, float arrived);

#endif
