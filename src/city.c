#include "city.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static const double PI = 3.14159265358979323846;

enum {
	// Tiles across the grid, and down it.
	GRID = 1 << CITY_ZOOM,
	// Protobuf's kinds of field, as the low three bits of a field's key name them: a varint, 8 bytes, a length and
	// that many bytes, 4 bytes.
	WIRE_VARINT = 0,
	WIRE_FIXED64 = 1,
	WIRE_BYTES = 2,
	WIRE_FIXED32 = 5,
	// A vector tile's fields by number: a tile's layers; a layer's name, features, keys, values and extent; a
	// feature's tags, type and geometry; a value as each of the kinds of number it may be.
	TILE_LAYER = 3,
	LAYER_NAME = 1,
	LAYER_FEATURE = 2,
	LAYER_KEY = 3,
	LAYER_VALUE = 4,
	LAYER_EXTENT = 5,
	FEATURE_TAGS = 2,
	FEATURE_TYPE = 3,
	FEATURE_GEOMETRY = 4,
	VALUE_STRING = 1,
	VALUE_FLOAT = 2,
	VALUE_DOUBLE = 3,
	VALUE_INT = 4,
	VALUE_UINT = 5,
	VALUE_SINT = 6,
	VALUE_BOOL = 7,
	TYPE_POLYGON = 3,
	// A geometry's commands, in a word's low three bits, under how many times each is to be done.
	COMMAND_MOVE = 1,
	COMMAND_LINE = 2,
	COMMAND_CLOSE = 7,
	// A tile is this many of its own units across unless its layer says otherwise, and never taken as more than
	// the most.
	EXTENT_USUAL = 4096,
	EXTENT_MOST = 1 << 20,
	// An outline of more corners than this gets its roof as a fan from one corner, right or not: cutting it
	// rightly takes time that grows faster than its corners do, and an outline of so many is rare.
	ROOF_CORNERS_MAX = 1024,
	// How many of a roof's corners, the nearest first, are tried as the end of a hole's bridge.
	BRIDGE_TRIES = 16,
};

// A key no layer has.
static const uint32_t NO_KEY = UINT32_MAX;
// An outline's corners closer together than this are one, and an outline smaller than this is no building.
static const float NEAREST_M = 0.2f;
static const float SMALLEST_M2 = 4.0f;
// The tiles give a building whose height nobody mapped 5 m, far more often than a building is 5 m high: one of
// that height is given a height by its size instead. No roof is put lower or higher than these.
static const double UNKNOWN_M = 5.0;
static const double LOWEST_ROOF_M = 2.0;
static const double TALLEST_M = 600.0;
// Twice the area of a corner so nearly straight that it is cut off as it is, and of what lies so nearly on a
// triangle's edge that it isn't inside it, in square metres.
static const double STRAIGHT_M2 = 1e-3;
static const double INSIDE_M2 = 1e-4;

static const char NOT_A_TILE[] = "its bytes aren't a vector tile's, or are cut short";
static const char GARBLED[] = "its layer of buildings is garbled or cut short";
static const char NO_MEMORY[] = "no memory for its buildings";

void city_tile_middle(uint32_t x, uint32_t y, double *lat, double *lon, double *width_m)
{
	const double across = ((double)x + 0.5) / GRID;
	const double down = ((double)y + 0.5) / GRID;
	*lon = across * 2.0 * PI - PI;
	*lat = atan(sinh(PI * (1.0 - 2.0 * down)));
	*width_m = 2.0 * PI * CITY_EARTH_RADIUS_M * cos(*lat) / GRID;
}

// The column or row a place is in, counted from the grid's edge in tiles and parts of a tile.
static uint32_t grid_cell(double along)
{
	if (!(along >= 0.0))
		return 0;
	return along >= (double)GRID ? (uint32_t)GRID - 1 : (uint32_t)along;
}

void city_tile_at(double lat, double lon, uint32_t *x, uint32_t *y)
{
	*x = grid_cell((lon + PI) / (2.0 * PI) * GRID);
	*y = grid_cell((1.0 - asinh(tan(lat)) / PI) / 2.0 * GRID);
}

// Bytes still to be read: a message, or a part of one.
typedef struct {
	const uint8_t *at;
	const uint8_t *end;
} Bytes;

// A protobuf varint: seven bits to a byte, the low ones first, the top bit set on every byte but the last. False
// if the bytes end inside it, or it runs past the ten bytes 64 bits take.
static bool read_varint(Bytes *bytes, uint64_t *value)
{
	uint64_t sum = 0;
	for (uint32_t shift = 0; shift < 64; shift += 7) {
		if (bytes->at == bytes->end)
			return false;
		const uint8_t byte = *bytes->at++;
		sum |= (uint64_t)(byte & 0x7F) << shift;
		if (!(byte & 0x80)) {
			*value = sum;
			return true;
		}
	}
	return false;
}

// A field of a message: its number and kind, a varint's value, and the bytes of any other kind.
typedef struct {
	uint32_t number;
	uint32_t wire;
	uint64_t value;
	Bytes body;
} Field;

// Reads a message's next field. False if it is cut short, of a kind protobuf hasn't, or numbered 0, as none is.
static bool read_field(Bytes *message, Field *field)
{
	*field = (Field){ .body = { message->at, message->at } };
	uint64_t key = 0;
	if (!read_varint(message, &key))
		return false;
	field->number = (uint32_t)(key >> 3);
	field->wire = (uint32_t)(key & 7);
	if (field->number == 0)
		return false;
	uint64_t size = 0;
	switch (field->wire) {
	case WIRE_VARINT:
		return read_varint(message, &field->value);
	case WIRE_FIXED64:
		size = 8;
		break;
	case WIRE_FIXED32:
		size = 4;
		break;
	case WIRE_BYTES:
		if (!read_varint(message, &size))
			return false;
		break;
	default:
		return false;
	}
	if (size > (uint64_t)(message->end - message->at))
		return false;
	field->body.at = message->at;
	field->body.end = message->at + (size_t)size;
	message->at = field->body.end;
	return true;
}

static bool same_text(Bytes text, const char *wanted)
{
	const size_t size = strlen(wanted);
	return (size_t)(text.end - text.at) == size && memcmp(text.at, wanted, size) == 0;
}

// A whole number from bytes with its low byte first, as protobuf stores its fixed ones whatever the machine.
static uint64_t low_byte_first(const uint8_t *bytes, uint32_t count)
{
	uint64_t value = 0;
	for (uint32_t i = 0; i < count; i++)
		value |= (uint64_t)bytes[i] << (8 * i);
	return value;
}

// A signed number from protobuf's zigzag: 0, -1, 1, -2 and so on, counted up from 0.
static int64_t unzigzag(uint64_t n)
{
	return (int64_t)(n >> 1) ^ -(int64_t)(n & 1);
}

// What reading a layer's features needs: whether it is the buildings' layer or that of woods and parks, how many
// units across a tile is in it, which of its keys are the three a building is made from and the two that say
// what grows in a place, and how many values it holds.
typedef struct {
	bool building;
	bool landcover;
	uint32_t extent;
	uint32_t key_height;
	uint32_t key_min_height;
	uint32_t key_hide;
	uint32_t key_class;
	uint32_t key_subclass;
	uint32_t value_count;
} LayerFacts;

// False for a layer cut short. A layer's fields come in no promised order, so it is read through for these first.
static bool layer_facts(Bytes layer, LayerFacts *facts)
{
	*facts = (LayerFacts){
		.extent = EXTENT_USUAL,
		.key_height = NO_KEY,
		.key_min_height = NO_KEY,
		.key_hide = NO_KEY,
		.key_class = NO_KEY,
		.key_subclass = NO_KEY,
	};
	uint32_t key = 0;
	while (layer.at != layer.end) {
		Field field;
		if (!read_field(&layer, &field))
			return false;
		if (field.number == LAYER_NAME && field.wire == WIRE_BYTES) {
			facts->building = same_text(field.body, "building");
			facts->landcover = same_text(field.body, "landcover");
		} else if (field.number == LAYER_KEY && field.wire == WIRE_BYTES) {
			if (same_text(field.body, "render_height"))
				facts->key_height = key;
			else if (same_text(field.body, "render_min_height"))
				facts->key_min_height = key;
			else if (same_text(field.body, "hide_3d"))
				facts->key_hide = key;
			else if (same_text(field.body, "class"))
				facts->key_class = key;
			else if (same_text(field.body, "subclass"))
				facts->key_subclass = key;
			key++;
		} else if (field.number == LAYER_VALUE && field.wire == WIRE_BYTES) {
			facts->value_count++;
		} else if (field.number == LAYER_EXTENT && field.wire == WIRE_VARINT) {
			if (field.value >= 1 && field.value <= EXTENT_MOST)
				facts->extent = (uint32_t)field.value;
		}
	}
	return true;
}

// Reads a layer's values, in their order, as numbers: true as 1 and false as 0, and a string, or a value of no
// kind, as not a number. False for a layer cut short, or holding more values than `count`.
static bool read_values(Bytes layer, double *values, uint32_t count)
{
	uint32_t index = 0;
	while (layer.at != layer.end) {
		Field field;
		if (!read_field(&layer, &field))
			return false;
		if (field.number != LAYER_VALUE || field.wire != WIRE_BYTES)
			continue;
		if (index == count)
			return false;
		double value = NAN;
		Bytes body = field.body;
		while (body.at != body.end) {
			Field part;
			if (!read_field(&body, &part))
				return false;
			if (part.number == VALUE_FLOAT && part.wire == WIRE_FIXED32) {
				const uint32_t bits = (uint32_t)low_byte_first(part.body.at, 4);
				float single = 0.0f;
				memcpy(&single, &bits, sizeof single);
				value = (double)single;
			} else if (part.number == VALUE_DOUBLE && part.wire == WIRE_FIXED64) {
				const uint64_t bits = low_byte_first(part.body.at, 8);
				memcpy(&value, &bits, sizeof value);
			} else if (part.wire == WIRE_VARINT) {
				if (part.number == VALUE_INT)
					value = (double)(int64_t)part.value;
				else if (part.number == VALUE_UINT)
					value = (double)part.value;
				else if (part.number == VALUE_SINT)
					value = (double)unzigzag(part.value);
				else if (part.number == VALUE_BOOL)
					value = part.value ? 1.0 : 0.0;
			}
		}
		values[index++] = value;
	}
	return true;
}

// A corner of an outline, in metres east and north of the tile's middle.
typedef struct {
	float east;
	float north;
} Point;

// An outline, or a hole in one: its corners among all those gathered, in the order the tile has them.
typedef struct {
	uint32_t first;
	uint32_t count;
} Ring;

typedef struct {
	// Its outline, then the holes in it, among all the rings gathered.
	uint32_t first_ring;
	uint32_t rings;
	float base_m;
	float top_m;
	uint32_t tint;
	// The land's height its roof and its windows are measured from, and its lowest wall's foot, metres above the
	// land at the tile's middle: stand() says both.
	float ground;
	float low;
	// How many corners its roof's ring has with every hole cut out of it: the outline's, each hole's, and two more a
	// hole for the bridge to it.
	uint32_t corners;
	// The box its rings lie in, metres east and north of the tile's middle; then its place among the tile's
	// buildings, and where it goes in the mesh's order, which arrange() says.
	float west;
	float south;
	float east;
	float north;
	uint32_t number;
	uint32_t band;
	float along;
	// What its walls and its roof take of a mesh.
	uint32_t vertices;
	uint32_t indices;
	// Its footprint times how high its roof is: the largest are kept when a tile holds more than a mesh has room
	// for.
	float size;
	bool kept;
} Building;

