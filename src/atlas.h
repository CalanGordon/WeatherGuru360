// The atlas: the borders between countries, and the names of countries, towns, airports and mountains with where
// each is, all from Natural Earth (naturalearthdata.com, public domain). The build makes one file of them
// (tools/atlas.c), which is built into the .xex. Here it is read where it lies; the borders are made into ribbons
// for src/shaders/line.vert; and for a view, the names that fit on its screen are chosen. No xsdk call in it.
//
// The file, big-endian: "WGA2"; for each of the borders' three levels of detail, the finest first, how many lines
// it has and how many of those are borders both sides agree on (they come first); how many corners, how many
// places and how many bytes of names; each line's first corner and its count, a level after another;
// each corner's longitude and latitude in units of 1e-7 degrees; each place's longitude, latitude, name's offset,
// and a word of its kind, its rank and a number of its own; then the names, UTF-8, a 0 after each.

#ifndef APP_ATLAS_H
#define APP_ATLAS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "camera.h"

#define ATLAS_MAGIC "WGA2"

enum {
	ATLAS_LINE_AGREED,
	// In dispute, a line of control, a limit of a lease: Natural Earth marks them and takes no side, and they
	// are drawn fainter.
	ATLAS_LINE_OTHER,
	ATLAS_LINE_KINDS,
};

// A place's kind. Its rank is Natural Earth's, 0 for what a map of the whole world would name. Its own number is
// a town's people in thousands, or a mountain's height in metres.
enum {
	ATLAS_COUNTRY,
	ATLAS_CAPITAL,
	ATLAS_TOWN,
	ATLAS_AIRPORT,
	ATLAS_PEAK,
	ATLAS_PLACE_KINDS,
};

enum {
	// The borders are kept three times over, each good to a pixel from a range of heights: to 150 m, to 1.5 km
	// and to 12 km. From far out the finest would be tens of thousands of ribbons under a pixel long.
	ATLAS_LEVELS = 3,
	ATLAS_HEADER_BYTES = 4 + ATLAS_LEVELS * 8 + 12,
	ATLAS_LINE_BYTES = 8,
	ATLAS_POINT_BYTES = 8,
	ATLAS_PLACE_BYTES = 16,
	// A ribbon's vertex: the corner of the line it is at, the line's other corner, and which of the ribbon's four
	// corners it is (line.vert). A ribbon is four of them, drawn as two triangles.
	ATLAS_VERTEX_FLOATS = 7,
	ATLAS_VERTEX_BYTES = ATLAS_VERTEX_FLOATS * 4,
	ATLAS_RIBBON_VERTICES = 4,
	ATLAS_RIBBON_INDICES = 6,
	ATLAS_RIBBON_BYTES = ATLAS_RIBBON_VERTICES * ATLAS_VERTEX_BYTES,
	// The ribbons are looked at for a view a batch at a time, this many that lie together or fewer; and a view's
	// batches are drawn as runs of them, this many at the most.
	ATLAS_BATCH_RIBBONS = 64,
	ATLAS_RUNS_MAX = 96,
	// As many ribbons as one draw's 65,535 indices reach.
	ATLAS_DRAW_RIBBONS = 10922,
	// The names a frame shows at the most, and the bytes of one with its mark before it and a height after it.
	// The floats line.vert and line.frag are given: a matrix and four vec4, and two vec4.
	ATLAS_VERTEX_CONSTANTS = 32,
	ATLAS_PIXEL_CONSTANTS = 8,
	ATLAS_LABELS_MAX = 40,
	ATLAS_LABEL_BYTES = 72,
};

// Ribbons that follow one another, and the ball they lie in: its middle, a unit vector, and how far from it they
// reach, in Earth radii. A view that has none of the ball has none of them, and doesn't draw them.
typedef struct {
	float towards[3];
	float reach;
	uint32_t first;
	uint32_t count;
} AtlasBatch;

// Ribbons to draw: the first, and how many.
typedef struct {
	uint32_t first;
	uint32_t count;
} AtlasRun;

typedef struct {
	float towards[3];
	// The camera's distances from the place it looks at between which the name shows, in Earth radii.
	float nearest;
	float furthest;
	uint16_t place;
	uint8_t kind;
	uint8_t weight;
} AtlasEntry;

