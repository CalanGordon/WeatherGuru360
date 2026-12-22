// Checks of src/city.c, for tests/host_test.c to include after its own helpers: they use its check, near and
// app_log. The tiles are made here a byte at a time, as the server packs them: a protobuf message of layers, each
// of features, keys and values.

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../src/city.h"
#include "../src/tiles.h"

enum {
	// The units to a metre in the tile the meshes are checked on, and the most corners a ring given in metres has.
	CITY_TEST_UNITS = 2,
	CITY_TEST_CORNERS = 8,
	// The tile crowded past what a mesh has room for: a square of small buildings this many a side, each this many
	// of the tile's units a side and this many from the next, and a large one beyond them.
	CITY_TEST_CROWD = 95,
	CITY_TEST_SMALL = 20,
	CITY_TEST_PITCH = 40,
	CITY_TEST_LARGE_FROM = 3850,
	CITY_TEST_LARGE_TO = 4050,
};

static const double CITY_TEST_PI = 3.14159265358979323846;

// Bytes as they are written: a tile, or a part of one. From malloc, and grown as more are put.
typedef struct {
	uint8_t *bytes;
	size_t size;
	size_t room;
} CityTestBytes;

static void city_test_put_bytes(CityTestBytes *out, const void *bytes, size_t size)
{
	if (size == 0)
		return;
	if (out->size + size > out->room) {
		out->room = (out->size + size) * 2 + 64;
		out->bytes = realloc(out->bytes, out->room);
		if (!out->bytes)
			abort();
	}
	memcpy(out->bytes + out->size, bytes, size);
	out->size += size;
}

// A protobuf varint: seven bits to a byte, the low ones first, the top bit set on every byte but the last.
static void city_test_put_varint(CityTestBytes *out, uint64_t value)
{
	do {
		uint8_t byte = (uint8_t)(value & 0x7F);
		value >>= 7;
		if (value)
			byte |= 0x80;
		city_test_put_bytes(out, &byte, 1);
	} while (value);
}

// A signed number as protobuf's zigzag has it: 0, -1, 1, -2 and so on as 0, 1, 2, 3.
static uint64_t city_test_zigzag(int64_t value)
{
	return ((uint64_t)value << 1) ^ (value < 0 ? UINT64_MAX : 0);
}

// A field holding a whole number: its key, the field's number over the kind of field, 0, then the number.
static void city_test_put_number(CityTestBytes *out, uint32_t field, uint64_t value)
{
	city_test_put_varint(out, (uint64_t)field << 3);
	city_test_put_varint(out, value);
}

// A field holding bytes: its key, of kind 2, then how many bytes, then the bytes.
static void city_test_put_part(CityTestBytes *out, uint32_t field, const void *bytes, size_t size)
{
	city_test_put_varint(out, ((uint64_t)field << 3) | 2u);
	city_test_put_varint(out, size);
	city_test_put_bytes(out, bytes, size);
}

static void city_test_put_text(CityTestBytes *out, uint32_t field, const char *text)
{
	city_test_put_part(out, field, text, strlen(text));
}

// Adds a value to a layer: a message of one field, numbered by the kind of value. 2 is a float and 3 a double,
// written as the 4 or 8 bytes of `bits` with the low byte first; 4, 5 and 7 are whole numbers and 6 a zigzag one,
// written as a varint.
static void city_test_put_value(CityTestBytes *layer, uint32_t kind, uint64_t bits)
{
	CityTestBytes value = { NULL, 0, 0 };
	if (kind == 2 || kind == 3) {
		const uint32_t count = kind == 2 ? 4 : 8;
		city_test_put_varint(&value, ((uint64_t)kind << 3) | (kind == 2 ? 5u : 1u));
		for (uint32_t i = 0; i < count; i++) {
			const uint8_t byte = (uint8_t)(bits >> (8 * i));
			city_test_put_bytes(&value, &byte, 1);
		}
	} else {
		city_test_put_number(&value, kind, bits);
	}
	city_test_put_part(layer, 4, value.bytes, value.size);
	free(value.bytes);
}

static uint64_t city_test_float_bits(float value)
{
	uint32_t bits = 0;
	memcpy(&bits, &value, sizeof bits);
	return bits;
}

static uint64_t city_test_double_bits(double value)
{
	uint64_t bits = 0;
	memcpy(&bits, &value, sizeof bits);
	return bits;
}

// A feature's rings as they are written, and where the last corner written was: a corner is written as its step
// from the one before, and the steps carry on from a ring to the next.
typedef struct {
	CityTestBytes commands;
	int32_t x;
	int32_t y;
} CityTestPath;

// Adds a ring of `count` corners, an x and a y each in the tile's units, y growing southward: a move to the first,
// lines to all the others, and a close. An outline goes clockwise as a map shows it, north up; a hole the other
// way.
static void city_test_put_ring(CityTestPath *path, const int32_t *corners, uint32_t count)
{
	for (uint32_t i = 0; i < count; i++) {
		if (i == 0)
			city_test_put_varint(&path->commands, (1u << 3) | 1u);
		else if (i == 1)
			city_test_put_varint(&path->commands, ((uint64_t)(count - 1) << 3) | 2u);
		city_test_put_varint(&path->commands, city_test_zigzag((int64_t)corners[2 * i] - path->x));
		city_test_put_varint(&path->commands, city_test_zigzag((int64_t)corners[2 * i + 1] - path->y));
		path->x = corners[2 * i];
		path->y = corners[2 * i + 1];
	}
	city_test_put_varint(&path->commands, (1u << 3) | 7u);
}

// Adds a ring given in whole metres east and north of the middle of a tile of CITY_TEST_UNITS units a metre, whose
// middle is `middle` units from its west and north edges.
static void city_test_put_ring_m(CityTestPath *path, int32_t middle, const int32_t *metres, uint32_t count)
{
	int32_t corners[2 * CITY_TEST_CORNERS] = { 0 };
	const uint32_t held = count < (uint32_t)CITY_TEST_CORNERS ? count : (uint32_t)CITY_TEST_CORNERS;
	for (uint32_t i = 0; i < held; i++) {
		corners[2 * i] = middle + CITY_TEST_UNITS * metres[2 * i];
		corners[2 * i + 1] = middle - CITY_TEST_UNITS * metres[2 * i + 1];
	}
	city_test_put_ring(path, corners, held);
}

// Adds a feature to a layer: an id; its tags, pairs of a key's place among the layer's keys and a value's among
// its values; its kind, a polygon; and the path's rings. The path is then empty, for the next feature.
static void city_test_put_feature(
	CityTestBytes *layer, CityTestPath *path, const uint32_t *tags, uint32_t tag_count)
{
	CityTestBytes packed = { NULL, 0, 0 };
	CityTestBytes feature = { NULL, 0, 0 };
	for (uint32_t i = 0; i < tag_count; i++)
		city_test_put_varint(&packed, tags[i]);
	city_test_put_number(&feature, 1, 7);
	city_test_put_part(&feature, 2, packed.bytes, packed.size);
	city_test_put_number(&feature, 3, 3);
	city_test_put_part(&feature, 4, path->commands.bytes, path->commands.size);
	city_test_put_part(layer, 2, feature.bytes, feature.size);
	free(packed.bytes);
	free(feature.bytes);
	free(path->commands.bytes);
	*path = (CityTestPath){ .x = 0 };
}

// Adds a layer that isn't the buildings', though its name starts as theirs does and it holds an outline 50 m high.
static void city_test_put_decoy(CityTestBytes *tile)
{
	static const int32_t outline[] = { 100, 100, 300, 100, 300, 300, 100, 300 };
	static const uint32_t tags[] = { 0, 0 };
	CityTestBytes layer = { NULL, 0, 0 };
	CityTestPath path = { .x = 0 };
	city_test_put_text(&layer, 1, "buildings");
	city_test_put_ring(&path, outline, 4);
	city_test_put_feature(&layer, &path, tags, 2);
	city_test_put_text(&layer, 3, "render_height");
	city_test_put_value(&layer, 6, city_test_zigzag(50));
	city_test_put_number(&layer, 15, 2);
	city_test_put_part(tile, 3, layer.bytes, layer.size);
	free(layer.bytes);
}

