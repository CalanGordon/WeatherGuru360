#include "terrain.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const double PI = 3.14159265358979323846;
// Where the Web Mercator grid ends, north and south: atan(sinh(pi)), 85.05 degrees.
static const double LAT_MAX = 1.4844222297453324;
// Toward the poles a degree of longitude is short: a slope to the east is taken over no less than this part of
// one at the equator.
static const double EAST_LEAST = 0.02;

// A place's part of the way across the grid from 180 west, and down it from its north edge, each 0 to 1.
static double across(double lon)
{
	const double x = (lon + PI) / (2.0 * PI);
	return x - floor(x);
}

static double down(double lat)
{
	const double held = lat > LAT_MAX ? LAT_MAX : lat < -LAT_MAX ? -LAT_MAX : lat;
	const double y = 0.5 - log(tan(PI / 4.0 + held / 2.0)) / (2.0 * PI);
	return y < 0.0 ? 0.0 : y > 1.0 ? 1.0 : y;
}

// The column, or the row, of a zoom's tiles that a part of the way across, or down, is in.
static uint32_t tile_of(double part, uint32_t zoom)
{
	const uint32_t tiles = 1u << zoom;
	const double at = part * (double)tiles;
	return at <= 0.0 ? 0 : at >= (double)tiles ? tiles - 1 : (uint32_t)at;
}

static uint32_t table_start(TerrainKey key)
{
	return (key * 2654435761u) >> 23;
}

_Static_assert(TERRAIN_TABLE == 1 << 9, "table_start keeps a hash's top 9 bits");

static void table_put(Terrain *terrain, TerrainKey key, int32_t slot)
{
	uint32_t at = table_start(key);
	while (terrain->table[at] >= 0)
		at = (at + 1) % TERRAIN_TABLE;
	terrain->table[at] = (int16_t)slot;
}

static int32_t find(const Terrain *terrain, TerrainKey key)
{
	for (uint32_t at = table_start(key); terrain->table[at] >= 0; at = (at + 1) % TERRAIN_TABLE)
		if (terrain->tiles[terrain->table[at]].key == key)
			return terrain->table[at];
	return -1;
}

void terrain_init(Terrain *terrain)
{
	memset(terrain, 0, sizeof *terrain);
	for (uint32_t i = 0; i < TERRAIN_HELD; i++)
		terrain->tiles[i].key = TERRAIN_NONE;
	for (uint32_t i = 0; i < TERRAIN_TABLE; i++)
		terrain->table[i] = -1;
}

void terrain_free(Terrain *terrain)
{
	for (uint32_t i = 0; i < TERRAIN_HELD; i++)
		free(terrain->tiles[i].heights);
	terrain_init(terrain);
}

int16_t *terrain_decode(const uint32_t *argb, uint32_t width, uint32_t height)
{
	if (width != TERRAIN_PIXELS || height != TERRAIN_PIXELS)
		return NULL;
	int16_t *const heights = malloc((size_t)TERRAIN_PIXELS * TERRAIN_PIXELS * sizeof heights[0]);
	if (!heights)
		return NULL;
	for (uint32_t i = 0; i < TERRAIN_PIXELS * TERRAIN_PIXELS; i++) {
		const uint32_t pixel = argb[i];
		// In 256ths of a metre above 32,768 m under the sea, then in half metres: TERRAIN_HEIGHT_STEPS to a metre.
		const int32_t fine = (int32_t)(pixel & 0xFFFFFF) - 32768 * 256;
		const int32_t steps = (fine + 64) / 128;
		heights[i] = (int16_t)(fine <= 0 ? 0 : steps > INT16_MAX ? INT16_MAX : steps);
	}
	return heights;
}

bool terrain_holds(const Terrain *terrain, TerrainKey key)
{
	return find(terrain, key) >= 0;
}

