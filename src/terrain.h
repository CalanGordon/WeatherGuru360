// The land's heights: the tiles of them, the height at a place, and for a patch of the ground (tiles.h) the height
// and the slope at each of its vertices, which is what makes the ground stand up as mountains and valleys and
// lets the sun light them. Nothing here touches the console, so GitHub's machines test it (tests/).
//
// The heights are Mapzen's Terrain Tiles as Amazon keeps them, in the "terrarium" form: PNG pictures 256 pixels
// square on the Web Mercator grid, zoom 0 the whole Earth in one, each zoom twice as fine, column 0 at 180 west
// and row 0 at the north edge, 85.05 degrees north. A pixel's red, green and blue hold its height:
// red * 256 + green + blue / 256 - 32768 metres, the sea's floor below 0. Whoever shows them credits Mapzen and
// the surveys it joined (assets/README.md).
//
// Here the sea is flat: every height under 0 is kept as 0.
#ifndef APP_TERRAIN_H
#define APP_TERRAIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tiles.h"

enum {
	TERRAIN_PIXELS = 256,
	// The finest zoom asked for, 76 m a pixel at the equator: a patch of the finest ground has a vertex as often.
	TERRAIN_ZOOM_MAX = 11,
	// A patch of ground of level z takes its heights from the zoom this much under z, whose pixels are as wide as
	// the cells of the patch's grid, and narrower north to south away from the equator.
	TERRAIN_ZOOM_UNDER = 2,
	// The tiles held in memory, 128 KiB each, and the most asked for at once.
	TERRAIN_HELD = 96,
	TERRAIN_TABLE = 512,
	TERRAIN_WANTED_MAX = 32,
	// A patch's relief is two 32-bit words a vertex, four 16-bit numbers as xsdk's SHORT4 lays them out, the first
	// in a word's low bits: the height, the slope to the east, the slope to the north, and nothing.
	TERRAIN_VERTEX_WORDS = 2,
	TERRAIN_RELIEF_WORDS = TERRAIN_VERTEX_WORDS * TILE_VERTICES,
	TERRAIN_RELIEF_BYTES = TERRAIN_RELIEF_WORDS * 4,
	// The reliefs held for the ground's patches, and how long one drawn stays untouched (the GPU may still read it).
	RELIEF_SLOTS = 320,
	RELIEF_TABLE = 1024,
	RELIEF_KEEP_FRAMES = 4,
	TERRAIN_NAME_MAX = 128,
	TERRAIN_FOLDER_SIDE = 64,
};

// The radius heights are made parts of: the same the buildings' metres are over (city.h), so both stand alike.
#define TERRAIN_EARTH_RADIUS_M 6378137.0
// A relief's numbers: a height is so many steps a metre, to 16 km, and a slope, metres up for a metre along, so
// many steps for 1.
#define TERRAIN_HEIGHT_STEPS 2.0f
#define TERRAIN_SLOPE_STEPS 2048.0f
// No land is higher than this, in Earth radii: 9 km.
#define TERRAIN_HIGHEST (9000.0f / (float)TERRAIN_EARTH_RADIUS_M)

// A tile: its zoom in the top 4 bits, then its row and its column in 14 bits each.
typedef uint32_t TerrainKey;
#define TERRAIN_NONE ((TerrainKey)0xFFFFFFFF)

static inline TerrainKey terrain_key(uint32_t zoom, uint32_t x, uint32_t y)
{
	return zoom << 28 | y << 14 | x;
}

static inline uint32_t terrain_zoom(TerrainKey key)
{
	return key >> 28;
}

static inline uint32_t terrain_x(TerrainKey key)
{
	return key & 0x3FFF;
}

static inline uint32_t terrain_y(TerrainKey key)
{
	return key >> 14 & 0x3FFF;
}

// A tile held: its heights a row after another from the north-west, in steps of half a metre, from malloc.
typedef struct {
	TerrainKey key;
	// When a height was last taken from it, counted in tiles looked up.
	uint32_t used;
	int16_t *heights;
	int16_t highest;
} TerrainTile;

// The tiles held. It has no lock of its own: src/terrain_loader.c keeps the app's behind one.
typedef struct {
	TerrainTile tiles[TERRAIN_HELD];
	// Open addressing by a tile's key: a tile's number, or -1.
	int16_t table[TERRAIN_TABLE];
	uint32_t held;
	uint32_t stamp;
	// One more for every tile that arrives, so what was made of the heights can tell there may be better.
	uint32_t generation;
} Terrain;