// Adds the layer of buildings the checks are of, to a tile `extent` units across. Its features come before its
// keys and values, as the server's do, and its keys in an order of the test's own.
static void city_test_put_buildings(CityTestBytes *tile, uint32_t extent)
{
	// Rings in metres east and north of the tile's middle, an x and a y to a corner: an outline goes clockwise
	// seen from above, as the tiles wind them, and a hole the other way.
	static const int32_t square[] = { 40, 40, 40, 60, 60, 60, 60, 40 };
	static const int32_t ell[] = { -100, 20, -100, 50, -85, 50, -85, 35, -70, 35, -70, 20 };
	static const int32_t court[] = { 20, -80, 20, -40, 60, -40, 60, -80 };
	static const int32_t court_hole[] = { 35, -65, 45, -65, 45, -55, 35, -55 };
	// Two holes, the second the tile has being the one further east.
	static const int32_t yard[] = { -300, -300, -300, -240, -200, -240, -200, -300 };
	static const int32_t yard_west[] = { -290, -290, -260, -290, -260, -250, -290, -250 };
	static const int32_t yard_east[] = { -240, -285, -210, -285, -210, -255, -240, -255 };
	// One of its corners is there twice.
	static const int32_t unmapped[] = { -60, -60, -60, -50, -60, -50, -50, -50, -50, -60 };
	static const int32_t hidden[] = { 100, 100, 100, 120, 120, 120, 120, 100 };
	static const int32_t west_twin[] = { -140, -20, -140, -10, -130, -10, -130, -20 };
	static const int32_t east_twin[] = { -120, -20, -120, -10, -110, -10, -110, -20 };
	static const int32_t shed[] = { 0, 0, 0, 1, 1, 1, 1, 0 };
	// Tags, a key and a value to a pair. The keys: 0 colour, 1 render_min_height, 2 hide_3d, 3 render_height. The
	// values: 0 is 30, 1 is 5, 2 is true, 3 is 12.5, 4 is 18, 5 is -3, 6 is 40, 7 is 10, 8 is a colour, 9 is false.
	static const uint32_t square_tags[] = { 3, 0, 0, 8, 2, 9 };
	static const uint32_t ell_tags[] = { 3, 3, 1, 5 };
	static const uint32_t court_tags[] = { 3, 4 };
	static const uint32_t unmapped_tags[] = { 3, 1 };
	static const uint32_t hidden_tags[] = { 3, 0, 2, 2 };
	static const uint32_t twin_tags[] = { 3, 6, 1, 7 };
	static const uint32_t shed_tags[] = { 3, 0 };
	const int32_t middle = (int32_t)(extent / 2);
	CityTestBytes layer = { NULL, 0, 0 };
	CityTestBytes colour = { NULL, 0, 0 };
	CityTestPath path = { .x = 0 };

	city_test_put_text(&layer, 1, "building");
	city_test_put_ring_m(&path, middle, square, 4);
	city_test_put_feature(&layer, &path, square_tags, 6);
	city_test_put_ring_m(&path, middle, ell, 6);
	city_test_put_feature(&layer, &path, ell_tags, 4);
	city_test_put_ring_m(&path, middle, court, 4);
	city_test_put_ring_m(&path, middle, court_hole, 4);
	city_test_put_feature(&layer, &path, court_tags, 2);
	city_test_put_ring_m(&path, middle, yard, 4);
	city_test_put_ring_m(&path, middle, yard_west, 4);
	city_test_put_ring_m(&path, middle, yard_east, 4);
	city_test_put_feature(&layer, &path, square_tags, 6);
	city_test_put_ring_m(&path, middle, unmapped, 5);
	city_test_put_feature(&layer, &path, unmapped_tags, 2);
	city_test_put_ring_m(&path, middle, hidden, 4);
	city_test_put_feature(&layer, &path, hidden_tags, 4);
	city_test_put_ring_m(&path, middle, west_twin, 4);
	city_test_put_ring_m(&path, middle, east_twin, 4);
	city_test_put_feature(&layer, &path, twin_tags, 4);
	city_test_put_ring_m(&path, middle, shed, 4);
	city_test_put_feature(&layer, &path, shed_tags, 2);

	city_test_put_text(&layer, 3, "colour");
	city_test_put_text(&layer, 3, "render_min_height");
	city_test_put_text(&layer, 3, "hide_3d");
	city_test_put_text(&layer, 3, "render_height");
	city_test_put_value(&layer, 6, city_test_zigzag(30));
	city_test_put_value(&layer, 6, city_test_zigzag(5));
	city_test_put_value(&layer, 7, 1);
	city_test_put_value(&layer, 3, city_test_double_bits(12.5));
	city_test_put_value(&layer, 2, city_test_float_bits(18.0f));
	city_test_put_value(&layer, 6, city_test_zigzag(-3));
	city_test_put_value(&layer, 4, 40);
	city_test_put_value(&layer, 5, 10);
	city_test_put_text(&colour, 1, "#c8b8a0");
	city_test_put_part(&layer, 4, colour.bytes, colour.size);
	city_test_put_value(&layer, 7, 0);
	city_test_put_number(&layer, 5, extent);
	city_test_put_number(&layer, 15, 2);
	city_test_put_part(tile, 3, layer.bytes, layer.size);
	free(colour.bytes);
	free(layer.bytes);
}

// A vertex of a mesh, its lengths in metres.
typedef struct {
	float east;
	float north;
	float up;
	float along;
	// How high it is above its own building's ground.
	float own;
	int32_t normal_east;
	int32_t normal_north;
	int32_t normal_up;
	uint32_t tint;
} CityTestVertex;

// The vertex an index is of: the first, for an index of none.
static CityTestVertex city_test_vertex(const CityMesh *mesh, uint32_t index)
{
	const uint32_t held = index < mesh->vertex_count ? index : 0;
	const uint32_t *const words = mesh->vertices + (size_t)held * CITY_VERTEX_WORDS;
	const float unit = 1.0f / (float)CITY_UNITS_PER_METRE;
	// The third word: the way out of a wall, the height above the building's ground in two halves, and the tint,
	// which on a roof is -1 less the tint.
	const uint32_t own = ((words[2] >> 8) & 0x7Fu) | ((words[2] >> 16) & 0x7Fu) << 7;
	const int32_t last = (int8_t)(words[2] >> 24);
	const bool roof = last < 0;
	float out_east = 0.0f;
	float out_north = 0.0f;
	city_turn_out((int8_t)(words[2] & 0xFFu), &out_east, &out_north);
	const float size = hypotf(out_east, out_north);
	return (CityTestVertex){
		.east = (float)(int16_t)(words[0] & 0xFFFFu) * unit,
		.north = (float)(int16_t)(words[0] >> 16) * unit,
		.up = (float)(int16_t)(words[1] & 0xFFFFu) * unit,
		.along = (float)(int16_t)(words[1] >> 16) * unit,
		.own = ((float)own - (float)CITY_OWN_UNDER) * unit,
		.normal_east = roof ? 0 : (int32_t)lroundf(out_east / size * 127.0f),
		.normal_north = roof ? 0 : (int32_t)lroundf(out_north / size * 127.0f),
		.normal_up = roof ? 127 : 0,
		.tint = (uint32_t)(roof ? -last - 1 : last),
	};
}

// A part of a tile, in metres east and north of its middle.
typedef struct {
	float west;
	float south;
	float east;
	float north;
} CityTestBox;

static bool city_test_inside(CityTestVertex vertex, CityTestBox box)
{
	return vertex.east >= box.west && vertex.east <= box.east && vertex.north >= box.south &&
		vertex.north <= box.north;
}

// What a mesh holds in a box: the triangles with all three corners in it.
typedef struct {
	uint32_t roof_triangles;
	uint32_t wall_triangles;
	// The roofs' area, whichever way each triangle goes round, and whether every one goes counter-clockwise seen
	// from above.
	float roof_m2;
	bool roofs_wind_up;
	// The walls' triangles that go counter-clockwise seen from the side their normal points to, and those whose
	// normal points away from the box's middle.
	uint32_t walls_wound_out;
	uint32_t walls_facing_away;
	float lowest_m;
	float highest_m;
	float roof_lowest_m;
	// The furthest along a wall any vertex is.
	float longest_m;
	bool one_tint;
} CityTestFound;