// An edge of an outline, in the cells trees are planted by: across from the tile's west edge, and down from its
// north edge.
typedef struct {
	float x0;
	float y0;
	float x1;
	float y1;
} Edge;

// A tree: where it stands, metres east and north of the tile's middle; how high it is and how wide its crown;
// the land's height under it, metres above the land at the tile's middle; and what makes it unlike the next one.
typedef struct {
	float east;
	float north;
	float height;
	float radius;
	float ground;
	uint32_t tint;
	// How far round its crown's corners are turned, in 256ths of the way from one to the next.
	uint32_t turned;
	// Where it comes among the tile's trees when there is room for some only: the lowest are kept.
	float chance;
	bool conifer;
	bool kept;
	// Where it goes in the mesh's order, as a building's.
	uint32_t number;
	uint32_t band;
	float along;
} Tree;

// A tile's buildings as they are read, before any is made into a mesh. The arrays are from malloc, and grow.
typedef struct {
	Point *points;
	uint32_t point_count;
	uint32_t point_room;
	Ring *rings;
	uint32_t ring_count;
	uint32_t ring_room;
	Building *buildings;
	uint32_t building_count;
	uint32_t building_room;
	// The most corners any building's roof has in its ring.
	uint32_t most_corners;
	// The metres to one of the tile's units, and the units from the tile's edge to its middle.
	double unit_m;
	double half;
	uint32_t tile_x;
	uint32_t tile_y;
	// The land under the tile, or NULL for level land; the tile's middle, radians, and the radians north and east
	// a metre is there; and the land's height at the middle, metres.
	const CityGround *ground;
	double lat;
	double lon;
	double per_north;
	double per_east;
	float ground_m;
	// The trees. What grows in each cell of a square grid over the tile, `side` cells a side, the first row along
	// the north edge, from calloc; the edges of the outline being filled in and where they cross a row of cells,
	// from malloc, which grow; the trees planted, from malloc; and the tile's width, metres.
	uint8_t *cells;
	uint32_t side;
	Edge *edges;
	uint32_t edge_count;
	uint32_t edge_room;
	float *crossings;
	uint32_t crossing_room;
	Tree *trees;
	uint32_t tree_count;
	double width_m;
	bool no_memory;
} Gathered;

// What grows where the tile's layer `landcover` outlines a place, the thicker the later: nothing to plant, scrub,
// an orchard, a park's scattered trees, a wood.
enum { GROWS_NOTHING, GROWS_SCRUB, GROWS_ORCHARD, GROWS_PARK, GROWS_WOOD, GROWS_KINDS };

// What grows where a value of that layer's, a word, is a place's class or its subclass, as OpenMapTiles names
// them.
static uint8_t grows_where(Bytes word)
{
	static const struct {
		const char *word;
		uint8_t grows;
	} known[] = {
		{ "wood", GROWS_WOOD }, { "forest", GROWS_WOOD }, { "swamp", GROWS_WOOD }, { "mangrove", GROWS_WOOD },
		{ "park", GROWS_PARK }, { "garden", GROWS_PARK }, { "village_green", GROWS_PARK },
		{ "golf_course", GROWS_PARK }, { "orchard", GROWS_ORCHARD }, { "plant_nursery", GROWS_ORCHARD },
		{ "scrub", GROWS_SCRUB }, { "heath", GROWS_SCRUB },
	};
	for (uint32_t i = 0; i < sizeof known / sizeof known[0]; i++)
		if (same_text(word, known[i].word))
			return known[i].grows;
	return GROWS_NOTHING;
}

// Reads a layer's values, in their order, as what grows where each is the class: nothing for a value that is no
// word, or none of those words. False for a layer cut short, or holding more values than `count`.
static bool read_grows(Bytes layer, uint8_t *grows, uint32_t count)
{
	uint32_t index = 0;
	while (layer.at != layer.end) {
		Field field;
		if (!read_field(&layer, &field))
			return false;
		if (field.number != LAYER_VALUE || field.wire != WIRE_BYTES)
			continue;
		if (index == count)
			return false;
		uint8_t found = GROWS_NOTHING;
		Bytes body = field.body;
		while (body.at != body.end) {
			Field part;
			if (!read_field(&body, &part))
				return false;
			if (part.number == VALUE_STRING && part.wire == WIRE_BYTES)
				found = grows_where(part.body);
		}
		grows[index++] = found;
	}
	return true;
}

// A feature's heights, which all its buildings share: where their walls start and end, if the tile knows.
typedef struct {
	bool known;
	float base_m;
	float top_m;
} Heights;

// The array, with room for an element more than its `count`: it doubles when it is full. Without memory, the
// array as it was, and *no_memory set.
static void *with_room(void *array, uint32_t count, uint32_t *room, size_t element_bytes, bool *no_memory)
{
	if (count < *room)
		return array;
	const uint32_t more = *room ? *room * 2 : 256;
	void *const grown = realloc(array, (size_t)more * element_bytes);
	if (!grown) {
		*no_memory = true;
		return array;
	}
	*room = more;
	return grown;
}

// A number that looks like chance from two others, and is the same each time.
static uint32_t scramble(uint32_t a, uint32_t b)
{
	uint32_t mixed = (a * 0x9E3779B1u) ^ ((b + 0x7F4A7C15u) * 0x85EBCA6Bu);
	mixed ^= mixed >> 15;
	mixed *= 0x2C1B3C6Du;
	mixed ^= mixed >> 12;
	mixed *= 0x297A2D39u;
	mixed ^= mixed >> 15;
	return mixed;
}

static float apart(Point a, Point b)
{
	return hypotf(a.east - b.east, a.north - b.north);
}

// Takes the ring whose corners lie from `start` to the end of those gathered: as a building's outline, as a hole
// in the building before it, or not at all if it is too small to be either. first_x and first_y are its first
// corner in the tile's units, which a building's tint and a guessed height are made from. False without memory.
static bool close_ring(
	Gathered *g, uint32_t start, int64_t first_x, int64_t first_y, const Heights *heights, bool *has_outline)
{
	Point *const points = g->points + start;
	const uint32_t count = g->point_count - start;
	// A corner on top of the one before it goes, and the last if it is on top of the first.
	uint32_t kept = 0;
	for (uint32_t i = 0; i < count; i++) {
		if (kept > 0 && apart(points[kept - 1], points[i]) < NEAREST_M)
			continue;
		points[kept++] = points[i];
	}
	while (kept > 1 && apart(points[kept - 1], points[0]) < NEAREST_M)
		kept--;
	// Until the ring is found worth keeping, its corners are no part of what is gathered.
	g->point_count = start;
	if (kept < 3)
		return true;
	double twice = 0.0;
	for (uint32_t i = 0; i < kept; i++) {
		const Point a = points[i];
		const Point b = points[(i + 1) % kept];
		twice += (double)a.east * (double)b.north - (double)b.east * (double)a.north;
	}
	const float area_m2 = (float)(fabs(twice) / 2.0);
	if (!(area_m2 >= SMALLEST_M2))
		return true;
	// As a tile winds them, a building's outline goes clockwise seen from above, and a hole in it the other way.
	// A hole is smaller than its outline, so the holes of an outline too small to keep are too small as well.
	const bool hole = twice > 0.0;
	if (hole && !*has_outline)
		return true;
	g->rings = with_room(g->rings, g->ring_count, &g->ring_room, sizeof *g->rings, &g->no_memory);
	if (g->no_memory)
		return false;
	if (!hole) {
		g->buildings =
			with_room(g->buildings, g->building_count, &g->building_room, sizeof *g->buildings, &g->no_memory);
		if (g->no_memory)
			return false;
		// The same for a building each time its tile is made, and not the same for the one beside it.
		const uint32_t chance =
			scramble((uint32_t)first_x + g->tile_x * 4099u, (uint32_t)first_y + g->tile_y * 8209u);
		Building building = {
			.first_ring = g->ring_count,
			.base_m = heights->base_m,
			.top_m = heights->top_m,
			.tint = chance % 127u,
			.corners = kept,
			.west = INFINITY,
			.south = INFINITY,
			.east = -INFINITY,
			.north = -INFINITY,
			.vertices = kept,
			.indices = 3 * (kept - 2),
		};
		if (!heights->known) {
			// A house's few metres for a small footprint, a hall's dozen for a large one, and up to a metre
			// more, so a street of them isn't level.
			building.base_m = 0.0f;
			building.top_m = fminf(fmaxf(3.0f + 0.25f * sqrtf(area_m2), 4.0f), 12.0f) +
				(float)((chance >> 8) & 0xFF) / 255.0f;
		}
		building.size = area_m2 * building.top_m;
		g->buildings[g->building_count++] = building;
		g->most_corners = kept > g->most_corners ? kept : g->most_corners;
		*has_outline = true;
	}
	// A wall for each side of the ring, four vertices and two triangles each; and for a hole, its corners among
	// the roof's vertices, and as many triangles more of roof as it has corners and two.
	Building *const building = &g->buildings[g->building_count - 1];
	building->rings++;
	building->vertices += 4 * kept;
	building->indices += 6 * kept;
	if (hole) {
		building->vertices += kept;
		building->indices += 3 * (kept + 2);
		building->corners += kept + 2;
		g->most_corners = building->corners > g->most_corners ? building->corners : g->most_corners;
	}
	for (uint32_t i = 0; i < kept; i++) {
		building->west = fminf(building->west, points[i].east);
		building->south = fminf(building->south, points[i].north);
		building->east = fmaxf(building->east, points[i].east);
		building->north = fmaxf(building->north, points[i].north);
	}
	g->rings[g->ring_count++] = (Ring){ .first = start, .count = kept };
	g->point_count = start + kept;
	return true;
}

