// The lines of where the street's photographs are (src/street.h), with no xsdk call in it: Mapillary's coverage,
// a vector tile of the line each run of photographs was taken along, as a map of the web cuts the Earth into
// tiles, 8,192 across. A tile of a city's middle has 56,000 pieces of line, most of them over one another, as a
// busy street was driven many times; here a line is cut into short pieces and a piece is left out where one of
// its direction has been before, so 12,000 or so are left, and they are put in order of place, so that those
// near one another are together. Each piece is drawn as a ribbon (src/shaders/road.vert) from the middle of its
// tile, as the ground is drawn from the camera, at the height the ground has at its ends. Nothing of them is
// written to the drive.
#ifndef APP_ROADS_H
#define APP_ROADS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "camera.h"

enum {
	ROADS_ZOOM = 13,
	// A tile's places are in 4,096ths of its side, whatever the server counts in.
	ROADS_EXTENT = 4096,
	// The most pieces of line kept of a tile, and the tiles held at once: the one under the place looked at and
	// the two nearest it.
	ROADS_PIECES_MAX = 12288,
	ROADS_TILES = 3,
	// A tile's pieces are in order of the square of the tile their middle is in, so many squares a side.
	ROADS_SQUARES = 32,
	ROADS_SQUARE_COUNT = ROADS_SQUARES * ROADS_SQUARES,
	// Where a tile's places are on the sphere is worked out at the corners of so many cells a side, and between
	// them is taken to go evenly, which over 600 m is good to a centimetre.
	ROADS_GRID = 8,
	ROADS_GRID_CORNERS = (ROADS_GRID + 1) * (ROADS_GRID + 1),
	// A ribbon is four vertices of seven floats: an end of its piece, the other end, and which corner it is, as
	// a border's is (src/atlas.h), and six indices.
	ROADS_VERTEX_FLOATS = 7,
	ROADS_RIBBON_VERTICES = 4,
	ROADS_RIBBON_INDICES = 6,
	ROADS_RIBBON_BYTES = ROADS_RIBBON_VERTICES * ROADS_VERTEX_FLOATS * 4,
	// What road.vert takes: a mat4 and two vec4.
	ROADS_VERTEX_CONSTANTS = 24,
	// What road.frag takes: three vec4.
	ROADS_PIXEL_CONSTANTS = 12,
	// A tile's part of its address, "13/4400/2840".
	ROADS_PATH_MAX = 24,
	// The cells a piece is left out by are no finer than this many of a tile's units, and the bits that say
	// which have been run over, four directions a cell.
	ROADS_CELL_LEAST = 24,
	ROADS_SEEN_BYTES = (ROADS_EXTENT / ROADS_CELL_LEAST + 1) * (ROADS_EXTENT / ROADS_CELL_LEAST + 1) / 2 + 1,
};

// A tile: its column from 180 west and its row from 85 north.
typedef struct {
	int32_t x;
	int32_t y;
} RoadsTile;

// A piece of line: its ends, in the tile's units from its north-west corner, east and south.
typedef struct {
	int16_t from[2];
	int16_t to[2];
	// 1 if the photographs taken along it are panoramas, which show all the way round; else 0.
	int16_t round;
} RoadsPiece;

typedef struct {
	RoadsTile tile;
	uint32_t count;
	// How many pieces the tile's lines were before any was left out, how wide the cells were that they were
	// left out by, in the tile's units, and how many there was no room for even so.
	uint32_t pieces_read;
	uint32_t cell;
	uint32_t no_room;
	// How many of the pieces are of panoramas.
	uint32_t round_count;
	// Where each square's pieces start, the squares row by row from the north-west, and after the last, the
	// count.
	uint16_t square_first[ROADS_SQUARE_COUNT + 1];
	RoadsPiece pieces[ROADS_PIECES_MAX];
} RoadsLines;

// What roads_read works in, too large for a stack.
typedef struct {
	uint8_t seen[ROADS_SEEN_BYTES];
	uint16_t next[ROADS_SQUARE_COUNT];
	uint16_t square[ROADS_PIECES_MAX];
	RoadsPiece pieces[ROADS_PIECES_MAX];
} RoadsScratch;

// Where a tile's places are on the sphere drawn: the way from the Earth's centre to each corner of its grid,
// each corner's latitude as a map has it and its longitude, radians, and the way to the tile's middle, which its
// ribbons are drawn from.
typedef struct {
	double towards[ROADS_GRID_CORNERS][3];
	double lat[ROADS_GRID_CORNERS];
	double lon[ROADS_GRID_CORNERS];
	double middle[3];
} RoadsGrid;

// The tile a place is in: its latitude as a map has it, and its longitude, radians.
RoadsTile roads_tile(double lat, double lon);
// The tiles to hold for a place: its own first, then the nearest of those about it that come within reach_m of
// it, ROADS_TILES at the most. Returns how many.
uint32_t roads_tiles_about(double lat, double lon, double reach_m, RoadsTile tiles[ROADS_TILES]);
// Where a place of a tile is, the place in the tile's units: its latitude as a map has it and its longitude.
void roads_place(RoadsTile tile, double x, double y, double *lat, double *lon);
void roads_path(RoadsTile tile, char path[ROADS_PATH_MAX]);

// Reads a tile as the server sent it, unpacked: the lines of its layer "sequence", cut into pieces, the doubled
// ones left out, in order of place. A tile of no bytes, or with no such layer, has no lines and is read. False
// if the bytes aren't a vector tile.
bool roads_read(const uint8_t *bytes, size_t size_bytes, RoadsTile tile, RoadsLines *lines, RoadsScratch *scratch);

// A tile's grid. `squashed` is for the sphere under Google's tiles, where a place has another latitude than on
// a map (src/earth.h).
void roads_grid(RoadsTile tile, bool squashed, RoadsGrid *grid);
// A place of a tile on the sphere drawn: the way to it from the Earth's centre, and its latitude as a map has it
// and its longitude.
void roads_towards(const RoadsGrid *grid, int32_t x, int32_t y, double towards[3], double *lat, double *lon);
// The middle of a square of a tile, and how far from it, in Earth radii, the ends of its pieces may be.
float roads_square(const RoadsGrid *grid, uint32_t square, double towards[3]);
// A piece's ribbon: each end from the tile's middle, the end being so far above the sphere, in Earth radii,
// and whether it is of panoramas, which road.vert knows by a corner's number being 3 or 4 and not 1 or 2.
void roads_ribbon(const RoadsGrid *grid, const double from[3], float from_height, const double to[3],
	float to_height, bool all_round, float vertices[ROADS_RIBBON_VERTICES][ROADS_VERTEX_FLOATS]);
void roads_ribbon_indices(uint16_t *indices, uint32_t count);

// What road.vert takes for a tile's ribbons: the camera's projection with every depth brought nearer by the
// share `nearer`, so a line that lies a little under the ground as the GPU has it still shows and a wall in front
// of it still hides it; the tile's middle from the camera; and the frame's size and half the ribbon's width, in
// pixels.
void roads_vertex_constants(const Camera *camera, const RoadsGrid *grid, float width, float height,
	float half_width, float nearer, float constants[ROADS_VERTEX_CONSTANTS]);
// What road.frag takes for them: a line with a dark edge, `shown` of it, yellow where the photographs look one
// way and blue where they are panoramas.
void roads_pixel_constants(float shown, float half_width, float constants[ROADS_PIXEL_CONSTANTS]);

#endif
