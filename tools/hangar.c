// Makes hangar.bin, the aircraft the app draws as models (src/hangar.h), of thirteen models as their makers
// publish them, each a binary glTF: an Airbus A320, a Boeing 737, a Boeing 787, an Airbus A350 and an Airbus
// A380 (amvlab, CC BY 4.0), each a mesh with a picture; a Boeing 747-400, a Gulfstream G650, a Cessna 208B and
// an F-16 (Zuujis, CC0), an ATR 72-600 (Sofyan Kurniawan, CC BY 4.0), and a Beech King Air, a Cessna 172 and a
// helicopter (SkyDeck, CC0), each parts in plain colours. Run by
// the build on GitHub's machine, never on the console:
//
//     hangar <the folder of the models> <hangar.bin>
//
// Each model is turned to the app's axes (x to its left, y up, z the way its nose points), made as long as
// the aircraft is and put about its middle; its wheels are left out where it has them down and they fold away;
// and a model of plain colours gets a square of a picture all of them share for each colour, with a mark
// beside it where the colour is glass. It fails the build if what comes out isn't an aircraft: one about as wide
// as its kind is for its length, whose fin stands over its middle, at its tail.
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/hangar.h"
#include "../src/image.h"
#include "../src/json.h"

enum {
	NAME_MAX_BYTES = 96,
	PATH_MAX_BYTES = 512,
	MATERIALS_MAX = 16,
	LEFT_OUT_MAX = 6,
	DEPTH_MAX = 16,
	// The picture of the colours of the models that have no picture of their own: a square a colour.
	PALETTE_SIDE = 128,
	PALETTE_CELL = 16,
	PALETTE_ACROSS = PALETTE_SIDE / PALETTE_CELL,
	PALETTE_CELLS = PALETTE_ACROSS * PALETTE_ACROSS,
	// A model's own picture is at the most this a side: an aircraft is seldom more than a few hundred pixels.
	PICTURE_SIDE_MOST = 512,
	NONE_SIDE = 16,
	// The pictures every model shares: nothing marked, the colours, and which of the colours are glass.
	PICTURE_NONE = 0,
	PICTURE_PALETTE = 1,
	PICTURE_PALETTE_MARKS = 2,
	PICTURES_SHARED = 3,
};

// No vertex of those written yet, in a primitive's list of its own.
#define NO_VERTEX 0xFFFFFFFFu

typedef struct {
	double m[16];
} Matrix;

typedef struct {
	Json *at;
	size_t count;
} List;

// A model as its maker has it.
typedef struct {
	const char *file;
	// Which of the file's axes its nose points along once its nodes have turned it, 0 for x and 2 for z, and
	// whether toward the greater end of it, 1, or the lesser, -1. Every one of them has y up.
	int nose_axis;
	int nose_sign;
	// How long the aircraft is, metres.
	double length_m;
	// Whether its highest point is its fin's, at its tail, which is checked; a helicopter's is its rotor's.
	bool fin;
	// How wide it is at the least and at the most, of its length.
	double span_least;
	double span_most;
	// The nodes left out, by how their names start: wheels that fold away, and a propeller's blur.
	const char *left_out[LEFT_OUT_MAX];
} Source;

static const Source SOURCES[HANGAR_MODELS] = {
	[HANGAR_A320] = { "a320.glb", 0, 1, 37.57, true, 0.7, 1.2, { NULL } },
	[HANGAR_B737] = { "b737.glb", 0, 1, 39.5, true, 0.7, 1.2, { NULL } },
	[HANGAR_B787] = { "b787.glb", 0, 1, 56.7, true, 0.7, 1.2, { NULL } },
	[HANGAR_A350] = { "a350.glb", 0, 1, 66.8, true, 0.7, 1.2, { NULL } },
	[HANGAR_A380] = { "a380.glb", 0, 1, 72.7, true, 0.7, 1.2, { NULL } },
	[HANGAR_B747] = { "b747.glb", 2, -1, 70.7, true, 0.7, 1.2, { "gear" } },
	[HANGAR_ATR72] = { "atr72.glb", 0, -1, 27.17, true, 0.7, 1.2,
		{ "Cylinder.020", "Cylinder.021", "Cylinder.022", "Cylinder.023", "Circle.027" } },
	[HANGAR_KING_AIR] = { "kingair.glb", 2, 1, 14.2, true, 0.8, 1.4, { "gear", "disc" } },
	[HANGAR_CARAVAN] = { "caravan.glb", 2, -1, 12.67, true, 0.9, 1.5, { NULL } },
	[HANGAR_G650] = { "g650.glb", 2, -1, 30.4, true, 0.7, 1.2, { "gear" } },
	// Its wheels stay down, as a Cessna 172's do, and a helicopter's skids.
	[HANGAR_LIGHT] = { "light.glb", 2, 1, 8.3, false, 0.8, 1.5, { "disc" } },
	[HANGAR_HELICOPTER] = { "helicopter.glb", 2, 1, 12.2, false, 0.1, 1.2, { "disc" } },
	[HANGAR_F16] = { "f16.glb", 2, -1, 15.0, true, 0.5, 0.9, { "gear" } },
};