bool terrain_put(Terrain *terrain, TerrainKey key, int16_t *heights)
{
	int32_t slot = -1;
	if (find(terrain, key) < 0) {
		for (uint32_t i = 0; i < TERRAIN_HELD; i++) {
			const TerrainTile *const tile = &terrain->tiles[i];
			if (tile->key == TERRAIN_NONE) {
				slot = (int32_t)i;
				break;
			}
			// The whole Earth's tile is what a place has when it has nothing finer.
			if (terrain_zoom(tile->key) == 0)
				continue;
			if (slot < 0 || tile->used < terrain->tiles[slot].used)
				slot = (int32_t)i;
		}
	}
	if (slot < 0) {
		free(heights);
		return false;
	}
	TerrainTile *const tile = &terrain->tiles[slot];
	if (tile->key != TERRAIN_NONE) {
		// The table has no way to forget one tile, so it is made again without it.
		free(tile->heights);
		tile->key = TERRAIN_NONE;
		tile->heights = NULL;
		terrain->held--;
		for (uint32_t i = 0; i < TERRAIN_TABLE; i++)
			terrain->table[i] = -1;
		for (uint32_t i = 0; i < TERRAIN_HELD; i++)
			if (terrain->tiles[i].key != TERRAIN_NONE)
				table_put(terrain, terrain->tiles[i].key, (int32_t)i);
	}
	int16_t highest = 0;
	for (uint32_t i = 0; i < TERRAIN_PIXELS * TERRAIN_PIXELS; i++)
		highest = heights[i] > highest ? heights[i] : highest;
	*tile = (TerrainTile){ .key = key, .used = ++terrain->stamp, .heights = heights, .highest = highest };
	terrain->held++;
	table_put(terrain, key, slot);
	terrain->generation++;
	return true;
}

void terrain_touch(Terrain *terrain, const TerrainKey *keys, uint32_t count)
{
	for (uint32_t i = 0; i < count; i++) {
		const int32_t slot = find(terrain, keys[i]);
		if (slot >= 0)
			terrain->tiles[slot].used = ++terrain->stamp;
	}
}

TerrainKey terrain_tile_at(double lat, double lon, uint32_t zoom)
{
	return terrain_key(zoom, tile_of(across(lon), zoom), tile_of(down(lat), zoom));
}

// The number of the tile held that is the nearest at or above the tile x, y of a zoom, or -1 with none held.
static int32_t held_above(const Terrain *terrain, uint32_t zoom, uint32_t x, uint32_t y)
{
	for (uint32_t up = 0; up <= zoom; up++) {
		const int32_t slot = find(terrain, terrain_key(zoom - up, x >> up, y >> up));
		if (slot >= 0)
			return slot;
	}
	return -1;
}

// Heights taken one after another from tiles of one zoom: the tile the last came from is likely the next one's.
typedef struct {
	Terrain *terrain;
	uint32_t zoom;
	// The tile of `zoom` last asked for, and the tile held that was found for it.
	TerrainKey asked;
	const TerrainTile *tile;
	// The coarsest zoom any height has come from.
	uint32_t coarsest;
} Sampler;

static Sampler sampler(Terrain *terrain, uint32_t zoom)
{
	const uint32_t held = zoom < TERRAIN_ZOOM_MAX ? zoom : TERRAIN_ZOOM_MAX;
	return (Sampler){ .terrain = terrain, .zoom = held, .asked = TERRAIN_NONE, .coarsest = held };
}

