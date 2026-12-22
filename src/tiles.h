// The ground's satellite imagery as a quadtree of tiles: which tiles a view needs, which of those are loaded, and
// what each patch of ground shows meanwhile. Nothing here touches the console, so GitHub's machines test it (tests/).
//
// The tiles are EOX's Sentinel-2 cloudless, on its WGS84 grid: level z has 2^(z+1) columns and 2^z rows of tiles 256
// pixels square, each 180 / 2^z degrees of longitude and latitude on a side, column 0 at 180 west and row 0 at the
// north pole. A tile's four children are the level below's tiles over the same ground.
#ifndef APP_TILES_H
#define APP_TILES_H

#include <stdbool.h>
#include <stdint.h>

#include "camera.h"

enum {
	// The coarsest level drawn and fetched, 45 degrees a tile, and the finest the source holds, about 10 m a pixel.
	TILE_Z_MIN = 2,
	TILE_Z_MAX = 13,
	TILE_PIXELS = 256,
	// A tile's texture has every mip level, 256 pixels down to 1.
	TILE_LEVELS = 9,
	// A patch of ground is a grid this many cells a side, each vertex at the height the land has there
	// (terrain.h), with a skirt hanging from each edge to hide the cracks between patches of different levels.
	TILE_SEGMENTS = 32,
	TILE_GRID_VERTICES = (TILE_SEGMENTS + 1) * (TILE_SEGMENTS + 1),
	TILE_VERTICES = TILE_GRID_VERTICES + 4 * (TILE_SEGMENTS + 1),
	TILE_INDICES = TILE_SEGMENTS * TILE_SEGMENTS * 6 + 4 * TILE_SEGMENTS * 6,
	// A patch vertex: across and down the tile from 0 to 1, 1 for a skirt's lower edge, then the sine and the cosine
	// less 1 of its latitude from the tile's centre, and of its longitude.
	TILE_VERTEX_FLOATS = 7,
	// The most patches a frame draws, the tiles held as textures, and the tiles asked for at once.
	TILE_PATCHES_MAX = 224,
	TILE_SLOTS = 256,
	TILE_WANTED_MAX = 24,
	TILE_TABLE = 1024,
	// A tile drawn this recently is never dropped for another: the GPU may still be drawing with it.
	TILE_KEEP_FRAMES = 4,
	// The built-in map of the whole Earth is as sharp as this level.
	TILE_MAP_Z = 3,
};

// A tile: its level in the top 4 bits, then its row and its column in 14 bits each.
typedef uint32_t TileKey;
// No tile: a level past any there is.
#define TILE_NONE ((TileKey)0xFFFFFFFF)

static inline TileKey tile_key(uint32_t z, uint32_t row, uint32_t col)
{
	return z << 28 | row << 14 | col;
}

static inline uint32_t tile_z(TileKey key)
{
	return key >> 28;
}

static inline uint32_t tile_row(TileKey key)
{
	return key >> 14 & 0x3FFF;
}

static inline uint32_t tile_col(TileKey key)
{
	return key & 0x3FFF;
}

// The tile a level up that holds this one.
static inline TileKey tile_parent(TileKey key)
{
	return tile_key(tile_z(key) - 1, tile_row(key) / 2, tile_col(key) / 2);
}

// A tile's side, in radians of latitude and of longitude.
double tile_span(uint32_t z);
// The tile's middle, in radians.
void tile_center(TileKey key, double *lat, double *lon);

// A rectangle of a texture: a point s across and t down a tile, each 0 to 1, is at (x + s * w, y + t * h).
typedef struct {
	float x;
	float y;
	float w;
	float h;
} TileRect;

// Where a tile lies in the texture of a tile above it, or of itself.
TileRect tile_rect_in(TileKey key, TileKey ancestor);
// Where a tile lies in a map of the whole Earth, longitude 180 west at its left edge and the north pole at its top.
TileRect tile_rect_in_map(TileKey key);

// The patch mesh every tile of level z draws with, TILE_VERTICES vertices: the grid a row after another from the
// north-west corner, then the skirts of the north, south, west and east edges.
void tile_grid_vertices(uint32_t z, float vertices[][TILE_VERTEX_FLOATS]);
// Its triangles, the same for every level: TILE_INDICES indices, the grid's counter-clockwise seen from outside.
void tile_grid_indices(uint16_t *indices);

