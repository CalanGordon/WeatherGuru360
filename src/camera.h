// The camera: it looks at a point of the ground from a distance, straight down with north up, or tipped up toward the
// horizon and turned to face any way.

#ifndef APP_CAMERA_H
#define APP_CAMERA_H

#include <stdbool.h>

#include "vecmath.h"

// The nearest and furthest the camera goes from the place it looks at, in Earth radii: about 300 m over the
// app's own ground, where a building of a few storeys stands tall on the screen and the finest tiles are
// stretched already, and 40 m over Google's, whose finest meshes are of single houses; and 76,000 km.
#define CAMERA_ALTITUDE_MIN 0.00005f
#define CAMERA_ALTITUDE_MIN_EARTH 0.000006f
#define CAMERA_ALTITUDE_MAX 12.0f
// The latitude stops short of the poles, where north has no direction on screen.
#define CAMERA_LAT_MAX (85.0f * APP_DEGREES)
#define CAMERA_FOV_Y (40.0f * APP_DEGREES)
// The furthest the view tips up from straight down: the horizon is then well inside the frame from any height.
#define CAMERA_TILT_MAX (80.0f * APP_DEGREES)

typedef struct {
	// The place on the ground the camera looks at, in doubles, as near the ground a float of either would move the
	// view a metre at a time; and how far from it the camera is: its height, when it looks straight down.
	double lat;
	double lon;
	float altitude;
	// How far the view is tipped up from straight down, and which way the top of the frame faces along the ground,
	// clockwise from north.
	float tilt;
	float heading;
	// How high the land stands at the place looked at, above the sphere, in Earth radii: the camera looks at the
	// ground there, not through it at the level of the sea. And how high it stands under the camera itself.
	float ground;
	float under;
	// Worked out by camera_update: where the camera is, its height above the sphere, its axes, the tangents of half
	// its field of view, and its matrices: the world into clip space; the same for positions measured from the camera,
	// which the ground is drawn with, as close to the ground the difference of two positions keeps digits their sum
	// with the camera's loses; and directions from the camera into clip space, for the sky.
	Vec3 eye;
	// The same place in doubles, for what is drawn from the camera close to the ground: a float of it is good to
	// half a metre.
	double eye_exact[3];
	float height;
	// Its height above the land under it.
	float clear;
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
// How near the ground the camera is, for the night's lights: 0 from 60 km up and more, where a city's are a
// point of light, to 1 from under 8 km, where they are the ground lit by its lamps.
float camera_low(const Camera *camera);

#endif