// The height, in metres, at a place x of the way across the grid and y of the way down it: between the four
// pixels about it in its tile, and at a tile's edge its last pixels'.
static float sample(Sampler *s, double x, double y)
{
	const uint32_t tx = tile_of(x, s->zoom);
	const uint32_t ty = tile_of(y, s->zoom);
	const TerrainKey key = terrain_key(s->zoom, tx, ty);
	if (key != s->asked) {
		s->asked = key;
		const int32_t slot = held_above(s->terrain, s->zoom, tx, ty);
		s->tile = slot >= 0 ? &s->terrain->tiles[slot] : NULL;
		if (slot >= 0)
			s->terrain->tiles[slot].used = ++s->terrain->stamp;
		const uint32_t found = slot >= 0 ? terrain_zoom(s->tile->key) : 0;
		s->coarsest = found < s->coarsest ? found : s->coarsest;
	}
	if (!s->tile)
		return 0.0f;
	const double tiles = (double)(1u << terrain_zoom(s->tile->key));
	const double most = TERRAIN_PIXELS - 1;
	double u = (x * tiles - (double)terrain_x(s->tile->key)) * TERRAIN_PIXELS - 0.5;
	double v = (y * tiles - (double)terrain_y(s->tile->key)) * TERRAIN_PIXELS - 0.5;
	u = u < 0.0 ? 0.0 : u > most ? most : u;
	v = v < 0.0 ? 0.0 : v > most ? most : v;
	const uint32_t column = (uint32_t)u;
	const uint32_t row = (uint32_t)v;
	const uint32_t next_column = column < TERRAIN_PIXELS - 1 ? column + 1 : column;
	const uint32_t next_row = row < TERRAIN_PIXELS - 1 ? row + 1 : row;
	const float part_across = (float)(u - (double)column);
	const float part_down = (float)(v - (double)row);
	const int16_t *const upper = s->tile->heights + (size_t)row * TERRAIN_PIXELS;
	const int16_t *const lower = s->tile->heights + (size_t)next_row * TERRAIN_PIXELS;
	const float top = (float)upper[column] + (float)(upper[next_column] - upper[column]) * part_across;
	const float bottom = (float)lower[column] + (float)(lower[next_column] - lower[column]) * part_across;
	return (top + (bottom - top) * part_down) / TERRAIN_HEIGHT_STEPS;
}

float terrain_height(Terrain *terrain, double lat, double lon, uint32_t zoom, uint32_t *found)
{
	Sampler s = sampler(terrain, zoom);
	const float height = sample(&s, across(lon), down(lat));
	if (found)
		*found = s.coarsest;
	return height;
}

// A 16-bit number of a relief, as a word holds it.
static uint32_t steps_of(float value, float steps, int32_t least)
{
	const float held = value * steps;
	const int32_t whole = !(held > (float)least) ? least : held > 32767.0f ? 32767 : (int32_t)lroundf(held);
	return (uint32_t)whole & 0xFFFFu;
}

// A patch's vertices are a whole number of its grid's cells from 180 west and from the north pole, and the same
// number gives the same place whichever patch of the level asks.
static double cell_of(TileKey patch)
{
	return tile_span(tile_z(patch)) / TILE_SEGMENTS;
}

