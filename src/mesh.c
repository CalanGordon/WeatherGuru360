#include "mesh.h"

#include "vecmath.h"

void mesh_sphere(float vertices[][SPHERE_VERTEX_FLOATS], uint16_t *indices)
{
	for (uint32_t j = 0; j <= SPHERE_LAT_SEGMENTS; j++) {
		const float v = (float)j / SPHERE_LAT_SEGMENTS;
		const float lat = APP_PI / 2.0f - v * APP_PI;
		for (uint32_t i = 0; i <= SPHERE_LON_SEGMENTS; i++) {
			const float u = (float)i / SPHERE_LON_SEGMENTS;
			const Vec3 point = sphere_point(lat, u * 2.0f * APP_PI - APP_PI);
			float *const vertex = vertices[j * (SPHERE_LON_SEGMENTS + 1) + i];
			vertex[0] = point.x;
			vertex[1] = point.y;
			vertex[2] = point.z;
			vertex[3] = u;
			vertex[4] = v;
		}
	}
	for (uint32_t j = 0; j < SPHERE_LAT_SEGMENTS; j++) {
		for (uint32_t i = 0; i < SPHERE_LON_SEGMENTS; i++) {
			// Seen from outside with north up: a is the cell's top left, b its top right, c and d below them.
			const uint16_t a = (uint16_t)(j * (SPHERE_LON_SEGMENTS + 1) + i);
			const uint16_t b = (uint16_t)(a + 1);
			const uint16_t c = (uint16_t)(a + SPHERE_LON_SEGMENTS + 1);
			const uint16_t d = (uint16_t)(c + 1);
			uint16_t *const cell = indices + (j * SPHERE_LON_SEGMENTS + i) * 6;
			cell[0] = a;
			cell[1] = c;
			cell[2] = b;
			cell[3] = b;
			cell[4] = c;
			cell[5] = d;
		}
	}
}

// A number from 0 up to 1, the next of a fixed sequence (Numerical Recipes' linear congruential generator).
static float next_random(uint32_t *state)
{
	*state = *state * 1664525u + 1013904223u;
	return (float)(*state >> 8) / 16777216.0f;
}

void mesh_stars(float vertices[][STAR_VERTEX_FLOATS])
{
	// The Milky Way's pole, in the sky's own axes: right ascension 192.86 degrees, declination 27.13.
	const Vec3 pole = sphere_point(27.13f * APP_DEGREES, 192.86f * APP_DEGREES);
	const Vec3 across = vec3_normalize(vec3_cross(pole, (Vec3){ 0, 1, 0 }));
	const Vec3 along = vec3_cross(across, pole);
	uint32_t state = 360;
	for (uint32_t i = 0; i < STARS; i++) {
		Vec3 way;
		if (i % 3 == 0) {
			// In the band: anywhere round it, and near its plane, the sum of three numbers bunching toward the middle.
			const float round = next_random(&state) * 2.0f * APP_PI;
			const float off = (next_random(&state) + next_random(&state) + next_random(&state) - 1.5f) * 0.28f;
			const Vec3 in_plane = vec3_add(vec3_scale(across, cosf(round)), vec3_scale(along, sinf(round)));
			way = vec3_normalize(vec3_add(in_plane, vec3_scale(pole, off)));
		} else {
			// Anywhere: evenly over the sphere.
			const float y = next_random(&state) * 2.0f - 1.0f;
			const float round = next_random(&state) * 2.0f * APP_PI;
			const float r = sqrtf(1.0f - y * y);
			way = (Vec3){ r * sinf(round), y, r * cosf(round) };
		}
		// Few stars are bright: the sixth power leaves one in ten above a half.
		float bright = next_random(&state);
		bright = bright * bright * bright;
		bright = bright * bright;
		const float level = 0.16f + 0.84f * bright;
		// From blue-white to orange.
		const float warmth = next_random(&state);
		float *const vertex = vertices[i];
		vertex[0] = way.x;
		vertex[1] = way.y;
		vertex[2] = way.z;
		vertex[3] = level * (0.72f + 0.28f * warmth);
		vertex[4] = level * 0.86f;
		vertex[5] = level * (1.0f - 0.38f * warmth);
		vertex[6] = 1.0f + 1.8f * bright;
	}
}