// What a material's name has in it when it is glass: a cockpit's, a cabin's windows.
static const char *const GLASS[] = { "glass", "Glass", "Jendela", "Window", "#233747" };

typedef struct {
	// Its colour as light, and whether it is glass, see-through, or has a picture: which of the file's images.
	double colour[3];
	bool glass;
	bool clear;
	int image;
	// The square of the shared picture it has, once anything is drawn with it.
	int cell;
} Material;

typedef struct {
	double place[3];
	double normal[3];
	double u;
	double v;
} Corner;

// A buffer of the file's as an accessor has it.
typedef struct {
	const uint8_t *at;
	uint32_t count;
	size_t stride;
	uint32_t kind;
} Access;

typedef struct {
	uint32_t width;
	uint32_t height;
	uint32_t levels;
	size_t word_count;
	uint16_t *words;
} Packed;

static const char *folder;
// The file being read: its JSON's lists and its bytes.
static const uint8_t *buffer;
static size_t buffer_bytes;
static List nodes, meshes, materials_json, accessors, views, textures, images;
static Material materials[MATERIALS_MAX];
static uint32_t material_count;
static int model_image;
static bool model_colours;
// The model being gathered.
static Corner *corners;
static uint32_t corner_count, corner_room;
static uint32_t *corner_indices;
static uint32_t corner_index_count, corner_index_room;
// What is written.
static uint32_t (*vertices)[HANGAR_VERTEX_WORDS];
static uint32_t vertex_count, vertex_room;
static uint16_t *indices;
static uint32_t index_count, index_room;
static Packed packed[HANGAR_PICTURES_MAX];
static uint32_t packed_count = PICTURES_SHARED;
static Image palette, palette_marks;
static uint32_t cells_used;
static bool glass_any;

static void fail(const char *what, const char *which)
{
	fprintf(stderr, "hangar: %s%s%s\n", what, which ? ": " : "", which ? which : "");
	exit(1);
}

static uint8_t *read_file(const char *name, size_t *size_bytes)
{
	char path[PATH_MAX_BYTES];
	if (snprintf(path, sizeof path, "%s/%s", folder, name) >= (int)sizeof path)
		fail("a path is too long", name);
	FILE *const file = fopen(path, "rb");
	if (!file)
		fail("a file is missing", path);
	if (fseek(file, 0, SEEK_END) != 0)
		fail("a file can't be read", path);
	const long size = ftell(file);
	rewind(file);
	uint8_t *const bytes = malloc((size_t)size + 1);
	if (size < 0 || !bytes || fread(bytes, 1, (size_t)size, file) != (size_t)size)
		fail("a file can't be read", path);
	fclose(file);
	bytes[size] = 0;
	*size_bytes = (size_t)size;
	return bytes;
}

static List list_of(Json parent, const char *name)
{
	List list = { NULL, 0 };
	Json array;
	if (!json_member(parent, name, &array))
		return list;
	list.count = json_count(array);
	list.at = malloc((list.count ? list.count : 1) * sizeof *list.at);
	if (!list.at)
		fail("no memory", name);
	Json element;
	size_t i = 0;
	for (bool more = json_first(array, &element); more && i < list.count; more = json_next(&element))
		list.at[i++] = element;
	return list;
}

static Json item(List list, double index, const char *what)
{
	if (index < 0.0 || index >= (double)list.count)
		fail("the model names something it hasn't", what);
	return list.at[(size_t)index];
}

static bool number_of(Json object, const char *name, double *number)
{
	Json value;
	return json_member(object, name, &value) && json_number(value, number);
}

// An array of numbers: as many as there are, up to `room`.
static size_t numbers_of(Json object, const char *name, double *numbers, size_t room)
{
	Json array;
	Json element;
	size_t count = 0;
	if (!json_member(object, name, &array))
		return 0;
	for (bool more = json_first(array, &element); more && count < room; more = json_next(&element))
		if (!json_number(element, &numbers[count++]))
			fail("a number isn't one", name);
	return count;
}

static bool starts_with(const char *text, const char *start)
{
	return strncmp(text, start, strlen(start)) == 0;
}

static Matrix identity(void)
{
	return (Matrix){ { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 } };
}

static Matrix multiply(const Matrix *a, const Matrix *b)
{
	Matrix product;
	for (int column = 0; column < 4; column++)
		for (int row = 0; row < 4; row++) {
			double sum = 0.0;
			for (int k = 0; k < 4; k++)
				sum += a->m[k * 4 + row] * b->m[column * 4 + k];
			product.m[column * 4 + row] = sum;
		}
	return product;
}

