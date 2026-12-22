// The globe on the GPU: the Earth's maps as textures, the sphere, the stars behind it and the air around it.

#ifndef APP_GLOBE_H
#define APP_GLOBE_H

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#include "camera.h"
#include "image.h"
#include "xsdk/gpu.h"

typedef struct {
	XsdkShader globe_vertex;
	XsdkShader globe_pixel;
	XsdkShader atmo_vertex;
	XsdkShader atmo_pixel;
	XsdkShader star_vertex;
	XsdkShader star_pixel;
	XsdkTexture day;
	XsdkTexture night;
	XsdkTexture clouds;
	XsdkSamplerState map_sampler;
	XsdkDepthStencilState depth_on;
	XsdkDepthStencilState depth_off;
	XsdkBlendState blend_add;
	volatile uint32_t *sphere_vertices;
	volatile uint32_t *sphere_indices;
	volatile uint32_t *star_vertices;
	volatile uint32_t *quad_vertices;
	// A small copy of the day map, for the app's check of what it drew.
	Image day_small;
	// How much of the clouds shows, 0 until a clouds map arrives, then rising to 1.
	float cloud_amount;
	bool has_clouds;
} Globe;

// What one frame shows.
typedef struct {
	// The moment drawn, which puts the sun and the stars where they are then.
	time_t utc;
	// The day map alone, as it is, with no sun, sky or air: what the check compares with the map.
	bool plain;
} GlobeFrame;

// Loads the shaders, builds the meshes and decodes the maps built into the .xex into textures. The GPU open; drawing
// thread. False, with the reason logged, if anything fails.
bool globe_create(Globe *globe);
// Draws the frame into the target that's set: the stars, the globe, then the air. Drawing thread. It leaves blending
// adding and the depth test off.
void globe_draw(const Globe *globe, const Camera *camera, const GlobeFrame *frame);
// Takes a new clouds map: a picture of the whole Earth, brighter the higher the cloud. Drawing thread; it waits for the
// GPU to finish with the old one.
bool globe_set_clouds(Globe *globe, const Gray *clouds);
// Moves on by seconds: the clouds fade in once they have arrived.
void globe_advance(Globe *globe, float seconds);
void globe_destroy(Globe *globe);

#endif
