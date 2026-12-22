// The stars, as a plain array: nothing here touches the console, so GitHub's machines test it (tests/). The ground's
// mesh is in tiles.h.

#ifndef APP_MESH_H
#define APP_MESH_H

#include <stdint.h>

enum {
	STARS = 6000,
	// A star: the way it lies, x, y and z, then its colour, red, green and blue, and its width in pixels.
	STAR_VERTEX_FLOATS = 7,
};

// Fills STARS stars, the same every time: most of them faint, a third gathered along a band as the Milky Way is.
void mesh_stars(float vertices[][STAR_VERTEX_FLOATS]);

#endif