static CityTestFound city_test_find(const CityMesh *mesh, CityTestBox box)
{
	CityTestFound found = { .roofs_wind_up = true, .one_tint = true, .lowest_m = 1e9f, .roof_lowest_m = 1e9f };
	if (mesh->vertex_count == 0)
		return found;
	const float middle_east = (box.west + box.east) / 2.0f;
	const float middle_north = (box.south + box.north) / 2.0f;
	bool tinted = false;
	uint32_t tint = 0;
	for (uint32_t i = 0; i + 2 < mesh->index_count; i += 3) {
		const CityTestVertex a = city_test_vertex(mesh, mesh->indices[i]);
		const CityTestVertex b = city_test_vertex(mesh, mesh->indices[i + 1]);
		const CityTestVertex c = city_test_vertex(mesh, mesh->indices[i + 2]);
		if (!city_test_inside(a, box) || !city_test_inside(b, box) || !city_test_inside(c, box))
			continue;
		const CityTestVertex corners[3] = { a, b, c };
		for (uint32_t k = 0; k < 3; k++) {
			found.lowest_m = fminf(found.lowest_m, corners[k].up);
			found.highest_m = fmaxf(found.highest_m, corners[k].up);
			found.longest_m = fmaxf(found.longest_m, corners[k].along);
			if (tinted && corners[k].tint != tint)
				found.one_tint = false;
			tint = corners[k].tint;
			tinted = true;
		}
		if (a.normal_up == 127 && b.normal_up == 127 && c.normal_up == 127) {
			// Twice the triangle's area as seen from above: over 0 where its corners go counter-clockwise.
			const float twice = (b.east - a.east) * (c.north - a.north) - (b.north - a.north) * (c.east - a.east);
			found.roof_triangles++;
			found.roof_m2 += fabsf(twice) / 2.0f;
			found.roofs_wind_up = found.roofs_wind_up && twice >= 0.0f;
			found.roof_lowest_m = fminf(fminf(found.roof_lowest_m, a.up), fminf(b.up, c.up));
		} else {
			// The side the triangle's corners go counter-clockwise seen from, east and north.
			const float face_east = (b.north - a.north) * (c.up - a.up) - (b.up - a.up) * (c.north - a.north);
			const float face_north = (b.up - a.up) * (c.east - a.east) - (b.east - a.east) * (c.up - a.up);
			const float out_east = (float)a.normal_east;
			const float out_north = (float)a.normal_north;
			found.wall_triangles++;
			if (face_east * out_east + face_north * out_north > 0.0f)
				found.walls_wound_out++;
			if ((a.east - middle_east) * out_east + (a.north - middle_north) * out_north > 0.0f)
				found.walls_facing_away++;
		}
	}
	return found;
}

// Whether a mesh is one that can be drawn: every index of a vertex it has, three to a triangle, and every tint
// 126 at most; its parts one after another through all of it, none larger than a part may be, and each one's
// indices of its own vertices, the last of them of trees and the rest of none; or nothing at all.
static bool city_test_sound(const CityMesh *mesh)
{
	if (mesh->vertex_count == 0 || mesh->index_count == 0)
		return mesh->vertex_count == 0 && mesh->index_count == 0 && !mesh->vertices && !mesh->indices &&
			mesh->part_count == 0;
	const uint32_t most = CITY_VERTICES_MAX + CITY_TREE_PARTS_MAX * CITY_TREES_A_PART * CITY_TREE_VERTICES;
	if (!mesh->vertices || !mesh->indices || mesh->index_count % 3 != 0 || mesh->vertex_count > most ||
		mesh->part_count == 0 || mesh->part_count > CITY_PARTS_MAX || mesh->tree_parts > mesh->part_count ||
		mesh->tree_parts > CITY_TREE_PARTS_MAX)
		return false;
	uint32_t vertices = 0;
	uint32_t indices = 0;
	for (uint32_t p = 0; p < mesh->part_count; p++) {
		const CityPart *const part = &mesh->parts[p];
		if (part->first_vertex != vertices || part->first_index != indices || part->vertex_count == 0 ||
			!city_part_holds(part->vertex_count, part->index_count) || part->index_count == 0 ||
			part->index_count % 3 != 0 || part->trees != (p >= mesh->part_count - mesh->tree_parts) ||
			part->vertex_count > mesh->vertex_count - vertices || part->index_count > mesh->index_count - indices)
			return false;
		// Every vertex of a part stands in the part's box, to the sixteenth of a metre a vertex is rounded by.
		for (uint32_t i = 0; i < part->vertex_count; i++) {
			const CityTestVertex vertex = city_test_vertex(mesh, part->first_vertex + i);
			if (vertex.east < part->west_m - 0.07f || vertex.east > part->east_m + 0.07f ||
				vertex.north < part->south_m - 0.07f || vertex.north > part->north_m + 0.07f ||
				vertex.up > part->top_m + 0.07f || vertex.up < part->bottom_m - 0.07f)
				return false;
		}
		for (uint32_t i = 0; i < part->index_count; i++) {
			const uint32_t index = mesh->indices[part->first_index + i];
			if (index < part->first_vertex || index - part->first_vertex >= part->vertex_count)
				return false;
		}
		vertices += part->vertex_count;
		indices += part->index_count;
	}
	if (vertices != mesh->vertex_count || indices != mesh->index_count)
		return false;
	for (uint32_t i = 0; i < mesh->vertex_count; i++) {
		// Neither half of a vertex's height over its building's ground is more than 7 bits.
		if (city_test_vertex(mesh, i).tint > 126u ||
			(mesh->vertices[(size_t)i * CITY_VERTEX_WORDS + 2] & 0x00808000u) != 0)
			return false;
	}
	return true;
}

// Whether the middle of the tile found for a place, degrees, is within half a tile of the place.
static bool city_test_tile_holds(double lat_degrees, double lon_degrees)
{
	const double lat = lat_degrees * CITY_TEST_PI / 180.0;
	const double lon = lon_degrees * CITY_TEST_PI / 180.0;
	uint32_t x = 0;
	uint32_t y = 0;
	city_tile_at(lat, lon, &x, &y);
	double middle_lat = 0.0;
	double middle_lon = 0.0;
	double width_m = 0.0;
	city_tile_middle(x, y, &middle_lat, &middle_lon, &width_m);
	const double half_m = width_m / 2.0 * 1.01;
	return width_m > 0.0 && fabs(lat - middle_lat) * CITY_EARTH_RADIUS_M <= half_m &&
		fabs(lon - middle_lon) * CITY_EARTH_RADIUS_M * cos(middle_lat) <= half_m;
}

static void city_test_check_grid(void)
{
	static const double places[][2] = {
		{ 40.7484, -73.9857 }, { 35.6895, 139.6917 }, { -33.8688, 151.2093 }, { 51.5074, -0.1278 },
		{ 64.1466, -21.9426 }, { -54.8019, -68.3030 }, { 0.0001, 0.0001 }, { 84.9, 179.99 },
	};
	uint32_t x = 0;
	uint32_t y = 0;
	city_tile_at(0.0001, 0.0001, &x, &y);
	check("city: a place just north and east of latitude 0, longitude 0 is in the tile north-east of the grid's middle",
		x == 8192 && y == 8191);
	city_tile_at(40.7484 * CITY_TEST_PI / 180.0, -73.9857 * CITY_TEST_PI / 180.0, &x, &y);
	check("city: midtown Manhattan is in column 4824, row 6157", x == 4824 && y == 6157);
	city_tile_at(1.55, -4.0, &x, &y);
	const bool north_west = x == 0 && y == 0;
	city_tile_at(-1.55, 4.0, &x, &y);
	check("city: a place past the grid's edges is given the nearest tile of it",
		north_west && x == 16383 && y == 16383);

	bool held = true;
	for (uint32_t i = 0; i < sizeof places / sizeof places[0]; i++)
		held = held && city_test_tile_holds(places[i][0], places[i][1]);
	check("city: the middle of the tile found for a place is within half a tile of the place", held);

	double lat = 0.0;
	double lon = 0.0;
	double width_m = 0.0;
	city_tile_middle(8192, 8192, &lat, &lon, &width_m);
	check("city: a tile at the equator is 2,446 m wide, and the one south-east of the grid's middle lies so",
		near((float)width_m, 2446.0f, 1.0f) && lat < 0.0 && lat > -0.001 && lon > 0.0 && lon < 0.001);
	city_tile_at(60.0 * CITY_TEST_PI / 180.0, 0.0, &x, &y);
	city_tile_middle(x, y, &lat, &lon, &width_m);
	check("city: a tile at 60 degrees north is half as wide", near((float)width_m, 1223.0f, 2.0f));
}