// A node's own matrix: the one it gives, or the one its move, turn and scale make.
static Matrix node_matrix(Json node)
{
	Matrix matrix = identity();
	if (numbers_of(node, "matrix", matrix.m, 16) == 16)
		return matrix;
	matrix = identity();
	double move[3] = { 0, 0, 0 };
	double turn[4] = { 0, 0, 0, 1 };
	double scale[3] = { 1, 1, 1 };
	numbers_of(node, "translation", move, 3);
	numbers_of(node, "rotation", turn, 4);
	numbers_of(node, "scale", scale, 3);
	const double x = turn[0], y = turn[1], z = turn[2], w = turn[3];
	const double rows[3][3] = {
		{ 1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w) },
		{ 2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w) },
		{ 2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y) },
	};
	for (int column = 0; column < 3; column++)
		for (int row = 0; row < 3; row++)
			matrix.m[column * 4 + row] = rows[row][column] * scale[column];
	for (int row = 0; row < 3; row++)
		matrix.m[12 + row] = move[row];
	return matrix;
}

static uint32_t le_u32(const uint8_t *at)
{
	return (uint32_t)at[0] | (uint32_t)at[1] << 8 | (uint32_t)at[2] << 16 | (uint32_t)at[3] << 24;
}

static double le_float(const uint8_t *at)
{
	const uint32_t bits = le_u32(at);
	float value;
	memcpy(&value, &bits, sizeof value);
	return (double)value;
}

// An accessor of a type, its numbers of one of the kinds given, 0 for none more.
static Access access_of(double index, const char *type, uint32_t kind_a, uint32_t kind_b, uint32_t kind_c,
	size_t parts)
{
	const Json json = item(accessors, index, "an accessor");
	char has[16] = "";
	Json value;
	double component = 0.0;
	double view_index = 0.0;
	double offset = 0.0;
	double elements = 0.0;
	if (!json_member(json, "type", &value) || !json_string(value, has, sizeof has) || strcmp(has, type) != 0 ||
		!number_of(json, "componentType", &component) || !number_of(json, "bufferView", &view_index) ||
		!number_of(json, "count", &elements) || json_member(json, "sparse", &value))
		fail("an accessor isn't of the kind this takes", type);
	const uint32_t kind = (uint32_t)component;
	if (kind != kind_a && (kind_b == 0 || kind != kind_b) && (kind_c == 0 || kind != kind_c))
		fail("an accessor's numbers aren't of a kind this takes", type);
	const size_t part_bytes = kind == 5126 || kind == 5125 ? 4 : kind == 5123 ? 2 : 1;
	number_of(json, "byteOffset", &offset);
	const Json view = item(views, view_index, "a buffer view");
	double view_offset = 0.0;
	double view_bytes = 0.0;
	double view_stride = 0.0;
	double view_buffer = 0.0;
	number_of(view, "byteOffset", &view_offset);
	number_of(view, "byteStride", &view_stride);
	number_of(view, "buffer", &view_buffer);
	if (!number_of(view, "byteLength", &view_bytes) || view_buffer != 0.0)
		fail("a buffer view isn't of the file's own bytes", NULL);
	Access access;
	access.stride = view_stride > 0.0 ? (size_t)view_stride : part_bytes * parts;
	access.count = (uint32_t)elements;
	access.kind = kind;
	const size_t first = (size_t)(view_offset + offset);
	if (elements < 1.0 || first + (size_t)(elements - 1.0) * access.stride + part_bytes * parts > buffer_bytes)
		fail("an accessor reaches past the model's data", type);
	access.at = buffer + first;
	return access;
}

static uint32_t index_at(const Access *access, uint32_t i)
{
	const uint8_t *const at = access->at + (size_t)i * access->stride;
	if (access->kind == 5125)
		return le_u32(at);
	if (access->kind == 5123)
		return (uint32_t)at[0] | (uint32_t)at[1] << 8;
	return at[0];
}

static double to_screen(double linear)
{
	return pow(fmin(fmax(linear, 0.0), 1.0), 1.0 / 2.2);
}

static void read_material(Json json, Material *material)
{
	material->colour[0] = material->colour[1] = material->colour[2] = 1.0;
	material->glass = false;
	material->clear = false;
	material->image = -1;
	material->cell = -1;
	char name[NAME_MAX_BYTES] = "";
	Json value;
	if (json_member(json, "name", &value))
		json_string(value, name, sizeof name);
	for (size_t i = 0; i < sizeof GLASS / sizeof GLASS[0]; i++)
		if (strstr(name, GLASS[i]))
			material->glass = true;
	char mode[16] = "";
	if (json_member(json, "alphaMode", &value) && json_string(value, mode, sizeof mode) && strcmp(mode, "BLEND") == 0)
		material->clear = true;
	Json rough;
	if (!json_member(json, "pbrMetallicRoughness", &rough))
		return;
	double colour[4] = { 1, 1, 1, 1 };
	if (numbers_of(rough, "baseColorFactor", colour, 4) >= 3)
		memcpy(material->colour, colour, sizeof material->colour);
	Json picture;
	double texture = 0.0;
	double source = 0.0;
	if (json_member(rough, "baseColorTexture", &picture) && number_of(picture, "index", &texture)) {
		if (!number_of(item(textures, texture, "a texture"), "source", &source) || source >= (double)images.count)
			fail("a material's picture isn't one of the file's", name);
		material->image = (int)source;
	}
}

