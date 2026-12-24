// The little map at the bottom left while a car is driven: the roads about the car and their names, anywhere on
// Earth, from OpenStreetMap as OpenFreeMap's vector tiles have it, the tiles the buildings are made of (city.h).
// A tile's roads and names; the window of them about the car, in metres from its middle; which road the car is on
// and what the place is called; the names written on the map; and the roads as ribbons for a shader. No xsdk
// call in it.
//
// Over Google's tiles the map's ground is those tiles seen from straight above (earth_draw.h), and the roads
// and names an overlay of the app's own on them, as the borders are: Google's terms leave no room for another
// map beside its own ("Customer will not use the Google Maps Core Services with or near a non-Google Map"),
// and do allow other geodata laid over it, named apart from Google's.

#ifndef APP_MINIMAP_H
#define APP_MINIMAP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
	// The tiles are the web's, of the level the buildings' are (CITY_ZOOM), 4,096 units a side.
	MINIMAP_ZOOM = 14,
	MINIMAP_EXTENT = 4096,
	// A name's bytes with its end: longer ones are cut at a letter.
	MINIMAP_NAME_MAX = 40,
	// The most of a tile's pieces of road, of those of them that have names, of its names and of its places.
	MINIMAP_ROADS_MAX = 28000,
	MINIMAP_NAMED_MAX = 14000,
	MINIMAP_NAMES_MAX = 1536,
	MINIMAP_PLACES_MAX = 64,
	// And of a window's.
	MINIMAP_SHOWN_MAX = 1536,
	MINIMAP_SHOWN_NAMED_MAX = 768,
	MINIMAP_SHOWN_NAMES_MAX = 64,
	MINIMAP_NO_NAME = 0xFFFF,
	// The tiles a window may lie over, and the names written on the map at once.
	MINIMAP_TILES_MAX = 4,
	MINIMAP_LABELS_MAX = 4,
	// A ribbon's corner as the shader takes it: where its end of the piece is, the step from there to the
	// corner, both metres east and north, and how light the road is drawn, 0 a lane to 1 a motorway.
	MINIMAP_VERTEX_FLOATS = 5,
};

// The kinds of road, the least first: a lane, a drive or a street for walking; a street; a main road; a
// motorway or a trunk road.
enum { MINIMAP_LANE, MINIMAP_STREET, MINIMAP_MAIN, MINIMAP_HIGHWAY, MINIMAP_KINDS };

// A piece of a road in a tile's units, x east and y south from its north-west corner, with which of the tile's
// names is its road's, or MINIMAP_NO_NAME.
typedef struct {
	int16_t from[2];
	int16_t to[2];
	uint16_t name;
	uint8_t kind;
	// 0: driven both ways; 1: only from its start to its end; 2: only from its end to its start; 3: walked only.
	uint8_t oneway;
} MinimapPiece;

// A place with a name: a quarter, a suburb, a village, a town.
typedef struct {
	int16_t at[2];
	char name[MINIMAP_NAME_MAX];
} MinimapPlace;

// A tile's roads, the pieces of the named ones again with their names, the names, and the places, all from
// malloc.
typedef struct {
	uint32_t x;
	uint32_t y;
	MinimapPiece *roads;
	uint32_t road_count;
	MinimapPiece *named;
	uint32_t named_count;
	char (*names)[MINIMAP_NAME_MAX];
	uint32_t name_count;
	MinimapPlace *places;
	uint32_t place_count;
	// Pieces there was no room for.
	uint32_t left_out;
} MinimapTile;

// The tile a place is in, as a map has the place.
void minimap_tile_at(double lat, double lon, uint32_t *x, uint32_t *y);
// The tiles a square of reach_m about a place lies over, the place's own first: how many, 4 at the most.
uint32_t minimap_tiles_about(double lat, double lon, double reach_m, uint32_t x[MINIMAP_TILES_MAX],
	uint32_t y[MINIMAP_TILES_MAX]);
// Reads a tile's bytes, unpacked; none at all is a tile with nothing in it. False, with nothing to free, if they
// aren't a vector tile's or there is no memory.
bool minimap_tile_read(MinimapTile *tile, const uint8_t *bytes, size_t size_bytes, uint32_t x, uint32_t y);
void minimap_tile_free(MinimapTile *tile);
// A name as the app's font can write it, into `name`: its quotes and dashes made plain ones, cut at a letter
// if it is too long. False if it is empty or has a letter the font lacks, which is Latin, Greek and Cyrillic.
bool minimap_name(const uint8_t *text, size_t size_bytes, char name[MINIMAP_NAME_MAX]);

// A piece of road in a window: metres east and north of the window's middle, its kind, and which of the
// window's names it has, or 0xFF, and which way it is driven, as a tile's piece has it.
typedef struct {
	float from[2];
	float to[2];
	uint8_t kind;
	uint8_t name;
	uint8_t oneway;
} MinimapShown;

// The roads within reach of a place, the least kind first so that the greater are drawn over them; the pieces
// that have names, and the names; and what the place is called.
typedef struct {
	// Whether there was a tile to make it of, and where its middle is, as a map has it.
	bool known;
	double lat;
	double lon;
	uint32_t road_count;
	MinimapShown roads[MINIMAP_SHOWN_MAX];
	uint32_t named_count;
	MinimapShown named[MINIMAP_SHOWN_NAMED_MAX];
	uint32_t name_count;
	char names[MINIMAP_SHOWN_NAMES_MAX][MINIMAP_NAME_MAX];
	uint8_t name_kinds[MINIMAP_SHOWN_NAMES_MAX];
	char place[MINIMAP_NAME_MAX];
	uint32_t left_out;
} MinimapWindow;