static void city_test_check_meshes(void)
{
	// A tile over New York, of a row where a tile is within 2 cm of a whole number of metres wide, and as many
	// units across as make CITY_TEST_UNITS of them a metre: so a corner given in metres is that many from the
	// tile's middle to within a millimetre or two, and the mesh's eighths of a metre hold it as it was given.
	const uint32_t x = 4824;
	const uint32_t y = 6153;
	double lat = 0.0;
	double lon = 0.0;
	double width_m = 0.0;
	city_tile_middle(x, y, &lat, &lon, &width_m);
	const uint32_t extent = CITY_TEST_UNITS * (uint32_t)lround(width_m);
	CityTestBytes tile = { NULL, 0, 0 };
	city_test_put_decoy(&tile);
	const size_t decoy_bytes = tile.size;
	city_test_put_buildings(&tile, extent);

	CityMesh mesh;
	char why[CITY_WHY_MAX];
	const bool made = city_mesh_make(&mesh, tile.bytes, tile.size, x, y, NULL, why);
	app_log("city: the test's tile, %u bytes, %u units across: %u buildings, %u vertices, %u indices, the tallest "
		"%.1f m%s%s", (unsigned)tile.size, (unsigned)extent, (unsigned)mesh.buildings, (unsigned)mesh.vertex_count,
		(unsigned)mesh.index_count, (double)mesh.tallest_m, made ? "" : ": ", made ? "" : why);
	check("city: a tile's outlines become buildings, but the hidden one, the one too small and another layer's",
		made && mesh.buildings == 7 && mesh.left_out == 0 && near(mesh.tallest_m, 40.0f, 0.001f));
	check("city: a building is four vertices and two triangles a wall, and a vertex a corner of its roof or a hole's",
		mesh.vertex_count == 210 && mesh.index_count == 354);
	check("city: every index is of a vertex the mesh has, and every tint is 126 at most",
		mesh.index_count > 0 && city_test_sound(&mesh));

	const CityTestFound all = city_test_find(&mesh, (CityTestBox){ -4000.0f, -4000.0f, 4000.0f, 4000.0f });
	check("city: every wall's corners go counter-clockwise seen from the side its normal points to",
		all.wall_triangles == 84 && all.walls_wound_out == 84);
	check("city: every roof's corners go counter-clockwise seen from above, and the roofs cover what the outlines do "
		"less their holes",
		all.roof_triangles == 34 && all.roofs_wind_up && near(all.roof_m2, 6775.0f, 1.0f) &&
		near(mesh.roof_m2, 6775.0f, 1.0f));

	const CityTestFound square = city_test_find(&mesh, (CityTestBox){ 39.0f, 39.0f, 61.0f, 61.0f });
	check("city: a square's four walls face away from its middle",
		square.wall_triangles == 8 && square.walls_facing_away == 8 && square.walls_wound_out == 8);
	check("city: its roof is at the 30 m the tile gives it, and covers its 400 m2",
		square.roof_triangles == 2 && near(square.roof_lowest_m, 30.0f, 0.001f) &&
		near(square.highest_m, 30.0f, 0.001f) && near(square.roof_m2, 400.0f, 0.5f));
	check("city: its walls stand on the ground, each 20 m along, and it is of one tint",
		near(square.lowest_m, 0.0f, 0.001f) && near(square.longest_m, 20.0f, 0.01f) && square.one_tint);

	const CityTestFound ell = city_test_find(&mesh, (CityTestBox){ -101.0f, 19.0f, -69.0f, 51.0f });
	check("city: an L's roof covers the L and none of its notch",
		ell.roof_triangles == 4 && ell.roofs_wind_up && near(ell.roof_m2, 675.0f, 0.5f));
	check("city: a height given as a double is taken, and a start below the ground is the ground",
		ell.wall_triangles == 12 && near(ell.highest_m, 12.5f, 0.001f) && near(ell.lowest_m, 0.0f, 0.001f));

	const CityTestFound court = city_test_find(&mesh, (CityTestBox){ 19.0f, -81.0f, 61.0f, -39.0f });
	const CityTestFound hole = city_test_find(&mesh, (CityTestBox){ 34.0f, -66.0f, 46.0f, -54.0f });
	check("city: a building with a hole has walls round both and a roof round the hole, at a height given as a float",
		court.wall_triangles == 16 && court.roof_triangles == 8 && court.roofs_wind_up &&
		near(court.roof_m2, 1500.0f, 0.5f) &&
		near(court.highest_m, 18.0f, 0.001f));
	check("city: the walls round a hole face into the hole, and no roof lies over it",
		hole.wall_triangles == 8 && hole.walls_facing_away == 0 && hole.walls_wound_out == 8 &&
		hole.roof_triangles == 0);

	const CityTestFound yard = city_test_find(&mesh, (CityTestBox){ -301.0f, -301.0f, -199.0f, -239.0f });
	const CityTestFound yard_west = city_test_find(&mesh, (CityTestBox){ -291.0f, -291.0f, -259.0f, -249.0f });
	const CityTestFound yard_east = city_test_find(&mesh, (CityTestBox){ -241.0f, -286.0f, -209.0f, -254.0f });
	check("city: a building with two holes has a roof round both, two triangles fewer than the ring through them has "
		"corners",
		yard.wall_triangles == 24 && yard.roof_triangles == 14 && yard.roofs_wind_up &&
		near(yard.roof_m2, 3900.0f, 1.0f) && yard_west.roof_triangles == 0 && yard_east.roof_triangles == 0);
	check("city: every hole of the tile's is counted, and cut out of its roof", mesh.holes == 3 && mesh.holes_cut == 3);

	const CityTestFound unmapped = city_test_find(&mesh, (CityTestBox){ -61.0f, -61.0f, -49.0f, -49.0f });
	check("city: a building of the height the tiles give the unmapped gets one from its size, 4 to 13 m and not 5",
		unmapped.roof_triangles == 2 && unmapped.highest_m > 5.25f && unmapped.highest_m <= 13.0f &&
		near(unmapped.lowest_m, 0.0f, 0.001f));
	check("city: a corner an outline has twice is one corner", unmapped.wall_triangles == 8);

	const CityTestFound hidden = city_test_find(&mesh, (CityTestBox){ 99.0f, 99.0f, 121.0f, 121.0f });
	const CityTestFound shed = city_test_find(&mesh, (CityTestBox){ -1.0f, -1.0f, 2.0f, 2.0f });
	check("city: an outline marked hidden makes nothing, nor does one of a square metre",
		made && hidden.wall_triangles + hidden.roof_triangles + shed.wall_triangles + shed.roof_triangles == 0);

	const CityTestFound west = city_test_find(&mesh, (CityTestBox){ -141.0f, -21.0f, -129.0f, -9.0f });
	const CityTestFound east = city_test_find(&mesh, (CityTestBox){ -121.0f, -21.0f, -109.0f, -9.0f });
	check("city: two outlines in one feature are two buildings, each from the 10 m to the 40 m the feature gives",
		west.wall_triangles == 8 && west.roof_triangles == 2 && east.wall_triangles == 8 && east.roof_triangles == 2 &&
		near(west.lowest_m, 10.0f, 0.001f) && near(west.highest_m, 40.0f, 0.001f) &&
		near(east.lowest_m, 10.0f, 0.001f) && near(east.highest_m, 40.0f, 0.001f));
	city_mesh_free(&mesh);
	check("city: a mesh freed is empty", !mesh.vertices && !mesh.indices && mesh.vertex_count == 0);

	// A tile of no bytes, one with no layer of buildings, and bytes that are no tile: the start of a gzip file,
	// which is what the server sends before it is unpacked.
	static const uint8_t gzipped[] = { 0x1F, 0x8B, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03 };
	const bool nothing = city_mesh_make(&mesh, tile.bytes, 0, x, y, NULL, why);
	const bool nothing_empty = city_test_sound(&mesh) && mesh.vertex_count == 0 && mesh.buildings == 0;
	city_mesh_free(&mesh);
	const bool decoy = city_mesh_make(&mesh, tile.bytes, decoy_bytes, x, y, NULL, why);
	const bool decoy_empty = city_test_sound(&mesh) && mesh.vertex_count == 0 && mesh.buildings == 0;
	city_mesh_free(&mesh);
	check("city: a tile of no bytes, and one with no layer of buildings, make an empty mesh",
		nothing && nothing_empty && decoy && decoy_empty);
	why[0] = 0;
	const bool unpacked = city_mesh_make(&mesh, gzipped, sizeof gzipped, x, y, NULL, why);
	check("city: bytes that are no tile are refused with a reason, and make nothing",
		!unpacked && why[0] != 0 && city_test_sound(&mesh) && mesh.vertex_count == 0);
	city_mesh_free(&mesh);

	// The tile cut short at every length, each in memory of just that size, so a read past the end is a read
	// past what malloc gave. Only a cut at a layer's end leaves a whole tile: before both, between them, after.
	uint32_t whole = 0;
	uint32_t refused = 0;
	bool sound = true;
	for (size_t size = 0; size <= tile.size; size++) {
		uint8_t *const cut = malloc(size ? size : 1);
		if (!cut)
			abort();
		if (size)
			memcpy(cut, tile.bytes, size);
		CityMesh part;
		char reason[CITY_WHY_MAX];
		if (city_mesh_make(&part, cut, size, x, y, NULL, reason)) {
			whole++;
			sound = sound && city_test_sound(&part);
		} else {
			refused++;
			sound = sound && reason[0] != 0 && city_test_sound(&part) && part.vertex_count == 0;
		}
		city_mesh_free(&part);
		free(cut);
	}
	check("city: a tile cut short anywhere is refused with a reason or makes a mesh that can be drawn", sound);
	check("city: only a tile cut at the end of a layer is taken for a whole one",
		whole == 3 && refused == tile.size - 2);
	free(tile.bytes);
}