// The square of the shared picture a colour has: the one a model before it took for the same colour, or the
// next free.
static int cell_for(const Material *material)
{
	const uint32_t argb = 0xFF000000u | (uint32_t)lround(to_screen(material->colour[0]) * 255.0) << 16 |
		(uint32_t)lround(to_screen(material->colour[1]) * 255.0) << 8 |
		(uint32_t)lround(to_screen(material->colour[2]) * 255.0);
	const uint32_t mark = material->glass ? 0xFF00FF00u : 0xFF000000u;
	for (uint32_t cell = 0; cell < cells_used; cell++) {
		const uint32_t at = cell / PALETTE_ACROSS * PALETTE_CELL * PALETTE_SIDE + cell % PALETTE_ACROSS * PALETTE_CELL;
		if (palette.argb[at] == argb && palette_marks.argb[at] == mark)
			return (int)cell;
	}
	if (cells_used == PALETTE_CELLS)
		fail("the models have more colours than the shared picture has squares", NULL);
	const uint32_t cell = cells_used++;
	for (uint32_t y = 0; y < PALETTE_CELL; y++)
		for (uint32_t x = 0; x < PALETTE_CELL; x++) {
			const uint32_t at = (cell / PALETTE_ACROSS * PALETTE_CELL + y) * PALETTE_SIDE +
				cell % PALETTE_ACROSS * PALETTE_CELL + x;
			palette.argb[at] = argb;
			palette_marks.argb[at] = mark;
		}
	glass_any = glass_any || material->glass;
	return (int)cell;
}

// The file's axes to the app's: its nose along z, its left along x.
static void to_app(const Source *source, const double from[3], double to[3])
{
	const double sign = (double)source->nose_sign;
	if (source->nose_axis == 0) {
		to[0] = -from[2] * sign;
		to[1] = from[1];
		to[2] = from[0] * sign;
	} else {
		to[0] = from[0] * sign;
		to[1] = from[1];
		to[2] = from[2] * sign;
	}
}

