// The buildings of a place as a mesh: their outlines and heights from OpenStreetMap, as OpenFreeMap's vector tiles
// hold them, stood up as walls with a roof on each. Nothing here touches the console, so GitHub's machines test it
// (tests/city_test.h).
//
// A tile is one of zoom 14 on the Web Mercator grid: 16,384 columns and rows, column 0 at 180 west and row 0 at
// the north edge, about 2.4 km a side at the equator and less by the latitude's cosine away from it. The server's
// answer for one, unpacked, is a Mapbox Vector Tile, a protobuf message of layers; the layer named `building`
// holds outlines, many buildings to a feature, with `render_height` and `render_min_height` in metres. Whoever
// shows them credits "OpenFreeMap © OpenMapTiles Data from OpenStreetMap".
//
// A mesh's lengths are from the middle of its tile: east, north and up, a right-handed frame, flat, as the ground
// very nearly is over a tile, and up from the land's height at the tile's middle. Every triangle's corners go
// counter-clockwise seen from outside the building: a roof's seen from above, a wall's seen from the air beside
// it. A building that starts above the ground has no floor under it, and a courtyard is roofed over with the
// rest.
//
// A building stands on the land: its ground is the land's height between its outline's corners, its roof is flat
// at its height over that, and each wall's foot is a little under the land at its own corner, so on a slope no
// wall hangs in the air.

#ifndef APP_CITY_H
#define APP_CITY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
	CITY_ZOOM = 14,
	// A vertex is three 32-bit words, as xsdk's vertex formats lay components out, the first in a word's low bits.
	// Word 0: east, then north, 16 bits each, signed. Word 1: up, then along, likewise. Word 2: four signed bytes.
	// The first is the way out of a wall, as city_turn has it, and 0 on a roof. The next two are how high the
	// vertex is above its own building's ground, in eighths of a metre and CITY_OWN_UNDER more, so none is under
	// 0: the low 7 bits of that, then the high 7. The last is the building's tint, 0 to 126, the same on all of
	// a building's vertices, on a wall; on a roof it is -1 less the tint.
	CITY_VERTEX_WORDS = 3,
	// Lengths are whole eighths of a metre: east and north from the tile's middle, up from the land's height at
	// the tile's middle, and along a wall from where it starts, which is 0 all over a roof.
	CITY_UNITS_PER_METRE = 8,
	// What a vertex's height above its building's ground is held with added, in eighths: 64 m, as a wall's foot
	// is under the building's ground where the land falls away from it. And the most the 14 bits hold.
	CITY_OWN_UNDER = 512,
	CITY_OWN_MOST = 16383,
	// The most rows of heights, and columns, the land under a tile is given in.
	CITY_GROUND_SIDE = 40,
	// A mesh is in parts, each with few enough vertices that 16 bits count them and no more indices than a draw
	// takes, so a part is drawn at once with indices of 16 bits; a building is whole in one part. A part's vertices
	// and indices at their most fill 256 KiB.
	CITY_PART_VERTICES = 16384,
	CITY_PART_INDICES = 32768,
	CITY_PARTS_MAX = 12,
	// The most vertices a tile's mesh is given, which the middle of an old city needs, its courtyards open. Past it,
	// or past what the parts hold, the smallest buildings are left out.
	CITY_VERTICES_MAX = 180000,
	CITY_WHY_MAX = 96,
	// The most tiles asked for about a place, and the longest address their server keeps them under, with its end.
	CITY_NEAR_MAX = 20,
	CITY_BASE_MAX = 96,
};

// The radius the grid's metres are of: a tile's width over this is the angle the tile takes at the Earth's centre,
// so meshes laid on a sphere with their metres over this radius meet at their tiles' edges.
#define CITY_EARTH_RADIUS_M 6378137.0

// A part of a mesh: its vertices and its indices, which are of those vertices and no others, and the box its
// buildings stand in: metres east and north of the tile's middle, and from its lowest wall's foot to its highest
// roof, metres above the land at the tile's middle. The
// buildings of a part are neighbours, so a view that has none of the box needs none of the part.
typedef struct {
	uint32_t first_vertex;
	uint32_t vertex_count;
	uint32_t first_index;
	uint32_t index_count;
	float west_m;
	float south_m;
	float east_m;
	float north_m;
	float bottom_m;
	float top_m;
} CityPart;

typedef struct {
	// CITY_VERTEX_WORDS words to a vertex, from malloc.
	uint32_t *vertices;
	uint32_t vertex_count;
	// Three to a triangle, each the number of a vertex among all the mesh's, from malloc.
	uint32_t *indices;
	uint32_t index_count;
	// The parts, one after another through the vertices and the indices.
	CityPart parts[CITY_PARTS_MAX];
	uint32_t part_count;
	// The outlines made into buildings, and those the tile holds that the mesh has no room for.
	uint32_t buildings;
	uint32_t left_out;
	// The holes the buildings' outlines have in them, courtyards mostly, and those cut out of the roofs: a hole no
	// roof's corner could be joined to is roofed over. Then the square metres the roofs are to cover, with those
	// cut out of them.
	uint32_t holes;
	uint32_t holes_cut;
	float roof_m2;
	// The highest roof in the mesh above its own building's ground, metres.
	float tallest_m;
	// The land's height at the tile's middle, metres, which the vertices' heights are from; and the lowest and the
	// highest of those.
	float ground_m;
	float lowest_m;
	float highest_m;
} CityMesh;

