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

// What reading a layer's features needs: whether it is the buildings' layer, how many units across a tile is in
// it, which of its keys are the three a building is made from, and how many values it holds.
typedef struct {
	bool building;
	uint32_t extent;
	uint32_t key_height;
	uint32_t key_min_height;
	uint32_t key_hide;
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
	};
	uint32_t key = 0;
	while (layer.at != layer.end) {
		Field field;
		if (!read_field(&layer, &field))
			return false;
		if (field.number == LAYER_NAME && field.wire == WIRE_BYTES) {
			facts->building = same_text(field.body, "building");
		} else if (field.number == LAYER_KEY && field.wire == WIRE_BYTES) {
			if (same_text(field.body, "render_height"))
				facts->key_height = key;
			else if (same_text(field.body, "render_min_height"))
				facts->key_min_height = key;
			else if (same_text(field.body, "hide_3d"))
				facts->key_hide = key;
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
	// What its walls and its roof take of a mesh.
	uint32_t vertices;
	uint32_t indices;
	// Its footprint times how high its roof is: the largest are kept when a tile holds more than a mesh has room
	// for.
	float size;
	bool kept;
} Building;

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
	// The most corners any building's outline has.
	uint32_t most_corners;
	// The metres to one of the tile's units, and the units from the tile's edge to its middle.
	double unit_m;
	double half;
	uint32_t tile_x;
	uint32_t tile_y;
	bool no_memory;
} Gathered;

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
			.tint = chance & 127,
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
	// A wall for each side of the ring, four vertices and two triangles each.
	Building *const building = &g->buildings[g->building_count - 1];
	building->rings++;
	building->vertices += 4 * kept;
	building->indices += 6 * kept;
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
	return building->vertices <= CITY_PART_VERTICES && building->indices <= CITY_PART_INDICES;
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

// Divides the buildings kept among the mesh's parts, in the order the tile has them, a new part where the next
// building is more than the last has room for. A building the last part of all has no room for isn't kept.
static void divide(CityMesh *mesh, Gathered *g)
{
	CityPart part = { 0, 0, 0, 0 };
	for (uint32_t i = 0; i < g->building_count; i++) {
		Building *const building = &g->buildings[i];
		if (!building->kept)
			continue;
		if (part.vertex_count + building->vertices > CITY_PART_VERTICES ||
			part.index_count + building->indices > CITY_PART_INDICES) {
			if (mesh->part_count == CITY_PARTS_MAX - 1) {
				building->kept = false;
				continue;
			}
			mesh->parts[mesh->part_count++] = part;
			part = (CityPart){
				.first_vertex = part.first_vertex + part.vertex_count,
				.first_index = part.first_index + part.index_count,
			};
		}
		part.vertex_count += building->vertices;
		part.index_count += building->indices;
	}
	if (part.vertex_count > 0)
		mesh->parts[mesh->part_count++] = part;
}

// A length as the mesh holds it, in eighths of a metre in 16 bits, no further than those reach.
static uint32_t eighths(float metres)
{
	const float most = 32767.0f / (float)CITY_UNITS_PER_METRE;
	const float least = -32768.0f / (float)CITY_UNITS_PER_METRE;
	const float held = !(metres > least) ? least : metres > most ? most : metres;
	return (uint32_t)(int32_t)lroundf(held * (float)CITY_UNITS_PER_METRE) & 0xFFFFu;
}

// A face's unit normal and its building's tint, as a vertex's third word holds them.
static uint32_t facing(float east, float north, float up, uint32_t tint)
{
	const uint32_t e = (uint32_t)(int32_t)lroundf(east * 127.0f) & 0xFFu;
	const uint32_t n = (uint32_t)(int32_t)lroundf(north * 127.0f) & 0xFFu;
	const uint32_t u = (uint32_t)(int32_t)lroundf(up * 127.0f) & 0xFFu;
	return e | (n << 8) | (u << 16) | ((tint & 0x7Fu) << 24);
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

// Fills the mesh's vertices and indices with the buildings kept. `order` has room for the most corners an outline
// has.
static void emit(CityMesh *mesh, const Gathered *g, uint32_t *order)
{
	// A wall's two triangles of its four vertices: counter-clockwise seen from outside.
	static const uint8_t wall_corners[6] = { 0, 3, 2, 0, 2, 1 };
	uint32_t made = 0;
	uint32_t drawn = 0;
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
				const uint32_t out = facing(-north / length, east / length, 0.0f, building->tint);
				uint32_t *const words = mesh->vertices + (size_t)made * CITY_VERTEX_WORDS;
				put_vertex(words, from, building->base_m, 0.0f, out);
				put_vertex(words + CITY_VERTEX_WORDS, to, building->base_m, length, out);
				put_vertex(words + 2 * CITY_VERTEX_WORDS, to, building->top_m, length, out);
				put_vertex(words + 3 * CITY_VERTEX_WORDS, from, building->top_m, 0.0f, out);
				for (uint32_t k = 0; k < 6; k++)
					mesh->indices[drawn++] = made + wall_corners[k];
				made += 4;
			}
		}
		// The roof lies over the whole outline, any holes in it roofed over too. Its triangles go the other way
		// round from the outline, which is clockwise seen from above.
		const Ring *const outline = &g->rings[building->first_ring];
		const Point *const corners = g->points + outline->first;
		const uint32_t up = facing(0.0f, 0.0f, 1.0f, building->tint);
		for (uint32_t c = 0; c < outline->count; c++) {
			put_vertex(
				mesh->vertices + (size_t)(made + c) * CITY_VERTEX_WORDS, corners[c], building->top_m, 0.0f, up);
			order[c] = outline->count - 1 - c;
		}
		roof_triangles(corners, order, outline->count, made, mesh->indices + drawn);
		drawn += 3 * (outline->count - 2);
		made += outline->count;
		mesh->buildings++;
		mesh->tallest_m = fmaxf(mesh->tallest_m, building->top_m);
	}
	mesh->vertex_count = made;
	mesh->index_count = drawn;
}