// A mesh's triangles, as a node has them standing.
static void gather(const Source *source, double mesh_index, const Matrix *whole, const char *name)
{
	Json list;
	Json primitive;
	if (!json_member(item(meshes, mesh_index, "a mesh"), "primitives", &list))
		fail("a mesh has no primitives", name);
	// A normal is turned by the matrix's cofactors, which keep it square to a surface the matrix stretches;
	// over the matrix's own sign, as one that mirrors turns a surface inside out.
	double a[3][3];
	for (int row = 0; row < 3; row++)
		for (int column = 0; column < 3; column++)
			a[row][column] = whole->m[column * 4 + row];
	const double c[3][3] = {
		{ a[1][1] * a[2][2] - a[1][2] * a[2][1], a[1][2] * a[2][0] - a[1][0] * a[2][2],
			a[1][0] * a[2][1] - a[1][1] * a[2][0] },
		{ a[0][2] * a[2][1] - a[0][1] * a[2][2], a[0][0] * a[2][2] - a[0][2] * a[2][0],
			a[0][1] * a[2][0] - a[0][0] * a[2][1] },
		{ a[0][1] * a[1][2] - a[0][2] * a[1][1], a[0][2] * a[1][0] - a[0][0] * a[1][2],
			a[0][0] * a[1][1] - a[0][1] * a[1][0] },
	};
	const double det = a[0][0] * c[0][0] + a[0][1] * c[0][1] + a[0][2] * c[0][2];
	if (fabs(det) < 1e-30)
		fail("a node's matrix squashes it flat", name);
	const double side = det < 0.0 ? -1.0 : 1.0;
	for (bool more = json_first(list, &primitive); more; more = json_next(&primitive)) {
		double mode = 4.0;
		double material_index = 0.0;
		double positions = 0.0;
		double normals = 0.0;
		Json attributes;
		number_of(primitive, "mode", &mode);
		if (mode != 4.0 || !number_of(primitive, "material", &material_index) || material_index < 0.0 ||
			material_index >= (double)material_count || !json_member(primitive, "attributes", &attributes) ||
			!number_of(attributes, "POSITION", &positions) || !number_of(attributes, "NORMAL", &normals))
			fail("a primitive isn't triangles with normals and a material", name);
		Material *const material = &materials[(size_t)material_index];
		if (material->clear)
			continue;
		const Access places = access_of(positions, "VEC3", 5126, 0, 0, 3);
		const Access facing = access_of(normals, "VEC3", 5126, 0, 0, 3);
		if (facing.count != places.count)
			fail("a primitive's normals aren't as many as its places", name);
		Access coords = { NULL, 0, 0, 0 };
		double u = 0.0;
		double v = 0.0;
		if (material->image >= 0) {
			double coords_index = 0.0;
			if (!number_of(attributes, "TEXCOORD_0", &coords_index))
				fail("a primitive with a picture has no place in it", name);
			coords = access_of(coords_index, "VEC2", 5126, 0, 0, 2);
			if (coords.count != places.count || model_colours || (model_image >= 0 && model_image != material->image))
				fail("a model has more than one picture, or a picture and plain colours", name);
			model_image = material->image;
		} else {
			if (model_image >= 0)
				fail("a model has a picture and plain colours", name);
			model_colours = true;
			if (material->cell < 0)
				material->cell = cell_for(material);
			u = ((double)(material->cell % PALETTE_ACROSS) + 0.5) / PALETTE_ACROSS;
			v = ((double)(material->cell / PALETTE_ACROSS) + 0.5) / PALETTE_ACROSS;
		}
		Access order = { NULL, places.count, 0, 0 };
		double order_index = 0.0;
		if (number_of(primitive, "indices", &order_index))
			order = access_of(order_index, "SCALAR", 5123, 5125, 5121, 1);
		if (order.count % 3 != 0)
			fail("a primitive's corners aren't threes", name);
		uint32_t *const remap = malloc((size_t)places.count * sizeof remap[0]);
		if (!remap)
			fail("no memory", name);
		for (uint32_t i = 0; i < places.count; i++)
			remap[i] = NO_VERTEX;
		for (uint32_t k = 0; k < order.count; k++) {
			const uint32_t from = order.at ? index_at(&order, k) : k;
			if (from >= places.count)
				fail("a primitive names a vertex it hasn't", name);
			if (remap[from] == NO_VERTEX) {
				if (corner_count == corner_room) {
					corner_room = corner_room ? corner_room * 2 : 16384;
					corners = realloc(corners, (size_t)corner_room * sizeof corners[0]);
					if (!corners)
						fail("no memory", name);
				}
				Corner *const corner = &corners[corner_count];
				const uint8_t *const p = places.at + (size_t)from * places.stride;
				const uint8_t *const n = facing.at + (size_t)from * facing.stride;
				const double place[3] = { le_float(p), le_float(p + 4), le_float(p + 8) };
				const double normal[3] = { le_float(n), le_float(n + 4), le_float(n + 8) };
				double stood[3];
				double turned[3];
				for (int row = 0; row < 3; row++) {
					stood[row] = a[row][0] * place[0] + a[row][1] * place[1] + a[row][2] * place[2] + whole->m[12 + row];
					turned[row] = (c[row][0] * normal[0] + c[row][1] * normal[1] + c[row][2] * normal[2]) * side;
				}
				const double length = sqrt(turned[0] * turned[0] + turned[1] * turned[1] + turned[2] * turned[2]);
				for (int axis = 0; axis < 3; axis++)
					turned[axis] = length > 1e-30 ? turned[axis] / length : (axis == 1 ? 1.0 : 0.0);
				to_app(source, stood, corner->place);
				to_app(source, turned, corner->normal);
				corner->u = u;
				corner->v = v;
				if (coords.at) {
					const uint8_t *const t = coords.at + (size_t)from * coords.stride;
					corner->u = le_float(t);
					corner->v = le_float(t + 4);
				}
				remap[from] = corner_count++;
			}
			if (corner_index_count == corner_index_room) {
				corner_index_room = corner_index_room ? corner_index_room * 2 : 65536;
				corner_indices = realloc(corner_indices, (size_t)corner_index_room * sizeof corner_indices[0]);
				if (!corner_indices)
					fail("no memory", name);
			}
			corner_indices[corner_index_count++] = remap[from];
		}
		free(remap);
	}
}

// Goes through a node and those under it, gathering what there is to draw.
static void walk(const Source *source, double index, const Matrix *parent, int depth)
{
	if (depth > DEPTH_MAX)
		fail("the model's nodes go deeper than this follows", source->file);
	const Json node = item(nodes, index, "a node");
	char name[NAME_MAX_BYTES] = "";
	Json value;
	if (json_member(node, "name", &value))
		json_string(value, name, sizeof name);
	for (size_t i = 0; i < LEFT_OUT_MAX && source->left_out[i]; i++)
		if (starts_with(name, source->left_out[i])) {
			printf("hangar: %s: left out %s\n", source->file, name);
			return;
		}
	const Matrix own = node_matrix(node);
	const Matrix whole = multiply(parent, &own);
	double mesh_index = 0.0;
	if (number_of(node, "mesh", &mesh_index))
		gather(source, mesh_index, &whole, name);
	Json children;
	Json child;
	if (json_member(node, "children", &children))
		for (bool more = json_first(children, &child); more; more = json_next(&child)) {
			double under = 0.0;
			if (!json_number(child, &under))
				fail("a node's child isn't a number", name);
			walk(source, under, &whole, depth + 1);
		}
}