// Reads a feature's geometry, a run of commands: move to a ring's first corner, draw lines to its others, close
// it. Each corner is given as its step from the one before, across and down the tile in the tile's units, and the
// steps carry on from ring to ring. False if the commands are cut short or make no sense, or without memory.
static bool gather_rings(Gathered *g, Bytes geometry, const Heights *heights)
{
	int64_t x = 0;
	int64_t y = 0;
	int64_t first_x = 0;
	int64_t first_y = 0;
	// Where the open ring's corners start among those gathered, and whether a ring is open.
	uint32_t start = g->point_count;
	bool open = false;
	bool has_outline = false;
	while (geometry.at != geometry.end) {
		uint64_t word = 0;
		if (!read_varint(&geometry, &word))
			return false;
		const uint32_t command = (uint32_t)(word & 7);
		const uint64_t times = word >> 3;
		if (command == COMMAND_CLOSE) {
			if (open && !close_ring(g, start, first_x, first_y, heights, &has_outline))
				return false;
			open = false;
			start = g->point_count;
			continue;
		}
		if (command != COMMAND_MOVE && command != COMMAND_LINE)
			return false;
		for (uint64_t i = 0; i < times; i++) {
			uint64_t across = 0;
			uint64_t down = 0;
			if (!read_varint(&geometry, &across) || !read_varint(&geometry, &down))
				return false;
			x += unzigzag((uint32_t)across);
			y += unzigzag((uint32_t)down);
			if (command == COMMAND_MOVE) {
				// A ring starts here, and one left open before it is dropped.
				g->point_count = start;
				open = true;
				first_x = x;
				first_y = y;
			} else if (!open) {
				return false;
			}
			g->points = with_room(g->points, g->point_count, &g->point_room, sizeof *g->points, &g->no_memory);
			if (g->no_memory)
				return false;
			// The tile counts down from its north edge; north of its middle is up.
			g->points[g->point_count++] = (Point){
				.east = (float)(((double)x - g->half) * g->unit_m),
				.north = (float)((g->half - (double)y) * g->unit_m),
			};
		}
	}
	// A ring left open at the end is dropped.
	g->point_count = start;
	return true;
}

// Gathers the buildings of the layer's features. False if the layer is cut short or garbled, or without memory.
static bool gather_layer(Gathered *g, Bytes layer, const LayerFacts *facts, const double *values)
{
	while (layer.at != layer.end) {
		Field field;
		if (!read_field(&layer, &field))
			return false;
		if (field.number != LAYER_FEATURE || field.wire != WIRE_BYTES)
			continue;
		Bytes feature = field.body;
		Bytes tags = { feature.at, feature.at };
		Bytes geometry = { feature.at, feature.at };
		uint64_t type = 0;
		while (feature.at != feature.end) {
			Field part;
			if (!read_field(&feature, &part))
				return false;
			if (part.number == FEATURE_TAGS && part.wire == WIRE_BYTES)
				tags = part.body;
			else if (part.number == FEATURE_TYPE && part.wire == WIRE_VARINT)
				type = part.value;
			else if (part.number == FEATURE_GEOMETRY && part.wire == WIRE_BYTES)
				geometry = part.body;
		}
		if (type != TYPE_POLYGON)
			continue;
		// The tags are pairs: which of the layer's keys, and which of its values.
		double height = NAN;
		double min_height = 0.0;
		double hide = 0.0;
		while (tags.at != tags.end) {
			uint64_t key = 0;
			uint64_t value = 0;
			if (!read_varint(&tags, &key) || !read_varint(&tags, &value))
				return false;
			if (value >= facts->value_count || isnan(values[value]))
				continue;
			if (key == facts->key_height)
				height = values[value];
			else if (key == facts->key_min_height)
				min_height = values[value];
			else if (key == facts->key_hide)
				hide = values[value];
		}
		// An outline marked so has its parts mapped each on its own, and they are in the tile too.
		if (hide != 0.0)
			continue;
		Heights heights = { .known = !isnan(height) && height != UNKNOWN_M && height > 0.0 };
		if (heights.known) {
			heights.top_m = (float)fmin(fmax(height, LOWEST_ROOF_M), TALLEST_M);
			heights.base_m = (float)fmax(min_height, 0.0);
			if (heights.base_m > heights.top_m - 1.0f)
				heights.base_m = fmaxf(heights.top_m - 3.0f, 0.0f);
		}
		if (!gather_rings(g, geometry, &heights))
			return false;
	}
	return true;
}

// A cell of the trees' grid is about this wide, metres, and a tile has no more of them a side than the most.
static const double TREE_CELL_M = 14.0;
enum { TREE_CELLS_LEAST = 4, TREE_CELLS_MOST = 192 };
// How far from its cell's middle a tree may stand, in cells: with less the grid shows.
static const float TREE_STRAY = 0.8f;

static bool add_edge(Gathered *g, float x0, float y0, float x1, float y1)
{
	g->edges = with_room(g->edges, g->edge_count, &g->edge_room, sizeof *g->edges, &g->no_memory);
	if (g->no_memory)
		return false;
	g->edges[g->edge_count++] = (Edge){ x0, y0, x1, y1 };
	return true;
}

// Reads a feature's geometry (gather_rings has how it is written) as the edges of its rings, in cells, in place
// of those gathered before. False if the commands are cut short or make no sense, or without memory.
static bool gather_edges(Gathered *g, Bytes geometry, double cells_per_unit)
{
	g->edge_count = 0;
	int64_t x = 0;
	int64_t y = 0;
	float first_x = 0.0f;
	float first_y = 0.0f;
	float last_x = 0.0f;
	float last_y = 0.0f;
	// Where the open ring's edges start among those gathered, and whether a ring is open.
	uint32_t start = 0;
	bool open = false;
	while (geometry.at != geometry.end) {
		uint64_t word = 0;
		if (!read_varint(&geometry, &word))
			return false;
		const uint32_t command = (uint32_t)(word & 7);
		const uint64_t times = word >> 3;
		if (command == COMMAND_CLOSE) {
			if (open && !add_edge(g, last_x, last_y, first_x, first_y))
				return false;
			open = false;
			start = g->edge_count;
			continue;
		}
		if (command != COMMAND_MOVE && command != COMMAND_LINE)
			return false;
		for (uint64_t i = 0; i < times; i++) {
			uint64_t across = 0;
			uint64_t down = 0;
			if (!read_varint(&geometry, &across) || !read_varint(&geometry, &down))
				return false;
			x += unzigzag((uint32_t)across);
			y += unzigzag((uint32_t)down);
			const float cell_x = (float)((double)x * cells_per_unit);
			const float cell_y = (float)((double)y * cells_per_unit);
			if (command == COMMAND_MOVE) {
				// A ring starts here, and one left open before it is dropped.
				g->edge_count = start;
				open = true;
				first_x = cell_x;
				first_y = cell_y;
			} else if (!open || !add_edge(g, last_x, last_y, cell_x, cell_y)) {
				return false;
			}
			last_x = cell_x;
			last_y = cell_y;
		}
	}
	// A ring left open at the end is dropped.
	if (open)
		g->edge_count = start;
	return true;
}

static int further_east(const void *a, const void *b)
{
	const float one = *(const float *)a;
	const float other = *(const float *)b;
	return one < other ? -1 : one > other ? 1 : 0;
}

// Fills in the outlines whose edges are gathered: every cell whose middle is inside one, and in no hole of it, is
// given what grows there, unless something thicker grows there already; or, with `bare`, is left with nothing.
// False without memory.
static bool fill_cells(Gathered *g, uint8_t grows, bool bare)
{
	if (g->edge_count == 0)
		return true;
	if (g->edge_count > g->crossing_room) {
		float *const more = realloc(g->crossings, (size_t)g->edge_count * sizeof *more);
		if (!more) {
			g->no_memory = true;
			return false;
		}
		g->crossings = more;
		g->crossing_room = g->edge_count;
	}
	const float side = (float)g->side;
	float top = INFINITY;
	float bottom = -INFINITY;
	for (uint32_t e = 0; e < g->edge_count; e++) {
		top = fminf(top, fminf(g->edges[e].y0, g->edges[e].y1));
		bottom = fmaxf(bottom, fmaxf(g->edges[e].y0, g->edges[e].y1));
	}
	// The rows whose middles the outlines reach.
	const int32_t first = (int32_t)ceilf(fminf(fmaxf(top, 0.0f), side) - 0.5f);
	const int32_t last = (int32_t)ceilf(fminf(fmaxf(bottom, 0.0f), side) - 0.5f) - 1;
	for (int32_t row = first; row <= last; row++) {
		const float y = (float)row + 0.5f;
		uint32_t count = 0;
		for (uint32_t e = 0; e < g->edge_count; e++) {
			const Edge *const edge = &g->edges[e];
			if ((edge->y0 <= y) == (edge->y1 <= y))
				continue;
			g->crossings[count++] = edge->x0 + (y - edge->y0) / (edge->y1 - edge->y0) * (edge->x1 - edge->x0);
		}
		qsort(g->crossings, count, sizeof *g->crossings, further_east);
		// Inside is from each crossing to the next, a pair at a time.
		for (uint32_t k = 0; k + 1 < count; k += 2) {
			const float from = fminf(fmaxf(g->crossings[k], 0.0f), side);
			const float to = fminf(fmaxf(g->crossings[k + 1], 0.0f), side);
			for (int32_t column = (int32_t)ceilf(from - 0.5f); (float)column + 0.5f < to; column++) {
				uint8_t *const cell = &g->cells[(size_t)row * g->side + (size_t)column];
				if (bare)
					*cell = GROWS_NOTHING;
				else if (grows > *cell)
					*cell = grows;
			}
		}
	}
	return true;
}

// Marks what grows in the cells the layer's outlines hold. False if the layer is cut short or garbled, or without
// memory.
static bool plant_layer(Gathered *g, Bytes layer, const LayerFacts *facts, const uint8_t *grows)
{
	const double cells_per_unit = (double)g->side / (double)facts->extent;
	while (layer.at != layer.end) {
		Field field;
		if (!read_field(&layer, &field))
			return false;
		if (field.number != LAYER_FEATURE || field.wire != WIRE_BYTES)
			continue;
		Bytes feature = field.body;
		Bytes tags = { feature.at, feature.at };
		Bytes geometry = { feature.at, feature.at };
		uint64_t type = 0;
		while (feature.at != feature.end) {
			Field part;
			if (!read_field(&feature, &part))
				return false;
			if (part.number == FEATURE_TAGS && part.wire == WIRE_BYTES)
				tags = part.body;
			else if (part.number == FEATURE_TYPE && part.wire == WIRE_VARINT)
				type = part.value;
			else if (part.number == FEATURE_GEOMETRY && part.wire == WIRE_BYTES)
				geometry = part.body;
		}
		if (type != TYPE_POLYGON)
			continue;
		// The thickest of what its class and its subclass say grows there.
		uint8_t here = GROWS_NOTHING;
		while (tags.at != tags.end) {
			uint64_t key = 0;
			uint64_t value = 0;
			if (!read_varint(&tags, &key) || !read_varint(&tags, &value))
				return false;
			if (value >= facts->value_count || (key != facts->key_class && key != facts->key_subclass))
				continue;
			here = grows[value] > here ? grows[value] : here;
		}
		if (here == GROWS_NOTHING)
			continue;
		if (!gather_edges(g, geometry, cells_per_unit) || !fill_cells(g, here, false))
			return false;
	}
	return true;
}