typedef struct {
	const uint8_t *lines;
	const uint8_t *points;
	const uint8_t *places;
	const char *names;
	uint32_t line_count;
	uint32_t point_count;
	uint32_t place_count;
	uint32_t names_bytes;
	// A ribbon for each two corners running of a line: how many in all, the first of each level with the end of
	// the last after them, and how many of a level are of agreed borders, which come first in it.
	uint32_t ribbon_count;
	uint32_t level_first[ATLAS_LEVELS + 1];
	uint32_t level_agreed[ATLAS_LEVELS];
	// The ribbons in batches, in their order, none across a level's end or the end of its agreed borders; and the
	// first batch of each level, with the end of the last after them. From malloc.
	AtlasBatch *batches;
	uint32_t batch_count;
	uint32_t level_batch[ATLAS_LEVELS + 1];
	// The places, the most worth naming first: from malloc.
	AtlasEntry *entries;
} Atlas;

typedef struct {
	// In radians.
	double lon;
	double lat;
	const char *name;
	uint8_t kind;
	uint8_t rank;
	int16_t number;
} AtlasPlace;

// A part of the frame, in pixels from its top left.
typedef struct {
	float left;
	float top;
	float right;
	float bottom;
} AtlasBox;

typedef struct {
	// The frame's size, and the size of a letter of the font the names are drawn in, in pixels.
	float width;
	float height;
	float cell_width;
	float cell_height;
	// The sphere has Google's latitudes (src/earth.h), not a map's.
	bool squashed;
	// Where no name goes: the app's own text.
	const AtlasBox *taken;
	uint32_t taken_count;
} AtlasView;

typedef struct {
	// Where the text's first letter goes, in pixels from the frame's top left.
	int32_t x;
	int32_t y;
	uint8_t kind;
	char text[ATLAS_LABEL_BYTES];
} AtlasLabel;

// Reads a file where it lies, which must outlast the atlas. False, with nothing kept, if it isn't one or anything
// in it points outside it.
bool atlas_open(Atlas *atlas, const void *file, size_t size_bytes);
void atlas_close(Atlas *atlas);
AtlasPlace atlas_place(const Atlas *atlas, uint32_t index);
// A unit vector to a place on the sphere of a map's latitudes, by the camera's axes (src/vecmath.h).
void atlas_towards(double lon, double lat, double towards[3]);
// The same place on the sphere as it is under Google's tiles.
void atlas_squash(double towards[3]);
// What line.vert takes to do as atlas_squash does: what the polar axis is shortened by, and the series after it.
void atlas_squash_series(bool squashed, float series[4]);
// The vertices of every ribbon, ribbon_count * ATLAS_RIBBON_VERTICES of them, a level after another.
void atlas_ribbons(const Atlas *atlas, float (*vertices)[ATLAS_VERTEX_FLOATS]);
// The colour a name of a kind is written in, as 0xAARRGGBB.
uint32_t atlas_label_argb(uint8_t kind);
// What line.vert is given to draw the ribbons for a view, in a frame of this size: its constants, in order.
// `squashed` says the sphere has Google's latitudes.
void atlas_vertex_constants(const Camera *camera, bool squashed, float width, float height,
	float constants[ATLAS_VERTEX_CONSTANTS]);
// What line.frag is given for the lines of a kind, `shown` of them showing, 0 to 1.
void atlas_pixel_constants(uint32_t line_kind, float shown, float constants[ATLAS_PIXEL_CONSTANTS]);
// Half a ribbon's width, in pixels.
float atlas_ribbon_half_width(void);
// The indices of `count` ribbons from a draw's first.
void atlas_ribbon_indices(uint16_t *indices, uint32_t count);
// The names a view shows, the most worth showing first and none over another or over what the frame has taken:
// up to `room`, and how many.
uint32_t atlas_labels(const Atlas *atlas, const Camera *camera, const AtlasView *view, AtlasLabel *labels,
	uint32_t room);
// The ribbons of a level and a kind of line that a view may show, as runs, a run as long as it can be: up to
// `room` of them, and how many. None of the others is in the frame; past `room`, the last run takes the rest.
// Drawing every ribbon from close by had the GPU work through 200,000 vertices for the few in view.
uint32_t atlas_runs(const Atlas *atlas, const Camera *camera, uint32_t level, uint32_t kind, AtlasRun *runs,
	uint32_t room);
// The level of the borders to draw from a height above the land, in Earth radii: the finest under 1,500 km,
// the coarsest over 10,000 km.
uint32_t atlas_level(float clear);
// How much of the borders shows from a height above the land, in Earth radii: all from 6 km, none under 1.5 km,
// where a line good to a few hundred metres would lie through the wrong street.
float atlas_borders_shown(float clear);

#endif