static void pack_at(uint32_t index, const Image *image, uint32_t levels, const char *name)
{
	Packed *const to = &packed[index];
	to->width = image->width;
	to->height = image->height;
	to->levels = levels;
	to->word_count = image_dxt1_words(image->width, image->height, levels);
	to->words = malloc(to->word_count * sizeof to->words[0]);
	if (!to->words || !image_to_dxt1_levels(image, levels, to->words))
		fail("a picture couldn't be packed", name);
}

// The model's own picture, which is in the file, as the next of those written.
static uint32_t pack_own(const Source *source)
{
	if (packed_count == HANGAR_PICTURES_MAX)
		fail("there are too many pictures", source->file);
	double view_index = 0.0;
	if (!number_of(item(images, model_image, "an image"), "bufferView", &view_index))
		fail("a model's picture isn't in its file", source->file);
	const Json view = item(views, view_index, "a buffer view");
	double offset = 0.0;
	double bytes = 0.0;
	number_of(view, "byteOffset", &offset);
	if (!number_of(view, "byteLength", &bytes) || offset + bytes > (double)buffer_bytes)
		fail("a model's picture reaches past its file", source->file);
	Image image = { 0, 0, NULL };
	if (!image_decode(&image, buffer + (size_t)offset, (size_t)bytes, source->file) ||
		!image_fit_blocks(&image, PICTURE_SIDE_MOST))
		fail("a model's picture can't be read", source->file);
	pack_at(packed_count, &image, image_dxt1_levels(image.width, image.height), source->file);
	printf("hangar: %s: its picture is %ux%u, %u levels\n", source->file, (unsigned)image.width,
		(unsigned)image.height, (unsigned)packed[packed_count].levels);
	image_free(&image);
	return packed_count++;
}

static uint32_t share_of(double value)
{
	const double share = fmin(fmax(value, -1.0), 1.0);
	return (uint32_t)(uint16_t)(int16_t)lround(share * 32767.0);
}

static int32_t hundredths(double metres)
{
	return (int32_t)lround(metres * 100000.0);
}

