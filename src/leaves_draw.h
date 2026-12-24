// The leaves on the road about a car on the GPU (leaves.h): their corners written afresh every frame, twice
// over so that a frame queued still has its own, and drawn with src/shaders/litter.vert and litter.frag.
#ifndef APP_LEAVES_DRAW_H
#define APP_LEAVES_DRAW_H

#include <stdbool.h>
#include <stdint.h>

#include "camera.h"
#include "leaves.h"
#include "vecmath.h"
#include "xsdk/gpu.h"
#include "xsdk/shader.h"

typedef struct {
	bool ready;
	XsdkShader vertex;
	XsdkShader pixel;
	XsdkDepthStencilState depth_on;
	XsdkDepthStencilState depth_off;
	XsdkBlendState opaque;
	volatile uint32_t *memory;
	uint32_t indices_address;
	uint32_t vertices_address[2];
	// Which of the two the last frame wrote.
	uint32_t written;
	// The leaves the last frame drew, the most a frame has, and the frames that drew any.
	uint32_t drawn;
	uint32_t most;
	uint32_t frames;
} LeavesDraw;

// Makes the shaders and takes the memory. Without either there are no leaves, and the reason is logged.
void leaves_draw_create(LeavesDraw *draw);
void leaves_draw_destroy(LeavesDraw *draw);
// Draws the leaves over the ground and the car, which hide what of them is behind either.
void leaves_draw(LeavesDraw *draw, const Leaves *leaves, const Camera *camera, Vec3 sun);

#endif
