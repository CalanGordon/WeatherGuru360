// The clouds as a layer of the air with depth to it, with no xsdk call in it: the satellites' map of the whole Earth
// wrapped onto a cube, which a shader looks up by direction with no arithmetic of angles; the noise that gives the
// layer its billows; and where the layer lies, and how it is drawn, for a camera at a height.

#ifndef APP_CLOUDS_H
#define APP_CLOUDS_H

#include <stdbool.h>
#include <stdint.h>

#include "camera.h"
#include "image.h"
#include "vecmath.h"

enum {
	CLOUDS_FACES = 6,
	// A face's side in texels: four of them go round the equator, as many texels as the satellites' map has there.
	CLOUDS_FACE_SIZE = 1024,
	CLOUDS_FACE_LEVELS = 11,
	// The noise is a cube of this many values a side that repeats in every direction.
	CLOUDS_NOISE_SIZE = 64,
	// The floats of cloud.frag's constants: nine vec4.
	CLOUDS_CONSTANTS = 36,
};

// The map's value where the sky is clear, and where the cloud is full, once clouds_lift_map has taken the ground
// out of it: what is left is brighter the colder the cloud is than its ground, so of two clouds the colder, which
// is the higher, stands the higher here too.
#define CLOUDS_CLEAR 0.04f
#define CLOUDS_FULL 0.94f
// How much of the sunlight full cloud keeps from the ground under it, seen from far out (clouds_shadow).
#define CLOUDS_SHADOW 0.55f

// The map on a cube: levels[i] holds level i's six faces one after another, +x, -x, +y, -y, +z then -z, each
// CLOUDS_FACE_SIZE >> i texels square, a row after another from the top, a byte a texel as the map has them.
typedef struct {
	uint8_t *levels[CLOUDS_FACE_LEVELS];
} CloudsCube;

// The direction a place on a face looks along, s across and t down from -1 to 1, as a cube texture's lookup has
// it (Vulkan's, which xsdk's cube textures follow): not of unit length.
Vec3 clouds_face_direction(uint32_t face, float s, float t);
// The face a direction looks at, and where on it, s across and t down from -1 to 1.
uint32_t clouds_face_of(Vec3 direction, float *s, float *t);
// Wraps a map of the whole Earth, longitude 180 west at its left edge and the north pole at its top, onto a cube, with
// every smaller level. False, with nothing to free, without memory. A second or two of one core for a large map.
bool clouds_cube_make(CloudsCube *cube, const Gray *map);
void clouds_cube_free(CloudsCube *cube);
// The cube's value toward a direction, 0 to 1, from the nearest texel of a level, 0 the finest.
float clouds_cube_at(const CloudsCube *cube, Vec3 direction, uint32_t level);

// Takes out of the satellites' map what is no cloud: the white beyond what the satellites see, toward the poles,
// and the white line NOAA's server draws down the map's first columns, at 180 west.
void clouds_clean_map(Gray *map);
// Takes the ground out of the cleaned map: what a place's surroundings hold at their darkest is taken as its
// ground, clear of cloud, and what is left as cloud, from 0 for none to 255 for the coldest tops. So a front over
// cold sea shows as a storm over warm sea does, and cold ground under a clear sky as no cloud at all.
void clouds_lift_map(Gray *map);

// Fills CLOUDS_NOISE_SIZE cubed bytes, a slice after another, with billows: bright blobs of three sizes, which
// repeat from each face of the cube to the one opposite.
void clouds_noise(uint8_t *values);

// How the layer is drawn for a camera at a height, all lengths in Earth radii.
typedef struct {
	// The layer lies between these heights above the ground: the clouds' true ones from near the ground, and several
	// times those from far out in space, where the truth would be thinner than a pixel and show no depth.
	float base;
	float top;
	// How many times the noise repeats along an Earth radius, and how much of the map's value its billows may add
	// or take away.
	float frequency;
	float amount;
	// How far toward the sun the layer is looked through for a cloud's shade on itself.
	float light_reach;
	// How far about the camera no cloud is drawn: none of it from under the base, the way down through the
	// layer and more from inside it, so that the ground shows, and none again from high over it.
	float clear;
	// How many texels a side the faces of the map's cube have at its finest level: the satellites' map's, unless
	// whoever draws with another map says so.
	float face;
	// How cloud is made of the map's value where a step is short enough to show billows, and where it is too long
	// to, as from far out: the value under which there is none; how much more of it each layer's height of cloud
	// takes; how soon past that the cloud is at its thickest; and the optical depth of a ray straight down through
	// a layer full of the thickest. Crisp cloud is thick and stops short, in billows; soft cloud is thin, and
	// covers as much of the ground as the satellites' picture shows covered.
	float crisp[4];
	float soft[4];
} CloudsLayer;

void clouds_layer(float camera_height, CloudsLayer *layer);
// The layer for a camera: that of its height, stood on the land under it where the camera is near that land,
// as cloud stands over a plateau as it does over the sea; and with the room about a camera inside it as much
// longer as the way the camera looks down through it is.
void clouds_layer_for(const Camera *camera, CloudsLayer *layer);
// How much of the sunlight full cloud keeps from the ground under it, for a camera at a height: CLOUDS_SHADOW
// from far out, and about half that from near the ground.
float clouds_shadow(float camera_height);
// How high above the ground the clouds are taken to be for the shadows they throw on it.
float clouds_shadow_height(const CloudsLayer *layer);
// How much of the air's glow the clouds hide where they cover the frame, for a camera at a height: all of it from
// under their top, as most of the air a ray goes through is then behind them, and none from twice as high.
float clouds_hide_air(const CloudsLayer *layer, float camera_height);
// The part of a width by height frame the layer can show in, for a camera outside it: rect holds its left, top,
// width and height in pixels. From under the layer that is the rows with a ray that clears the ground, as a
// ray that meets the ground comes to no cloud. False if none of the layer is in the frame.
bool clouds_bounds(const CloudsLayer *layer, const Camera *camera, uint32_t width, uint32_t height, uint32_t rect[4]);
// cloud.frag's constants, as its block has them: for a camera and the unit vector to the sun, with `amount` of the
// clouds showing, 0 to 1, in a frame this many pixels high.
void clouds_constants(const CloudsLayer *layer, const Camera *camera, Vec3 sun, float amount, uint32_t height,
	float constants[CLOUDS_CONSTANTS]);

#endif