// A tile of more buildings than a mesh has room for: 9,025 small ones in a feature, 20 vertices each, and after
// them, in a feature of its own, a large one.
static void city_test_check_crowd(void)
{
	static const int32_t large[] = {
		CITY_TEST_LARGE_FROM, CITY_TEST_LARGE_FROM, CITY_TEST_LARGE_TO, CITY_TEST_LARGE_FROM,
		CITY_TEST_LARGE_TO, CITY_TEST_LARGE_TO, CITY_TEST_LARGE_FROM, CITY_TEST_LARGE_TO,
	};
	// The one key is render_height, and the values 10 and 100.
	static const uint32_t small_tags[] = { 0, 0 };
	static const uint32_t large_tags[] = { 0, 1 };
	CityTestBytes tile = { NULL, 0, 0 };
	CityTestBytes layer = { NULL, 0, 0 };
	CityTestPath path = { .x = 0 };
	city_test_put_text(&layer, 1, "building");
	for (int32_t row = 0; row < CITY_TEST_CROWD; row++) {
		for (int32_t column = 0; column < CITY_TEST_CROWD; column++) {
			const int32_t west = 8 + CITY_TEST_PITCH * column;
			const int32_t north = 8 + CITY_TEST_PITCH * row;
			const int32_t corners[] = {
				west, north, west + CITY_TEST_SMALL, north,
				west + CITY_TEST_SMALL, north + CITY_TEST_SMALL, west, north + CITY_TEST_SMALL,
			};
			city_test_put_ring(&path, corners, 4);
		}
	}
	city_test_put_feature(&layer, &path, small_tags, 2);
	city_test_put_ring(&path, large, 4);
	city_test_put_feature(&layer, &path, large_tags, 2);
	city_test_put_text(&layer, 3, "render_height");
	city_test_put_value(&layer, 6, city_test_zigzag(10));
	city_test_put_value(&layer, 6, city_test_zigzag(100));
	city_test_put_part(&tile, 3, layer.bytes, layer.size);
	free(layer.bytes);

	// A tile at the equator, 4,096 units across as its layer doesn't say otherwise.
	const uint32_t x = 8192;
	const uint32_t y = 8192;
	double lat = 0.0;
	double lon = 0.0;
	double width_m = 0.0;
	city_tile_middle(x, y, &lat, &lon, &width_m);
	const float unit_m = (float)(width_m / 4096.0);
	CityMesh mesh;
	char why[CITY_WHY_MAX];
	const bool made = city_mesh_make(&mesh, tile.bytes, tile.size, x, y, NULL, why);
	app_log("city: the crowded tile, %u bytes: %u buildings, %u left out, %u vertices%s%s", (unsigned)tile.size,
		(unsigned)mesh.buildings, (unsigned)mesh.left_out, (unsigned)mesh.vertex_count, made ? "" : ": ",
		made ? "" : why);
	// The large one's 20 vertices, then as many small ones as the rest has room for.
	const uint32_t all = CITY_TEST_CROWD * CITY_TEST_CROWD + 1;
	const uint32_t kept = 1 + (CITY_VERTICES_MAX - 20) / 20;
	check("city: a tile of more buildings than a mesh has room for fills the mesh, and the rest are counted",
		made && city_test_sound(&mesh) && mesh.vertex_count == 20 * kept && mesh.buildings == kept &&
		mesh.left_out == all - kept && mesh.left_out > 0);
	// A part holds this many of them, 20 vertices and 30 indices each.
	const uint32_t to_a_part = CITY_PART_VERTICES / 20;
	check("city: a mesh of more vertices than 16 bits count is in parts, each full but the last",
		made && mesh.part_count == (kept + to_a_part - 1) / to_a_part && mesh.part_count > 1 &&
		mesh.parts[0].vertex_count == 20 * to_a_part && mesh.parts[0].index_count == 30 * to_a_part &&
		mesh.parts[1].first_vertex == 20 * to_a_part);
	const CityTestBox box = {
		.west = (float)(CITY_TEST_LARGE_FROM - 2048) * unit_m - 1.0f,
		.south = -(float)(CITY_TEST_LARGE_TO - 2048) * unit_m - 1.0f,
		.east = (float)(CITY_TEST_LARGE_TO - 2048) * unit_m + 1.0f,
		.north = -(float)(CITY_TEST_LARGE_FROM - 2048) * unit_m + 1.0f,
	};
	const CityTestFound found = city_test_find(&mesh, box);
	const float side_m = (float)(CITY_TEST_LARGE_TO - CITY_TEST_LARGE_FROM) * unit_m;
	check("city: the largest building is kept, though the tile holds it last",
		near(mesh.tallest_m, 100.0f, 0.001f) && found.wall_triangles == 8 && found.roof_triangles == 2 &&
		near(found.roof_lowest_m, 100.0f, 0.001f) && near(found.roof_m2, side_m * side_m, 40.0f));
	city_mesh_free(&mesh);
	free(tile.bytes);
}

// The lowest and the highest of a mesh's vertices in a box, and of how high each is above its building's ground;
// and the lowest of its roofs' vertices.
typedef struct {
	float lowest_m;
	float highest_m;
	float own_lowest_m;
	float own_highest_m;
	float roof_lowest_m;
	uint32_t vertices;
} CityTestHeights;

static CityTestHeights city_test_heights(const CityMesh *mesh, CityTestBox box)
{
	CityTestHeights found = { 1e9f, -1e9f, 1e9f, -1e9f, 1e9f, 0 };
	for (uint32_t i = 0; i < mesh->vertex_count; i++) {
		const CityTestVertex vertex = city_test_vertex(mesh, i);
		if (!city_test_inside(vertex, box))
			continue;
		found.lowest_m = fminf(found.lowest_m, vertex.up);
		found.highest_m = fmaxf(found.highest_m, vertex.up);
		found.own_lowest_m = fminf(found.own_lowest_m, vertex.own);
		found.own_highest_m = fmaxf(found.own_highest_m, vertex.own);
		if (vertex.normal_up == 127)
			found.roof_lowest_m = fminf(found.roof_lowest_m, vertex.up);
		found.vertices++;
	}
	return found;
}

// The land under tile x, y as the app gives it to the mesh's maker, `base_m` high at the tile's middle and
// rising by `slope` to the east: `heights` has room for CITY_GROUND_SIDE squared.
static CityGround city_test_slope(uint32_t x, uint32_t y, float base_m, float slope, float *heights)
{
	const double pi = 3.14159265358979323846;
	const double cell = pi / (8192.0 * 32.0);
	double lat = 0.0;
	double lon = 0.0;
	double width_m = 0.0;
	city_tile_middle(x, y, &lat, &lon, &width_m);
	int64_t first_row = 0;
	int64_t first_column = 0;
	CityGround ground = { .heights = heights, .cell = cell };
	city_ground_cells(x, y, cell, &first_row, &first_column, &ground.rows, &ground.columns);
	ground.north = pi / 2.0 - (double)first_row * cell;
	ground.west = -pi + (double)first_column * cell;
	for (uint32_t j = 0; j < ground.rows; j++) {
		for (uint32_t i = 0; i < ground.columns; i++) {
			const double east_m = (ground.west + (double)i * cell - lon) * CITY_EARTH_RADIUS_M * cos(lat);
			heights[j * ground.columns + i] = base_m + slope * (float)east_m;
		}
	}
	return ground;
}