void terrain_relief(Terrain *terrain, TileKey patch, uint32_t *words, TerrainPatch *made)
{
	// The grid, with a cell more all round it, for the slopes at its edges.
	enum { SIDE = TILE_SEGMENTS + 1, WIDE = SIDE + 2 };
	float heights[WIDE][WIDE];
	double xs[WIDE];
	double ys[WIDE];
	double lats[WIDE];
	const double cell = cell_of(patch);
	const int64_t first_column = (int64_t)tile_col(patch) * TILE_SEGMENTS - 1;
	const int64_t first_row = (int64_t)tile_row(patch) * TILE_SEGMENTS - 1;
	for (uint32_t k = 0; k < WIDE; k++) {
		lats[k] = PI / 2.0 - (double)(first_row + k) * cell;
		xs[k] = across(-PI + (double)(first_column + k) * cell);
		ys[k] = down(lats[k]);
	}
	Sampler s = sampler(terrain, terrain_zoom_for(patch));
	for (uint32_t j = 0; j < WIDE; j++)
		for (uint32_t i = 0; i < WIDE; i++)
			heights[j][i] = sample(&s, xs[i], ys[j]);

	const double cell_m = cell * TERRAIN_EARTH_RADIUS_M;
	float low = INFINITY;
	float high = -INFINITY;
	for (uint32_t j = 0; j < SIDE; j++) {
		const double narrow = fmax(cos(lats[j + 1]), EAST_LEAST);
		const float per_east = (float)(1.0 / (2.0 * cell_m * narrow));
		const float per_north = (float)(1.0 / (2.0 * cell_m));
		for (uint32_t i = 0; i < SIDE; i++) {
			const float height = heights[j + 1][i + 1];
			const float east = (heights[j + 1][i + 2] - heights[j + 1][i]) * per_east;
			const float north = (heights[j][i + 1] - heights[j + 2][i + 1]) * per_north;
			uint32_t *const vertex = words + (size_t)(j * SIDE + i) * TERRAIN_VERTEX_WORDS;
			vertex[0] = steps_of(height, TERRAIN_HEIGHT_STEPS, 0) | steps_of(east, TERRAIN_SLOPE_STEPS, -32767) << 16;
			vertex[1] = steps_of(north, TERRAIN_SLOPE_STEPS, -32767);
			low = fminf(low, height);
			high = fmaxf(high, height);
		}
	}
	// The skirts' vertices hang from the edges' and have what those have: north, south, west and east.
	uint32_t *const skirts = words + (size_t)TILE_GRID_VERTICES * TERRAIN_VERTEX_WORDS;
	for (uint32_t k = 0; k < SIDE; k++) {
		const uint32_t from[4] = { k, TILE_SEGMENTS * SIDE + k, k * SIDE, k * SIDE + TILE_SEGMENTS };
		for (uint32_t edge = 0; edge < 4; edge++)
			memcpy(skirts + (size_t)(edge * SIDE + k) * TERRAIN_VERTEX_WORDS,
				words + (size_t)from[edge] * TERRAIN_VERTEX_WORDS, TERRAIN_VERTEX_WORDS * sizeof words[0]);
	}
	*made = (TerrainPatch){
		.low = low / (float)TERRAIN_EARTH_RADIUS_M,
		.high = high / (float)TERRAIN_EARTH_RADIUS_M,
		.coarsest = s.coarsest,
	};
}

uint32_t terrain_ground(Terrain *terrain, int64_t first_row, int64_t first_column, uint32_t rows, uint32_t columns,
	float *heights)
{
	// As terrain_relief asks for a height and holds it, so the two agree to the last digit.
	const TileKey finest = tile_key(TILE_Z_MAX, 0, 0);
	const double cell = cell_of(finest);
	Sampler s = sampler(terrain, terrain_zoom_for(finest));
	for (uint32_t j = 0; j < rows; j++) {
		const double y = down(PI / 2.0 - (double)(first_row + j) * cell);
		for (uint32_t i = 0; i < columns; i++) {
			const float height = sample(&s, across(-PI + (double)(first_column + i) * cell), y);
			heights[j * columns + i] =
				(float)(int16_t)steps_of(height, TERRAIN_HEIGHT_STEPS, 0) / TERRAIN_HEIGHT_STEPS;
		}
	}
	return s.coarsest;
}

uint32_t terrain_ground_tiles(int64_t first_row, int64_t first_column, uint32_t rows, uint32_t columns,
	TerrainKey *keys, uint32_t max)
{
	const TileKey finest = tile_key(TILE_Z_MAX, 0, 0);
	const double cell = cell_of(finest);
	const uint32_t zoom = terrain_zoom_for(finest);
	const uint32_t tiles = 1u << zoom;
	const uint32_t west = tile_of(across(-PI + (double)first_column * cell), zoom);
	const uint32_t east = tile_of(across(-PI + (double)(first_column + columns - 1) * cell), zoom);
	const uint32_t north = tile_of(down(PI / 2.0 - (double)first_row * cell), zoom);
	const uint32_t south = tile_of(down(PI / 2.0 - (double)(first_row + rows - 1) * cell), zoom);
	uint32_t count = 0;
	for (uint32_t y = north; y <= south; y++) {
		// Eastward, and round past 180 where the cells are either side of it.
		for (uint32_t x = west;; x = (x + 1) % tiles) {
			if (count < max)
				keys[count++] = terrain_key(zoom, x, y);
			if (x == east)
				break;
		}
	}
	return count;
}