// Reads a model and adds it to what is written.
static void read_model(const Source *source, HangarModel *model)
{
	size_t file_bytes = 0;
	const uint8_t *const file = read_file(source->file, &file_bytes);
	if (file_bytes < 28 || memcmp(file, "glTF", 4) != 0 || le_u32(file + 4) != 2)
		fail("a model isn't a binary glTF 2", source->file);
	const uint32_t json_bytes = le_u32(file + 12);
	if (le_u32(file + 16) != 0x4E4F534Au || (size_t)json_bytes + 28 > file_bytes)
		fail("a model's first chunk isn't its JSON", source->file);
	const uint8_t *const chunk = file + 20 + json_bytes;
	buffer_bytes = le_u32(chunk);
	if (le_u32(chunk + 4) != 0x004E4942u || (size_t)(chunk - file) + 8 + buffer_bytes > file_bytes)
		fail("a model's second chunk isn't its data", source->file);
	buffer = chunk + 8;
	const Json root = json_text((const char *)file + 20, json_bytes);
	nodes = list_of(root, "nodes");
	meshes = list_of(root, "meshes");
	materials_json = list_of(root, "materials");
	accessors = list_of(root, "accessors");
	views = list_of(root, "bufferViews");
	textures = list_of(root, "textures");
	images = list_of(root, "images");
	if (materials_json.count == 0 || materials_json.count > MATERIALS_MAX)
		fail("a model has no materials, or more than this takes", source->file);
	material_count = (uint32_t)materials_json.count;
	for (uint32_t i = 0; i < material_count; i++)
		read_material(materials_json.at[i], &materials[i]);
	model_image = -1;
	model_colours = false;
	corner_count = 0;
	corner_index_count = 0;

	// The scene's nodes, each with those under it.
	const List scenes = list_of(root, "scenes");
	double scene = 0.0;
	number_of(root, "scene", &scene);
	Json roots;
	Json first;
	if (scenes.count == 0 || !json_member(item(scenes, scene, "a scene"), "nodes", &roots))
		fail("a model has no scene", source->file);
	const Matrix none = identity();
	for (bool more = json_first(roots, &first); more; more = json_next(&first)) {
		double index = 0.0;
		if (!json_number(first, &index))
			fail("a scene's node isn't a number", source->file);
		walk(source, index, &none, 0);
	}
	if (corner_index_count < 600 || corner_count > 65535)
		fail("a model has too few triangles to be an aircraft, or more vertices than an index counts", source->file);

	// What it spans, and where its highest point is.
	double low[3] = { 1e30, 1e30, 1e30 };
	double high[3] = { -1e30, -1e30, -1e30 };
	double top_at = 0.0;
	double top_across = 0.0;
	double u_low = 1e30, u_high = -1e30, v_low = 1e30, v_high = -1e30;
	for (uint32_t i = 0; i < corner_count; i++) {
		const Corner *const corner = &corners[i];
		if (corner->place[1] > high[1]) {
			top_at = corner->place[2];
			top_across = corner->place[0];
		}
		for (int axis = 0; axis < 3; axis++) {
			low[axis] = fmin(low[axis], corner->place[axis]);
			high[axis] = fmax(high[axis], corner->place[axis]);
		}
		u_low = fmin(u_low, corner->u);
		u_high = fmax(u_high, corner->u);
		v_low = fmin(v_low, corner->v);
		v_high = fmax(v_high, corner->v);
	}
	const double long_as = high[2] - low[2];
	const double wide_as = high[0] - low[0];
	const double tall_as = high[1] - low[1];
	if (long_as <= 0.0 || wide_as <= 0.0 || tall_as <= 0.0)
		fail("a model is flat", source->file);
	const double scale = source->length_m / long_as;
	const double middle[3] = { (low[0] + high[0]) * 0.5, (low[1] + high[1]) * 0.5, (low[2] + high[2]) * 0.5 };
	const double tail_share = (top_at - low[2]) / long_as;
	printf("hangar: %s: %u triangles, %u vertices, %.2f m long, %.2f wide, %.2f high, its top %.0f%% of the way "
		"from its tail, its picture's places %.3f to %.3f across and %.3f to %.3f down\n", source->file,
		(unsigned)(corner_index_count / 3), (unsigned)corner_count, long_as * scale, wide_as * scale,
		tall_as * scale, tail_share * 100.0, u_low, u_high, v_low, v_high);
	if (wide_as < long_as * source->span_least || wide_as > long_as * source->span_most)
		fail("a model isn't as wide as an aircraft of its length is: is its nose along another axis?", source->file);
	if (tall_as > long_as * 0.62)
		fail("a model is taller than an aircraft of its length is", source->file);
	if (source->fin && tail_share > 0.3)
		fail("a model's highest point isn't at its tail: its nose points the other way", source->file);

	// Its fin stands on its middle line: else what is taken for its length is its span.
	if (source->fin && fabs(top_across - middle[0]) > wide_as * 0.06)
		fail("a model's highest point isn't over its middle", source->file);

	double reach = 0.0;
	for (uint32_t i = 0; i < corner_count; i++) {
		double far = 0.0;
		for (int axis = 0; axis < 3; axis++) {
			corners[i].place[axis] = (corners[i].place[axis] - middle[axis]) * scale;
			far += corners[i].place[axis] * corners[i].place[axis];
		}
		reach = fmax(reach, sqrt(far));
	}
	reach *= 1.0005;

	if (vertex_count + corner_count > vertex_room) {
		vertex_room = (vertex_count + corner_count) * 2;
		vertices = realloc(vertices, (size_t)vertex_room * sizeof vertices[0]);
	}
	if (index_count + corner_index_count > index_room) {
		index_room = (index_count + corner_index_count) * 2;
		indices = realloc(indices, (size_t)index_room * sizeof indices[0]);
	}
	if (!vertices || !indices)
		fail("no memory for the vertices", source->file);
	model->first_vertex = vertex_count;
	model->vertex_count = corner_count;
	model->first_index = index_count;
	model->index_count = corner_index_count;
	model->picture = model_image >= 0 ? pack_own(source) : PICTURE_PALETTE;
	model->marks = model_image >= 0 ? PICTURE_NONE : PICTURE_PALETTE_MARKS;
	model->length_m = (float)(long_as * scale);
	model->span_m = (float)(wide_as * scale);
	model->height_m = (float)(tall_as * scale);
	model->reach_m = (float)reach;
	for (uint32_t i = 0; i < corner_count; i++) {
		const Corner *const corner = &corners[i];
		uint32_t *const words = vertices[vertex_count++];
		words[0] = share_of(corner->place[0] / reach) | share_of(corner->place[1] / reach) << 16;
		words[1] = share_of(corner->place[2] / reach);
		words[2] = share_of(fmin(fmax(corner->u, 0.0), 1.0)) | share_of(fmin(fmax(corner->v, 0.0), 1.0)) << 16;
		words[3] = 0;
		words[4] = 0;
		for (int axis = 0; axis < 3; axis++)
			words[4] |= (uint32_t)(uint8_t)(int8_t)lround(corner->normal[axis] * 127.0) << (axis * 8);
	}
	for (uint32_t i = 0; i < corner_index_count; i++)
		indices[index_count++] = (uint16_t)corner_indices[i];
	free(nodes.at);
	free(meshes.at);
	free(materials_json.at);
	free(accessors.at);
	free(views.at);
	free(textures.at);
	free(images.at);
	free(scenes.at);
	free((void *)file);
}

