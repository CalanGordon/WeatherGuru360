// Makes car.bin, the car the app has built in (src/car.h), from Khronos's sample model "Car Concept" (Eric
// Chadwick, Darmstadt Graphics Group GmbH, CC BY 4.0), a glTF. The build runs it on GitHub's machine, never
// the console:
//
//     car <the folder of CarConcept.gltf and the files it names> <car.bin>
//
// It takes every part of the car that shows from outside, the body in the car's own axes and each wheel about
// its own middle, for the app to turn and steer. The model's materials become numbers in each vertex: a
// colour, how glossy, how much a metal, which lamp, how much glass, and how much light reaches the place, which
// the model has painted in a picture of its own (Occlusion.png). None of its other pictures is used: the
// surfaces' grain is too fine to show from behind a car, and its logos aren't under the model's licence.

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/car.h"
#include "../src/json.h"

#define STBI_NO_STDIO
#include "stb_image.h"

enum {
	NAME_MAX_BYTES = 128,
	PATH_MAX_BYTES = 1024,
	PRIMITIVES_MAX = 512,
	MATERIALS_MAX = 64,
	IMAGES_MAX = 32,
	BUCKETS = CAR_GROUPS * 2,
};

// A part of the model whose name starts with one of these is left out, with all under it: what a closed car
// hides, and the logo on its steering wheel.
static const char *const LEFT_OUT[] = {
	"Engine", "BodyHoodInterior", "BodyHoodUnder", "InteriorPedal", "InteriorSteeringEmblem",
};
// The wheels, by their names, in the order of src/car.h's groups.
static const char *const WHEELS[CAR_WHEELS] = { "WheelFrontL", "WheelFrontR", "WheelRearL", "WheelRearR" };
// Pictures that are logos, which the model's licence leaves out: a material that has one is taken without it.
static const char *const LOGOS[] = { "Khronos_C.png" };

typedef struct {
	Json *at;
	size_t count;
} List;

typedef struct {
	uint8_t *pixels;
	int width;
	int height;
	bool tried;
} Picture;

typedef struct {
	// As the screen takes them, 0 to 1.
	double rgb[3];
	double gloss;
	double metal;
	double glass;
	uint32_t lamp;
	// The picture of how much light reaches a place, how much of it counts, and which of a vertex's picture
	// coordinates it goes by; -1 for none.
	int occlusion;
	double occlusion_strength;
	int occlusion_coords;
} Material;

typedef struct {
	// Column after column, as glTF has them.
	double m[16];
} Matrix;

typedef struct {
	uint32_t bucket;
	uint32_t material;
	uint32_t positions;
	uint32_t normals;
	int coords;
	uint32_t indices;
	Matrix matrix;
} Primitive;

static const char *folder;
static const uint8_t *buffer;
static size_t buffer_bytes;
static List nodes, meshes, materials_json, accessors, views, textures, images;
static Material materials[MATERIALS_MAX];
static Picture pictures[IMAGES_MAX];
static Primitive primitives[PRIMITIVES_MAX];
static uint32_t primitive_count;
static double wheels[CAR_WHEELS][3];
static bool wheel_found[CAR_WHEELS];