void terrain_relief_vertex(const uint32_t *words, float *lift, float *slope_east, float *slope_north)
{
	*lift = (float)(int16_t)(words[0] & 0xFFFF) / TERRAIN_HEIGHT_STEPS / (float)TERRAIN_EARTH_RADIUS_M;
	*slope_east = (float)(int16_t)(words[0] >> 16) / TERRAIN_SLOPE_STEPS;
	*slope_north = (float)(int16_t)(words[1] & 0xFFFF) / TERRAIN_SLOPE_STEPS;
}

// How much the ground's light makes of the land's slopes: as they are within RELIEF_NEAR of the camera, in Earth
// radii, 16 km, and past it more by this power of how many times further, as far ground is drawn with fewer
// vertices, which smooth its slopes away: from space a mountain range's are a few hundredths.
static const float RELIEF_SLOPE = 1.0f;
static const float RELIEF_NEAR = 0.0025f;
static const float RELIEF_POWER = 0.28f;

void terrain_lit(const float sun[3], bool plain, float constants[TERRAIN_LIT_CONSTANTS])
{
	const float lit[TERRAIN_LIT_CONSTANTS] = {
		sun[0], sun[1], sun[2], 1.0f / (TERRAIN_HEIGHT_STEPS * (float)TERRAIN_EARTH_RADIUS_M),
		plain ? 0.0f : RELIEF_SLOPE / TERRAIN_SLOPE_STEPS, 1.0f / RELIEF_NEAR, RELIEF_POWER, 0.0f,
	};
	memcpy(constants, lit, sizeof lit);
}

// The tiles of the patch's zoom that its grid, with the cell more all round it, takes heights from: columns x[0]
// to x[1], going east and round past 180 if x[1] is the lesser, and rows y[0] to y[1].
static uint32_t tiles_under(TileKey patch, uint32_t x[2], uint32_t y[2])
{
	const uint32_t zoom = terrain_zoom_for(patch);
	const double cell = cell_of(patch);
	const int64_t first_column = (int64_t)tile_col(patch) * TILE_SEGMENTS - 1;
	const int64_t first_row = (int64_t)tile_row(patch) * TILE_SEGMENTS - 1;
	const uint32_t last = TILE_SEGMENTS + 2;
	x[0] = tile_of(across(-PI + (double)first_column * cell), zoom);
	x[1] = tile_of(across(-PI + (double)(first_column + last) * cell), zoom);
	y[0] = tile_of(down(PI / 2.0 - (double)first_row * cell), zoom);
	y[1] = tile_of(down(PI / 2.0 - (double)(first_row + last) * cell), zoom);
	return zoom;
}

uint32_t terrain_coarsest(const Terrain *terrain, TileKey patch)
{
	uint32_t x[2];
	uint32_t y[2];
	const uint32_t zoom = tiles_under(patch, x, y);
	const uint32_t tiles = 1u << zoom;
	uint32_t coarsest = zoom;
	for (uint32_t row = y[0]; row <= y[1]; row++) {
		for (uint32_t column = x[0];; column = (column + 1) % tiles) {
			const int32_t slot = held_above(terrain, zoom, column, row);
			const uint32_t found = slot >= 0 ? terrain_zoom(terrain->tiles[slot].key) : 0;
			coarsest = found < coarsest ? found : coarsest;
			if (column == x[1])
				break;
		}
	}
	return coarsest;
}

uint32_t terrain_wanted(const TileKey *patches, uint32_t count, TerrainKey *keys, uint32_t max)
{
	uint32_t wanted = 0;
	for (uint32_t zoom = 0; zoom <= TERRAIN_ZOOM_MAX; zoom++) {
		for (uint32_t i = 0; i < count; i++) {
			if (terrain_zoom_for(patches[i]) != zoom)
				continue;
			uint32_t x[2];
			uint32_t y[2];
			(void)tiles_under(patches[i], x, y);
			const uint32_t tiles = 1u << zoom;
			for (uint32_t row = y[0]; row <= y[1]; row++) {
				for (uint32_t column = x[0];; column = (column + 1) % tiles) {
					const TerrainKey key = terrain_key(zoom, column, row);
					bool listed = false;
					for (uint32_t k = 0; k < wanted && !listed; k++)
						listed = keys[k] == key;
					if (!listed && wanted < max)
						keys[wanted++] = key;
					if (column == x[1])
						break;
				}
			}
		}
	}
	return wanted;
}

