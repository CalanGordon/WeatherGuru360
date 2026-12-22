// Vectors, matrices and the globe's axes. The Earth is a unit sphere at the origin: +y is the north pole, +z is
// latitude 0, longitude 0, and +x is latitude 0, longitude 90 east. Angles are radians.
//
// Clip space is the console's, as xsdk's samples/cube has it: y up, depth from 0 at the near plane to 1 at the far one.
// A view looks down its own -z, so east is to the right of a camera that faces the globe with north up.

#ifndef APP_VECMATH_H
#define APP_VECMATH_H

#include <math.h>

#define APP_PI 3.14159265358979323846f
#define APP_DEGREES (APP_PI / 180.0f)

typedef struct {
	float x;
	float y;
	float z;
} Vec3;

// Column-major, a column after another, as GLSL reads a mat4 from constants.
typedef struct {
	float m[16];
} Mat4;

static inline Vec3 vec3_add(Vec3 a, Vec3 b)
{
	return (Vec3){ a.x + b.x, a.y + b.y, a.z + b.z };
}

static inline Vec3 vec3_sub(Vec3 a, Vec3 b)
{
	return (Vec3){ a.x - b.x, a.y - b.y, a.z - b.z };
}

static inline Vec3 vec3_scale(Vec3 a, float s)
{
	return (Vec3){ a.x * s, a.y * s, a.z * s };
}

static inline float vec3_dot(Vec3 a, Vec3 b)
{
	return a.x * b.x + a.y * b.y + a.z * b.z;
}

static inline Vec3 vec3_cross(Vec3 a, Vec3 b)
{
	return (Vec3){ a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}

static inline Vec3 vec3_normalize(Vec3 a)
{
	return vec3_scale(a, 1.0f / sqrtf(vec3_dot(a, a)));
}

// The point of the unit sphere at a latitude and longitude.
static inline Vec3 sphere_point(float lat, float lon)
{
	const float c = cosf(lat);
	return (Vec3){ c * sinf(lon), sinf(lat), c * cosf(lon) };
}

static inline Mat4 mat4_multiply(const Mat4 *a, const Mat4 *b)
{
	Mat4 product;
	for (int column = 0; column < 4; column++) {
		for (int row = 0; row < 4; row++) {
			float sum = 0.0f;
			for (int k = 0; k < 4; k++)
				sum += a->m[k * 4 + row] * b->m[column * 4 + k];
			product.m[column * 4 + row] = sum;
		}
	}
	return product;
}

// The view from eye with these unit axes: right, up, and forward, the way it looks.
static inline Mat4 mat4_view(Vec3 eye, Vec3 right, Vec3 up, Vec3 forward)
{
	return (Mat4){ { right.x, up.x, -forward.x, 0, right.y, up.y, -forward.y, 0, right.z, up.z, -forward.z, 0,
		-vec3_dot(right, eye), -vec3_dot(up, eye), vec3_dot(forward, eye), 1 } };
}

// Perspective with a vertical field of view: depth 0 at near_plane and 1 at far_plane.
static inline Mat4 mat4_perspective(float fov_y, float aspect, float near_plane, float far_plane)
{
	const float f = 1.0f / tanf(fov_y / 2.0f);
	const float fz = far_plane / (near_plane - far_plane);
	return (Mat4){ { f / aspect, 0, 0, 0, 0, f, 0, 0, 0, 0, fz, -1, 0, 0, near_plane * fz, 0 } };
}

#endif