// What the vertex shader is given for one patch: the tile's middle from the camera, how far its skirts hang, and the
// sines and cosines of the middle's latitude and longitude. Worked out in doubles, so that close to the ground the
// shader adds small numbers to small ones.
typedef struct {
	float centre_from_eye[3];
	float skirt;
	// sin lat, cos lat, sin lon, cos lon.
	float centre_trig[4];
} TilePlace;

void tile_place(TileKey key, Vec3 eye, TilePlace *place);
// The same for a camera whose position is kept in doubles, as close to the ground it must be (camera.h).
void tile_place_exact(TileKey key, const double eye[3], TilePlace *place);
// A vertex's position from the camera, as src/shaders/tile.vert works it out from a TilePlace and the height the
// land has at the vertex, `lift`, in Earth radii: the tests hold the shader's arithmetic to the sphere through this.
Vec3 tile_vertex_from_eye(const TilePlace *place, const float vertex[TILE_VERTEX_FLOATS], float lift);

// A tile the view needs, and how far its nearest ground is from the camera, in Earth radii.
typedef struct {
	TileKey key;
	float distance;
} TileSeen;

// What is known of how high a tile's land stands, lowest and highest, in Earth radii; false if nothing is.
typedef bool (*TileHeights)(void *context, TileKey key, float *low, float *high);
// The tiles that cover what the camera sees of the globe in a frame screen_height pixels high, each ground point in
// exactly one, each fine enough that one of its pixels covers about one of the screen's, or as fine as tiles come.
// `highest` is as high as the land may stand anywhere, in Earth radii, 0 for a plain sphere: a tile is kept if
// any of it might show at any height up to that, and then dropped if `heights`, where it isn't NULL, knows how
// high the tile's own land stands and none of it shows at that; `spared`, if not NULL, is given how many were.
// Returns how many are kept, at most `max`.
uint32_t tiles_select(const Camera *camera, float screen_height, float highest, TileHeights heights, void *context,
	TileSeen *seen, uint32_t max, uint32_t *spared);

// A tile held as a texture.
typedef struct {
	TileKey key;
	// The frame it was last drawn in, and the second it arrived, for fading it in.
	uint32_t used_frame;
	float ready_seconds;
} TileSlot;

// The tiles held: slot i's texture is the app's i-th tile texture. Only the drawing thread touches it.
typedef struct {
	TileSlot slots[TILE_SLOTS];
	// Open addressing by a tile's key: a slot's number, or -1.
	int16_t table[TILE_TABLE];
	uint32_t held;
} TileCache;

void tile_cache_init(TileCache *cache);
// The slot holding a tile, or -1.
int32_t tile_cache_find(const TileCache *cache, TileKey key);
// A slot for a tile that has just arrived: an empty one, else the one drawn longest ago, whose tile is dropped. -1 if
// the tile is already held, or every slot was drawn within the last TILE_KEEP_FRAMES frames.
int32_t tile_cache_take(TileCache *cache, TileKey key, uint32_t frame, float seconds);

// What a patch of ground shows: the tile whose shape it has, the slot of the texture on it, the nearest held tile at
// or above it, or -1 for the built-in map; and, while that texture fades in, the slot or -1 of what shows beneath it.
typedef struct {
	TileKey key;
	int32_t own;
	int32_t under;
	// How much of `own` shows over `under`, 0 to 1.
	float fade;
} TilePatch;

// Seconds a tile takes to fade in over what was there.
#define TILE_FADE_SECONDS 0.4f

// For the tiles a view needs: what each patch shows this frame, marking those tiles as drawn, and the tiles to fetch,
// the patch that shows the most blurred first and the nearest first among equals. `patches` holds `count`; `wanted`
// holds TILE_WANTED_MAX. With `plain`, every patch shows the built-in map and nothing is wanted.
void tiles_plan(TileCache *cache, const TileSeen *seen, uint32_t count, uint32_t frame, float seconds, bool plain,
	TilePatch *patches, TileKey *wanted, uint32_t *wanted_count);

// The tile's address at EOX, and its file in the cache beside the .xex and that file's folder; each fits
// TILE_NAME_MAX bytes. A folder holds the tiles of a square of TILE_FOLDER_SIDE rows and columns, 4,096 files at
// most, and a level's folders are as few: FATX folders are slow, and limited, long before a level's millions.
enum { TILE_NAME_MAX = 128, TILE_FOLDER_SIDE = 64 };
void tile_url(TileKey key, char url[TILE_NAME_MAX]);
void tile_cache_folder(TileKey key, char path[TILE_NAME_MAX]);
void tile_cache_path(TileKey key, char path[TILE_NAME_MAX]);

#endif
