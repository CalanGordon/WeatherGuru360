// The traffic on the GPU (src/traffic.h, src/fleet.h): the vehicles' models, the poses of whoever is on foot
// and their pictures in memory of their own, and a frame's drawing of them, the shadows under them first,
// then each vehicle with its wheels, then the people.
#ifndef APP_TRAFFIC_DRAW_H
#define APP_TRAFFIC_DRAW_H

#include <stdbool.h>
#include <stdint.h>

#include "camera.h"
#include "fleet.h"
#include "traffic.h"
#include "vecmath.h"
#include "xsdk/gpu.h"
#include "xsdk/texture.h"

typedef struct {
	bool ready;
	Fleet fleet;
	XsdkShader vertex;
	XsdkShader pixel;
	XsdkDepthStencilState depth_on;
	XsdkDepthStencilState depth_read;
	XsdkDepthStencilState depth_off;
	XsdkBlendState cover;
	XsdkSamplerState sampler;
	XsdkTexture pictures[FLEET_PICTURES_MAX];
	uint32_t picture_count;
	// The models' vertices and the poses', a shadow's sheet for each model after them and one for somebody on
	// foot, then the indices and a sheet's.
	volatile uint32_t *memory;
	uint32_t vertices_address;
	uint32_t indices_address;
	// Counts: the vehicles and the triangles the last frame drew, the most vehicles any did, and the frames
	// that drew any.
	uint32_t vehicles_drawn;
	uint32_t triangles_drawn;
	uint32_t vehicles_most;
	// The same of the people on foot.
	uint32_t walkers_drawn;
	uint32_t walkers_most;
	uint32_t frames_drawn;
} TrafficDraw;

// What a frame draws of the traffic: the vehicles, where their window's roads lie on the sphere, and how much
// of them all shows, 0 to 1.
typedef struct {
	const Traffic *traffic;
	FleetGround ground;
	float shown;
} TrafficFrame;

// Reads the fleet built in and puts it on the GPU. Without it there is no traffic, and the reason is logged.
void traffic_draw_create(TrafficDraw *draw);
void traffic_draw_destroy(TrafficDraw *draw);
// Draws the vehicles whose road's height is known, over the ground already drawn, whose depth they are
// hidden by.
void traffic_draw(TrafficDraw *draw, const TrafficFrame *frame, const Camera *camera, Vec3 sun);

#endif
