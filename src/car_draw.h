// The car on the GPU (src/car.h): its model in memory of its own, and a frame's drawing of it, the shadow
// under it first, then its body and wheels, then its glass.
#ifndef APP_CAR_DRAW_H
#define APP_CAR_DRAW_H

#include <stdbool.h>
#include <stdint.h>

#include "camera.h"
#include "car.h"
#include "vecmath.h"
#include "xsdk/gpu.h"

typedef struct {
	bool ready;
	CarModel model;
	XsdkShader vertex;
	XsdkShader pixel;
	XsdkDepthStencilState depth_on;
	XsdkDepthStencilState depth_read;
	XsdkDepthStencilState depth_off;
	XsdkBlendState opaque;
	XsdkBlendState cover;
	// The model's vertices, the shadow's after them, then the model's indices and the shadow's.
	volatile uint32_t *memory;
	uint32_t vertices_address;
	uint32_t indices_address;
	// Counts: the triangles a frame of it draws, and the frames that drew it.
	uint32_t triangles;
	uint32_t frames_drawn;
} CarDraw;

// Reads the model built in and puts it on the GPU. Without it there is no car, and the reason is logged.
void car_draw_create(CarDraw *draw);
void car_draw_destroy(CarDraw *draw);
// Draws a car that is placed, over the ground already drawn, whose depth it is hidden by.
void car_draw(CarDraw *draw, const Car *car, const Camera *camera, Vec3 sun);

#endif
