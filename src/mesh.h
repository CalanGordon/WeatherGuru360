// The globe's meshes, as plain arrays: nothing here touches the console, so GitHub's machines test it (tests/).

#ifndef APP_MESH_H
#define APP_MESH_H

#include <stdint.h>

enum {
	// The sphere: a grid of longitudes and latitudes, the 180th meridian twice so the maps wrap without a seam.
	SPHERE_LON_SEGMENTS = 128,
	SPHERE_LAT_SEGMENTS = 64,
	SPHERE_VERTICES = (SPHERE_LON_SEGMENTS + 1) * (SPHERE_LAT_SEGMENTS + 1),
	SPHERE_INDICES = SPHERE_LON_SEGMENTS * SPHERE_LAT_SEGMENTS * 6,
	// A sphere vertex: its position, x, y and z, then its place in the maps, u and v.
	SPHERE_VERTEX_FLOATS = 5,
	STARS = 6000,
	// A star: the way it lies, x, y and z, then its colour, red, green and blue, and its width in pixels.
	STAR_VERTEX_FLOATS = 7,
};

// Fills SPHERE_VERTICES vertices and SPHERE_INDICES indices: two triangles a cell, each counter-clockwise seen from
// outside. u runs from 0 at longitude 180 west to 1 at 180 east, and v from 0 at the north pole to 1 at the south.
void mesh_sphere(float vertices[][SPHERE_VERTEX_FLOATS], uint16_t *indices);
// Fills STARS stars, the same every time: most of them faint, a third gathered along a band as the Milky Way is.
void mesh_stars(float vertices[][STAR_VERTEX_FLOATS]);

#endif