static void city_test_check_land(void)
{
	// A cell of the land whose corners aren't on one plane: north-west 0 m, north-east 10, south-west 20 and
	// south-east 100. The ground's two triangles meet along the line from the north-east to the south-west.
	const float corners[4] = { 0.0f, 10.0f, 20.0f, 100.0f };
	const CityGround cell = { .heights = corners, .rows = 2, .columns = 2, .north = 0.5, .west = 1.0, .cell = 0.001 };
	check("city: the land between a cell's corners is its two triangles', not a curve through all four",
		near(city_ground_at(&cell, 0.5 - 0.00025, 1.0 + 0.00025), 7.5f, 1e-3f) &&
			near(city_ground_at(&cell, 0.5 - 0.00075, 1.0 + 0.00075), 57.5f, 1e-3f) &&
			near(city_ground_at(&cell, 0.5 - 0.0005, 1.0 + 0.0005), 15.0f, 1e-3f));
	check("city: at its corners the land is the corners', and past its edge its edge's",
		near(city_ground_at(&cell, 0.5, 1.0), 0.0f, 1e-4f) && near(city_ground_at(&cell, 0.499, 1.001), 100.0f, 1e-3f) &&
			near(city_ground_at(&cell, 0.6, 1.001), 10.0f, 1e-3f) && near(city_ground_at(&cell, 0.4, 0.9), 20.0f, 1e-3f));
	// That is how the ground is drawn: the first cell's two triangles both have its north-east and its south-west.
	static uint16_t indices[TILE_INDICES];
	tile_grid_indices(indices);
	const uint16_t north_east = 1;
	const uint16_t south_west = TILE_SEGMENTS + 1;
	bool along = true;
	for (uint32_t triangle = 0; triangle < 2; triangle++) {
		const uint16_t *const three = indices + triangle * 3;
		along = along && (three[0] == north_east || three[1] == north_east || three[2] == north_east) &&
			(three[0] == south_west || three[1] == south_west || three[2] == south_west);
	}
	check("city: and the ground's own triangles meet along that line", along);

	// The way out of a wall, as one number of a vertex's: all the way round, it comes back within a degree or so.
	float worst = 0.0f;
	for (int32_t degrees = -180; degrees < 180; degrees += 3) {
		const float angle = (float)degrees * 3.14159265f / 180.0f;
		float east = 0.0f;
		float north = 0.0f;
		city_turn_out(city_turn(cosf(angle), sinf(angle)), &east, &north);
		const float size = hypotf(east, north);
		worst = fmaxf(worst, hypotf(east / size - cosf(angle), north / size - sinf(angle)));
	}
	check("city: a wall's way out is kept in a byte to within a degree and a half", worst < 0.026f);
	check("city: east, north, west and south are kept as they are",
		city_turn(1.0f, 0.0f) == 0 && abs(city_turn(-1.0f, 0.0f)) == 127 && city_turn(0.0f, -1.0f) == -city_turn(0.0f, 1.0f));

	// The checks' buildings on land 500 m high at the tile's middle that rises 1 m in 10 to the east.
	const uint32_t x = 4824;
	const uint32_t y = 6153;
	double lat = 0.0;
	double lon = 0.0;
	double width_m = 0.0;
	city_tile_middle(x, y, &lat, &lon, &width_m);
	static float heights[CITY_GROUND_SIDE * CITY_GROUND_SIDE];
	CityGround slope = city_test_slope(x, y, 500.0f, 0.1f, heights);
	const double tile_north = atan(sinh(3.14159265358979323846 * (1.0 - 2.0 * (double)y / 16384.0)));
	const double tile_south = atan(sinh(3.14159265358979323846 * (1.0 - 2.0 * ((double)y + 1.0) / 16384.0)));
	const double tile_west = (double)x / 16384.0 * 2.0 * 3.14159265358979323846 - 3.14159265358979323846;
	check("city: the land under a tile is given at the corners of the ground's cells, with two more all round",
		slope.columns == 37 && slope.rows > 20 && slope.rows <= 38 &&
			near((float)((tile_west - slope.west) / slope.cell), 2.0f, 1e-3f) &&
			slope.north - tile_north >= 2.0 * slope.cell && slope.north - tile_north < 3.0 * slope.cell &&
			tile_south - (slope.north - (double)(slope.rows - 1) * slope.cell) >= 2.0 * slope.cell);

	const uint32_t extent = CITY_TEST_UNITS * (uint32_t)lround(width_m);
	CityTestBytes tile = { NULL, 0, 0 };
	city_test_put_buildings(&tile, extent);
	CityMesh mesh;
	char why[CITY_WHY_MAX];
	bool made = city_mesh_make(&mesh, tile.bytes, tile.size, x, y, &slope, why);
	check("city: buildings on a slope are as many as on the level, and sound",
		made && mesh.buildings == 7 && mesh.vertex_count == 210 && mesh.index_count == 354 && city_test_sound(&mesh));
	check("city: a mesh's heights are from the land's at its tile's middle", made && near(mesh.ground_m, 500.0f, 0.01f));
	// The square is from 40 m to 60 m east, where the land is 4 m to 6 m over the middle's, and 30 m high.
	const CityTestHeights square = city_test_heights(&mesh, (CityTestBox){ 39.0f, 39.0f, 61.0f, 61.0f });
	app_log("city: on the slope the square's vertices are from %.2f m to %.2f m, and from %.2f m to %.2f m over its "
		"own ground", (double)square.lowest_m, (double)square.highest_m, (double)square.own_lowest_m,
		(double)square.own_highest_m);
	check("city: a building's roof is level, at its height over the land between its corners",
		made && near(square.roof_lowest_m, 35.0f, 0.07f) && near(square.highest_m, 35.0f, 0.07f));
	check("city: each wall's foot is 2 m under the land at its own corner",
		made && near(square.lowest_m, 2.0f, 0.07f) && near(square.own_lowest_m, -3.0f, 0.07f));
	check("city: a vertex knows how high it is over its own building's ground",
		made && near(square.own_highest_m, 30.0f, 0.07f));
	// The west twin starts 10 m over its ground, which is 13.5 m under the middle's, and ends 40 m over it.
	const CityTestHeights twin = city_test_heights(&mesh, (CityTestBox){ -141.0f, -21.0f, -129.0f, -9.0f });
	check("city: a building that starts above its ground starts level",
		made && near(twin.lowest_m, -3.5f, 0.07f) && near(twin.highest_m, 26.5f, 0.07f) &&
			near(twin.own_lowest_m, 10.0f, 0.07f) && near(twin.own_highest_m, 40.0f, 0.07f));
	check("city: the mesh knows its lowest foot and its highest roof, and a part its own",
		made && mesh.lowest_m < -20.0f && near(mesh.highest_m, 35.0f, 0.07f) && mesh.part_count == 1 &&
			near(mesh.parts[0].bottom_m, mesh.lowest_m, 1e-3f) && near(mesh.parts[0].top_m, mesh.highest_m, 1e-3f));
	city_mesh_free(&mesh);

	// On land as steep as 1 in 1, the L, 12.5 m high and 30 m wide, would have its roof under the land at its
	// east end, 15 m over the land between its corners: it stands as much higher as has its roof clear that.
	slope = city_test_slope(x, y, 500.0f, 1.0f, heights);
	made = city_mesh_make(&mesh, tile.bytes, tile.size, x, y, &slope, why);
	const CityTestHeights ell = city_test_heights(&mesh, (CityTestBox){ -101.0f, 19.0f, -69.0f, 51.0f });
	check("city: on a steep slope a low building's roof clears the land at its highest corner",
		made && near(ell.roof_lowest_m, -67.5f, 0.07f) && near(ell.lowest_m, -102.0f, 0.07f) && city_test_sound(&mesh));
	city_mesh_free(&mesh);
	free(tile.bytes);
}

// Adds a value that is a word to a layer.
static void city_test_put_word(CityTestBytes *layer, const char *word)
{
	CityTestBytes value = { NULL, 0, 0 };
	city_test_put_text(&value, 1, word);
	city_test_put_part(layer, 4, value.bytes, value.size);
	free(value.bytes);
}

// Ends a layer of woods and parks and adds it to a tile. The keys: 0 class, 1 a name, 2 subclass. The values: 0
// wood, 1 forest, 2 grass, 3 park, 4 meadow, 5 the number 7, 6 a name that is a kind of place's too.
static void city_test_end_land(CityTestBytes *tile, CityTestBytes *layer, uint32_t extent)
{
	city_test_put_text(layer, 3, "class");
	city_test_put_text(layer, 3, "name");
	city_test_put_text(layer, 3, "subclass");
	city_test_put_word(layer, "wood");
	city_test_put_word(layer, "forest");
	city_test_put_word(layer, "grass");
	city_test_put_word(layer, "park");
	city_test_put_word(layer, "meadow");
	city_test_put_value(layer, 5, 7);
	city_test_put_word(layer, "forest");
	city_test_put_number(layer, 5, extent);
	city_test_put_number(layer, 15, 2);
	city_test_put_part(tile, 3, layer->bytes, layer->size);
	free(layer->bytes);
	*layer = (CityTestBytes){ NULL, 0, 0 };
}

// The places the trees' checks are of, in metres east and north of the tile's middle: a wood with a clearing in
// it and a house, a park, a meadow, and a wood that runs out past the tile's east edge.
static const int32_t city_test_wood[] = { -300, 20, -300, 300, -20, 300, -20, 20 };
static const int32_t city_test_clearing[] = { -120, 200, -60, 200, -60, 260, -120, 260 };
static const int32_t city_test_house[] = { -200, 100, -200, 140, -160, 140, -160, 100 };
static const int32_t city_test_park[] = { 100, -400, 100, -100, 500, -100, 500, -400 };
static const int32_t city_test_meadow[] = { 100, 100, 100, 300, 300, 300, 300, 100 };