void terrain_url(TerrainKey key, char url[TERRAIN_NAME_MAX])
{
	(void)snprintf(url, TERRAIN_NAME_MAX, "https://s3.amazonaws.com/elevation-tiles-prod/terrarium/%u/%u/%u.png",
		(unsigned)terrain_zoom(key), (unsigned)terrain_x(key), (unsigned)terrain_y(key));
}

void terrain_cache_folder(TerrainKey key, char path[TERRAIN_NAME_MAX])
{
	(void)snprintf(path, TERRAIN_NAME_MAX, "game:/cache/dem/%u/%u/%u", (unsigned)terrain_zoom(key),
		(unsigned)(terrain_y(key) / TERRAIN_FOLDER_SIDE), (unsigned)(terrain_x(key) / TERRAIN_FOLDER_SIDE));
}

void terrain_cache_path(TerrainKey key, char path[TERRAIN_NAME_MAX])
{
	(void)snprintf(path, TERRAIN_NAME_MAX, "game:/cache/dem/%u/%u/%u/%u_%u.png", (unsigned)terrain_zoom(key),
		(unsigned)(terrain_y(key) / TERRAIN_FOLDER_SIDE), (unsigned)(terrain_x(key) / TERRAIN_FOLDER_SIDE),
		(unsigned)(terrain_y(key) % TERRAIN_FOLDER_SIDE), (unsigned)(terrain_x(key) % TERRAIN_FOLDER_SIDE));
}

static uint32_t relief_start(TileKey key)
{
	return (key * 2654435761u) >> 22;
}

_Static_assert(RELIEF_TABLE == 1 << 10, "relief_start keeps a hash's top 10 bits");

void relief_cache_init(ReliefCache *cache)
{
	memset(cache, 0, sizeof *cache);
	for (uint32_t i = 0; i < RELIEF_SLOTS; i++)
		cache->slots[i].key = TILE_NONE;
	for (uint32_t i = 0; i < RELIEF_TABLE; i++)
		cache->table[i] = -1;
}

int32_t relief_cache_find(const ReliefCache *cache, TileKey key)
{
	for (uint32_t at = relief_start(key); cache->table[at] >= 0; at = (at + 1) % RELIEF_TABLE)
		if (cache->slots[cache->table[at]].key == key)
			return cache->table[at];
	return -1;
}

int32_t relief_cache_take(ReliefCache *cache, TileKey key, uint32_t frame)
{
	const int32_t had = relief_cache_find(cache, key);
	int32_t slot = -1;
	for (uint32_t i = 0; i < RELIEF_SLOTS; i++) {
		const ReliefSlot *const held = &cache->slots[i];
		// A slot never taken is as free in the first frames as later.
		const bool resting =
			(held->key == TILE_NONE && held->used_frame == 0) || held->used_frame + RELIEF_KEEP_FRAMES <= frame;
		if ((int32_t)i == had || !resting)
			continue;
		if (held->key == TILE_NONE) {
			slot = (int32_t)i;
			break;
		}
		if (slot < 0 || held->used_frame < cache->slots[slot].used_frame)
			slot = (int32_t)i;
	}
	if (slot < 0)
		return -1;
	if (had >= 0)
		cache->slots[had].key = TILE_NONE;
	cache->slots[slot] = (ReliefSlot){ .key = key, .used_frame = frame };
	for (uint32_t i = 0; i < RELIEF_TABLE; i++)
		cache->table[i] = -1;
	for (uint32_t i = 0; i < RELIEF_SLOTS; i++) {
		if (cache->slots[i].key == TILE_NONE)
			continue;
		uint32_t at = relief_start(cache->slots[i].key);
		while (cache->table[at] >= 0)
			at = (at + 1) % RELIEF_TABLE;
		cache->table[at] = (int16_t)i;
	}
	return slot;
}
