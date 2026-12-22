// The camera: it looks straight down at a point of the ground, north up, from a height above it.

#ifndef APP_CAMERA_H
#define APP_CAMERA_H

#include <stdbool.h>

#include "vecmath.h"

// The lowest and highest the camera goes, in Earth radii above the ground: about 10 km, where a pixel of the finest
// tiles covers a pixel of the screen, and 76,000 km.
#define CAMERA_ALTITUDE_MIN 0.0015f
#define CAMERA_ALTITUDE_MAX 12.0f
// The latitude stops short of the poles, where north has no direction on screen.
#define CAMERA_LAT_MAX (85.0f * APP_DEGREES)
#define CAMERA_FOV_Y (40.0f * APP_DEGREES)

typedef struct {
	// What the camera looks at, and how high above it the camera is.
	float lat;
	float lon;
	float altitude;
	// Worked out by camera_update: where the camera is, its axes, the tangents of half its field of view, and its
	// matrices: the world into clip space; the same for positions measured from the camera, which the ground is drawn
	// with, as close to the ground the difference of two positions keeps digits their sum with the camera's loses;
	// and directions from the camera into clip space, for the sky.
	Vec3 eye;
	Vec3 forward;
	Vec3 right;
	Vec3 up;
	float tan_half_fov_x;
	float tan_half_fov_y;
	Mat4 view_projection;
	Mat4 ground_projection;
	Mat4 sky_projection;
} Camera;

// Works out the camera's position, axes and matrices for a frame of this aspect ratio.
void camera_update(Camera *camera, float aspect);
// Where a point of the world lands in a width by height frame, in pixels from its top left; false behind the camera.
bool camera_project(const Camera *camera, Vec3 point, float width, float height, float *x, float *y);

#endif