// Makes the window about a place of the tiles there are of it.
void minimap_window(MinimapWindow *window, const MinimapTile *const *tiles, uint32_t tile_count, double lat,
	double lon, double reach_m);
// Where a place is in a window: metres east and north of its middle.
void minimap_place(const MinimapWindow *window, double lat, double lon, float *east, float *north);
// And the other way: the place that is so far east and north of the window's middle, as a map has it.
void minimap_unplace(const MinimapWindow *window, float east, float north, double *lat, double *lon);
// The road at a place of the window: which of the window's names the nearest named piece within reach_m has,
// or 0xFF.
uint32_t minimap_street(const MinimapWindow *window, float east, float north, float reach_m);

// The roadway about a place: the few pieces of road that lie over a circle about it, for whoever needs to know
// what of the ground there is road, a mesh of the ground (earth_draw.h) and the leaves that lie on it
// (litter.h). OpenStreetMap has a road as a line and a kind, with no width, so a kind has one: the road from
// kerb to kerb with the cars parked along it.
enum {
	MINIMAP_ROADWAY_PIECES = 6,
	// A piece: where it starts, metres east and north of the place; the step from there to its end; 1 over that
	// step's length squared; and how far from the piece the road has ended, half its width and its soft edge.
	MINIMAP_ROADWAY_FLOATS = 6,
};
// How far past a road's edge the ground is still a little the road's, metres.
#define MINIMAP_ROADWAY_SOFT_M 1.5f
typedef struct {
	uint32_t count;
	float pieces[MINIMAP_ROADWAY_PIECES][MINIMAP_ROADWAY_FLOATS];
} MinimapRoadway;
// Half of what is taken for a road's width by its kind, metres, where the meshes are drawn with the roads
// known, which is generous; and half of what is surely road, which the leaves lie on.
float minimap_roadway_half_m(uint32_t kind);
float minimap_road_half_m(uint32_t kind);
// The roadway about a place of the window, metres east and north of its middle, within reach_m: the pieces of
// road that come within the circle, cut to it, those that go on straight from one another made one, and the
// longest of them kept. How many.
uint32_t minimap_roadway(const MinimapWindow *window, float east, float north, float reach_m,
	MinimapRoadway *roadway);
// How much a spot is of a roadway's road, metres east and north of the roadway's place: 1 on a road, less
// over its soft edge, 0 off it. The sums are earth_road.vert's.
float minimap_roadway_share(const MinimapRoadway *roadway, float east, float north);
enum { MINIMAP_NEAR_MAX = 160 };
typedef struct {
	uint32_t count;
	uint16_t pieces[MINIMAP_NEAR_MAX];
} MinimapNear;
// Which of the window's roads come within `reach_m` of a place, their widths and all: for asking after many
// places about it, as a window has a thousand pieces and a street a dozen.
void minimap_near(const MinimapWindow *window, float east, float north, float reach_m, MinimapNear *near);
// How far a spot of the window is from the edge of the nearest of those roads, metres, under 0 on the
// road; half that road's width; and the spot of that road's middle that is nearest. reach_m where none
// comes within it.
float minimap_road_away(const MinimapWindow *window, const MinimapNear *near, float east, float north,
	float reach_m, float *half_m, float nearest[2]);

// The map as it shows a window: where its middle is in the window, which way is up on it, clockwise from
// north, half its side in metres and in pixels, and a letter's width and height in pixels.
typedef struct {
	float east;
	float north;
	float heading;
	float half_m;
	float half_px;
	float letter_px[2];
} MinimapView;

// A name written on the map, and the place of the window its middle is at.
typedef struct {
	uint8_t name;
	float east;
	float north;
} MinimapLabel;

// Where a place of the window is on the map, in pixels right and down from the map's middle.
void minimap_on_map(const MinimapView *view, float east, float north, float *right_px, float *down_px);
// The rectangle a label's letters take on the map, from the map's middle: left, top, width and height in
// pixels. False if it isn't wholly on the map.
bool minimap_label_box(const MinimapWindow *window, const MinimapView *view, const MinimapLabel *label,
	float box[4]);
// The names to write on the map: those of `before` that still fit where they were, so a name stays put while
// the map moves under it, then the weightiest roads' not yet written, each at a piece of its road away from
// the map's middle, none over another. `skip` is a name not to write, the road the car is on, or 0xFF.
uint32_t minimap_labels(const MinimapWindow *window, const MinimapView *view, uint32_t skip,
	const MinimapLabel *before, uint32_t before_count, MinimapLabel labels[MINIMAP_LABELS_MAX]);

// A window's roads as ribbons: four corners a piece, MINIMAP_VERTEX_FLOATS floats each, in the window's
// order. Returns the pieces.
uint32_t minimap_ribbons(const MinimapWindow *window, float *vertices);
// The indices of that many ribbons, six each.
void minimap_ribbon_indices(uint16_t *indices, uint32_t pieces);
// How wide a road of a kind is drawn, metres.
float minimap_width_m(uint32_t kind);

#endif