// Leaves bare the cells a building stands in: those whose middles its outline holds, and those its walls go
// through. False without memory.
static bool clear_under_buildings(Gathered *g)
{
	const float per_m = (float)((double)g->side / g->width_m);
	const float half = (float)g->side / 2.0f;
	for (uint32_t i = 0; i < g->building_count; i++) {
		const Ring *const outline = &g->rings[g->buildings[i].first_ring];
		const Point *const corners = g->points + outline->first;
		g->edge_count = 0;
		for (uint32_t c = 0; c < outline->count; c++) {
			const Point from = corners[c];
			const Point to = corners[(c + 1) % outline->count];
			const float x0 = half + from.east * per_m;
			const float y0 = half - from.north * per_m;
			const float x1 = half + to.east * per_m;
			const float y1 = half - to.north * per_m;
			if (!add_edge(g, x0, y0, x1, y1))
				return false;
			// Along the wall, a place every half a cell.
			const uint32_t steps = (uint32_t)fminf(ceilf(hypotf(x1 - x0, y1 - y0) * 2.0f), 4096.0f) + 1;
			for (uint32_t s = 0; s <= steps; s++) {
				const float x = x0 + (x1 - x0) * (float)s / (float)steps;
				const float y = y0 + (y1 - y0) * (float)s / (float)steps;
				if (x >= 0.0f && y >= 0.0f && x < (float)g->side && y < (float)g->side)
					g->cells[(size_t)y * g->side + (size_t)x] = GROWS_NOTHING;
			}
		}
		if (!fill_cells(g, GROWS_NOTHING, true))
			return false;
	}
	return true;
}

// Plants the trees: one to a cell where a wood grows, but for a few, and to fewer of the cells where what grows
// is thinner, each a little way from its cell's middle and of a size of its own. More of a wood's are conifers
// the higher the land and the nearer a pole, and they stand in stands, not one by one. False without memory.
static bool sow(Gathered *g)
{
	// How many cells in a hundred have a tree, by what grows there.
	static const uint8_t in_100[GROWS_KINDS] = { 0, 45, 88, 22, 93 };
	uint32_t wooded = 0;
	for (size_t i = 0; i < (size_t)g->side * g->side; i++)
		wooded += g->cells[i] != GROWS_NOTHING;
	if (wooded == 0)
		return true;
	g->trees = malloc((size_t)wooded * sizeof *g->trees);
	if (!g->trees)
		return false;
	const float cell_m = (float)(g->width_m / (double)g->side);
	const float half_m = (float)(g->width_m / 2.0);
	const float degrees = (float)(fabs(g->lat) * 180.0 / PI);
	const float conifers =
		fminf(fmaxf(0.18f + (g->ground_m - 500.0f) / 1100.0f + (degrees - 50.0f) / 14.0f, 0.04f), 0.94f);
	for (uint32_t row = 0; row < g->side; row++) {
		for (uint32_t column = 0; column < g->side; column++) {
			const uint8_t grows = g->cells[(size_t)row * g->side + column];
			// The same for a cell each time its tile is made, and not the same for the cell beside it.
			const uint32_t chance = scramble(column + g->tile_x * 4099u, row + g->tile_y * 8209u);
			if (grows == GROWS_NOTHING || chance % 100u >= in_100[grows])
				continue;
			const uint32_t more = scramble(chance, 0x51ED270Bu);
			const uint32_t stand = scramble(column / 6 + g->tile_x * 4099u, row / 6 + g->tile_y * 8209u + 77u);
			const float east = (float)((chance >> 8) & 0xFF) / 255.0f - 0.5f;
			const float north = (float)((chance >> 16) & 0xFF) / 255.0f - 0.5f;
			const float tall = (float)(more & 0xFF) / 255.0f;
			const float wide = (float)((more >> 8) & 0xFF) / 255.0f;
			const float kind = (float)((more >> 16) & 0xFF) / 255.0f + ((float)(stand & 0xFF) / 255.0f - 0.5f) * 0.7f;
			Tree tree = {
				.east = ((float)column + 0.5f + east * TREE_STRAY) * cell_m - half_m,
				.north = half_m - ((float)row + 0.5f + north * TREE_STRAY) * cell_m,
				.turned = more >> 24,
				.chance = (float)(scramble(more, 0x2545F491u) >> 8) / 16777216.0f,
			};
			if (grows == GROWS_WOOD) {
				tree.conifer = kind < conifers;
				tree.height = 13.0f + 11.0f * tall;
				tree.radius = tree.height * (tree.conifer ? 0.19f + 0.05f * wide : 0.27f + 0.09f * wide);
			} else if (grows == GROWS_PARK) {
				tree.conifer = kind < conifers * 0.3f;
				tree.height = 9.0f + 9.0f * tall;
				tree.radius = tree.height * (tree.conifer ? 0.2f + 0.05f * wide : 0.3f + 0.1f * wide);
			} else if (grows == GROWS_ORCHARD) {
				tree.height = 3.5f + 2.0f * tall;
				tree.radius = tree.height * 0.5f;
			} else {
				tree.height = 2.0f + 2.5f * tall;
				tree.radius = tree.height * 0.65f;
			}
			// Dark for a conifer, lighter for a tree in leaf, and olive for scrub.
			tree.tint = tree.conifer ? 2u + (more >> 4) % 38u :
				grows == GROWS_SCRUB ? 44u + (more >> 4) % 30u : 62u + (more >> 4) % 65u;
			g->trees[g->tree_count++] = tree;
		}
	}
	return true;
}

static const char GARBLED_LAND[] = "its layer of woods and parks is garbled or cut short";

// Plants the trees of the tile's layer of woods and parks. NULL, or the reason there are none.
static const char *plant(Gathered *g, Bytes layer, const LayerFacts *facts)
{
	const double cells = fmin(fmax(round(g->width_m / TREE_CELL_M), TREE_CELLS_LEAST), TREE_CELLS_MOST);
	g->side = (uint32_t)cells;
	g->cells = calloc((size_t)g->side * g->side, 1);
	uint8_t *const grows = facts->value_count ? malloc(facts->value_count) : NULL;
	if (!g->cells || (facts->value_count && !grows)) {
		free(grows);
		return NO_MEMORY;
	}
	const char *reason = NULL;
	if (grows && !read_grows(layer, grows, facts->value_count))
		reason = GARBLED_LAND;
	else if (!plant_layer(g, layer, facts, grows))
		reason = g->no_memory ? NO_MEMORY : GARBLED_LAND;
	else if (!clear_under_buildings(g) || !sow(g))
		reason = NO_MEMORY;
	free(grows);
	return reason;
}

// A building and its size, to put the buildings in order by.
typedef struct {
	float size;
	uint32_t building;
} Sized;

static int larger_first(const void *a, const void *b)
{
	const Sized *const one = a;
	const Sized *const other = b;
	if (one->size != other->size)
		return one->size > other->size ? -1 : 1;
	if (one->building != other->building)
		return one->building < other->building ? -1 : 1;
	return 0;
}

// Whether a part of a mesh has room for a building by itself.
static bool part_holds(const Building *building)
{
	return city_part_holds(building->vertices, building->indices);
}

// Marks the buildings a mesh has room for: all a part can hold, or as many of those as fit, the largest first.
// False without memory.
static bool choose(Gathered *g)
{
	uint64_t wanted = 0;
	for (uint32_t i = 0; i < g->building_count; i++) {
		g->buildings[i].kept = part_holds(&g->buildings[i]);
		if (g->buildings[i].kept)
			wanted += g->buildings[i].vertices;
	}
	if (wanted <= CITY_VERTICES_MAX)
		return true;
	Sized *const sized = malloc((size_t)g->building_count * sizeof *sized);
	if (!sized)
		return false;
	for (uint32_t i = 0; i < g->building_count; i++)
		sized[i] = (Sized){ .size = g->buildings[i].size, .building = i };
	qsort(sized, g->building_count, sizeof *sized, larger_first);
	uint32_t vertices = 0;
	for (uint32_t i = 0; i < g->building_count; i++) {
		Building *const building = &g->buildings[sized[i].building];
		building->kept = building->kept && building->vertices <= CITY_VERTICES_MAX - vertices;
		if (building->kept)
			vertices += building->vertices;
	}
	free(sized);
	return true;
}

// Which of two buildings comes first in a mesh: by the band across the tile each stands in, then by how far along
// the band, then as the tile has them.
static int earlier(const void *a, const void *b)
{
	const Building *const one = a;
	const Building *const other = b;
	if (one->band != other->band)
		return one->band < other->band ? -1 : 1;
	if (one->along != other->along)
		return one->along < other->along ? -1 : 1;
	if (one->number != other->number)
		return one->number < other->number ? -1 : 1;
	return 0;
}

// Puts the buildings kept in an order that keeps neighbours together, and the rest after them: each part of the
// mesh holds buildings that follow one another, so it is then of one corner of the tile, and isn't drawn when the
// view has none of that corner. They go in bands from south to north, as many as leave a part about as long as
// wide, eastward along one band and back westward along the next.
static void arrange(Gathered *g)
{
	uint32_t vertices = 0;
	float south = INFINITY;
	float north = -INFINITY;
	for (uint32_t i = 0; i < g->building_count; i++) {
		const Building *const building = &g->buildings[i];
		if (!building->kept)
			continue;
		vertices += building->vertices;
		south = fminf(south, building->south + building->north);
		north = fmaxf(north, building->south + building->north);
	}
	if (vertices == 0)
		return;
	const uint32_t bands = (uint32_t)lroundf(sqrtf((float)(vertices / CITY_PART_VERTICES + 1)));
	const float span = fmaxf(north - south, 1.0f);
	for (uint32_t i = 0; i < g->building_count; i++) {
		Building *const building = &g->buildings[i];
		const float up_tile = (building->south + building->north - south) / span * (float)bands;
		const uint32_t band = (uint32_t)fminf(fmaxf(up_tile, 0.0f), (float)(bands - 1));
		const float along = building->west + building->east;
		building->number = i;
		building->band = building->kept ? band : bands;
		building->along = band % 2 == 0 ? along : -along;
	}
	qsort(g->buildings, g->building_count, sizeof *g->buildings, earlier);
}

void city_ground_cells(uint32_t x, uint32_t y, double cell, int64_t *first_row, int64_t *first_column,
	uint32_t *rows, uint32_t *columns)
{
	enum { ROUND = 2 };
	// The tile's edges: down from the north pole, and east from 180 west.
	const double north = PI / 2.0 - atan(sinh(PI * (1.0 - 2.0 * (double)y / GRID)));
	const double south = PI / 2.0 - atan(sinh(PI * (1.0 - 2.0 * ((double)y + 1.0) / GRID)));
	const double west = (double)x / GRID * 2.0 * PI;
	const double east = ((double)x + 1.0) / GRID * 2.0 * PI;
	// A corner within a millionth of a cell of a tile's edge is on it.
	const int64_t row_from = (int64_t)floor(north / cell + 1e-6) - ROUND;
	const int64_t row_to = (int64_t)ceil(south / cell - 1e-6) + ROUND;
	const int64_t column_from = (int64_t)floor(west / cell + 1e-6) - ROUND;
	const int64_t column_to = (int64_t)ceil(east / cell - 1e-6) + ROUND;
	const int64_t down = row_to - row_from + 1;
	const int64_t across = column_to - column_from + 1;
	*first_row = row_from;
	*first_column = column_from;
	*rows = (uint32_t)(down < CITY_GROUND_SIDE ? down : CITY_GROUND_SIDE);
	*columns = (uint32_t)(across < CITY_GROUND_SIDE ? across : CITY_GROUND_SIDE);
}