static void put_u32(FILE *file, uint32_t value)
{
	const uint8_t bytes[4] = { (uint8_t)(value >> 24), (uint8_t)(value >> 16), (uint8_t)(value >> 8), (uint8_t)value };
	if (fwrite(bytes, 1, 4, file) != 4)
		fail("hangar.bin can't be written", NULL);
}

static void put_u16(FILE *file, uint32_t value)
{
	const uint8_t bytes[2] = { (uint8_t)(value >> 8), (uint8_t)value };
	if (fwrite(bytes, 1, 2, file) != 2)
		fail("hangar.bin can't be written", NULL);
}

int main(int argc, char **argv)
{
	if (argc != 3) {
		fprintf(stderr, "usage: hangar <the folder of the models> <hangar.bin>\n");
		return 2;
	}
	folder = argv[1];
	Image none = { NONE_SIDE, NONE_SIDE, malloc(NONE_SIDE * NONE_SIDE * sizeof(uint32_t)) };
	palette = (Image){ PALETTE_SIDE, PALETTE_SIDE, malloc(PALETTE_SIDE * PALETTE_SIDE * sizeof(uint32_t)) };
	palette_marks = (Image){ PALETTE_SIDE, PALETTE_SIDE, malloc(PALETTE_SIDE * PALETTE_SIDE * sizeof(uint32_t)) };
	if (!none.argb || !palette.argb || !palette_marks.argb)
		fail("no memory for the pictures", NULL);
	for (int i = 0; i < NONE_SIDE * NONE_SIDE; i++)
		none.argb[i] = 0xFF000000u;
	// A square no model has taken is grey, and no glass.
	for (int i = 0; i < PALETTE_SIDE * PALETTE_SIDE; i++) {
		palette.argb[i] = 0xFF808080u;
		palette_marks.argb[i] = 0xFF000000u;
	}

	static HangarModel models[HANGAR_MODELS];
	uint32_t triangles = 0;
	for (uint32_t m = 0; m < HANGAR_MODELS; m++) {
		read_model(&SOURCES[m], &models[m]);
		triangles += models[m].index_count / 3;
	}
	pack_at(PICTURE_NONE, &none, 1, "no marks");
	pack_at(PICTURE_PALETTE, &palette, 1, "the colours");
	pack_at(PICTURE_PALETTE_MARKS, &palette_marks, 1, "the colours' marks");
	if (!glass_any)
		fail("none of the models' colours is glass: their materials' names have changed", NULL);

	size_t word_count = 0;
	for (uint32_t i = 0; i < packed_count; i++)
		word_count += packed[i].word_count;
	FILE *const out = fopen(argv[2], "wb");
	if (!out)
		fail("hangar.bin can't be made", argv[2]);
	if (fwrite(HANGAR_MAGIC, 1, 4, out) != 4)
		fail("hangar.bin can't be written", NULL);
	put_u32(out, HANGAR_MODELS);
	put_u32(out, packed_count);
	put_u32(out, vertex_count);
	put_u32(out, index_count);
	put_u32(out, (uint32_t)word_count);
	for (uint32_t m = 0; m < HANGAR_MODELS; m++) {
		const HangarModel *const model = &models[m];
		put_u32(out, model->first_vertex);
		put_u32(out, model->vertex_count);
		put_u32(out, model->first_index);
		put_u32(out, model->index_count);
		put_u32(out, model->picture);
		put_u32(out, model->marks);
		put_u32(out, (uint32_t)hundredths(model->length_m));
		put_u32(out, (uint32_t)hundredths(model->span_m));
		put_u32(out, (uint32_t)hundredths(model->height_m));
		put_u32(out, (uint32_t)hundredths(model->reach_m));
	}
	size_t first_word = 0;
	for (uint32_t i = 0; i < packed_count; i++) {
		put_u32(out, packed[i].width);
		put_u32(out, packed[i].height);
		put_u32(out, packed[i].levels);
		put_u32(out, (uint32_t)first_word);
		put_u32(out, (uint32_t)packed[i].word_count);
		first_word += packed[i].word_count;
	}
	for (uint32_t i = 0; i < vertex_count; i++)
		for (uint32_t word = 0; word < HANGAR_VERTEX_WORDS; word++)
			put_u32(out, vertices[i][word]);
	for (uint32_t i = 0; i < index_count; i++)
		put_u16(out, indices[i]);
	if (index_count % 2 != 0)
		put_u16(out, 0);
	for (uint32_t i = 0; i < packed_count; i++)
		for (size_t word = 0; word < packed[i].word_count; word++)
			put_u16(out, packed[i].words[word]);
	if (fclose(out) != 0)
		fail("hangar.bin can't be written", NULL);
	printf("hangar: %u models of %u triangles and %u vertices, %u pictures of %u KB, %u colours in the shared one\n",
		(unsigned)HANGAR_MODELS, (unsigned)triangles, (unsigned)vertex_count, (unsigned)packed_count,
		(unsigned)(word_count / 512), (unsigned)cells_used);
	return 0;
}