static void fail(const char *what, const char *which)
{
	fprintf(stderr, "car: %s%s%s\n", what, which ? ": " : "", which ? which : "");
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
	if (!bytes || fread(bytes, 1, (size_t)size, file) != (size_t)size)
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

// A picture the model names, decoded once; NULL for a logo. `channels` is how many numbers a pixel is wanted as.
static const Picture *picture_of(double texture, int channels, const char **name_out)
{
	static char names[IMAGES_MAX][NAME_MAX_BYTES];
	double source = 0.0;
	if (!number_of(item(textures, texture, "a texture"), "source", &source))
		fail("a texture has no picture", NULL);
	if (source >= IMAGES_MAX)
		fail("the model has too many pictures", NULL);
	const size_t i = (size_t)source;
	Json uri;
	if (!json_member(item(images, source, "a picture"), "uri", &uri) || !json_string(uri, names[i], sizeof names[i]))
		fail("a picture has no file", NULL);
	if (name_out)
		*name_out = names[i];
	for (size_t logo = 0; logo < sizeof LOGOS / sizeof LOGOS[0]; logo++)
		if (strcmp(names[i], LOGOS[logo]) == 0)
			return NULL;
	Picture *const picture = &pictures[i];
	if (!picture->tried) {
		picture->tried = true;
		size_t size_bytes = 0;
		uint8_t *const file = read_file(names[i], &size_bytes);
		int in_file = 0;
		picture->pixels = stbi_load_from_memory(file, (int)size_bytes, &picture->width, &picture->height, &in_file, 3);
		free(file);
		if (!picture->pixels)
			fail("a picture can't be decoded", names[i]);
	}
	(void)channels;
	return picture;
}

static double to_linear(double screen)
{
	return pow(screen, 2.2);
}

static double to_screen(double linear)
{
	return pow(fmin(fmax(linear, 0.0), 1.0), 1.0 / 2.2);
}

// The average of a picture's pixels, each channel 0 to 1: as light, for a picture of colours, or as the
// numbers they are.
static void picture_mean(const Picture *picture, bool colours, double mean[3])
{
	double sums[3] = { 0, 0, 0 };
	const size_t count = (size_t)picture->width * (size_t)picture->height;
	for (size_t i = 0; i < count; i++)
		for (int channel = 0; channel < 3; channel++) {
			const double value = picture->pixels[i * 3 + channel] / 255.0;
			sums[channel] += colours ? to_linear(value) : value;
		}
	for (int channel = 0; channel < 3; channel++)
		mean[channel] = sums[channel] / (double)count;
}

static void read_material(Json json, Material *material)
{
	char name[NAME_MAX_BYTES] = "";
	Json value;
	if (json_member(json, "name", &value))
		json_string(value, name, sizeof name);
	double colour[4] = { 1, 1, 1, 1 };
	double metal = 1.0;
	double rough = 1.0;
	Json pbr;
	if (json_member(json, "pbrMetallicRoughness", &pbr)) {
		numbers_of(pbr, "baseColorFactor", colour, 4);
		number_of(pbr, "metallicFactor", &metal);
		number_of(pbr, "roughnessFactor", &rough);
		Json texture;
		double index = 0.0;
		if (json_member(pbr, "baseColorTexture", &texture) && number_of(texture, "index", &index)) {
			const Picture *const picture = picture_of(index, 3, NULL);
			if (picture) {
				double mean[3];
				picture_mean(picture, true, mean);
				for (int channel = 0; channel < 3; channel++)
					colour[channel] *= mean[channel];
			}
		}
		// glTF keeps roughness in such a picture's green and how much a metal in its blue.
		if (json_member(pbr, "metallicRoughnessTexture", &texture) && number_of(texture, "index", &index)) {
			const Picture *const picture = picture_of(index, 3, NULL);
			if (picture) {
				double mean[3];
				picture_mean(picture, false, mean);
				rough *= mean[1];
				metal *= mean[2];
			}
		}
	}
	double coat = 0.0;
	double glass = 0.0;
	double glow_strength = 1.0;
	Json extensions;
	if (json_member(json, "extensions", &extensions)) {
		Json extension;
		if (json_member(extensions, "KHR_materials_clearcoat", &extension))
			number_of(extension, "clearcoatFactor", &coat);
		if (json_member(extensions, "KHR_materials_transmission", &extension))
			number_of(extension, "transmissionFactor", &glass);
		if (json_member(extensions, "KHR_materials_emissive_strength", &extension))
			number_of(extension, "emissiveStrength", &glow_strength);
	}
	double glow[3] = { 0, 0, 0 };
	numbers_of(json, "emissiveFactor", glow, 3);
	// A picture of where a material glows is the dashboard's dials or a logo: neither is taken, and without
	// its picture the whole of the material would glow.
	const bool glows = !json_member(json, "emissiveTexture", &value) && glow[0] + glow[1] + glow[2] > 0.0;
	material->lamp = 0;
	if (glows) {
		// A lamp has its light's colour, at its brightest.
		const double most = fmax(glow[0], fmax(glow[1], glow[2]));
		for (int channel = 0; channel < 3; channel++)
			colour[channel] = glow[channel] / most;
		const bool red = glow[0] > 2.0 * glow[1] && glow[0] > 2.0 * glow[2];
		material->lamp = starts_with(name, "Head") ? CAR_LAMP_HEAD
			: starts_with(name, "Brake") || (red && !starts_with(name, "Signal")) ? CAR_LAMP_BRAKE
			: starts_with(name, "Signal") || glow[2] < 0.5 * glow[0] ? CAR_LAMP_SIGNAL : CAR_LAMP_HEAD;
		(void)glow_strength;
	}
	for (int channel = 0; channel < 3; channel++)
		material->rgb[channel] = to_screen(colour[channel]);
	// A clear coat over a paint shines as a mirror would, whatever the paint under it; and the paint under it,
	// flakes of metal, shows its own colour from every side, as a plain metal doesn't.
	const double gloss = 1.0 - fmin(fmax(rough, 0.0), 1.0);
	material->gloss = gloss + (1.0 - gloss) * coat * 0.5;
	material->metal = fmin(fmax(metal, 0.0), 1.0) * (1.0 - 0.5 * fmin(coat, 1.0));
	material->glass = fmin(fmax(glass, 0.0), 1.0);
	material->occlusion = -1;
	material->occlusion_strength = 1.0;
	material->occlusion_coords = 0;
	Json occlusion;
	double index = 0.0;
	if (json_member(json, "occlusionTexture", &occlusion) && number_of(occlusion, "index", &index)) {
		double coords = 0.0;
		number_of(occlusion, "strength", &material->occlusion_strength);
		number_of(occlusion, "texCoord", &coords);
		material->occlusion_coords = (int)coords;
		const char *file = NULL;
		const Picture *const picture = picture_of(index, 3, &file);
		if (picture && material->occlusion_strength > 0.0)
			material->occlusion = (int)(picture - pictures);
	}
	printf("car: material %-22s colour %3.0f %3.0f %3.0f, gloss %.2f, metal %.2f, glass %.0f, lamp %u, light by %s\n",
		name[0] ? name : "(no name)", material->rgb[0] * 255.0, material->rgb[1] * 255.0, material->rgb[2] * 255.0,
		material->gloss, material->metal, material->glass, (unsigned)material->lamp,
		material->occlusion >= 0 ? "its picture" : "nothing");
}

// The bytes of an accessor's element, which must be of this type and kind, and how many it has.
static const uint8_t *accessor(double index, const char *type, double kind, size_t element_bytes, uint32_t *count,
	size_t *stride)
{
	const Json json = item(accessors, index, "an accessor");
	char has[16] = "";
	Json value;
	double component = 0.0;
	double view_index = 0.0;
	double offset = 0.0;
	double elements = 0.0;
	if (!json_member(json, "type", &value) || !json_string(value, has, sizeof has) || strcmp(has, type) != 0 ||
		!number_of(json, "componentType", &component) || component != kind ||
		!number_of(json, "bufferView", &view_index) || !number_of(json, "count", &elements) ||
		json_member(json, "sparse", &value))
		fail("an accessor isn't of the kind this takes", type);
	number_of(json, "byteOffset", &offset);
	const Json view = item(views, view_index, "a buffer view");
	double view_offset = 0.0;
	double view_bytes = 0.0;
	double view_stride = 0.0;
	number_of(view, "byteOffset", &view_offset);
	number_of(view, "byteStride", &view_stride);
	if (!number_of(view, "byteLength", &view_bytes))
		fail("a buffer view has no length", NULL);
	*stride = view_stride > 0.0 ? (size_t)view_stride : element_bytes;
	*count = (uint32_t)elements;
	const size_t first = (size_t)(view_offset + offset);
	if (elements < 1.0 || first + (size_t)(elements - 1.0) * *stride + element_bytes > buffer_bytes)
		fail("an accessor reaches past the model's data", type);
	return buffer + first;
}

static float le_float(const uint8_t *at)
{
	const uint32_t bits = (uint32_t)at[0] | (uint32_t)at[1] << 8 | (uint32_t)at[2] << 16 | (uint32_t)at[3] << 24;
	float value;
	memcpy(&value, &bits, sizeof value);
	return value;
}

// Goes through a node and those under it, gathering what there is to draw. `whole` is the node's matrix in the
// car, and `bucket` the group its triangles are of. A wheel's parts are gathered about the wheel's own
// middle, without the turn the model has the wheel standing at.
static void walk(double index, const Matrix *parent, uint32_t group, const Matrix *root)
{
	const Json node = item(nodes, index, "a node");
	char name[NAME_MAX_BYTES] = "";
	Json value;
	if (json_member(node, "name", &value))
		json_string(value, name, sizeof name);
	for (size_t i = 0; i < sizeof LEFT_OUT / sizeof LEFT_OUT[0]; i++)
		if (starts_with(name, LEFT_OUT[i])) {
			printf("car: left out %s and what is under it\n", name);
			return;
		}
	const Matrix own = node_matrix(node);
	Matrix whole = multiply(parent, &own);
	for (uint32_t wheel = 0; wheel < CAR_WHEELS && group == CAR_GROUP_BODY; wheel++) {
		if (strcmp(name, WHEELS[wheel]) != 0)
			continue;
		group = CAR_GROUP_WHEEL + wheel;
		wheel_found[wheel] = true;
		for (int axis = 0; axis < 3; axis++)
			wheels[wheel][axis] = whole.m[12 + axis];
		// From here down: the model's turn of its axes, and no more.
		whole = *root;
	}
	double mesh_index = 0.0;
	if (number_of(node, "mesh", &mesh_index)) {
		Json list;
		Json primitive;
		if (!json_member(item(meshes, mesh_index, "a mesh"), "primitives", &list))
			fail("a mesh has no primitives", name);
		for (bool more = json_first(list, &primitive); more; more = json_next(&primitive)) {
			double mode = 4.0;
			double material = 0.0;
			double indices = 0.0;
			double positions = 0.0;
			double normals = 0.0;
			Json attributes;
			number_of(primitive, "mode", &mode);
			if (mode != 4.0 || !number_of(primitive, "material", &material) || !number_of(primitive, "indices", &indices) ||
				!json_member(primitive, "attributes", &attributes) || !number_of(attributes, "POSITION", &positions) ||
				!number_of(attributes, "NORMAL", &normals) || material >= MATERIALS_MAX ||
				material >= (double)materials_json.count)
				fail("a primitive isn't triangles with indices, normals and a material", name);
			if (primitive_count == PRIMITIVES_MAX)
				fail("the model has too many primitives", NULL);
			const Material *const look = &materials[(size_t)material];
			Primitive *const kept = &primitives[primitive_count++];
			kept->bucket = group * 2 + (look->glass > 0.5 ? 1 : 0);
			kept->material = (uint32_t)material;
			kept->positions = (uint32_t)positions;
			kept->normals = (uint32_t)normals;
			kept->indices = (uint32_t)indices;
			kept->matrix = whole;
			kept->coords = -1;
			double coords = 0.0;
			if (look->occlusion >= 0 && number_of(attributes, look->occlusion_coords == 1 ? "TEXCOORD_1" : "TEXCOORD_0",
					&coords))
				kept->coords = (int)coords;
		}
	}
	Json children;
	Json child;
	if (json_member(node, "children", &children))
		for (bool more = json_first(children, &child); more; more = json_next(&child)) {
			double under = 0.0;
			if (!json_number(child, &under))
				fail("a node's child isn't a number", name);
			walk(under, &whole, group, root);
		}
}

// How much light a picture says reaches a place, 0 to 1, between its four pixels about the place.
static double light_at(const Picture *picture, double u, double v)
{
	const double x = fmin(fmax(u, 0.0), 1.0) * (double)(picture->width - 1);
	const double y = fmin(fmax(v, 0.0), 1.0) * (double)(picture->height - 1);
	const int left = (int)x;
	const int top = (int)y;
	const int right = left + 1 < picture->width ? left + 1 : left;
	const int bottom = top + 1 < picture->height ? top + 1 : top;
	const double across = x - (double)left;
	const double down = y - (double)top;
	const uint8_t *const p = picture->pixels;
	const size_t w = (size_t)picture->width;
	const double upper = p[((size_t)top * w + (size_t)left) * 3] * (1.0 - across) +
		p[((size_t)top * w + (size_t)right) * 3] * across;
	const double lower = p[((size_t)bottom * w + (size_t)left) * 3] * (1.0 - across) +
		p[((size_t)bottom * w + (size_t)right) * 3] * across;
	return (upper * (1.0 - down) + lower * down) / 255.0;
}

static void put_u32(FILE *file, uint32_t value)
{
	const uint8_t bytes[4] = { (uint8_t)(value >> 24), (uint8_t)(value >> 16), (uint8_t)(value >> 8), (uint8_t)value };
	if (fwrite(bytes, 1, 4, file) != 4)
		fail("car.bin can't be written", NULL);
}

static void put_u16(FILE *file, uint32_t value)
{
	const uint8_t bytes[2] = { (uint8_t)(value >> 8), (uint8_t)value };
	if (fwrite(bytes, 1, 2, file) != 2)
		fail("car.bin can't be written", NULL);
}

static uint32_t hundredths(double metres)
{
	return (uint32_t)(int32_t)lround(metres * 100000.0);
}

static uint32_t byte_of(double share)
{
	return (uint32_t)lround(fmin(fmax(share, 0.0), 1.0) * 255.0);
}

int main(int argc, char **argv)
{
	if (argc != 3) {
		fprintf(stderr, "car <the folder of CarConcept.gltf and the files it names> <car.bin>\n");
		return 1;
	}
	folder = argv[1];
	size_t text_bytes = 0;
	const char *const text = (const char *)read_file("CarConcept.gltf", &text_bytes);
	const Json gltf = json_text(text, text_bytes);
	if (json_kind(gltf) != '{' || !json_after(gltf))
		fail("CarConcept.gltf isn't JSON", NULL);
	nodes = list_of(gltf, "nodes");
	meshes = list_of(gltf, "meshes");
	materials_json = list_of(gltf, "materials");
	accessors = list_of(gltf, "accessors");
	views = list_of(gltf, "bufferViews");
	textures = list_of(gltf, "textures");
	images = list_of(gltf, "images");
	const List buffers = list_of(gltf, "buffers");
	char buffer_name[NAME_MAX_BYTES];
	Json uri;
	if (buffers.count != 1 || !json_member(buffers.at[0], "uri", &uri) ||
		!json_string(uri, buffer_name, sizeof buffer_name))
		fail("the model's data isn't one file", NULL);
	buffer = read_file(buffer_name, &buffer_bytes);
	if (materials_json.count > MATERIALS_MAX)
		fail("the model has too many materials", NULL);
	for (size_t i = 0; i < materials_json.count; i++)
		read_material(materials_json.at[i], &materials[i]);

	// The scene's first node turns the model's axes to glTF's, y up and z the way the car faces: a wheel's own
	// parts are turned so too, and no more.
	const List scenes = list_of(gltf, "scenes");
	double roots[4];
	if (scenes.count < 1 || numbers_of(scenes.at[0], "nodes", roots, 4) != 1)
		fail("the model's scene isn't one node", NULL);
	Matrix root = node_matrix(item(nodes, roots[0], "the scene's node"));
	root.m[12] = root.m[13] = root.m[14] = 0.0;
	const Matrix none = identity();
	walk(roots[0], &none, CAR_GROUP_BODY, &root);
	for (uint32_t wheel = 0; wheel < CAR_WHEELS; wheel++)
		if (!wheel_found[wheel])
			fail("the model lacks a wheel", WHEELS[wheel]);

	// The primitives of a bucket go into parts, one after another, a part as many as its 16-bit indices reach.
	static CarPart parts[CAR_PARTS_MAX];
	uint32_t part_count = 0;
	uint32_t vertex_total = 0;
	uint32_t index_total = 0;
	for (uint32_t i = 0; i < primitive_count; i++) {
		uint32_t count = 0;
		size_t stride = 0;
		accessor(primitives[i].positions, "VEC3", 5126.0, 12, &count, &stride);
		vertex_total += count;
		accessor(primitives[i].indices, "SCALAR", 5123.0, 2, &count, &stride);
		index_total += count + 1;
	}
	uint32_t (*const vertices)[CAR_VERTEX_WORDS] = malloc((size_t)vertex_total * sizeof *vertices);
	uint16_t *const indices = malloc((size_t)(index_total + CAR_PARTS_MAX) * sizeof *indices);
	if (!vertices || !indices)
		fail("no memory", NULL);
	uint32_t vertex_count = 0;
	uint32_t index_count = 0;
	double low[3] = { 1e9, 1e9, 1e9 };
	double high[3] = { -1e9, -1e9, -1e9 };
	double wheel_reach = 0.0;
	uint32_t triangles[BUCKETS] = { 0 };
	for (uint32_t bucket = 0; bucket < BUCKETS; bucket++) {
		CarPart *part = NULL;
		for (uint32_t i = 0; i < primitive_count; i++) {
			const Primitive *const primitive = &primitives[i];
			if (primitive->bucket != bucket)
				continue;
			const Material *const look = &materials[primitive->material];
			uint32_t count = 0;
			uint32_t normal_count = 0;
			uint32_t coord_count = 0;
			uint32_t corner_count = 0;
			size_t stride = 0;
			size_t normal_stride = 0;
			size_t coord_stride = 0;
			size_t corner_stride = 0;
			const uint8_t *const places = accessor(primitive->positions, "VEC3", 5126.0, 12, &count, &stride);
			const uint8_t *const normals = accessor(primitive->normals, "VEC3", 5126.0, 12, &normal_count, &normal_stride);
			const uint8_t *const coords = primitive->coords < 0 ? NULL
				: accessor(primitive->coords, "VEC2", 5126.0, 8, &coord_count, &coord_stride);
			const uint8_t *const corners =
				accessor(primitive->indices, "SCALAR", 5123.0, 2, &corner_count, &corner_stride);
			if (normal_count != count || (coords && coord_count != count) || corner_count % 3 != 0 ||
				count > CAR_PART_VERTICES_MAX)
				fail("a primitive's numbers don't agree", NULL);
			if (!part || part->vertex_count + count > CAR_PART_VERTICES_MAX) {
				if (part_count == CAR_PARTS_MAX)
					fail("the car has too many parts", NULL);
				// A part's indices start on a whole word.
				if (index_count % 2 != 0)
					indices[index_count++] = 0;
				part = &parts[part_count++];
				*part = (CarPart){ .group = bucket / 2, .glass = bucket % 2 != 0, .first_vertex = vertex_count,
					.first_index = index_count };
			}
			const double *const m = primitive->matrix.m;
			const uint32_t base = part->vertex_count;
			for (uint32_t v = 0; v < count; v++) {
				const uint8_t *const at = places + (size_t)v * stride;
				const uint8_t *const facing = normals + (size_t)v * normal_stride;
				const double own[3] = { le_float(at), le_float(at + 4), le_float(at + 8) };
				const double out[3] = { le_float(facing), le_float(facing + 4), le_float(facing + 8) };
				double place[3];
				double normal[3];
				for (int row = 0; row < 3; row++) {
					place[row] = m[row] * own[0] + m[4 + row] * own[1] + m[8 + row] * own[2] + m[12 + row];
					normal[row] = m[row] * out[0] + m[4 + row] * out[1] + m[8 + row] * out[2];
				}
				const double length = sqrt(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
				uint32_t shares[3];
				uint32_t faces[3];
				for (int axis = 0; axis < 3; axis++) {
					if (fabs(place[axis]) > CAR_REACH_M)
						fail("a vertex lies further out than a car reaches", NULL);
					shares[axis] = (uint32_t)(int32_t)lround(place[axis] / CAR_REACH_M * 32767.0) & 0xFFFFu;
					faces[axis] = (uint32_t)(int32_t)lround((length > 0.0 ? normal[axis] / length : 0.0) * 127.0) & 0xFFu;
					if (bucket / 2 == CAR_GROUP_BODY) {
						low[axis] = fmin(low[axis], place[axis]);
						high[axis] = fmax(high[axis], place[axis]);
					}
				}
				if (bucket / 2 != CAR_GROUP_BODY)
					wheel_reach = fmax(wheel_reach, sqrt(place[1] * place[1] + place[2] * place[2]));
				double light = 1.0;
				if (coords) {
					const uint8_t *const uv = coords + (size_t)v * coord_stride;
					const double painted = light_at(&pictures[look->occlusion], le_float(uv), le_float(uv + 4));
					light = 1.0 + (painted - 1.0) * fmin(look->occlusion_strength, 1.0);
				}
				uint32_t *const words = vertices[vertex_count + v];
				words[0] = shares[0] | shares[1] << 16;
				words[1] = shares[2];
				words[2] = faces[0] | faces[1] << 8 | faces[2] << 16;
				words[3] = byte_of(look->rgb[0]) | byte_of(look->rgb[1]) << 8 | byte_of(look->rgb[2]) << 16 |
					byte_of(look->gloss) << 24;
				words[4] = byte_of(look->metal) | look->lamp << 8 | byte_of(look->glass) << 16 | byte_of(light) << 24;
			}
			for (uint32_t c = 0; c < corner_count; c++) {
				const uint8_t *const at = corners + (size_t)c * corner_stride;
				const uint32_t corner = (uint32_t)at[0] | (uint32_t)at[1] << 8;
				if (corner >= count)
					fail("an index names a vertex its primitive hasn't", NULL);
				indices[index_count++] = (uint16_t)(base + corner);
			}
			vertex_count += count;
			part->vertex_count += count;
			part->index_count += corner_count;
			triangles[bucket] += corner_count / 3;
		}
	}
	if (index_count % 2 != 0)
		indices[index_count++] = 0;

	// The wheels stand on the ground, and the ground is at 0: so each wheel's middle is as high as it is wide.
	uint32_t all = 0;
	for (uint32_t bucket = 0; bucket < BUCKETS; bucket++) {
		all += triangles[bucket];
		printf("car: %-7s %u%s: %u triangles\n", bucket / 2 == CAR_GROUP_BODY ? "body" : "wheel", (unsigned)(bucket / 2),
			bucket % 2 ? ", glass" : "", (unsigned)triangles[bucket]);
	}
	printf("car: %u triangles and %u vertices in %u parts; the body spans %.3f to %.3f m across, %.3f to %.3f up "
		"and %.3f to %.3f along; a wheel reaches %.3f m from its axle\n", (unsigned)all, (unsigned)vertex_count,
		(unsigned)part_count, low[0], high[0], low[1], high[1], low[2], high[2], wheel_reach);
	for (uint32_t wheel = 0; wheel < CAR_WHEELS; wheel++)
		printf("car: %s is at %.3f across, %.3f up and %.3f along\n", WHEELS[wheel], wheels[wheel][0], wheels[wheel][1],
			wheels[wheel][2]);
	// What a car is, or this is some other model, or it has been read wrongly: longer than wide, wider than a
	// metre, its front wheels ahead of its rear ones and on the left what is named so, and standing on its wheels.
	const bool a_car = all > 50000 && high[2] - low[2] > 3.0 && high[2] - low[2] < 2.0 * CAR_REACH_M &&
		high[0] - low[0] > 1.2 && high[0] - low[0] < high[2] - low[2] && high[1] > 0.8 && high[1] < 2.5 &&
		wheels[0][2] > wheels[2][2] + 1.5 && wheels[0][0] > 0.5 && wheels[1][0] < -0.5 && wheel_reach > 0.2 &&
		wheel_reach < 0.6 && fabs(wheels[0][1] - wheel_reach) < 0.05 && fabs(wheels[3][1] - wheel_reach) < 0.05;
	if (!a_car)
		fail("what was read isn't a car standing on its wheels, facing along z", NULL);

	FILE *const file = fopen(argv[2], "wb");
	if (!file)
		fail("car.bin can't be made", argv[2]);
	if (fwrite(CAR_MAGIC, 1, 4, file) != 4)
		fail("car.bin can't be written", NULL);
	put_u32(file, part_count);
	put_u32(file, vertex_count);
	put_u32(file, index_count);
	for (uint32_t wheel = 0; wheel < CAR_WHEELS; wheel++)
		for (int axis = 0; axis < 3; axis++)
			put_u32(file, hundredths(wheels[wheel][axis]));
	put_u32(file, hundredths(wheel_reach));
	for (int axis = 0; axis < 3; axis++)
		put_u32(file, hundredths(low[axis]));
	for (int axis = 0; axis < 3; axis++)
		put_u32(file, hundredths(high[axis]));
	for (uint32_t i = 0; i < part_count; i++) {
		put_u32(file, parts[i].group);
		put_u32(file, parts[i].glass);
		put_u32(file, parts[i].first_vertex);
		put_u32(file, parts[i].vertex_count);
		put_u32(file, parts[i].first_index);
		put_u32(file, parts[i].index_count);
	}
	for (uint32_t i = 0; i < vertex_count; i++)
		for (uint32_t word = 0; word < CAR_VERTEX_WORDS; word++)
			put_u32(file, vertices[i][word]);
	for (uint32_t i = 0; i < index_count; i++)
		put_u16(file, indices[i]);
	if (fclose(file) != 0)
		fail("car.bin can't be written", NULL);
	return 0;
}