float city_ground_at(const CityGround *ground, double lat, double lon)
{
	const double most_across = (double)(ground->columns - 1);
	const double most_down = (double)(ground->rows - 1);
	double across = (lon - ground->west) / ground->cell;
	double down = (ground->north - lat) / ground->cell;
	across = !(across > 0.0) ? 0.0 : across > most_across ? most_across : across;
	down = !(down > 0.0) ? 0.0 : down > most_down ? most_down : down;
	const uint32_t column = (uint32_t)across < ground->columns - 1 ? (uint32_t)across : ground->columns - 2;
	const uint32_t row = (uint32_t)down < ground->rows - 1 ? (uint32_t)down : ground->rows - 2;
	const float u = (float)(across - (double)column);
	const float v = (float)(down - (double)row);
	// The cell's corners north-west, north-east, south-west and south-east: its two triangles meet along the line
	// from the north-east to the south-west.
	const float *const upper = ground->heights + (size_t)row * ground->columns + column;
	const float *const lower = upper + ground->columns;
	const float a = upper[0];
	const float b = upper[1];
	const float c = lower[0];
	const float d = lower[1];
	return u + v <= 1.0f ? a + (b - a) * u + (c - a) * v : d + (c - d) * (1.0f - u) + (b - d) * (1.0f - v);
}

int32_t city_turn(float east, float north)
{
	const float size = fabsf(east) + fabsf(north);
	if (!(size > 0.0f))
		return 0;
	const float turn = (1.0f - east / size) * 0.5f;
	return (int32_t)lroundf((north < 0.0f ? -turn : turn) * 127.0f);
}

void city_turn_out(int32_t turn, float *east, float *north)
{
	const float t = (float)turn / 127.0f;
	*east = 1.0f - 2.0f * fabsf(t);
	*north = (1.0f - fabsf(*east)) * (t < 0.0f ? -1.0f : 1.0f);
}

// The land's height under a point of the tile, metres above the land's at the tile's middle: 0 on level land.
static float land_under(const Gathered *g, Point at)
{
	if (!g->ground)
		return 0.0f;
	const double lat = g->lat + (double)at.north * g->per_north;
	const double lon = g->lon + (double)at.east * g->per_east;
	return city_ground_at(g->ground, lat, lon) - g->ground_m;
}

// How far under the land at its corner a wall's foot is, metres, as between two corners the land may lie under
// the straight line a wall's foot is; how far over the land's highest corner a roof is at the least, if the
// building is that high; and the lowest a wall's foot is held under its building's ground, which a vertex has
// room for.
static const float WALL_UNDER_M = 2.0f;
static const float ROOF_CLEAR_M = 2.5f;
static const float FOOT_LOWEST_M = 60.0f;

// Where a wall's foot is at a corner of its building, metres above the land at the tile's middle.
static float foot(const Gathered *g, const Building *building, Point at)
{
	if (!g->ground || building->base_m > 0.0f)
		return building->ground + building->base_m;
	return fmaxf(land_under(g, at) - WALL_UNDER_M, building->ground - FOOT_LOWEST_M);
}

// Stands each building kept on the land: its ground is the land's height at its outline's corners, between
// them all, or as much higher as has its roof clear the highest of them.
static void stand(Gathered *g)
{
	for (uint32_t i = 0; i < g->building_count; i++) {
		Building *const building = &g->buildings[i];
		if (!building->kept)
			continue;
		const Ring *const outline = &g->rings[building->first_ring];
		double sum = 0.0;
		float highest = -INFINITY;
		for (uint32_t c = 0; c < outline->count; c++) {
			const float land = land_under(g, g->points[outline->first + c]);
			sum += (double)land;
			highest = fmaxf(highest, land);
		}
		building->ground = (float)(sum / (double)outline->count);
		if (building->base_m <= 0.0f)
			building->ground =
				fmaxf(building->ground, highest + fminf(ROOF_CLEAR_M, building->top_m) - building->top_m);
		building->low = INFINITY;
		for (uint32_t r = 0; r < building->rings; r++) {
			const Ring *const ring = &g->rings[building->first_ring + r];
			for (uint32_t c = 0; c < ring->count; c++)
				building->low = fminf(building->low, foot(g, building, g->points[ring->first + c]));
		}
	}
}

// Divides the buildings kept among the mesh's parts, in the order they are in, a new part where the next building
// is more than the last has room for, and notes the box each part's buildings stand in. A building the last part
// of all has no room for isn't kept.
static void divide(CityMesh *mesh, Gathered *g)
{
	const CityPart nothing = {
		.west_m = INFINITY, .south_m = INFINITY, .east_m = -INFINITY, .north_m = -INFINITY,
		.bottom_m = INFINITY, .top_m = -INFINITY,
	};
	CityPart part = nothing;
	for (uint32_t i = 0; i < g->building_count; i++) {
		Building *const building = &g->buildings[i];
		if (!building->kept)
			continue;
		if (!city_part_holds(part.vertex_count + building->vertices, part.index_count + building->indices)) {
			if (mesh->part_count == CITY_PARTS_MAX - 1) {
				building->kept = false;
				continue;
			}
			mesh->parts[mesh->part_count++] = part;
			const uint32_t first_vertex = part.first_vertex + part.vertex_count;
			const uint32_t first_index = part.first_index + part.index_count;
			part = nothing;
			part.first_vertex = first_vertex;
			part.first_index = first_index;
		}
		part.vertex_count += building->vertices;
		part.index_count += building->indices;
		part.west_m = fminf(part.west_m, building->west);
		part.south_m = fminf(part.south_m, building->south);
		part.east_m = fmaxf(part.east_m, building->east);
		part.north_m = fmaxf(part.north_m, building->north);
		part.bottom_m = fminf(part.bottom_m, building->low);
		part.top_m = fmaxf(part.top_m, building->ground + building->top_m);
	}
	if (part.vertex_count > 0)
		mesh->parts[mesh->part_count++] = part;
}

_Static_assert(CITY_TREES_A_PART * CITY_TREE_VERTICES <= CITY_PART_VERTICES &&
	CITY_TREES_A_PART * CITY_TREE_INDICES <= CITY_PART_INDICES &&
	CITY_TREES_A_PART * (CITY_TREE_VERTICES * CITY_VERTEX_WORDS * 4 + CITY_TREE_INDICES * 2) <= CITY_PART_BYTES,
	"a part holds its trees");

// Marks the trees the mesh has room for after its buildings: all of them, or the luckiest, so those left out are
// from all over the tile; and has the ones kept fill out a little where others were left out, so a wood stays a
// wood. False without memory.
static bool choose_trees(const CityMesh *mesh, Gathered *g)
{
	const uint32_t parts = CITY_PARTS_MAX - mesh->part_count;
	const uint32_t room = (parts < CITY_TREE_PARTS_MAX ? parts : CITY_TREE_PARTS_MAX) * CITY_TREES_A_PART;
	if (g->tree_count <= room) {
		for (uint32_t i = 0; i < g->tree_count; i++)
			g->trees[i].kept = true;
		return true;
	}
	Sized *const sized = malloc((size_t)g->tree_count * sizeof *sized);
	if (!sized)
		return false;
	for (uint32_t i = 0; i < g->tree_count; i++)
		sized[i] = (Sized){ .size = -g->trees[i].chance, .building = i };
	qsort(sized, g->tree_count, sizeof *sized, larger_first);
	const float fuller = room ? fminf(sqrtf((float)g->tree_count / (float)room), 1.3f) : 1.0f;
	for (uint32_t i = 0; i < room; i++) {
		Tree *const tree = &g->trees[sized[i].building];
		tree->kept = true;
		tree->radius *= fuller;
		tree->height *= sqrtf(fuller);
	}
	free(sized);
	return true;
}

// Which of two trees comes first in a mesh: as with two buildings, those kept before the rest.
static int earlier_tree(const void *a, const void *b)
{
	const Tree *const one = a;
	const Tree *const other = b;
	if (one->band != other->band)
		return one->band < other->band ? -1 : 1;
	if (one->along != other->along)
		return one->along < other->along ? -1 : 1;
	if (one->number != other->number)
		return one->number < other->number ? -1 : 1;
	return 0;
}

// Where a tree's crown ends under it and where it is widest, as shares of the tree's height: low, so a crown is
// a cone with a little under it, as a tree is drawn, and no diamond.
static float crown_under(const Tree *tree)
{
	return tree->conifer ? 0.08f : 0.14f;
}

static float crown_widest(const Tree *tree)
{
	return tree->conifer ? 0.20f : 0.40f;
}

// Stands the trees kept on the land, puts them in an order that keeps neighbours together, as arrange() does the
// buildings, and divides them among parts of their own after the buildings', so many to a part.
static void divide_trees(CityMesh *mesh, Gathered *g)
{
	uint32_t kept = 0;
	float south = INFINITY;
	float north = -INFINITY;
	for (uint32_t i = 0; i < g->tree_count; i++) {
		Tree *const tree = &g->trees[i];
		if (!tree->kept)
			continue;
		kept++;
		tree->ground = land_under(g, (Point){ tree->east, tree->north });
		south = fminf(south, tree->north);
		north = fmaxf(north, tree->north);
	}
	if (kept == 0)
		return;
	const uint32_t parts = (kept + CITY_TREES_A_PART - 1) / CITY_TREES_A_PART;
	const uint32_t bands = (uint32_t)lroundf(sqrtf((float)parts));
	const float span = fmaxf(north - south, 1.0f);
	for (uint32_t i = 0; i < g->tree_count; i++) {
		Tree *const tree = &g->trees[i];
		const float up_tile = (tree->north - south) / span * (float)bands;
		const uint32_t band = (uint32_t)fminf(fmaxf(up_tile, 0.0f), (float)(bands - 1));
		tree->number = i;
		tree->band = tree->kept ? band : bands;
		tree->along = band % 2 == 0 ? tree->east : -tree->east;
	}
	qsort(g->trees, g->tree_count, sizeof *g->trees, earlier_tree);
	uint32_t first_vertex = 0;
	uint32_t first_index = 0;
	if (mesh->part_count > 0) {
		const CityPart *const last = &mesh->parts[mesh->part_count - 1];
		first_vertex = last->first_vertex + last->vertex_count;
		first_index = last->first_index + last->index_count;
	}
	for (uint32_t i = 0; i < kept; i++) {
		const Tree *const tree = &g->trees[i];
		if (i % CITY_TREES_A_PART == 0) {
			mesh->parts[mesh->part_count++] = (CityPart){
				.first_vertex = first_vertex + i * CITY_TREE_VERTICES,
				.first_index = first_index + i * CITY_TREE_INDICES,
				.west_m = INFINITY, .south_m = INFINITY, .east_m = -INFINITY, .north_m = -INFINITY,
				.bottom_m = INFINITY, .top_m = -INFINITY,
				.trees = true,
			};
			mesh->tree_parts++;
		}
		CityPart *const part = &mesh->parts[mesh->part_count - 1];
		part->vertex_count += CITY_TREE_VERTICES;
		part->index_count += CITY_TREE_INDICES;
		part->west_m = fminf(part->west_m, tree->east - tree->radius);
		part->south_m = fminf(part->south_m, tree->north - tree->radius);
		part->east_m = fmaxf(part->east_m, tree->east + tree->radius);
		part->north_m = fmaxf(part->north_m, tree->north + tree->radius);
		part->bottom_m = fminf(part->bottom_m, tree->ground + crown_under(tree) * tree->height);
		part->top_m = fmaxf(part->top_m, tree->ground + tree->height);
	}
}