// Makes the mesh of what was gathered. False without memory, the mesh left empty.
static bool build(CityMesh *mesh, Gathered *g)
{
	if (!choose(g))
		return false;
	divide(mesh, g);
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
	if (vertices == 0)
		return true;
	uint32_t *const order = malloc((size_t)g->most_corners * sizeof *order);
	mesh->vertices = malloc((size_t)vertices * CITY_VERTEX_WORDS * sizeof *mesh->vertices);
	mesh->indices = malloc((size_t)indices * sizeof *mesh->indices);
	if (!order || !mesh->vertices || !mesh->indices) {
		free(order);
		city_mesh_free(mesh);
		return false;
	}
	emit(mesh, g, order);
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
	CityMesh *mesh, const uint8_t *tile, size_t tile_bytes, uint32_t x, uint32_t y, char why[CITY_WHY_MAX])
{
	memset(mesh, 0, sizeof *mesh);
	why[0] = 0;
	if (tile_bytes == 0)
		return true;
	// The tile is read through to its end, so one cut short is refused wherever its buildings lie in it.
	Bytes whole = { tile, tile + tile_bytes };
	Bytes layer = { tile, tile };
	LayerFacts facts = { .extent = EXTENT_USUAL };
	bool found = false;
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
		}
	}
	if (!found)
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
	};
	double *values = NULL;
	if (facts.value_count) {
		values = malloc((size_t)facts.value_count * sizeof *values);
		if (!values)
			return refuse(why, NO_MEMORY);
	}
	const char *reason = NULL;
	if (values && !read_values(layer, values, facts.value_count))
		reason = GARBLED;
	else if (!gather_layer(&gathered, layer, &facts, values))
		reason = gathered.no_memory ? NO_MEMORY : GARBLED;
	else if (!build(mesh, &gathered))
		reason = NO_MEMORY;
	free(values);
	free(gathered.points);
	free(gathered.rings);
	free(gathered.buildings);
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

void city_place(double tile_lat, double tile_lon, const double eye[3], double near_lat, double near_lon,
	float stands, float constants[CITY_PLACE_CONSTANTS])
{
	const double sin_lat = sin(tile_lat);
	const double cos_lat = cos(tile_lat);
	const double sin_lon = sin(tile_lon);
	const double cos_lon = cos(tile_lon);
	// Earth radii to one of the mesh's units, and the units to a radian along the ground.
	const double per_radian = (double)CITY_UNITS_PER_METRE * CITY_EARTH_RADIUS_M;
	const float unit = (float)(1.0 / per_radian);
	const float sink_over = (float)((CITY_NEAR_M - CITY_SINK_FROM_M) * CITY_UNITS_PER_METRE);
	const float place[CITY_PLACE_CONSTANTS] = {
		// The middle from the camera, and Earth radii to a unit.
		(float)(cos_lat * sin_lon - eye[0]), (float)(sin_lat - eye[1]), (float)(cos_lat * cos_lon - eye[2]), unit,
		// East there, and how much of their height the buildings stand at.
		(float)cos_lon, 0.0f, (float)-sin_lon, stands,
		// North, and metres to a unit.
		(float)(-sin_lat * sin_lon), (float)cos_lat, (float)(-sin_lat * cos_lon), 1.0f / (float)CITY_UNITS_PER_METRE,
		// Up, and how far the round ground has fallen away from the flat mesh, in units, a unit squared from the
		// middle: the square of the way there over twice the radius.
		(float)(cos_lat * sin_lon), (float)sin_lat, (float)(cos_lat * cos_lon), unit * 0.5f,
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