// The middle of a tile, radians, and how many metres wide the tile is there.
void city_tile_middle(uint32_t x, uint32_t y, double *lat, double *lon, double *width_m);
// The tile that holds a place, radians: the nearest of the grid's for a place past its edges.
void city_tile_at(double lat, double lon, uint32_t *x, uint32_t *y);
// The land under a tile's buildings: its height in metres at the corners of the cells the ground is drawn in,
// `rows` of `columns` of them, the first at `north` and `west`, radians, going east and then south, `cell`
// radians from one to the next both ways. Between the corners the land is as the ground's triangles have it
// (tile_grid_indices in src/tiles.c): each cell cut from its north-east corner to its south-west.
typedef struct {
	const float *heights;
	uint32_t rows;
	uint32_t columns;
	double north;
	double west;
	double cell;
} CityGround;
// The cells of that size that hold tile x, y, and two more all round, as an outline may reach past its tile's
// edge: the first one's row from the north pole and its column from 180 west, and how many corners they have
// each way, CITY_GROUND_SIDE at most.
void city_ground_cells(uint32_t x, uint32_t y, double cell, int64_t *first_row, int64_t *first_column,
	uint32_t *rows, uint32_t *columns);
// The land's height at a place, radians, and its edge's past its edge.
float city_ground_at(const CityGround *ground, double lat, double lon);
// The way out of a wall as a vertex holds it, -127 to 127, for the unit vector's parts east and north; and
// that number as the vector it stands for, which is no unit vector: the way east runs from 1 to -1 as the
// number goes from 0 to 127 or to -127, and the way north is what is left of 1, with the number's sign.
int32_t city_turn(float east, float north);
void city_turn_out(int32_t turn, float *east, float *north);

// Makes a mesh of the buildings in tile x, y, from the server's answer for it unpacked, standing on `ground`, or
// with NULL on land that is level at the height of the sea. True with an empty mesh,
// its counts 0 and its pointers NULL, for a tile of no bytes or with no buildings in it. False, with the reason in
// `why`, for bytes that aren't a vector tile's or are cut short, or without memory.
bool city_mesh_make(
	CityMesh *mesh, const uint8_t *tile, size_t tile_bytes, uint32_t x, uint32_t y, const CityGround *ground,
	char why[CITY_WHY_MAX]);
void city_mesh_free(CityMesh *mesh);

// A tile as one number, its row over its column, and no tile.
#define CITY_NONE UINT32_MAX
static inline uint32_t city_key(uint32_t x, uint32_t y)
{
	return y << CITY_ZOOM | x;
}
static inline uint32_t city_key_x(uint32_t key)
{
	return key & ((1u << CITY_ZOOM) - 1u);
}
static inline uint32_t city_key_y(uint32_t key)
{
	return key >> CITY_ZOOM;
}
// The tiles any part of which lies within radius_m of a place, radians, as keys, those whose middles are nearest
// first: at most `max` of them, and CITY_NEAR_MAX. Returns how many.
uint32_t city_tiles_near(double lat, double lon, double radius_m, uint32_t *keys, uint32_t max);
// From OpenFreeMap's description of its tiles (TileJSON, https://tiles.openfreemap.org/planet), the address the
// tiles are under, which changes with each week's: what the first of its "tiles" has before "/{z}/{x}/{y}.pbf".
// False unless that is under https://tiles.openfreemap.org/planet/ with a name of letters, digits, - and _ after
// it, so nothing a server says sends the app's requests anywhere else.
bool city_tiles_base(const char *json, size_t size_bytes, char base[CITY_BASE_MAX]);


enum {
	// The floats city.vert takes after its matrix, five vec4, and those city.frag takes, three.
	CITY_PLACE_CONSTANTS = 20,
	CITY_LIGHT_CONSTANTS = 12,
};
// The tiles within this of the place the camera looks at are asked for, metres, and within it the buildings sink
// into the ground from this far out, so the last of them are no higher than the ground past them, which has none.
#define CITY_NEAR_M 2600.0
#define CITY_SINK_FROM_M 1900.0
// Windows show whole to six tenths of this far from the camera, metres, and not at all from 1.6 times it, where one
// is a pixel of a frame 720 high and would only flicker.
#define CITY_WINDOWS_TO_M 650.0
// How far under its ground city.vert has a building that doesn't stand at all, metres: the land hides it
// unless it falls this far under the building.
#define CITY_SINK_M 12.0
// What src/shaders/city.vert is given for a tile after its matrix: where the tile's middle, radians, on land
// `ground_m` high, is from the
// camera, whose place on the unit sphere `eye` is, in doubles, as close to the ground a float of either has too few
// digits for their difference; the ground's axes there; the place the camera looks at, radians, about which the
// buildings stand; and how much of their height they stand at, 0 to 1.
void city_place(double tile_lat, double tile_lon, double ground_m, const double eye[3], double near_lat,
	double near_lon, float stands, float constants[CITY_PLACE_CONSTANTS]);
// Whether any of a part of a tile's mesh may show in a view: false only if all of its box lies behind the eye,
// or past one edge of what the view takes in. `place` is the tile's, as city_place makes it; forward, right and
// up are the view's unit vectors, and the tangents those of half the angle it takes in across and down.
bool city_part_shows(const CityPart *part, const float place[CITY_PLACE_CONSTANTS], const float forward[3],
	const float right[3], const float up[3], float tan_across, float tan_down);
// What src/shaders/city.frag is given: the light at the place the camera looks at, radians, for the unit vector to
// the sun, the same on all the buildings about it.
void city_light(double near_lat, double near_lon, const float sun[3], float constants[CITY_LIGHT_CONSTANTS]);

#endif