// A length as the mesh holds it, in eighths of a metre in 16 bits, no further than those reach.
static uint32_t eighths(float metres)
{
	const float most = 32767.0f / (float)CITY_UNITS_PER_METRE;
	const float least = -32768.0f / (float)CITY_UNITS_PER_METRE;
	const float held = !(metres > least) ? least : metres > most ? most : metres;
	return (uint32_t)(int32_t)lroundf(held * (float)CITY_UNITS_PER_METRE) & 0xFFFFu;
}

// A vertex's third word: the way out of its wall, as city_turn has it, or that it is a roof's; how high it is
// above its building's ground, metres; and the building's tint.
static uint32_t facing(int32_t turn, bool roof, float own_m, uint32_t tint)
{
	const float held = own_m * (float)CITY_UNITS_PER_METRE + (float)CITY_OWN_UNDER;
	const uint32_t most = CITY_OWN_MOST;
	const uint32_t own = !(held > 0.0f) ? 0u : held > (float)most ? most : (uint32_t)lroundf(held);
	const int32_t last = roof ? -(int32_t)tint - 1 : (int32_t)tint;
	return ((uint32_t)turn & 0xFFu) | (own & 0x7Fu) << 8 | (own >> 7) << 16 | ((uint32_t)last & 0xFFu) << 24;
}

static void put_vertex(uint32_t *words, Point at, float up_m, float along_m, uint32_t faces)
{
	words[0] = eighths(at.east) | (eighths(at.north) << 16);
	words[1] = eighths(up_m) | (eighths(along_m) << 16);
	words[2] = faces;
}

// Twice the area of the triangle a, b, c: more than 0 where it goes counter-clockwise seen from above.
static double turn(Point a, Point b, Point c)
{
	return ((double)b.east - (double)a.east) * ((double)c.north - (double)a.north) -
		((double)b.north - (double)a.north) * ((double)c.east - (double)a.east);
}

// Whether the corner `here` of a ring that goes counter-clockwise, between the corners before and after it, can be
// cut off as a triangle: it turns the ring's way, and none of the `left` corners still in the ring is inside it.
static bool is_ear(
	const Point *corners, const uint32_t *order, uint32_t left, uint32_t before, uint32_t here, uint32_t after)
{
	const Point a = corners[before];
	const Point b = corners[here];
	const Point c = corners[after];
	const double turns = turn(a, b, c);
	if (turns < -STRAIGHT_M2)
		return false;
	// A corner that goes straight on is cut off as a triangle of no area, which covers nothing it shouldn't.
	if (turns <= STRAIGHT_M2)
		return true;
	for (uint32_t i = 0; i < left; i++) {
		const uint32_t other = order[i];
		if (other == before || other == here || other == after)
			continue;
		const Point p = corners[other];
		if (turn(a, b, p) > INSIDE_M2 && turn(b, c, p) > INSIDE_M2 && turn(c, a, p) > INSIDE_M2)
			return false;
	}
	return true;
}

// Cuts a roof into triangles, two fewer than its corners: an ear at a time, a corner with nothing of the ring
// inside the triangle it makes with its neighbours. `order` holds the ring's corners counter-clockwise seen from
// above, and is used up; the triangles' vertices are the corners' places after first_vertex.
static void roof_triangles(
	const Point *corners, uint32_t *order, uint32_t count, uint32_t first_vertex, uint32_t *indices)
{
	uint32_t left = count;
	uint32_t at = 0;
	// How many corners in a row were no ear: once it is all of them, no more are looked for.
	uint32_t passed = 0;
	uint32_t made = 0;
	while (left > 3 && count <= ROOF_CORNERS_MAX && passed < left) {
		const uint32_t before = order[(at + left - 1) % left];
		const uint32_t here = order[at];
		const uint32_t after = order[(at + 1) % left];
		if (!is_ear(corners, order, left, before, here, after)) {
			at = (at + 1) % left;
			passed++;
			continue;
		}
		indices[made++] = first_vertex + before;
		indices[made++] = first_vertex + here;
		indices[made++] = first_vertex + after;
		memmove(&order[at], &order[at + 1], (size_t)(left - at - 1) * sizeof *order);
		left--;
		// The corner before has a new neighbour, and may be an ear now.
		at = (at + left - 1) % left;
		passed = 0;
	}
	// What is left is a triangle, or a ring that crosses itself or has too many corners: a fan from one corner,
	// which a triangle is too.
	for (uint32_t i = 1; i + 1 < left; i++) {
		indices[made++] = first_vertex + order[0];
		indices[made++] = first_vertex + order[i];
		indices[made++] = first_vertex + order[i + 1];
	}
}

// The square metres a ring goes round.
static double ring_m2(const Point *corners, uint32_t count)
{
	double twice = 0.0;
	for (uint32_t i = 0; i < count; i++) {
		const Point a = corners[i];
		const Point b = corners[(i + 1) % count];
		twice += (double)a.east * (double)b.north - (double)b.east * (double)a.north;
	}
	return fabs(twice) / 2.0;
}

// Whether the stretch from a to b and the one from c to d cross, each going right through the other.
static bool crosses(Point a, Point b, Point c, Point d)
{
	const double c_side = turn(a, b, c);
	const double d_side = turn(a, b, d);
	const double a_side = turn(c, d, a);
	const double b_side = turn(c, d, b);
	return ((c_side > 0.0 && d_side < 0.0) || (c_side < 0.0 && d_side > 0.0)) &&
		((a_side > 0.0 && b_side < 0.0) || (a_side < 0.0 && b_side > 0.0));
}

// Whether a place is on the roof's side of the corner at order[at], for a ring that goes counter-clockwise: within
// the angle the ring's two sides make there.
static bool opens_toward(const Point *corners, const uint32_t *order, uint32_t count, uint32_t at, Point place)
{
	const Point before = corners[order[(at + count - 1) % count]];
	const Point here = corners[order[at]];
	const Point after = corners[order[(at + 1) % count]];
	const bool past_first = turn(before, here, place) > 0.0;
	const bool past_second = turn(here, after, place) > 0.0;
	return turn(before, here, after) >= 0.0 ? past_first && past_second : past_first || past_second;
}

// The furthest east any corner of a ring is, and which corner that is.
static float most_easterly(const Point *corners, uint32_t count, uint32_t *which)
{
	uint32_t east = 0;
	for (uint32_t i = 1; i < count; i++)
		if (corners[i].east > corners[east].east)
			east = i;
	if (which)
		*which = east;
	return corners[east].east;
}

// Cuts a hole out of a roof. `order` holds the roof's ring, `count` corners that go counter-clockwise seen from
// above, as their places among `corners`, where the hole's own corners start at hole_at. The hole's most easterly
// corner is joined by a bridge to the nearest corner of the ring east of it that nothing lies between, of the
// ring or of the building's `holes`, `hole_count` of them, whose corners are first_point further on in `corners`
// than each says; the ring then goes over the bridge, round the hole the other way, and back over the bridge, so
// the hole is outside it. Returns how many corners the ring then has: as many as before if no corner could be
// joined to, and the hole stays roofed over.
static uint32_t cut_hole(const Point *corners, uint32_t *order, uint32_t count, const Ring *holes,
	uint32_t hole_count, uint32_t which, uint32_t first_point)
{
	const Ring *const hole = &holes[which];
	const uint32_t hole_at = hole->first - first_point;
	uint32_t east = 0;
	(void)most_easterly(corners + hole_at, hole->count, &east);
	const Point from = corners[hole_at + east];
	// The square of how far off the last corner tried was, and its place in the ring: the next is the nearest that
	// is further, or as far and later in the ring, as a corner a bridge already ends at is in the ring twice.
	double tried = -1.0;
	uint32_t tried_at = 0;
	for (uint32_t attempt = 0; attempt < BRIDGE_TRIES; attempt++) {
		uint32_t best = count;
		double best_far = 0.0;
		for (uint32_t i = 0; i < count; i++) {
			const Point to = corners[order[i]];
			// East of all the hole, a bridge can't cross the hole it starts from.
			if (!(to.east > from.east))
				continue;
			const double far = ((double)to.east - (double)from.east) * ((double)to.east - (double)from.east) +
				((double)to.north - (double)from.north) * ((double)to.north - (double)from.north);
			const bool untried = far > tried || (far == tried && i > tried_at);
			if (untried && (best == count || far < best_far)) {
				best = i;
				best_far = far;
			}
		}
		if (best == count)
			break;
		tried = best_far;
		tried_at = best;
		const Point to = corners[order[best]];
		bool clear = opens_toward(corners, order, count, best, from);
		for (uint32_t i = 0; i < count && clear; i++)
			clear = !crosses(from, to, corners[order[i]], corners[order[(i + 1) % count]]);
		for (uint32_t h = 0; h < hole_count && clear; h++) {
			if (h == which)
				continue;
			const Point *const other = corners + (holes[h].first - first_point);
			for (uint32_t i = 0; i < holes[h].count && clear; i++)
				clear = !crosses(from, to, other[i], other[(i + 1) % holes[h].count]);
		}
		if (!clear)
			continue;
		// After the ring's corner come the hole's, from its most easterly and back to it, the other way round
		// from how the tile has them, and then the ring's corner again.
		memmove(&order[best + hole->count + 3], &order[best + 1], (size_t)(count - best - 1) * sizeof *order);
		for (uint32_t i = 0; i <= hole->count; i++)
			order[best + 1 + i] = hole_at + (east + hole->count - i % hole->count) % hole->count;
		order[best + hole->count + 2] = order[best];
		return count + hole->count + 2;
	}
	return count;
}

