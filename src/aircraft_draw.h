// The aircraft on the GPU: each a picture of four corners that plane.vert moves on along its way, so between two
// answers of the network nothing is written. A new list is written a part a frame into the memory no queued
// frame reads, and drawn from the frame after its last part.
#ifndef APP_AIRCRAFT_DRAW_H
#define APP_AIRCRAFT_DRAW_H

#include <stdbool.h>
#include <stdint.h>

#include "aircraft.h"
#include "camera.h"
#include "xsdk/gpu.h"
#include "xsdk/shader.h"

typedef struct {
	XsdkShader vertex;
	XsdkShader pixel;
	XsdkBlendState blend;
	XsdkDepthStencilState depth_off;
	volatile uint32_t *memory;
	uint32_t indices_address;
	uint32_t vertices_address[2];
	bool ready;
	// The list drawn and the one being written, which change places when the writing is done; which of the
	// GPU's two the drawn one is in; and how far the writing has got, or `writing` false.
	AircraftShown *lists[2];
	uint32_t drawn;
	bool writing;
	uint32_t written;
	uint32_t number;
	// Over the run: the lists drawn, the most aircraft in one, and the frames any were drawn in.
	uint32_t lists_drawn;
	uint32_t most;
	uint32_t frames;
} AircraftDraw;

// Takes the GPU's memory and the lists'. Without either, no aircraft are drawn, and the reason is logged.
void aircraft_draw_create(AircraftDraw *draw);
void aircraft_draw_destroy(AircraftDraw *draw);
// Once a frame: takes a newer list from the loader and writes a part of it.
void aircraft_draw_update(AircraftDraw *draw);
// The list drawn now, or NULL.
const AircraftShown *aircraft_draw_shown(const AircraftDraw *draw);
// Draws them over the frame at the moment `now`, seconds since 1970, `shown` of them showing, 0 to 1, but
// for those nearer the camera than `models_within`, in Earth radii, which are drawn as models
// (src/hangar_draw.h).
void aircraft_draw(AircraftDraw *draw, const Camera *camera, double now, float width, float height, float shown,
	float models_within);

#endif
