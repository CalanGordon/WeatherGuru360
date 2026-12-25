// The aircraft drawn as models (src/hangar.h): the models and their pictures in GPU memory of their own, and
// a frame's drawing of the nearest of them, each in a slice of the frame's depth by itself, with the
// traffic's shaders (fleet.vert, fleet.frag). The rest of the sky stays pictures (src/aircraft_draw.h).
#ifndef APP_HANGAR_DRAW_H
#define APP_HANGAR_DRAW_H

#include <stdbool.h>
#include <stdint.h>

#include "aircraft.h"
#include "camera.h"
#include "hangar.h"
#include "vecmath.h"
#include "xsdk/gpu.h"
#include "xsdk/shader.h"
#include "xsdk/texture.h"

typedef struct {
	bool ready;
	Hangar hangar;
	XsdkShader vertex;
	XsdkShader pixel;
	// A model hides what of itself is behind; the sheet behind it sets the depth whatever was there, and
	// writes no colour.
	XsdkDepthStencilState depth_on;
	XsdkDepthStencilState depth_set;
	XsdkDepthStencilState depth_off;
	XsdkBlendState cover;
	XsdkBlendState nothing;
	XsdkSamplerState sampler;
	XsdkTexture pictures[HANGAR_PICTURES_MAX];
	uint32_t picture_count;
	// The models' vertices, then the sheet's four, then the indices and the sheet's six.
	volatile uint32_t *memory;
	uint32_t vertices_address;
	uint32_t indices_address;
	// The frame's choice (hangar_choose), which hangar_draw_choose makes and hangar_draw draws.
	HangarChosen chosen[HANGAR_SHOWN_MAX];
	uint32_t chosen_count;
	float within;
	float seconds;
	// Counts: the models and the triangles the last frame drew, the most models any did, the frames that
	// drew any, and which of the models have been drawn at all, a bit each.
	uint32_t drawn;
	uint32_t triangles_drawn;
	uint32_t most;
	uint32_t frames_drawn;
	uint32_t models_seen;
} HangarDraw;

// Reads the models built in and puts them on the GPU. Without them every aircraft stays a picture, and the
// reason is logged.
void hangar_draw_create(HangarDraw *draw);
void hangar_draw_destroy(HangarDraw *draw);
// Chooses the aircraft of a list that this frame draws as models, at the moment `now`, seconds since 1970,
// and gives how near the camera an aircraft has to be to be one: the pictures of those are left out
// (aircraft_draw). 0 if none is, or `shown` is 0.
float hangar_draw_choose(HangarDraw *draw, const AircraftShown *list, const Camera *camera, double now,
	float height, float shown);
// Draws those chosen over the frame, `shown` of them showing, 0 to 1. Whatever depth the frame had where
// they are is gone after it.
void hangar_draw(HangarDraw *draw, const AircraftShown *list, const Camera *camera, Vec3 sun, float width,
	float height, float shown);

#endif