// Fills the mesh's vertices and indices with the buildings kept. `order` has room for the most corners a roof's
// ring has.
static void emit(CityMesh *mesh, const Gathered *g, uint32_t *order)
{
	// A wall's two triangles of its four vertices: counter-clockwise seen from outside.
	static const uint8_t wall_corners[6] = { 0, 3, 2, 0, 2, 1 };
	mesh->lowest_m = INFINITY;
	mesh->highest_m = -INFINITY;
	uint32_t made = 0;
	uint32_t drawn = 0;
	double covered_m2 = 0.0;
	for (uint32_t i = 0; i < g->building_count; i++) {
		const Building *const building = &g->buildings[i];
		if (!building->kept)
			continue;
		for (uint32_t r = 0; r < building->rings; r++) {
			const Ring *const ring = &g->rings[building->first_ring + r];
			const Point *const corners = g->points + ring->first;
			for (uint32_t c = 0; c < ring->count; c++) {
				const Point from = corners[c];
				const Point to = corners[(c + 1) % ring->count];
				const float east = to.east - from.east;
				const float north = to.north - from.north;
				const float length = fmaxf(hypotf(east, north), 1e-6f);
				// Out of the building is to the left of the way round, for an outline and for a hole alike. The
				// vertices: the wall's start and its end on the ground, then its end and its start at the top.
				const int32_t turn = city_turn(-north / length, east / length);
				const float foot_from = foot(g, building, from);
				const float foot_to = foot(g, building, to);
				const float top = building->ground + building->top_m;
				const uint32_t at_top = facing(turn, false, building->top_m, building->tint);
				uint32_t *const words = mesh->vertices + (size_t)made * CITY_VERTEX_WORDS;
				put_vertex(words, from, foot_from, 0.0f,
					facing(turn, false, foot_from - building->ground, building->tint));
				put_vertex(words + CITY_VERTEX_WORDS, to, foot_to, length,
					facing(turn, false, foot_to - building->ground, building->tint));
				put_vertex(words + 2 * CITY_VERTEX_WORDS, to, top, length, at_top);
				put_vertex(words + 3 * CITY_VERTEX_WORDS, from, top, 0.0f, at_top);
				for (uint32_t k = 0; k < 6; k++)
					mesh->indices[drawn++] = made + wall_corners[k];
				made += 4;
			}
		}
		// The roof lies over the outline and leaves its holes open, where each could be cut out of it. Its
		// vertices are all the rings' corners, which follow one another, and its triangles go the other way
		// round from the outline, which is clockwise seen from above.
		const Ring *const outline = &g->rings[building->first_ring];
		const Ring *const holes = outline + 1;
		const uint32_t hole_count = building->rings - 1;
		const Ring *const last_ring = outline + hole_count;
		const Point *const corners = g->points + outline->first;
		const uint32_t corner_count = last_ring->first + last_ring->count - outline->first;
		const float roof_m = building->ground + building->top_m;
		const uint32_t up = facing(0, true, building->top_m, building->tint);
		for (uint32_t c = 0; c < corner_count; c++)
			put_vertex(mesh->vertices + (size_t)(made + c) * CITY_VERTEX_WORDS, corners[c], roof_m, 0.0f, up);
		for (uint32_t c = 0; c < outline->count; c++)
			order[c] = outline->count - 1 - c;
		// The holes are cut from the east, as each is joined to what lies east of it: every time, the one furthest
		// east of those not yet cut, and of two as far east the one the tile has first.
		uint32_t count = outline->count;
		double roof_m2 = ring_m2(corners, outline->count);
		float last_east = INFINITY;
		uint32_t last_hole = 0;
		for (uint32_t n = 0; n < hole_count && building->corners <= ROOF_CORNERS_MAX; n++) {
			uint32_t next = hole_count;
			float next_east = 0.0f;
			for (uint32_t h = 0; h < hole_count; h++) {
				const float east = most_easterly(g->points + holes[h].first, holes[h].count, NULL);
				const bool waits = n == 0 || east < last_east || (east == last_east && h > last_hole);
				if (waits && (next == hole_count || east > next_east)) {
					next = h;
					next_east = east;
				}
			}
			if (next == hole_count)
				break;
			const uint32_t with_hole = cut_hole(corners, order, count, holes, hole_count, next, outline->first);
			if (with_hole > count) {
				mesh->holes_cut++;
				roof_m2 -= ring_m2(g->points + holes[next].first, holes[next].count);
			}
			count = with_hole;
			last_east = next_east;
			last_hole = next;
		}
		mesh->holes += hole_count;
		covered_m2 += roof_m2;
		roof_triangles(corners, order, count, made, mesh->indices + drawn);
		// A hole that couldn't be cut is roofed over, and the triangles it would have made are of no size.
		const uint32_t roof_indices = 3 * (building->corners - 2);
		for (uint32_t k = 3 * (count - 2); k < roof_indices; k++)
			mesh->indices[drawn + k] = made;
		drawn += roof_indices;
		made += corner_count;
		mesh->buildings++;
		mesh->tallest_m = fmaxf(mesh->tallest_m, building->top_m);
		mesh->lowest_m = fminf(mesh->lowest_m, building->low);
		mesh->highest_m = fmaxf(mesh->highest_m, building->ground + building->top_m);
	}
	mesh->vertex_count = made;
	mesh->index_count = drawn;
	mesh->roof_m2 = (float)covered_m2;
}

// Puts the trees kept into the mesh after its buildings: for each the point under its crown, the five corners
// round its widest, counter-clockwise seen from above, and its top; five triangles from the corners up to the
// top and five down to the point under, each counter-clockwise seen from outside. The way along a wall is the
// tree's height, under 0, which is how city.vert knows a tree; a corner's way out is as a wall's, and the top and
// the point under are as a roof's.
static void emit_trees(CityMesh *mesh, const Gathered *g)
{
	enum { ROUND = 5 };
	_Static_assert(CITY_TREE_VERTICES == ROUND + 2 && CITY_TREE_INDICES == ROUND * 6, "a crown of five corners");
	uint32_t made = mesh->vertex_count;
	uint32_t drawn = mesh->index_count;
	for (uint32_t i = 0; i < g->tree_count; i++) {
		const Tree *const tree = &g->trees[i];
		if (!tree->kept) {
			mesh->trees_left_out++;
			continue;
		}
		const float under = crown_under(tree) * tree->height;
		const float widest = crown_widest(tree) * tree->height;
		const Point middle = { tree->east, tree->north };
		uint32_t *const words = mesh->vertices + (size_t)made * CITY_VERTEX_WORDS;
		put_vertex(words, middle, tree->ground + under, -tree->height, facing(0, true, under, tree->tint));
		for (uint32_t k = 0; k < ROUND; k++) {
			const double angle = ((double)k + (double)(tree->turned & 0xFF) / 256.0) * 2.0 * PI / ROUND;
			const float east = (float)cos(angle);
			const float north = (float)sin(angle);
			const Point corner = { tree->east + tree->radius * east, tree->north + tree->radius * north };
			put_vertex(words + (size_t)(1 + k) * CITY_VERTEX_WORDS, corner, tree->ground + widest, -tree->height,
				facing(city_turn(east, north), false, widest, tree->tint));
		}
		put_vertex(words + (size_t)(ROUND + 1) * CITY_VERTEX_WORDS, middle, tree->ground + tree->height,
			-tree->height, facing(0, true, tree->height, tree->tint));
		for (uint32_t k = 0; k < ROUND; k++) {
			const uint32_t corner = made + 1 + k;
			const uint32_t next = made + 1 + (k + 1) % ROUND;
			mesh->indices[drawn++] = corner;
			mesh->indices[drawn++] = next;
			mesh->indices[drawn++] = made + ROUND + 1;
			mesh->indices[drawn++] = next;
			mesh->indices[drawn++] = corner;
			mesh->indices[drawn++] = made;
		}
		made += CITY_TREE_VERTICES;
		mesh->trees++;
		mesh->lowest_m = fminf(mesh->lowest_m, tree->ground + under);
		mesh->highest_m = fmaxf(mesh->highest_m, tree->ground + tree->height);
	}
	mesh->vertex_count = made;
	mesh->index_count = drawn;
}

// Makes the mesh of what was gathered. False without memory, the mesh left empty.
static bool build(CityMesh *mesh, Gathered *g)
{
	if (!choose(g))
		return false;
	stand(g);
	arrange(g);
	divide(mesh, g);
	if (!choose_trees(mesh, g))
		return false;
	divide_trees(mesh, g);
	uint32_t vertices = 0;
	uint32_t indices = 0;
	for (uint32_t i = 0; i < g->building_count; i++) {
		const Building *const building = &g->buildings[i];
		if (building->kept) {
			vertices += building->vertices;
			indices += building->indices;
		} else {
			mesh->left_out++;
		}
	}
	for (uint32_t i = 0; i < g->tree_count; i++) {
		if (g->trees[i].kept) {
			vertices += CITY_TREE_VERTICES;
			indices += CITY_TREE_INDICES;
		}
	}
	if (vertices == 0) {
		// Nothing of the tile's is kept: no part was made of it either.
		mesh->trees_left_out = g->tree_count;
		return true;
	}
	uint32_t *const order = malloc((size_t)(g->most_corners ? g->most_corners : 1) * sizeof *order);
	mesh->vertices = malloc((size_t)vertices * CITY_VERTEX_WORDS * sizeof *mesh->vertices);
	mesh->indices = malloc((size_t)indices * sizeof *mesh->indices);
	if (!order || !mesh->vertices || !mesh->indices) {
		free(order);
		city_mesh_free(mesh);
		return false;
	}
	emit(mesh, g, order);
	emit_trees(mesh, g);
	free(order);
	return true;
}

// The reason, for the caller to log. Always false, for the caller to return.
static bool refuse(char why[CITY_WHY_MAX], const char *reason)
{
	size_t size = strlen(reason);
	if (size > CITY_WHY_MAX - 1)
		size = CITY_WHY_MAX - 1;
	memcpy(why, reason, size);
	why[size] = 0;
	return false;
}

bool city_mesh_make(
	CityMesh *mesh, const uint8_t *tile, size_t tile_bytes, uint32_t x, uint32_t y, const CityGround *ground,
	char why[CITY_WHY_MAX])
{
	memset(mesh, 0, sizeof *mesh);
	why[0] = 0;
	if (tile_bytes == 0)
		return true;
	// The tile is read through to its end, so one cut short is refused wherever its buildings lie in it.
	Bytes whole = { tile, tile + tile_bytes };
	Bytes layer = { tile, tile };
	Bytes land = { tile, tile };
	LayerFacts facts = { .extent = EXTENT_USUAL };
	LayerFacts land_facts = { .extent = EXTENT_USUAL };
	bool found = false;
	bool land_found = false;
	while (whole.at != whole.end) {
		Field field;
		if (!read_field(&whole, &field))
			return refuse(why, NOT_A_TILE);
		if (field.number != TILE_LAYER || field.wire != WIRE_BYTES)
			continue;
		LayerFacts seen;
		if (!layer_facts(field.body, &seen))
			return refuse(why, NOT_A_TILE);
		if (seen.building && !found) {
			layer = field.body;
			facts = seen;
			found = true;
		} else if (seen.landcover && !land_found) {
			land = field.body;
			land_facts = seen;
			land_found = true;
		}
	}
	if (!found && !land_found)
		return true;

	double lat = 0.0;
	double lon = 0.0;
	double width_m = 0.0;
	city_tile_middle(x, y, &lat, &lon, &width_m);
	Gathered gathered = {
		.unit_m = width_m / (double)facts.extent,
		.half = (double)facts.extent / 2.0,
		.tile_x = x,
		.tile_y = y,
		.ground = ground,
		.lat = lat,
		.lon = lon,
		.per_north = 1.0 / CITY_EARTH_RADIUS_M,
		.per_east = 1.0 / (CITY_EARTH_RADIUS_M * cos(lat)),
		.ground_m = ground ? city_ground_at(ground, lat, lon) : 0.0f,
		.width_m = width_m,
	};
	double *values = NULL;
	const char *reason = NULL;
	if (found && facts.value_count) {
		values = malloc((size_t)facts.value_count * sizeof *values);
		if (!values)
			reason = NO_MEMORY;
	}
	if (!reason && found) {
		if (values && !read_values(layer, values, facts.value_count))
			reason = GARBLED;
		else if (!gather_layer(&gathered, layer, &facts, values))
			reason = gathered.no_memory ? NO_MEMORY : GARBLED;
	}
	if (!reason && land_found)
		reason = plant(&gathered, land, &land_facts);
	if (!reason && !build(mesh, &gathered))
		reason = NO_MEMORY;
	if (!reason)
		mesh->ground_m = gathered.ground_m;
	else
		city_mesh_free(mesh);
	free(values);
	free(gathered.points);
	free(gathered.rings);
	free(gathered.buildings);
	free(gathered.cells);
	free(gathered.edges);
	free(gathered.crossings);
	free(gathered.trees);
	return reason ? refuse(why, reason) : true;
}

