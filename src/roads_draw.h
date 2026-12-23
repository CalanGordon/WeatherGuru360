// The lines of where the street's photographs are (src/roads.h), on the GPU: the tiles of lines the street's
// loader holds, each piece a ribbon, in one block of GPU memory with a place for each tile. A ribbon lies at the
// height the ground has at its ends, which is asked of a callback, and the ground changes as finer meshes of it
// arrive: so the ribbons are written a few hundred a frame, round and round, a square of a tile after another.
// src/globe.c draws them.
#ifndef APP_ROADS_DRAW_H
#define APP_ROADS_DRAW_H

#include <stdbool.h>
#include <stdint.h>

#include "roads.h"

enum {
	// xsdk draws 65,535 indices a call at the most: so many ribbons.
	ROADS_DRAW_RIBBONS = 10922,
};

// The ground the ribbons lie on.
typedef struct {
	// Heights are about to be asked for within `reach` Earth radii of a place.
	void (*about)(void *context, const double towards[3], float reach);
	// How high the ground is at a place, in Earth radii above the sphere drawn: the way to the place from the
	// Earth's centre, its latitude as a map has it and its longitude.
	float (*height)(void *context, const double towards[3], double lat, double lon);
} RoadsGround;

typedef struct {
	bool held;
	// The tile's number at the loader, 0 for none, and whether its ribbons are for the sphere under Google's
	// tiles.
	uint32_t number;
	bool squashed;
	RoadsGrid grid;
	// The ribbons of the first `built` pieces are on the GPU; `next` is the piece written next, in `square`.
	uint32_t built;
	uint32_t next;
	uint32_t square;
	RoadsLines lines;
} RoadsHeld;

typedef struct {
	bool ready;
	volatile uint32_t *memory;
	// Where the ribbons of the first tile are, each tile's ROADS_PIECES_MAX after the last's, and the indices.
	uint32_t ribbons_address;
	uint32_t indices_address;
	RoadsHeld held[ROADS_TILES];
	uint32_t turn;
	// Ribbons written over the run, tiles taken from the loader, and ribbons drawn in the last frame.
	uint32_t written;
	uint32_t taken;
	uint32_t drawn;
} RoadsDraw;

// Takes the GPU memory, 4 MB. False, with the reason logged, if there is none.
bool roads_draw_start(RoadsDraw *roads);
void roads_draw_free(RoadsDraw *roads);
// Takes the tiles the loader has new, and writes the ribbons of up to `pieces` pieces, at the heights `ground`
// gives. `squashed` is for the sphere under Google's tiles. Each frame the lines show, from the drawing thread.
void roads_draw_prepare(RoadsDraw *roads, bool squashed, const RoadsGround *ground, void *context, uint32_t pieces);
// How many pieces have a ribbon.
uint32_t roads_draw_built(const RoadsDraw *roads);

#endif