// Adds the trees' tile's layers: a building, and the woods and parks. `edge_m` is how far east of the middle the
// tile ends, in whole metres.
static void city_test_put_land(CityTestBytes *tile, uint32_t extent, int32_t edge_m)
{
	static const uint32_t house_tags[] = { 0, 0 };
	static const uint32_t wood_tags[] = { 0, 0, 2, 1 };
	static const uint32_t park_tags[] = { 2, 3, 0, 2 };
	static const uint32_t meadow_tags[] = { 0, 2, 2, 4 };
	// A field whose name is a wood's word and whose number is no word: neither plants anything.
	static const uint32_t named_tags[] = { 1, 6, 0, 5 };
	const int32_t past_edge[] = { edge_m - 50, -50, edge_m - 50, 50, edge_m + 200, 50, edge_m + 200, -50 };
	const int32_t middle = (int32_t)(extent / 2);
	CityTestPath path = { .x = 0 };
	CityTestBytes layer = { NULL, 0, 0 };
	city_test_put_text(&layer, 1, "building");
	city_test_put_ring_m(&path, middle, city_test_house, 4);
	city_test_put_feature(&layer, &path, house_tags, 2);
	city_test_put_text(&layer, 3, "render_height");
	city_test_put_value(&layer, 6, city_test_zigzag(30));
	city_test_put_number(&layer, 5, extent);
	city_test_put_number(&layer, 15, 2);
	city_test_put_part(tile, 3, layer.bytes, layer.size);
	free(layer.bytes);

	layer = (CityTestBytes){ NULL, 0, 0 };
	city_test_put_text(&layer, 1, "landcover");
	city_test_put_ring_m(&path, middle, city_test_wood, 4);
	city_test_put_ring_m(&path, middle, city_test_clearing, 4);
	city_test_put_feature(&layer, &path, wood_tags, 4);
	city_test_put_ring_m(&path, middle, city_test_park, 4);
	city_test_put_feature(&layer, &path, park_tags, 4);
	city_test_put_ring_m(&path, middle, city_test_meadow, 4);
	city_test_put_feature(&layer, &path, meadow_tags, 4);
	city_test_put_ring_m(&path, middle, city_test_meadow, 4);
	city_test_put_feature(&layer, &path, named_tags, 4);
	city_test_put_ring_m(&path, middle, past_edge, 4);
	city_test_put_feature(&layer, &path, wood_tags, 4);
	city_test_end_land(tile, &layer, extent);
}

// A tree of a mesh as its seven vertices have it: where it stands, how high its top is over the land at the
// tile's middle and over its own ground, how wide its crown is, and whether the seven are a tree's.
typedef struct {
	float east;
	float north;
	float top_m;
	float height;
	float radius;
	uint32_t tint;
	bool sound;
} CityTestTree;

static uint32_t city_test_first_tree(const CityMesh *mesh)
{
	return mesh->tree_parts ? mesh->parts[mesh->part_count - mesh->tree_parts].first_vertex : mesh->vertex_count;
}

static CityTestTree city_test_tree(const CityMesh *mesh, uint32_t number)
{
	const uint32_t first = city_test_first_tree(mesh) + number * CITY_TREE_VERTICES;
	const CityTestVertex under = city_test_vertex(mesh, first);
	const CityTestVertex top = city_test_vertex(mesh, first + CITY_TREE_VERTICES - 1);
	CityTestTree tree = {
		.east = top.east, .north = top.north, .top_m = top.up, .height = -top.along, .tint = top.tint,
	};
	// The top and the point under it are one over the other and face up, as a roof does; the top is as high over
	// the tree's ground as the tree is, and the point under it is over the ground and under the corners.
	tree.sound = top.normal_up == 127 && under.normal_up == 127 && near(under.east, top.east, 1e-3f) &&
		near(under.north, top.north, 1e-3f) && near(under.along, top.along, 1e-3f) && under.tint == top.tint &&
		tree.height >= 2.0f && tree.height < 40.0f && near(top.own, tree.height, 0.13f) && under.own > 0.1f &&
		near(top.up - top.own, under.up - under.own, 0.26f);
	for (uint32_t k = 1; k + 1 < CITY_TREE_VERTICES; k++) {
		const CityTestVertex corner = city_test_vertex(mesh, first + k);
		const float east = corner.east - top.east;
		const float north = corner.north - top.north;
		const float radius = hypotf(east, north);
		if (k == 1)
			tree.radius = radius;
		// The corners are at one height between the two, as far from the middle as one another, and face out.
		tree.sound = tree.sound && corner.normal_up == 0 && near(corner.along, top.along, 1e-3f) &&
			corner.tint == top.tint && corner.own > under.own + 0.1f && corner.own < top.own - 0.5f &&
			near(corner.up - corner.own, top.up - top.own, 0.26f) && near(radius, tree.radius, 0.4f) &&
			radius > 0.8f && radius < 0.7f * tree.height + 0.4f &&
			(float)corner.normal_east * east + (float)corner.normal_north * north > 0.97f * 127.0f * radius;
	}
	// Its triangles are of its own vertices.
	const uint32_t first_index = mesh->index_count - (mesh->trees - number) * CITY_TREE_INDICES;
	for (uint32_t i = 0; i < CITY_TREE_INDICES; i++) {
		const uint32_t index = mesh->indices[first_index + i];
		tree.sound = tree.sound && index >= first && index < first + CITY_TREE_VERTICES;
	}
	return tree;
}

static bool city_test_in(const CityTestTree *tree, const int32_t *ring, float wider_m)
{
	// The rings here are rectangles, their first corner the south-west and their third the north-east, or the
	// other way round.
	const float west = (float)(ring[0] < ring[4] ? ring[0] : ring[4]) - wider_m;
	const float east = (float)(ring[0] < ring[4] ? ring[4] : ring[0]) + wider_m;
	const float south = (float)(ring[1] < ring[5] ? ring[1] : ring[5]) - wider_m;
	const float north = (float)(ring[1] < ring[5] ? ring[5] : ring[1]) + wider_m;
	return tree->east > west && tree->east < east && tree->north > south && tree->north < north;
}