void terrain_init(Terrain *terrain);
// Frees the tiles' heights.
void terrain_free(Terrain *terrain);
// A tile's heights from its picture decoded, each pixel 0xAARRGGBB: TERRAIN_PIXELS squared numbers from malloc, or
// NULL if the picture isn't 256 pixels square, or without memory.
int16_t *terrain_decode(const uint32_t *argb, uint32_t width, uint32_t height);
// Holds a tile, whose heights are the terrain's from now on. If none is free, the tile looked up longest ago is
// dropped for it, though never the whole Earth's. False, the heights freed, if the tile is already held.
bool terrain_put(Terrain *terrain, TerrainKey key, int16_t *heights);
bool terrain_holds(const Terrain *terrain, TerrainKey key);
// Counts those of the tiles that are held as looked up now, so that none the view needs is the next dropped.
void terrain_touch(Terrain *terrain, const TerrainKey *keys, uint32_t count);
// The tile of a zoom that holds a place, radians.
TerrainKey terrain_tile_at(double lat, double lon, uint32_t zoom);
// The land's height at a place, radians, in metres: from the tile of `zoom` there, or the nearest held above it,
// whose zoom `found` is given, if it isn't NULL. 0 with no tile held at all.
float terrain_height(Terrain *terrain, double lat, double lon, uint32_t zoom, uint32_t *found);
// The land's heights at the corners of the cells the ground is drawn in at its finest level, TILE_Z_MAX, just as
// the reliefs of that level's patches have them: `rows` of `columns` of them, metres, the first at the cell row
// `first_row` from the north pole and the cell column `first_column` from 180 west, going east and then south.
// Returns the coarsest zoom any came from.
uint32_t terrain_ground(Terrain *terrain, int64_t first_row, int64_t first_column, uint32_t rows, uint32_t columns,
	float *heights);
// The tiles those heights come from when they are as fine as they come, at most `max` of them. Returns how many.
uint32_t terrain_ground_tiles(int64_t first_row, int64_t first_column, uint32_t rows, uint32_t columns,
	TerrainKey *keys, uint32_t max);

// The zoom a patch of the ground takes its heights from.
static inline uint32_t terrain_zoom_for(TileKey patch)
{
	const uint32_t z = tile_z(patch);
	const uint32_t zoom = z > TERRAIN_ZOOM_UNDER ? z - TERRAIN_ZOOM_UNDER : 0;
	return zoom < TERRAIN_ZOOM_MAX ? zoom : TERRAIN_ZOOM_MAX;
}

// What a patch's relief was made of: its lowest and highest vertex, in Earth radii, and the coarsest zoom any of
// its heights came from, which is the patch's own zoom once all its tiles are held.
typedef struct {
	float low;
	float high;
	uint32_t coarsest;
} TerrainPatch;

// A patch's relief: for each of its TILE_VERTICES vertices, in the order tile_grid_vertices has them, its height
// and the ground's slope there to the east and to the north, as TERRAIN_VERTEX_WORDS words. Two patches of a
// level give the vertices they share the same numbers, so the ground has no cracks between them.
void terrain_relief(Terrain *terrain, TileKey patch, uint32_t *words, TerrainPatch *made);
// What a vertex of a relief holds: its height in Earth radii, and the slopes.
void terrain_relief_vertex(const uint32_t *words, float *lift, float *slope_east, float *slope_north);
// What src/shaders/tile.vert is given for the reliefs after a patch's place and rects, two vec4: the unit vector
// to the sun, and the Earth radii to a step of a relief's height; then how much is made of a step of slope near
// the camera, 1 over how far from it that holds, the power of the distance past there that more is made of it
// by, and 0, where the caller puts the height of a patch that has no relief yet. `plain` makes nothing of the
// slopes, for the app's check of its first frame.
enum { TERRAIN_LIT_CONSTANTS = 8 };
void terrain_lit(const float sun[3], bool plain, float constants[TERRAIN_LIT_CONSTANTS]);
// The coarsest zoom terrain_relief would now take any of a patch's heights from.
uint32_t terrain_coarsest(const Terrain *terrain, TileKey patch);
// The tiles the patches' reliefs are made of, the coarsest first, as they are the fewest and show the most, each
// once: at most `max` of them. Returns how many.
uint32_t terrain_wanted(const TileKey *patches, uint32_t count, TerrainKey *keys, uint32_t max);

// The tile's address, and its file in the cache beside the .xex and that file's folder; each fits
// TERRAIN_NAME_MAX bytes. A folder holds the tiles of a square of TERRAIN_FOLDER_SIDE rows and columns.
void terrain_url(TerrainKey key, char url[TERRAIN_NAME_MAX]);
void terrain_cache_folder(TerrainKey key, char path[TERRAIN_NAME_MAX]);
void terrain_cache_path(TerrainKey key, char path[TERRAIN_NAME_MAX]);

// A relief held in the GPU's memory for a patch.
typedef struct {
	TileKey key;
	uint32_t used_frame;
	TerrainPatch made;
	// The terrain's generation when the relief was last found as good as the tiles held could make it.
	uint32_t checked;
} ReliefSlot;

// The reliefs held: slot i is the app's i-th block of relief. Only the drawing thread touches it.
typedef struct {
	ReliefSlot slots[RELIEF_SLOTS];
	int16_t table[RELIEF_TABLE];
} ReliefCache;

void relief_cache_init(ReliefCache *cache);
// The slot holding a patch's relief, or -1.
int32_t relief_cache_find(const ReliefCache *cache, TileKey key);
// A slot for a patch's relief, new or made again of better heights: an empty one, else the one drawn longest ago,
// and never one drawn within the last RELIEF_KEEP_FRAMES frames, which the GPU may still be reading; -1 if there
// is none. The slot the patch had, if any, is the patch's no longer, and is left until it too has not been drawn
// for as long.
int32_t relief_cache_take(ReliefCache *cache, TileKey key, uint32_t frame);

#endif
