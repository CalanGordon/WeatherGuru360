// The little map on the GPU (minimap.h): its roads as ribbons, written when the window about the car is made
// again, and its flat shapes, drawn with src/shaders/map.vert and map.frag in a square of the frame.

#ifndef APP_MINIMAP_DRAW_H
#define APP_MINIMAP_DRAW_H

#include <stdbool.h>
#include <stdint.h>

#include "minimap.h"
#include "xsdk/gpu.h"
#include "xsdk/shader.h"

typedef struct {
	bool ready;
	XsdkShader vertex;
	XsdkShader pixel;
	volatile uint32_t *memory;
	uint32_t shapes_address;
	uint32_t indices_address;
	// The ribbons are kept twice over, and a window written to the copy that no frame queued still draws.
	uint32_t ribbons_address[2];
	uint32_t shown;
	uint32_t pieces;
	XsdkDepthStencilState depth_off;
	XsdkDepthStencilState depth_clear;
	XsdkBlendState opaque;
	XsdkBlendState cover;
	// Windows written and frames drawn.
	uint32_t taken;
	uint32_t frames;
} MinimapDraw;

// A frame's map: the square of the frame it is in, pixels from the top left, and the frame's own size; where
// the car is in the window the ribbons were made of, metres east and north; which way is up on the map,
// clockwise from north; half the map's side in metres; which way the car faces, the same; and whether the
// ground is drawn into the square between minimap_draw_under and minimap_draw_over.
typedef struct {
	float x;
	float y;
	float side;
	float width;
	float height;
	float east;
	float north;
	float heading;
	float half_m;
	float car_heading;
	bool ground;
} MinimapFrame;

void minimap_draw_create(MinimapDraw *draw);
void minimap_draw_destroy(MinimapDraw *draw);
// Writes a window's roads.
void minimap_draw_take(MinimapDraw *draw, const MinimapWindow *window);
// The map's edge and what shows where there is no ground: a dark square. It leaves the square's depth at the
// far plane and its stencil 0, for a ground drawn into it next, and the scissor at the square.
void minimap_draw_under(MinimapDraw *draw, const MinimapFrame *frame);
// What lies over the ground: a shade over a photograph, so the roads tell on it, the roads, and the car's
// mark. It opens the scissor to the frame again.
void minimap_draw_over(MinimapDraw *draw, const MinimapFrame *frame);

#endif