void city_mesh_free(CityMesh *mesh)
{
	free(mesh->vertices);
	free(mesh->indices);
	memset(mesh, 0, sizeof *mesh);
}

uint32_t city_tiles_near(double lat, double lon, double radius_m, uint32_t *keys, uint32_t max)
{
	uint32_t at_x = 0;
	uint32_t at_y = 0;
	city_tile_at(lat, lon, &at_x, &at_y);
	double middle_lat = 0.0;
	double middle_lon = 0.0;
	double width_m = 1.0;
	city_tile_middle(at_x, at_y, &middle_lat, &middle_lon, &width_m);
	// Where the place is in its tile, across and down from the tile's north-west corner, 0 to 1: tiles are as
	// good as square, so its distance from the middle in metres over the tile's width is the same in tiles.
	const double across = 0.5 + (lon - middle_lon) * cos(middle_lat) * CITY_EARTH_RADIUS_M / width_m;
	const double down = 0.5 - (lat - middle_lat) * CITY_EARTH_RADIUS_M / width_m;
	const double reach = radius_m / width_m;
	const int32_t span = (int32_t)fmin(ceil(reach), 8.0);
	const int32_t side = 1 << CITY_ZOOM;
	double apart[CITY_NEAR_MAX];
	uint32_t count = 0;
	max = max < CITY_NEAR_MAX ? max : CITY_NEAR_MAX;
	for (int32_t dy = -span; dy <= span; dy++) {
		const int32_t y = (int32_t)at_y + dy;
		if (y < 0 || y >= side)
			continue;
		for (int32_t dx = -span; dx <= span; dx++) {
			// How far the place is from the nearest of the tile's edges, in tiles: 0 inside it.
			const double left = (double)dx - across;
			const double top = (double)dy - down;
			const double beside = left > 0.0 ? left : left < -1.0 ? -1.0 - left : 0.0;
			const double beyond = top > 0.0 ? top : top < -1.0 ? -1.0 - top : 0.0;
			if (beside * beside + beyond * beyond > reach * reach)
				continue;
			// The tiles are kept in order of how far their middles are, the nearest first.
			const double from_middle = hypot(left + 0.5, top + 0.5);
			uint32_t place = count;
			while (place > 0 && apart[place - 1] > from_middle)
				place--;
			if (place >= max)
				continue;
			const uint32_t last = count < max ? count : max - 1;
			for (uint32_t i = last; i > place; i--) {
				apart[i] = apart[i - 1];
				keys[i] = keys[i - 1];
			}
			apart[place] = from_middle;
			// Round the Earth at its seam, 180 degrees east and west.
			keys[place] = city_key((uint32_t)(((int32_t)at_x + dx + side) % side), (uint32_t)y);
			count = count < max ? count + 1 : max;
		}
	}
	return count;
}

bool city_tiles_base(const char *json, size_t size_bytes, char base[CITY_BASE_MAX])
{
	static const char named[] = "\"tiles\"";
	static const char under[] = "https://tiles.openfreemap.org/planet/";
	static const char after[] = "/{z}/{x}/{y}.pbf\"";
	const size_t named_length = sizeof named - 1;
	const size_t under_length = sizeof under - 1;
	const size_t after_length = sizeof after - 1;
	for (size_t at = 0; at + named_length <= size_bytes; at++) {
		if (memcmp(json + at, named, named_length) != 0)
			continue;
		// Past the name: a colon, the list's bracket and the first address's quote, with any space between.
		size_t next = at + named_length;
		while (next < size_bytes && (json[next] == ' ' || json[next] == ':' || json[next] == '[' ||
			json[next] == '\n' || json[next] == '\r' || json[next] == '\t'))
			next++;
		if (next >= size_bytes || json[next] != '"')
			return false;
		next++;
		if (size_bytes - next < under_length || memcmp(json + next, under, under_length) != 0)
			return false;
		// Then the name the server gives this week's tiles: letters, digits, - and _ alone.
		size_t length = 0;
		while (next + under_length + length < size_bytes) {
			const char c = json[next + under_length + length];
			const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
				c == '-' || c == '_';
			if (!plain)
				break;
			length++;
		}
		const size_t end = next + under_length + length;
		if (length == 0 || under_length + length >= CITY_BASE_MAX || size_bytes - end < after_length ||
			memcmp(json + end, after, after_length) != 0)
			return false;
		memcpy(base, json + next, under_length + length);
		base[under_length + length] = '\0';
		return true;
	}
	return false;
}

void city_place(double tile_lat, double tile_lon, double ground_m, const double eye[3], double near_lat,
	double near_lon, float stands, float constants[CITY_PLACE_CONSTANTS])
{
	const double sin_lat = sin(tile_lat);
	const double cos_lat = cos(tile_lat);
	const double sin_lon = sin(tile_lon);
	const double cos_lon = cos(tile_lon);
	// Earth radii to one of the mesh's units, and the units to a radian along the ground.
	const double per_radian = (double)CITY_UNITS_PER_METRE * CITY_EARTH_RADIUS_M;
	const float unit = (float)(1.0 / per_radian);
	// The middle is on the land, that much further from the Earth's centre than the sea, and so many times
	// further is a metre east or north of it, as the mesh's metres are the sea's.
	const double out = 1.0 + ground_m / CITY_EARTH_RADIUS_M;
	const float sink_over = (float)((CITY_NEAR_M - CITY_SINK_FROM_M) * CITY_UNITS_PER_METRE);
	const float place[CITY_PLACE_CONSTANTS] = {
		// The middle from the camera, and Earth radii to a unit.
		(float)(out * cos_lat * sin_lon - eye[0]), (float)(out * sin_lat - eye[1]),
		(float)(out * cos_lat * cos_lon - eye[2]), unit,
		// East there, and how much of their height the buildings stand at.
		(float)(out * cos_lon), 0.0f, (float)(out * -sin_lon), stands,
		// North, and metres to a unit.
		(float)(out * -sin_lat * sin_lon), (float)(out * cos_lat), (float)(out * -sin_lat * cos_lon),
		1.0f / (float)CITY_UNITS_PER_METRE,
		// Up, and how far the round ground has fallen away from the flat mesh, in units, a unit squared from the
		// middle: the square of the way there over twice the radius.
		(float)(cos_lat * sin_lon), (float)sin_lat, (float)(cos_lat * cos_lon), unit * 0.5f * (float)out,
		// The place looked at, east and north of the middle in units, and the ring the buildings sink over.
		(float)((near_lon - tile_lon) * cos_lat * per_radian), (float)((near_lat - tile_lat) * per_radian),
		(float)(CITY_SINK_FROM_M * CITY_UNITS_PER_METRE), 1.0f / sink_over,
	};
	memcpy(constants, place, sizeof place);
}

// 0 below `low`, 1 above `high`, and smoothly between.
static float eased(float low, float high, float x)
{
	const float t = fminf(fmaxf((x - low) / (high - low), 0.0f), 1.0f);
	return t * t * (3.0f - 2.0f * t);
}

bool city_part_shows(const CityPart *part, const float place[CITY_PLACE_CONSTANTS], const float forward[3],
	const float right[3], const float up[3], float tan_across, float tan_down)
{
	// The box about the part's buildings, in the mesh's units: a metre wider each way than they are, and from as
	// far under its lowest wall's foot as city.vert sinks a building, and a metre, to a metre over the highest
	// roof.
	const float units = (float)CITY_UNITS_PER_METRE;
	const float east[2] = { (part->west_m - 1.0f) * units, (part->east_m + 1.0f) * units };
	const float north[2] = { (part->south_m - 1.0f) * units, (part->north_m + 1.0f) * units };
	const float height[2] = {
		(part->bottom_m - (float)CITY_SINK_M - 1.0f) * units, (part->top_m + 1.0f) * units };
	// Whether every corner so far is behind the eye, or past one and the same edge of what the view takes in.
	bool behind = true;
	bool left = true;
	bool rightward = true;
	bool below = true;
	bool above = true;
	for (uint32_t corner = 0; corner < 8; corner++) {
		// As city.vert places a vertex, but for the ground's falling away, which is centimetres across a tile.
		const float e = east[corner & 1];
		const float n = north[corner >> 1 & 1];
		const float h = height[corner >> 2];
		float ahead = 0.0f;
		float across = 0.0f;
		float over = 0.0f;
		for (uint32_t k = 0; k < 3; k++) {
			const float from_eye = place[k] + (place[4 + k] * e + place[8 + k] * n + place[12 + k] * h) * place[3];
			ahead += from_eye * forward[k];
			across += from_eye * right[k];
			over += from_eye * up[k];
		}
		behind = behind && ahead <= 0.0f;
		left = left && across < -ahead * tan_across;
		rightward = rightward && across > ahead * tan_across;
		below = below && over < -ahead * tan_down;
		above = above && over > ahead * tan_down;
	}
	return !(behind || left || rightward || below || above);
}

bool city_part_near(const CityPart *part, const float place[CITY_PLACE_CONSTANTS])
{
	// The place looked at, metres east and north of the tile's middle, and how far from it the nearest of the
	// part's box is, a metre wider each way than its trees.
	const float east = place[16] / (float)CITY_UNITS_PER_METRE;
	const float north = place[17] / (float)CITY_UNITS_PER_METRE;
	const float aside = fmaxf(fmaxf(part->west_m - 1.0f - east, east - part->east_m - 1.0f), 0.0f);
	const float along = fmaxf(fmaxf(part->south_m - 1.0f - north, north - part->north_m - 1.0f), 0.0f);
	return hypotf(aside, along) < (float)CITY_TREES_NEAR_M;
}

void city_light(double near_lat, double near_lon, const float sun[3], float constants[CITY_LIGHT_CONSTANTS])
{
	const float ground[3] = {
		(float)(cos(near_lat) * sin(near_lon)), (float)sin(near_lat), (float)(cos(near_lat) * cos(near_lon)) };
	// The sun's height there decides the daylight, as the ground's shader has it (src/shaders/globe.frag), and a
	// low sun's light is red.
	const float height = ground[0] * sun[0] + ground[1] * sun[1] + ground[2] * sun[2];
	const float daylight = eased(-0.10f, 0.22f, height);
	const float dusk = eased(-0.10f, 0.02f, height) * (1.0f - eased(0.02f, 0.30f, height));
	const float light[CITY_LIGHT_CONSTANTS] = {
		sun[0], sun[1], sun[2], daylight,
		ground[0], ground[1], ground[2], 1.0f - daylight,
		1.0f, 1.0f - 0.38f * dusk, 1.0f - 0.62f * dusk, (float)(CITY_EARTH_RADIUS_M / CITY_WINDOWS_TO_M),
	};
	memcpy(constants, light, sizeof light);
}