static void city_test_check_trees(void)
{
	// The tile over New York the meshes are checked on: 1,854 m wide, so 132 cells of 14 m a side.
	const uint32_t x = 4824;
	const uint32_t y = 6153;
	double lat = 0.0;
	double lon = 0.0;
	double width_m = 0.0;
	city_tile_middle(x, y, &lat, &lon, &width_m);
	const uint32_t extent = CITY_TEST_UNITS * (uint32_t)lround(width_m);
	const int32_t edge_m = (int32_t)lround(width_m / 2.0);
	const float cell_m = (float)(width_m / round(width_m / 14.0));
	// A tree stands within four tenths of a cell of its cell's middle.
	const float stray_m = 0.4f * cell_m + 0.2f;
	CityTestBytes tile = { NULL, 0, 0 };
	city_test_put_land(&tile, extent, edge_m);

	CityMesh mesh;
	char why[CITY_WHY_MAX];
	bool made = city_mesh_make(&mesh, tile.bytes, tile.size, x, y, NULL, why);
	app_log("city: the trees' tile, %u bytes: %u buildings, %u trees and %u left out, %u vertices in %u parts, %u "
		"of them of trees%s%s", (unsigned)tile.size, (unsigned)mesh.buildings, (unsigned)mesh.trees,
		(unsigned)mesh.trees_left_out, (unsigned)mesh.vertex_count, (unsigned)mesh.part_count,
		(unsigned)mesh.tree_parts, made ? "" : ": ", made ? "" : why);
	check("city: a tile's woods and parks are planted with trees, after its buildings and in a part of their own",
		made && city_test_sound(&mesh) && mesh.buildings == 1 && mesh.trees > 100 && mesh.trees_left_out == 0 &&
			mesh.tree_parts == 1 && mesh.part_count == 2 && !mesh.parts[0].trees && mesh.parts[1].trees &&
			mesh.vertex_count == 20 + mesh.trees * CITY_TREE_VERTICES &&
			mesh.index_count == 30 + mesh.trees * CITY_TREE_INDICES);
	bool sound = made;
	uint32_t in_wood = 0;
	uint32_t in_park = 0;
	uint32_t at_edge = 0;
	uint32_t astray = 0;
	uint32_t in_house = 0;
	uint32_t in_clearing = 0;
	uint32_t in_meadow = 0;
	float furthest_east = -1e9f;
	float lowest = 1e9f;
	float highest = -1e9f;
	uint32_t tints = 0;
	for (uint32_t i = 0; made && i < mesh.trees; i++) {
		const CityTestTree tree = city_test_tree(&mesh, i);
		sound = sound && tree.sound;
		const bool wood = city_test_in(&tree, city_test_wood, stray_m);
		const bool park = city_test_in(&tree, city_test_park, stray_m);
		const bool edge = tree.east > (float)edge_m - 50.0f - stray_m && fabsf(tree.north) < 50.0f + stray_m;
		in_wood += wood;
		in_park += park;
		at_edge += edge;
		astray += !wood && !park && !edge;
		in_house += city_test_in(&tree, city_test_house, 0.0f);
		in_clearing += city_test_in(&tree, city_test_clearing, -stray_m);
		in_meadow += city_test_in(&tree, city_test_meadow, -stray_m);
		furthest_east = fmaxf(furthest_east, tree.east);
		lowest = fminf(lowest, tree.height);
		highest = fmaxf(highest, tree.height);
		tints += i > 0 && tree.tint != city_test_tree(&mesh, i - 1).tint;
	}
	app_log("city: %u trees in the wood, %u in the park, %u by the edge, %u anywhere else; %u in the house, %u in "
		"the clearing, %u in the meadow; from %.1f m to %.1f m high, the furthest east %.1f m of %d",
		(unsigned)in_wood, (unsigned)in_park, (unsigned)at_edge, (unsigned)astray, (unsigned)in_house,
		(unsigned)in_clearing, (unsigned)in_meadow, (double)lowest, (double)highest, (double)furthest_east,
		(int)edge_m);
	check("city: a tree is a crown: a point under it, five corners round its widest facing out, and its top",
		sound);
	// The wood is 74,800 m2 without its clearing, 379 cells, less the nine or so the house stands in; the park is
	// 120,000 m2, 608 cells.
	check("city: a wood has a tree to nearly every cell of 14 m, and a park to one in five or so",
		made && in_wood > 300 && in_wood < 380 && in_park > 85 && in_park < 190);
	check("city: no tree stands where nothing is planted, in a clearing, in a meadow or in a building",
		made && astray == 0 && in_clearing == 0 && in_meadow == 0 && in_house == 0);
	check("city: a wood that runs past the tile's edge is planted as far as the edge",
		made && at_edge >= 10 && furthest_east <= (float)edge_m && furthest_east > (float)edge_m - cell_m - 0.5f);
	check("city: trees are of many heights and tints", made && highest - lowest > 8.0f && tints * 2 > mesh.trees);
	check("city: the mesh's highest and a part of trees' box hold the trees",
		made && mesh.highest_m >= highest - 0.07f && mesh.parts[1].top_m >= highest - 0.07f &&
			mesh.parts[1].bottom_m > 0.0f && mesh.parts[1].west_m < -290.0f && mesh.parts[1].east_m > 490.0f);

	// The same tile makes the same trees.
	CityMesh again;
	const bool made_again = city_mesh_make(&again, tile.bytes, tile.size, x, y, NULL, why);
	check("city: a tile's trees are the same each time it is made",
		made && made_again && again.vertex_count == mesh.vertex_count && again.index_count == mesh.index_count &&
			memcmp(again.vertices, mesh.vertices,
				(size_t)mesh.vertex_count * CITY_VERTEX_WORDS * sizeof *mesh.vertices) == 0 &&
			memcmp(again.indices, mesh.indices, (size_t)mesh.index_count * sizeof *mesh.indices) == 0);
	city_mesh_free(&again);
	city_mesh_free(&mesh);

	// On land that rises a metre in ten to the east, each tree stands on the land under it.
	static float heights[CITY_GROUND_SIDE * CITY_GROUND_SIDE];
	const CityGround slope = city_test_slope(x, y, 500.0f, 0.1f, heights);
	made = city_mesh_make(&mesh, tile.bytes, tile.size, x, y, &slope, why);
	float worst = 0.0f;
	for (uint32_t i = 0; made && i < mesh.trees; i++) {
		const CityTestTree tree = city_test_tree(&mesh, i);
		worst = fmaxf(worst, fabsf(tree.top_m - tree.height - 0.1f * tree.east));
	}
	check("city: on a slope each tree stands on the land under it",
		made && mesh.trees > 100 && city_test_sound(&mesh) && worst < 0.2f);
	city_mesh_free(&mesh);
	free(tile.bytes);

	// A tile that is all one wood, with no buildings: more trees than a mesh has room for.
	static const uint32_t wood_tags[] = { 0, 0 };
	const int32_t all[] = { -edge_m - 100, -edge_m - 100, -edge_m - 100, edge_m + 100, edge_m + 100, edge_m + 100,
		edge_m + 100, -edge_m - 100 };
	tile = (CityTestBytes){ NULL, 0, 0 };
	CityTestBytes layer = { NULL, 0, 0 };
	CityTestPath path = { .x = 0 };
	city_test_put_text(&layer, 1, "landcover");
	city_test_put_ring_m(&path, (int32_t)(extent / 2), all, 4);
	city_test_put_feature(&layer, &path, wood_tags, 2);
	city_test_end_land(&tile, &layer, extent);
	made = city_mesh_make(&mesh, tile.bytes, tile.size, x, y, NULL, why);
	const uint32_t room = CITY_TREE_PARTS_MAX * CITY_TREES_A_PART;
	uint32_t quarters[4] = { 0, 0, 0, 0 };
	sound = made;
	for (uint32_t i = 0; made && i < mesh.trees; i++) {
		const CityTestTree tree = city_test_tree(&mesh, i);
		sound = sound && tree.sound;
		quarters[(tree.east > 0.0f) + 2 * (tree.north > 0.0f)]++;
	}
	app_log("city: a tile all wood: %u trees and %u left out, in %u parts; %u, %u, %u and %u to its quarters",
		(unsigned)mesh.trees, (unsigned)mesh.trees_left_out, (unsigned)mesh.part_count, (unsigned)quarters[0],
		(unsigned)quarters[1], (unsigned)quarters[2], (unsigned)quarters[3]);
	check("city: a tile all wood has as many trees as a mesh has room for, and no buildings",
		made && sound && city_test_sound(&mesh) && mesh.buildings == 0 && mesh.trees == room &&
			mesh.trees_left_out > room / 2 && mesh.tree_parts == CITY_TREE_PARTS_MAX &&
			mesh.part_count == CITY_TREE_PARTS_MAX && mesh.parts[0].vertex_count == CITY_TREES_A_PART * 7);
	check("city: the trees left out are from all over the tile",
		made && quarters[0] > room / 5 && quarters[1] > room / 5 && quarters[2] > room / 5 && quarters[3] > room / 5);

	// Trees stand within 1,300 m of the place looked at: a part whose box is all further isn't drawn, and none of
	// its trees is nearer, where city.vert would have it stand.
	const double eye[3] = { 0.0, 0.0, 2.0 };
	float place[CITY_PLACE_CONSTANTS];
	const double near_lon = lon - (width_m / 2.0 + 700.0) / (CITY_EARTH_RADIUS_M * cos(lat));
	city_place(lat, lon, 0.0, eye, lat - (width_m / 2.0) / CITY_EARTH_RADIUS_M, near_lon, 1.0f, place);
	const float near_east = place[16] / (float)CITY_UNITS_PER_METRE;
	const float near_north = place[17] / (float)CITY_UNITS_PER_METRE;
	uint32_t parts_near = 0;
	uint32_t parts_far = 0;
	uint32_t wrongly_far = 0;
	for (uint32_t p = 0; made && p < mesh.part_count; p++) {
		const CityPart *const part = &mesh.parts[p];
		const bool is_near = city_part_near(part, place);
		parts_near += is_near;
		parts_far += !is_near;
		for (uint32_t i = 0; !is_near && i < part->vertex_count; i++) {
			const CityTestVertex vertex = city_test_vertex(&mesh, part->first_vertex + i);
			wrongly_far += hypotf(vertex.east - near_east, vertex.north - near_north) < (float)CITY_TREES_NEAR_M;
		}
	}
	check("city: a part of trees is drawn only if some of it is near the place looked at, and none nearer is left",
		made && parts_near > 0 && parts_far > 0 && wrongly_far == 0 &&
			near(near_east, (float)(-width_m / 2.0 - 700.0), 1.0f));
	city_mesh_free(&mesh);
	free(tile.bytes);

	// A layer of woods whose outline has a command no geometry has is refused, the mesh left empty.
	tile = (CityTestBytes){ NULL, 0, 0 };
	city_test_put_text(&layer, 1, "landcover");
	city_test_put_varint(&path.commands, (1u << 3) | 5u);
	city_test_put_varint(&path.commands, 2);
	city_test_put_varint(&path.commands, 2);
	city_test_put_feature(&layer, &path, wood_tags, 2);
	city_test_end_land(&tile, &layer, extent);
	const bool garbled = city_mesh_make(&mesh, tile.bytes, tile.size, x, y, NULL, why);
	check("city: a layer of woods that makes no sense is refused with a reason, the mesh left empty",
		!garbled && why[0] != 0 && city_test_sound(&mesh) && mesh.vertex_count == 0);
	free(tile.bytes);
}

static void check_city(void)
{
	city_test_check_grid();
	city_test_check_meshes();
	city_test_check_crowd();
	city_test_check_land();
	city_test_check_trees();
}
