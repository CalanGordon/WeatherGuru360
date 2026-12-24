// Makes fleet.bin, the traffic's vehicles and the people who walk beside them, which the app has built in
// (src/fleet.h). The vehicles are models the Open Source Robotics Foundation made for its simulator Gazebo: a
// hatchback, an SUV and a coach (github.com/osrf/gazebo_models, CC BY 3.0, Copyright 2012 Nathan Koenig) and
// a box truck (Open Robotics, "TruckBox", CC BY 4.0, from fuel.gazebosim.org); the walker is Open Robotics's
// "Male visitor" (CC0, from fuel.gazebosim.org too). The build runs it on GitHub's machine, never the console:
//
//     fleet <the folder of the models' files> <fleet.bin>
//
// Each model is a Wavefront OBJ of a thousand triangles or two and a picture laid on it. The tool turns each
// into the vehicle's own axes, on its wheels on the ground at the size a vehicle of its kind is, its body and
// its wheels apart so the app can turn them, and packs its pictures as the GPU takes them. Gazebo's pictures
// say which of their texels are paint by being opaque there, so a vehicle can be given a colour: that, where
// a picture is glass and where it is a rear light go into a second picture of marks beside each.

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/fleet.h"
#include "../src/image.h"

#define STBI_NO_STDIO
#include "stb_image.h"

enum {
	PATH_MAX_BYTES = 1024,
	// What a body's picture and a wheel's are made no larger than, a side.
	BODY_SIDE = 512,
	WHEEL_SIDE = 256,
	MARKS_SIDE = 256,
	CAPS_MAX = 4,
};

// How a picture says what is paint.
typedef enum {
	// Nothing of it is: the vehicle is the colour its picture has.
	PAINT_NONE,
	// Where it is opaque, as Gazebo's are.
	PAINT_OPAQUE,
	// Where it is light and has no colour of its own.
	PAINT_LIGHT,
} PaintRule;

// A wheel's picture has the wheel's face with its maker's badge at the middle: a disc there is made plain.
typedef struct {
	float x;
	float y;
	float radius;
} Cap;

typedef struct {
	const char *file;
	uint32_t side;
	PaintRule paint;
	// Whether its glass is what is bluish, and not what is plain and grey.
	bool blue_glass;
	uint32_t cap_count;
	Cap caps[CAPS_MAX];
} PictureSource;

typedef struct {
	const char *name;
	const char *mesh;
	uint32_t kind;
	bool painted;
	double length_m;
	uint32_t share;
	// Which of the file's axes the vehicle's left, up and ahead are, 0 to 2, and whether against it.
	int axis[3];
	double sign[3];
	// Its body's picture and its wheels', of the pictures below; the latter also where it has no wheels apart.
	uint32_t body_picture;
	uint32_t wheel_picture;
	bool has_wheels;
} ModelSource;

static const PictureSource PICTURES[] = {
	{ "hatchback.png", BODY_SIDE, PAINT_OPAQUE, false, 0, { { 0.0f, 0.0f, 0.0f } } },
	{ "suv.png", BODY_SIDE, PAINT_OPAQUE, false, 0, { { 0.0f, 0.0f, 0.0f } } },
	{ "bus.png", BODY_SIDE, PAINT_NONE, false, 0, { { 0.0f, 0.0f, 0.0f } } },
	{ "truck.png", BODY_SIDE, PAINT_LIGHT, true, 0, { { 0.0f, 0.0f, 0.0f } } },
	{ "wheels3.png", WHEEL_SIDE, PAINT_NONE, false, 3,
		{ { 0.247f, 0.238f, 0.045f }, { 0.742f, 0.242f, 0.045f }, { 0.742f, 0.742f, 0.045f } } },
	{ "wheels_01.png", WHEEL_SIDE, PAINT_NONE, false, 3,
		{ { 0.250f, 0.250f, 0.050f }, { 0.750f, 0.250f, 0.050f }, { 0.750f, 0.750f, 0.050f } } },
};
enum { PICTURE_SOURCES = sizeof PICTURES / sizeof PICTURES[0] };

// Gazebo's models stand with z up; the hatchback and the coach face against y, the SUV along it, and the
// truck along x. The truck is the van again, longer, and in the white its picture has: a model that isn't
// painted is given white for its paint.
static const ModelSource MODELS[] = {
	{ "hatchback", "hatchback.obj", TRAFFIC_CAR, true, 4.00, 780, { 0, 2, 1 }, { 1, 1, -1 }, 0, 4, true },
	{ "SUV", "suv.obj", TRAFFIC_CAR, true, 4.70, 220, { 0, 2, 1 }, { -1, 1, 1 }, 1, 5, true },
	{ "box van", "truck.obj", TRAFFIC_VAN, true, 5.30, 1000, { 1, 2, 0 }, { 1, 1, 1 }, 3, 3, false },
	{ "box truck", "truck.obj", TRAFFIC_TRUCK, false, 6.60, 1000, { 1, 2, 0 }, { 1, 1, 1 }, 3, 3, false },
	{ "coach", "bus.obj", TRAFFIC_BUS, false, 12.30, 1000, { 0, 2, 1 }, { 1, 1, -1 }, 2, 5, true },
};
enum { MODEL_SOURCES = sizeof MODELS / sizeof MODELS[0] };

static void fail(const char *what, const char *which)
{
	fprintf(stderr, "fleet: %s%s%s\n", what, which ? ": " : "", which ? which : "");
	exit(1);
}

static uint8_t *read_file(const char *folder, const char *name, size_t *size_bytes)
{
	char path[PATH_MAX_BYTES];
	if (snprintf(path, sizeof path, "%s/%s", folder, name) >= (int)sizeof path)
		fail("a path is too long", name);
	FILE *const file = fopen(path, "rb");
	if (!file)
		fail("a file can't be opened", path);
	if (fseek(file, 0, SEEK_END) != 0)
		fail("a file can't be read", path);
	const long size = ftell(file);
	if (size <= 0 || fseek(file, 0, SEEK_SET) != 0)
		fail("a file can't be read", path);
	uint8_t *const bytes = malloc((size_t)size + 1);
	if (!bytes || fread(bytes, 1, (size_t)size, file) != (size_t)size)
		fail("a file can't be read", path);
	bytes[size] = 0;
	fclose(file);
	*size_bytes = (size_t)size;
	return bytes;
}

// The pictures, as they go into the file.
typedef struct {
	uint32_t width;
	uint32_t height;
	uint32_t levels;
	uint16_t *words;
	size_t word_count;
} Packed;

static Packed packed[FLEET_PICTURES_MAX];
static uint32_t packed_count;

static uint32_t pack(Image *image, const char *name)
{
	if (packed_count >= FLEET_PICTURES_MAX)
		fail("there are too many pictures", name);
	Packed *const to = &packed[packed_count];
	to->width = image->width;
	to->height = image->height;
	to->levels = image_dxt1_levels(image->width, image->height);
	to->word_count = image_dxt1_words(image->width, image->height, to->levels);
	to->words = malloc(to->word_count * sizeof to->words[0]);
	if (!to->words || !image_to_dxt1_levels(image, to->levels, to->words))
		fail("a picture couldn't be packed", name);
	return packed_count++;
}

static float channel(uint32_t argb, int shift)
{
	return (float)((argb >> shift) & 0xFFu) / 255.0f;
}

static uint32_t argb_of(float alpha, float red, float green, float blue)
{
	const uint32_t a = (uint32_t)lroundf(fminf(fmaxf(alpha, 0.0f), 1.0f) * 255.0f);
	const uint32_t r = (uint32_t)lroundf(fminf(fmaxf(red, 0.0f), 1.0f) * 255.0f);
	const uint32_t g = (uint32_t)lroundf(fminf(fmaxf(green, 0.0f), 1.0f) * 255.0f);
	const uint32_t b = (uint32_t)lroundf(fminf(fmaxf(blue, 0.0f), 1.0f) * 255.0f);
	return a << 24 | r << 16 | g << 8 | b;
}

// A picture's file made into the picture the GPU is given and its marks beside it. `marks` is left alone
// where a picture has none to say.
static void make_pictures(const char *folder, const PictureSource *source, uint32_t *picture, uint32_t *marks)
{
	size_t size = 0;
	uint8_t *const bytes = read_file(folder, source->file, &size);
	int width = 0;
	int height = 0;
	int channels = 0;
	uint8_t *const rgba = stbi_load_from_memory(bytes, (int)size, &width, &height, &channels, 4);
	if (!rgba || width < 16 || height < 16)
		fail("a picture doesn't decode", source->file);
	free(bytes);
	Image image = { (uint32_t)width, (uint32_t)height, malloc((size_t)width * (size_t)height * sizeof(uint32_t)) };
	if (!image.argb)
		fail("no memory for a picture", source->file);
	for (size_t i = 0; i < (size_t)width * (size_t)height; i++)
		image.argb[i] = (uint32_t)rgba[i * 4 + 3] << 24 | (uint32_t)rgba[i * 4] << 16 | (uint32_t)rgba[i * 4 + 1] << 8 |
			rgba[i * 4 + 2];
	stbi_image_free(rgba);

	// A wheel's badge, made the plain colour of what it is on.
	for (uint32_t c = 0; c < source->cap_count; c++) {
		const Cap *const cap = &source->caps[c];
		const float middle_x = cap->x * (float)image.width;
		const float middle_y = cap->y * (float)image.height;
		const float radius = cap->radius * (float)image.width;
		double mean[3] = { 0.5, 0.5, 0.5 };
		for (int pass = 0; pass < 2; pass++) {
			double sum[3] = { 0, 0, 0 };
			double count = 0;
			for (uint32_t y = 0; y < image.height; y++) {
				for (uint32_t x = 0; x < image.width; x++) {
					const float away = hypotf((float)x + 0.5f - middle_x, (float)y + 0.5f - middle_y);
					uint32_t *const at = &image.argb[(size_t)y * image.width + x];
					// The first pass takes the colour of the ring about the badge, the second lays it on.
					if (pass == 0 && away >= radius && away < radius * 1.25f) {
						sum[0] += channel(*at, 16);
						sum[1] += channel(*at, 8);
						sum[2] += channel(*at, 0);
						count += 1.0;
					} else if (pass == 1 && away < radius) {
						// A little darker toward its middle, so it is still a cap and not a hole.
						const float shade = 0.82f + 0.18f * away / radius;
						*at = argb_of(channel(*at, 24), (float)mean[0] * shade, (float)mean[1] * shade, (float)mean[2] * shade);
					}
				}
			}
			if (pass == 0)
				for (int k = 0; k < 3; k++)
					mean[k] = count > 0 ? sum[k] / count : 0.5;
		}
	}

	// Halved until it is the size wanted: every texel's colour counts, see-through or not, as Gazebo's pictures
	// have the colours of their glass and their lamps under what they say is see-through.
	while (image.width > source->side || image.height > source->side) {
		Image half = { 0, 0, NULL };
		if (!image_halve(&half, &image))
			fail("no memory for a picture", source->file);
		image_free(&image);
		image = half;
	}
	if (image.width != image.height || (image.width & (image.width - 1)) != 0 || image.width < 64)
		fail("a picture isn't a square with a power of two a side", source->file);

	// The marks, at the picture's own size first: red for paint, green for glass, blue for a rear light.
	const uint32_t side = image.width;
	Image marked = { side, side, malloc((size_t)side * side * sizeof(uint32_t)) };
	if (!marked.argb)
		fail("no memory for a picture", source->file);
	uint32_t painted = 0;
	uint32_t glazed = 0;
	uint32_t lamps = 0;
	for (uint32_t y = 0; y < side; y++) {
		for (uint32_t x = 0; x < side; x++) {
			const uint32_t texel = image.argb[(size_t)y * side + x];
			const float alpha = channel(texel, 24);
			const float red = channel(texel, 16);
			const float green = channel(texel, 8);
			const float blue = channel(texel, 0);
			const float most = fmaxf(red, fmaxf(green, blue));
			const float least = fminf(red, fminf(green, blue));
			const float light = red * 0.30f + green * 0.59f + blue * 0.11f;
			float paint = 0.0f;
			if (source->paint == PAINT_OPAQUE)
				paint = alpha;
			else if (source->paint == PAINT_LIGHT)
				paint = alpha > 0.5f && most - least < 0.035f ? fminf(fmaxf((light - 0.62f) / 0.12f, 0.0f), 1.0f) : 0.0f;
			// How much the picture changes about the texel: glass is plain, and what is under a vehicle is not.
			float rough = 0.0f;
			for (int dy = -2; dy <= 2; dy += 2) {
				for (int dx = -2; dx <= 2; dx += 2) {
					const uint32_t nx = (uint32_t)fminf(fmaxf((float)((int)x + dx), 0.0f), (float)(side - 1));
					const uint32_t ny = (uint32_t)fminf(fmaxf((float)((int)y + dy), 0.0f), (float)(side - 1));
					const uint32_t near = image.argb[(size_t)ny * side + nx];
					const float near_light = channel(near, 16) * 0.30f + channel(near, 8) * 0.59f + channel(near, 0) * 0.11f;
					rough = fmaxf(rough, fabsf(near_light - light));
				}
			}
			float glass = 0.0f;
			if (source->blue_glass)
				glass = alpha > 0.5f && blue > red + 0.03f && light > 0.35f ? 1.0f : 0.0f;
			else if (source->paint == PAINT_OPAQUE || source->paint == PAINT_NONE)
				glass = alpha < 0.5f && most - least < 0.06f && rough < 0.045f && light > 0.02f && light < 0.80f ? 1.0f : 0.0f;
			float lamp = paint < 0.5f && red > 0.40f && red > green * 1.9f && red > blue * 1.9f ? 1.0f : 0.0f;
			// A wheel's picture has neither glass nor lamps, whatever is plain or red in it.
			if (source->cap_count) {
				glass = 0.0f;
				lamp = 0.0f;
			}
			glass *= 1.0f - lamp;
			painted += paint > 0.5f;
			glazed += glass > 0.5f;
			lamps += lamp > 0.5f;
			marked.argb[(size_t)y * side + x] = argb_of(1.0f, paint, glass, lamp);
		}
	}
	// Paint is kept as the light and shade the picture has there, with no colour: a vehicle's own is laid on.
	if (source->paint != PAINT_NONE) {
		for (size_t i = 0; i < (size_t)side * side; i++) {
			const float paint = channel(marked.argb[i], 16);
			const uint32_t texel = image.argb[i];
			const float light = channel(texel, 16) * 0.30f + channel(texel, 8) * 0.59f + channel(texel, 0) * 0.11f;
			image.argb[i] = argb_of(1.0f, channel(texel, 16) + (light - channel(texel, 16)) * paint,
				channel(texel, 8) + (light - channel(texel, 8)) * paint, channel(texel, 0) + (light - channel(texel, 0)) * paint);
		}
	}
	while (marked.width > MARKS_SIDE) {
		Image half = { 0, 0, NULL };
		if (!image_halve(&half, &marked))
			fail("no memory for a picture", source->file);
		image_free(&marked);
		marked = half;
	}
	*picture = pack(&image, source->file);
	const double all = (double)side * side;
	printf("fleet: %s is %ux%u in %u levels: %.0f%% of it paint, %.0f%% glass and %.1f%% rear lights\n", source->file,
		(unsigned)image.width, (unsigned)image.height, (unsigned)packed[*picture].levels, 100.0 * painted / all,
		100.0 * glazed / all, 100.0 * lamps / all);
	if (painted || glazed || lamps)
		*marks = pack(&marked, source->file);
	if (source->paint == PAINT_OPAQUE && (painted < all * 0.15 || painted > all * 0.85))
		fail("a picture that should say where its paint is doesn't", source->file);
	image_free(&image);
	image_free(&marked);
}

// A model as its file has it.
typedef struct {
	double (*places)[3];
	double (*coords)[2];
	double (*normals)[3];
	uint32_t place_count;
	uint32_t coord_count;
	uint32_t normal_count;
	// A triangle's corners: place, coords, normal, each counted from 0, the last two -1 where the file has
	// none; and which part it is of.
	int32_t (*corners)[3];
	uint8_t *corner_part;
	uint32_t corner_count;
} Mesh;

static uint32_t part_of(const char *group, bool has_wheels)
{
	if (!has_wheels || !strstr(group, "Wheel"))
		return FLEET_BODY;
	if (!strstr(group, "Front"))
		return FLEET_WHEELS_REAR;
	return strstr(group, "Left") ? FLEET_WHEEL_FRONT_LEFT : FLEET_WHEEL_FRONT_RIGHT;
}

static void read_mesh(const char *folder, const ModelSource *source, Mesh *mesh)
{
	size_t size = 0;
	char *const text = (char *)read_file(folder, source->mesh, &size);
	uint32_t lines = 1;
	for (size_t i = 0; i < size; i++)
		lines += text[i] == '\n';
	memset(mesh, 0, sizeof *mesh);
	mesh->places = malloc(lines * sizeof mesh->places[0]);
	mesh->coords = malloc(lines * sizeof mesh->coords[0]);
	mesh->normals = malloc(lines * sizeof mesh->normals[0]);
	// A face of more than three corners is a fan of triangles: no more corners than the file has numbers.
	mesh->corners = malloc((size / 2 + 16) * sizeof mesh->corners[0]);
	mesh->corner_part = malloc(size / 2 + 16);
	if (!mesh->places || !mesh->coords || !mesh->normals || !mesh->corners || !mesh->corner_part)
		fail("no memory for a model", source->mesh);
	uint32_t part = FLEET_BODY;
	char *line = text;
	while (line && *line) {
		char *const end = strchr(line, '\n');
		if (end)
			*end = '\0';
		const size_t length = strlen(line);
		if (length && line[length - 1] == '\r')
			line[length - 1] = '\0';
		if (line[0] == 'v' && line[1] == ' ') {
			double *const to = mesh->places[mesh->place_count++];
			if (sscanf(line + 2, "%lf %lf %lf", &to[0], &to[1], &to[2]) != 3)
				fail("a vertex's line can't be read", source->mesh);
		} else if (line[0] == 'v' && line[1] == 't') {
			double *const to = mesh->coords[mesh->coord_count++];
			if (sscanf(line + 3, "%lf %lf", &to[0], &to[1]) != 2)
				fail("a picture coordinate's line can't be read", source->mesh);
		} else if (line[0] == 'v' && line[1] == 'n') {
			double *const to = mesh->normals[mesh->normal_count++];
			if (sscanf(line + 3, "%lf %lf %lf", &to[0], &to[1], &to[2]) != 3)
				fail("a normal's line can't be read", source->mesh);
		} else if ((line[0] == 'g' || line[0] == 'o') && line[1] == ' ') {
			part = part_of(line + 2, source->has_wheels);
		} else if (line[0] == 'f' && line[1] == ' ') {
			int32_t face[16][3];
			uint32_t count = 0;
			char *at = line + 2;
			while (*at && count < 16) {
				while (*at == ' ')
					at++;
				if (!*at)
					break;
				int32_t numbers[3] = { 0, 0, 0 };
				for (int k = 0; k < 3; k++) {
					numbers[k] = (int32_t)strtol(at, &at, 10);
					if (*at != '/')
						break;
					at++;
				}
				while (*at && *at != ' ')
					at++;
				// Counted from 1 in the file, and from the end where under 0.
				const int32_t counts[3] = { (int32_t)mesh->place_count, (int32_t)mesh->coord_count,
					(int32_t)mesh->normal_count };
				for (int k = 0; k < 3; k++) {
					const int32_t n = numbers[k] < 0 ? counts[k] + numbers[k] : numbers[k] - 1;
					if (n >= counts[k] || (k == 0 && n < 0))
						fail("a face names a vertex the file hasn't", source->mesh);
					face[count][k] = n < 0 ? -1 : n;
				}
				count++;
			}
			for (uint32_t k = 1; k + 1 < count; k++) {
				const uint32_t three[3] = { 0, k, k + 1 };
				for (int c = 0; c < 3; c++) {
					memcpy(mesh->corners[mesh->corner_count], face[three[c]], sizeof face[0]);
					mesh->corner_part[mesh->corner_count++] = (uint8_t)part;
				}
			}
		}
		line = end ? end + 1 : NULL;
	}
	free(text);
	if (mesh->corner_count < 300 || mesh->coord_count == 0)
		fail("a model has too little in it to be one", source->mesh);
}

// The people who walk (src/traffic.h): Open Robotics's "Male visitor", a man walking, which its makers gave to
// the public domain (CC0), from fuel.gazebosim.org. It is a COLLADA file as Blender writes one: a mesh, the
// skeleton it hangs on, and a walk of one stride, each joint's matrix at so many moments. The app has no
// skeletons, so the walk is made into poses here, each the whole mesh as it stands at one moment of the stride,
// which the app shows one after another (src/fleet.h). The file is read for what such a file has and no more.
enum {
	WALKER_POSES = 24,
	NODES_MAX = 128,
	JOINTS_MAX = 64,
	KEYS_MAX = 64,
	INFLUENCES = 4,
	NAME_MAX_BYTES = 96,
};

_Static_assert((int)WALKER_POSES <= (int)FLEET_POSES_MAX, "the app has room for so many poses");

static const char WALKER_FILE[] = "walker.dae";
static const char WALKER_PICTURE[] = "walker.png";

// As COLLADA writes one: row after row, for vectors that stand to its right.
typedef struct {
	double m[16];
} Matrix;

static const Matrix IDENTITY = { { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 } };

static Matrix matrix_times(const Matrix *a, const Matrix *b)
{
	Matrix out;
	for (int row = 0; row < 4; row++) {
		for (int column = 0; column < 4; column++) {
			double sum = 0.0;
			for (int k = 0; k < 4; k++)
				sum += a->m[row * 4 + k] * b->m[k * 4 + column];
			out.m[row * 4 + column] = sum;
		}
	}
	return out;
}

static void matrix_point(const Matrix *matrix, const double in[3], double out[3])
{
	for (int row = 0; row < 3; row++)
		out[row] = matrix->m[row * 4] * in[0] + matrix->m[row * 4 + 1] * in[1] + matrix->m[row * 4 + 2] * in[2] +
			matrix->m[row * 4 + 3];
}

// Where the next tag of a name opens, from `from` and before `limit`; NULL if none does.
static const char *tag_next(const char *from, const char *limit, const char *name)
{
	const size_t length = strlen(name);
	const char *at = from;
	while (at && at < limit) {
		at = memchr(at, '<', (size_t)(limit - at));
		if (!at)
			return NULL;
		if ((size_t)(limit - at) > length + 1 && memcmp(at + 1, name, length) == 0 &&
			(at[length + 1] == ' ' || at[length + 1] == '>' || at[length + 1] == '/'))
			return at;
		at++;
	}
	return NULL;
}

// The value of an attribute of the tag that opens at `tag`; false if it has none, or one too long.
static bool attribute(const char *tag, const char *name, char value[NAME_MAX_BYTES])
{
	const char *const end = strchr(tag, '>');
	const size_t length = strlen(name);
	value[0] = 0;
	if (!end)
		return false;
	for (const char *at = tag; at + length + 3 < end; at++) {
		if (at[0] != ' ' || memcmp(at + 1, name, length) != 0 || at[length + 1] != '=' || at[length + 2] != '"')
			continue;
		const char *const from = at + length + 3;
		const char *const close = memchr(from, '"', (size_t)(end - from));
		if (!close || close - from >= NAME_MAX_BYTES)
			return false;
		memcpy(value, from, (size_t)(close - from));
		value[close - from] = 0;
		return true;
	}
	return false;
}

// What follows the tag that opens at `tag`: its content.
static const char *content_of(const char *tag, const char *what)
{
	const char *const end = tag ? strchr(tag, '>') : NULL;
	if (!end)
		fail("the walker's file lacks", what);
	return end + 1;
}

// So many numbers of a text, one after another.
static double *numbers(const char *text, size_t count, const char *what)
{
	double *const out = malloc((count ? count : 1) * sizeof *out);
	if (!out)
		fail("no memory for the walker's", what);
	const char *at = text;
	for (size_t i = 0; i < count; i++) {
		char *end = NULL;
		out[i] = strtod(at, &end);
		if (end == at)
			fail("the walker's file has fewer numbers than it says of its", what);
		at = end;
	}
	return out;
}

// A part of the file, from the tag that opens it to the one that closes it.
static const char *section(const char *text, const char *name, const char **end)
{
	char closing[NAME_MAX_BYTES];
	const size_t length = strlen(name);
	if (length + 4 > sizeof closing)
		fail("a name too long", name);
	closing[0] = '<';
	closing[1] = '/';
	memcpy(closing + 2, name, length);
	closing[length + 2] = '>';
	closing[length + 3] = 0;
	const char *const start = tag_next(text, text + strlen(text), name);
	*end = start ? strstr(start, closing) : NULL;
	if (!start || !*end)
		fail("the walker's file lacks its", name);
	return start;
}

// The array of a kind whose id ends as said, in a part of the file: its content, and how many it says it holds.
static const char *array_ending(const char *from, const char *limit, const char *kind, const char *ending,
	size_t *count)
{
	const size_t wanted = strlen(ending);
	for (const char *at = tag_next(from, limit, kind); at; at = tag_next(at + 1, limit, kind)) {
		char id[NAME_MAX_BYTES];
		char number[NAME_MAX_BYTES];
		if (!attribute(at, "id", id) || !attribute(at, "count", number))
			continue;
		const size_t length = strlen(id);
		if (length >= wanted && strcmp(id + length - wanted, ending) == 0) {
			*count = (size_t)strtoul(number, NULL, 10);
			return content_of(at, ending);
		}
	}
	fail("the walker's file lacks the array", ending);
	return NULL;
}

typedef struct {
	char id[NAME_MAX_BYTES];
	char sid[NAME_MAX_BYTES];
	int parent;
	Matrix local;
	// Its matrix at each of the walk's moments, or NULL for one that keeps as it is.
	const double *keys;
} Node;

typedef struct {
	// The file's places, and for each the joints it hangs on and by how much.
	uint32_t place_count;
	double (*places)[3];
	uint32_t (*joints)[INFLUENCES];
	double (*weights)[INFLUENCES];
	// The places and their normals as a pose has them, in the app's axes: walker_pose's own.
	double (*posed)[3];
	double (*smooth)[3];
	// 1, or -1 for a file whose walker faces against its x: then it is turned about its upright.
	double turn;
	// 1, or -1 if the file's triangles go round the other way than the app's.
	double outward;
	// The mesh as the GPU has it: a vertex for each place and picture coordinates met together.
	uint32_t vertex_count;
	uint32_t *vertex_place;
	double (*vertex_coords)[2];
	uint32_t index_count;
	uint16_t *indices;
	Node nodes[NODES_MAX];
	uint32_t node_count;
	uint32_t joint_count;
	int joint_node[JOINTS_MAX];
	Matrix inverse_bind[JOINTS_MAX];
	Matrix bind_shape;
	uint32_t key_count;
	double times[KEYS_MAX];
} Walker;

static int node_called(const Walker *walker, const char *name, bool by_id)
{
	for (uint32_t i = 0; i < walker->node_count; i++)
		if (strcmp(by_id ? walker->nodes[i].id : walker->nodes[i].sid, name) == 0)
			return (int)i;
	return -1;
}

static void read_walker(const char *folder, const char *name, Walker *walker)
{
	memset(walker, 0, sizeof *walker);
	walker->outward = 1.0;
	walker->turn = 1.0;
	size_t size = 0;
	uint8_t *const bytes = read_file(folder, name, &size);
	// read_file ends what it read with a 0, and a text has none before that.
	if (strlen((const char *)bytes) != size)
		fail("the walker's file isn't a text", name);
	const char *const text = (const char *)bytes;

	// The mesh: places and picture coordinates, and polygons whose corners name one of each. The file's
	// normals are a polygon's own, which would show every one of them: a pose makes its own (walker_pose).
	const char *part_end = NULL;
	const char *part = section(text, "library_geometries", &part_end);
	size_t count = 0;
	const char *array = array_ending(part, part_end, "float_array", "-positions-array", &count);
	walker->place_count = (uint32_t)(count / 3);
	walker->places = (double (*)[3])numbers(array, count, "places");
	array = array_ending(part, part_end, "float_array", "-map-0-array", &count);
	const size_t coord_count = count / 2;
	double (*const coords)[2] = (double (*)[2])numbers(array, count, "picture coordinates");
	const char *const polygons = tag_next(part, part_end, "polylist");
	const char *const polygons_end = polygons ? strstr(polygons, "</polylist>") : NULL;
	char value[NAME_MAX_BYTES];
	if (!polygons || !polygons_end || polygons_end > part_end || !attribute(polygons, "count", value))
		fail("the walker's file has no list of polygons", name);
	const size_t polygon_count = (size_t)strtoul(value, NULL, 10);
	int offset_of[2] = { -1, -1 };
	size_t stride = 0;
	for (const char *at = tag_next(polygons, polygons_end, "input"); at; at = tag_next(at + 1, polygons_end, "input")) {
		char semantic[NAME_MAX_BYTES];
		if (!attribute(at, "semantic", semantic) || !attribute(at, "offset", value))
			continue;
		const size_t offset = (size_t)strtoul(value, NULL, 10);
		stride = offset + 1 > stride ? offset + 1 : stride;
		if (strcmp(semantic, "VERTEX") == 0)
			offset_of[0] = (int)offset;
		else if (strcmp(semantic, "TEXCOORD") == 0 && offset_of[1] < 0)
			offset_of[1] = (int)offset;
	}
	if (offset_of[0] < 0 || offset_of[1] < 0 || polygon_count == 0 || walker->place_count == 0 || stride > 16)
		fail("the walker's polygons lack places or picture coordinates", name);
	double *const sides = numbers(content_of(tag_next(polygons, polygons_end, "vcount"), "vcount"), polygon_count,
		"polygons");
	size_t corner_count = 0;
	size_t triangle_count = 0;
	for (size_t i = 0; i < polygon_count; i++) {
		if (sides[i] < 3.0 || sides[i] > 64.0)
			fail("the walker has a polygon of fewer than three corners, or of very many", name);
		corner_count += (size_t)sides[i];
		triangle_count += (size_t)sides[i] - 2;
	}
	double *const corners = numbers(content_of(tag_next(polygons, polygons_end, "p"), "p"), corner_count * stride,
		"corners");
	walker->vertex_place = malloc(corner_count * sizeof walker->vertex_place[0]);
	walker->vertex_coords = malloc(corner_count * sizeof walker->vertex_coords[0]);
	walker->indices = malloc(triangle_count * 3 * sizeof walker->indices[0]);
	walker->posed = malloc(walker->place_count * sizeof walker->posed[0]);
	walker->smooth = malloc(walker->place_count * sizeof walker->smooth[0]);
	uint32_t *const corner_vertex = malloc(corner_count * sizeof corner_vertex[0]);
	if (!walker->vertex_place || !walker->vertex_coords || !walker->indices || !walker->posed || !walker->smooth ||
		!corner_vertex)
		fail("no memory for the walker's mesh", name);
	for (size_t c = 0; c < corner_count; c++) {
		if (corners[c * stride + (size_t)offset_of[0]] < 0.0 || corners[c * stride + (size_t)offset_of[1]] < 0.0)
			fail("a corner of the walker's names what the file hasn't", name);
		const size_t place = (size_t)corners[c * stride + (size_t)offset_of[0]];
		const size_t coord = (size_t)corners[c * stride + (size_t)offset_of[1]];
		if (place >= walker->place_count || coord >= coord_count)
			fail("a corner of the walker's names what the file hasn't", name);
		// Blender gives every corner picture coordinates of its own, most of them a neighbour's again.
		uint32_t found = walker->vertex_count;
		for (uint32_t v = 0; v < walker->vertex_count && found == walker->vertex_count; v++)
			if (walker->vertex_place[v] == place && fabs(walker->vertex_coords[v][0] - coords[coord][0]) < 2e-4 &&
				fabs(walker->vertex_coords[v][1] - coords[coord][1]) < 2e-4)
				found = v;
		if (found == walker->vertex_count) {
			walker->vertex_place[found] = (uint32_t)place;
			memcpy(walker->vertex_coords[found], coords[coord], sizeof coords[0]);
			walker->vertex_count++;
		}
		corner_vertex[c] = found;
	}
	if (walker->vertex_count > 65535)
		fail("the walker has too many vertices", name);
	// A polygon as a fan of triangles about its first corner.
	size_t first = 0;
	for (size_t i = 0; i < polygon_count; i++) {
		for (size_t k = 1; k + 1 < (size_t)sides[i]; k++) {
			walker->indices[walker->index_count++] = (uint16_t)corner_vertex[first];
			walker->indices[walker->index_count++] = (uint16_t)corner_vertex[first + k];
			walker->indices[walker->index_count++] = (uint16_t)corner_vertex[first + k + 1];
		}
		first += (size_t)sides[i];
	}
	free(sides);
	free(corners);
	free(corner_vertex);
	free(coords);

	// The skin: which joints, where each was when the mesh was hung on it, and each place's joints and weights.
	part = section(text, "library_controllers", &part_end);
	double *sixteen = numbers(content_of(tag_next(part, part_end, "bind_shape_matrix"), "bind_shape_matrix"), 16,
		"bind shape");
	memcpy(walker->bind_shape.m, sixteen, sizeof walker->bind_shape.m);
	free(sixteen);
	array = array_ending(part, part_end, "Name_array", "-joints-array", &count);
	if (count == 0 || count > JOINTS_MAX)
		fail("the walker has no joints, or too many", name);
	walker->joint_count = (uint32_t)count;
	static char joint_names[JOINTS_MAX][NAME_MAX_BYTES];
	const char *at = array;
	for (uint32_t j = 0; j < walker->joint_count; j++) {
		while (*at == ' ' || *at == '\n' || *at == '\r' || *at == '\t')
			at++;
		size_t length = 0;
		while (at[length] && at[length] != ' ' && at[length] != '<' && at[length] != '\n' && at[length] != '\r' &&
			at[length] != '\t')
			length++;
		if (length == 0 || length >= NAME_MAX_BYTES)
			fail("a joint of the walker's has no name, or one too long", name);
		memcpy(joint_names[j], at, length);
		joint_names[j][length] = 0;
		at += length;
	}
	array = array_ending(part, part_end, "float_array", "-bind_poses-array", &count);
	if (count != (size_t)walker->joint_count * 16)
		fail("the walker's joints and their matrices are not as many", name);
	double *const binds = numbers(array, count, "bind poses");
	for (uint32_t j = 0; j < walker->joint_count; j++)
		memcpy(walker->inverse_bind[j].m, binds + (size_t)j * 16, sizeof walker->inverse_bind[j].m);
	free(binds);
	array = array_ending(part, part_end, "float_array", "-weights-array", &count);
	const size_t weight_count = count;
	double *const weights = numbers(array, count, "weights");
	const char *const hung = tag_next(part, part_end, "vertex_weights");
	const char *const hung_end = hung ? strstr(hung, "</vertex_weights>") : NULL;
	if (!hung || !hung_end || !attribute(hung, "count", value) ||
		strtoul(value, NULL, 10) != (unsigned long)walker->place_count)
		fail("the walker's weights are not one set for each place", name);
	double *const hung_counts = numbers(content_of(tag_next(hung, hung_end, "vcount"), "vcount"), walker->place_count,
		"weights' counts");
	size_t pair_count = 0;
	for (uint32_t i = 0; i < walker->place_count; i++) {
		if (hung_counts[i] < 0.0 || hung_counts[i] > 64.0)
			fail("a place of the walker's hangs on very many joints", name);
		pair_count += (size_t)hung_counts[i];
	}
	double *const pairs = numbers(content_of(tag_next(hung, hung_end, "v"), "v"), pair_count * 2, "weights' pairs");
	walker->joints = calloc(walker->place_count, sizeof walker->joints[0]);
	walker->weights = calloc(walker->place_count, sizeof walker->weights[0]);
	if (!walker->joints || !walker->weights)
		fail("no memory for the walker's weights", name);
	size_t pair = 0;
	for (uint32_t i = 0; i < walker->place_count; i++) {
		// The few joints a place hangs on most, their weights made to sum to 1.
		for (size_t k = 0; k < (size_t)hung_counts[i]; k++, pair++) {
			if (pairs[pair * 2] < 0.0 || pairs[pair * 2 + 1] < 0.0)
				fail("a weight of the walker's names what the file hasn't", name);
			const size_t joint = (size_t)pairs[pair * 2];
			const size_t which = (size_t)pairs[pair * 2 + 1];
			if (joint >= walker->joint_count || which >= weight_count)
				fail("a weight of the walker's names what the file hasn't", name);
			uint32_t least = 0;
			for (uint32_t slot = 1; slot < INFLUENCES; slot++)
				if (walker->weights[i][slot] < walker->weights[i][least])
					least = slot;
			if (weights[which] > walker->weights[i][least]) {
				walker->weights[i][least] = weights[which];
				walker->joints[i][least] = (uint32_t)joint;
			}
		}
		double sum = 0.0;
		for (uint32_t slot = 0; slot < INFLUENCES; slot++)
			sum += walker->weights[i][slot];
		if (sum < 1e-6)
			fail("a place of the walker's hangs on no joint", name);
		for (uint32_t slot = 0; slot < INFLUENCES; slot++)
			walker->weights[i][slot] /= sum;
	}
	free(weights);
	free(hung_counts);
	free(pairs);

	// The skeleton: nodes within nodes, each with its matrix from its parent's.
	part = section(text, "library_visual_scenes", &part_end);
	int open[NODES_MAX];
	int depth = 0;
	for (at = memchr(part, '<', (size_t)(part_end - part)); at && at < part_end;
		at = memchr(at + 1, '<', (size_t)(part_end - at - 1))) {
		if (memcmp(at, "<node ", 6) == 0) {
			if (walker->node_count == NODES_MAX || depth == NODES_MAX)
				fail("the walker has too many nodes", name);
			Node *const node = &walker->nodes[walker->node_count];
			(void)attribute(at, "id", node->id);
			if (!attribute(at, "sid", node->sid))
				memcpy(node->sid, node->id, sizeof node->sid);
			node->parent = depth > 0 ? open[depth - 1] : -1;
			node->local = IDENTITY;
			open[depth++] = (int)walker->node_count++;
		} else if (memcmp(at, "</node>", 7) == 0) {
			if (depth > 0)
				depth--;
		} else if (memcmp(at, "<matrix", 7) == 0 && depth > 0) {
			sixteen = numbers(content_of(at, "matrix"), 16, "a node's matrix");
			memcpy(walker->nodes[open[depth - 1]].local.m, sixteen, sizeof(Matrix));
			free(sixteen);
		}
	}
	for (uint32_t j = 0; j < walker->joint_count; j++) {
		walker->joint_node[j] = node_called(walker, joint_names[j], false);
		if (walker->joint_node[j] < 0)
			fail("a joint of the walker's skin is no node of its skeleton", joint_names[j]);
	}

	// The walk: for each joint that moves, its matrix at the moments all of them share.
	part = section(text, "library_animations", &part_end);
	uint32_t moving = 0;
	for (at = tag_next(part, part_end, "channel"); at; at = tag_next(at + 1, part_end, "channel")) {
		char source[NAME_MAX_BYTES];
		char target[NAME_MAX_BYTES];
		if (!attribute(at, "source", source) || !attribute(at, "target", target))
			continue;
		char *const slash = strchr(target, '/');
		const size_t length = strlen(source);
		static const char ENDING[] = "-sampler";
		if (!slash || strcmp(slash, "/transform") != 0 || source[0] != '#' || length < sizeof ENDING ||
			strcmp(source + length - (sizeof ENDING - 1), ENDING) != 0)
			continue;
		*slash = 0;
		const int node = node_called(walker, target, true);
		if (node < 0)
			continue;
		source[length - (sizeof ENDING - 1)] = 0;
		char id[NAME_MAX_BYTES + 16];
		(void)snprintf(id, sizeof id, "%s-input-array", source + 1);
		array = array_ending(part, part_end, "float_array", id, &count);
		if (count < 2 || count > KEYS_MAX || (walker->key_count != 0 && count != walker->key_count))
			fail("the walker's joints don't share the moments of the walk", name);
		if (walker->key_count == 0) {
			double *const times = numbers(array, count, "moments");
			memcpy(walker->times, times, count * sizeof times[0]);
			free(times);
			walker->key_count = (uint32_t)count;
		}
		(void)snprintf(id, sizeof id, "%s-output-array", source + 1);
		array = array_ending(part, part_end, "float_array", id, &count);
		if (count != (size_t)walker->key_count * 16)
			fail("a joint of the walker's hasn't a matrix for each moment", target);
		walker->nodes[node].keys = numbers(array, count, "a joint's walk");
		moving++;
	}
	if (moving < 8 || walker->key_count < 8)
		fail("the walker's file has no walk in it", name);
	printf("fleet: %s: %u places, %u vertices and %u triangles on %u joints of %u nodes, %u of which move through "
		"%u moments of %.3f s\n", name, (unsigned)walker->place_count, (unsigned)walker->vertex_count,
		(unsigned)(walker->index_count / 3), (unsigned)walker->joint_count, (unsigned)walker->node_count,
		(unsigned)moving, (unsigned)walker->key_count, walker->times[walker->key_count - 1] - walker->times[0]);
	free(bytes);
}

// Where every node is at a share of the way through the stride, 0 to 1: its matrix into the file's own axes.
static void walker_nodes(const Walker *walker, double through, Matrix world[NODES_MAX])
{
	const double at = fmin(fmax(through, 0.0), 1.0) * (double)(walker->key_count - 1);
	const uint32_t before = at >= (double)(walker->key_count - 1) ? walker->key_count - 2 : (uint32_t)at;
	const double t = at - (double)before;
	for (uint32_t i = 0; i < walker->node_count; i++) {
		const Node *const node = &walker->nodes[i];
		Matrix local = node->local;
		// Between two of its moments a joint's matrix is taken number by number: they are a 24th of a second
		// apart, and alike enough for that.
		if (node->keys)
			for (int k = 0; k < 16; k++)
				local.m[k] = node->keys[(size_t)before * 16 + k] * (1.0 - t) + node->keys[(size_t)(before + 1) * 16 + k] * t;
		// A node's parent comes before it in the file.
		world[i] = node->parent >= 0 ? matrix_times(&world[node->parent], &local) : local;
	}
}

// The mesh at a share of the way through the stride, in the app's axes: x to the walker's left, y up, z the way
// it walks; the file has z up and the walker facing along x. Each vertex's place, and its normal: the mean of
// the triangles' about its place, the larger ones counting for more, so the mesh is lit as one skin.
static void walker_pose(const Walker *walker, double through, double (*places)[3], double (*normals)[3])
{
	static Matrix world[NODES_MAX];
	static Matrix skin[JOINTS_MAX];
	walker_nodes(walker, through, world);
	for (uint32_t j = 0; j < walker->joint_count; j++) {
		const Matrix hung = matrix_times(&walker->inverse_bind[j], &walker->bind_shape);
		skin[j] = matrix_times(&world[walker->joint_node[j]], &hung);
	}
	for (uint32_t i = 0; i < walker->place_count; i++) {
		double moved[3] = { 0.0, 0.0, 0.0 };
		for (uint32_t slot = 0; slot < INFLUENCES; slot++) {
			const double weight = walker->weights[i][slot];
			if (weight <= 0.0)
				continue;
			double point[3];
			matrix_point(&skin[walker->joints[i][slot]], walker->places[i], point);
			for (int axis = 0; axis < 3; axis++)
				moved[axis] += point[axis] * weight;
		}
		walker->posed[i][0] = moved[1] * walker->turn;
		walker->posed[i][1] = moved[2];
		walker->posed[i][2] = moved[0] * walker->turn;
		memset(walker->smooth[i], 0, sizeof walker->smooth[i]);
	}
	for (uint32_t t = 0; t < walker->index_count; t += 3) {
		const uint32_t a = walker->vertex_place[walker->indices[t]];
		const uint32_t b = walker->vertex_place[walker->indices[t + 1]];
		const uint32_t c = walker->vertex_place[walker->indices[t + 2]];
		const double *const p0 = walker->posed[a];
		const double e1[3] = { walker->posed[b][0] - p0[0], walker->posed[b][1] - p0[1], walker->posed[b][2] - p0[2] };
		const double e2[3] = { walker->posed[c][0] - p0[0], walker->posed[c][1] - p0[1], walker->posed[c][2] - p0[2] };
		const double flat[3] = { e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2],
			e1[0] * e2[1] - e1[1] * e2[0] };
		for (int axis = 0; axis < 3; axis++) {
			walker->smooth[a][axis] += flat[axis];
			walker->smooth[b][axis] += flat[axis];
			walker->smooth[c][axis] += flat[axis];
		}
	}
	for (uint32_t v = 0; v < walker->vertex_count; v++) {
		const uint32_t place = walker->vertex_place[v];
		const double *const normal = walker->smooth[place];
		const double length = sqrt(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
		for (int axis = 0; axis < 3; axis++) {
			places[v][axis] = walker->posed[place][axis];
			normals[v][axis] = length > 1e-12 ? normal[axis] / length * walker->outward : (axis == 1);
		}
	}
}

// Where a joint is at a share of the way through the stride, in the app's axes.
static void walker_joint(const Walker *walker, const char *sid, double through, double at[3])
{
	static Matrix world[NODES_MAX];
	const int node = node_called(walker, sid, false);
	if (node < 0)
		fail("the walker has no joint called", sid);
	walker_nodes(walker, through, world);
	at[0] = world[node].m[7] * walker->turn;
	at[1] = world[node].m[11];
	at[2] = world[node].m[3] * walker->turn;
}

// What a texel of the walker's picture is of.
enum {
	OF_NOTHING,
	OF_THE_REST,
	OF_SHIRT,
	OF_HAIR,
	OF_SHORTS,
	OF_KINDS,
};

// The walker's picture and its marks. The man has a purple shirt, khaki shorts and grey hair, and the app has
// many people walk who are all him: so where the picture is his shirt, his hair or his shorts it is kept as
// light and shade with no colour, as a vehicle's paint is, and the marks say which it is, red, green and blue,
// for the app to give each walker colours of their own. Which is which goes by where in the picture it is
// and by its colour: the shirt is the purple of the lower left, the hair what is grey at the lower right,
// the shorts what is neither grey nor as light as skin in a strip down the right.
static void make_walker_pictures(const char *folder, const char *name, uint32_t *picture, uint32_t *marks)
{
	size_t size = 0;
	uint8_t *const bytes = read_file(folder, name, &size);
	int width = 0;
	int height = 0;
	int channels = 0;
	uint8_t *const rgba = stbi_load_from_memory(bytes, (int)size, &width, &height, &channels, 4);
	if (!rgba || width != height || width < BODY_SIDE || width > 4096 || (width & (width - 1)) != 0)
		fail("the walker's picture doesn't decode, or isn't a square with a power of two a side", name);
	free(bytes);
	const uint32_t side = (uint32_t)width;
	const size_t texels = (size_t)side * side;
	Image image = { side, side, malloc(texels * sizeof(uint32_t)) };
	Image marked = { side, side, malloc(texels * sizeof(uint32_t)) };
	uint8_t *const kind = malloc(texels);
	uint8_t *const was = malloc(texels);
	if (!image.argb || !marked.argb || !kind || !was)
		fail("no memory for the walker's picture", name);
	double sum[OF_KINDS] = { 0 };
	double count[OF_KINDS] = { 0 };
	for (uint32_t y = 0; y < side; y++) {
		for (uint32_t x = 0; x < side; x++) {
			const size_t i = (size_t)y * side + x;
			const float red = (float)rgba[i * 4] / 255.0f;
			const float green = (float)rgba[i * 4 + 1] / 255.0f;
			const float blue = (float)rgba[i * 4 + 2] / 255.0f;
			const float most = fmaxf(red, fmaxf(green, blue));
			const float least = fminf(red, fminf(green, blue));
			const float across = ((float)x + 0.5f) / (float)side;
			const float down = ((float)y + 0.5f) / (float)side;
			uint8_t of = OF_THE_REST;
			// Between the picture's pieces it is black, to the last bit or nearly.
			if (most <= 4.0f / 255.0f)
				of = OF_NOTHING;
			else if (down > 0.52f && across < 0.66f && blue > green * 1.15f && blue > red * 1.02f)
				of = OF_SHIRT;
			else if (across > 0.58f && down > 0.41f && most - least < 0.05f)
				of = OF_HAIR;
			// A hand's fingers lie in the shorts' part of the picture, and at their edge skin is as dark as cloth:
			// but skin is redder over its green than khaki is, however dark.
			else if (across > 0.845f && down > 0.215f && down < 0.64f && most - least >= 0.05f && red < 0.66f &&
				most > 0.10f && red - green < 0.24f * red)
				of = OF_SHORTS;
			kind[i] = of;
			sum[of] += (double)(red * 0.30f + green * 0.59f + blue * 0.11f);
			count[of] += 1.0;
			image.argb[i] = argb_of(1.0f, red, green, blue);
		}
	}
	stbi_image_free(rgba);
	printf("fleet: %s is %ux%u: %.1f%% of it a shirt, %.1f%% hair, %.1f%% shorts and %.1f%% between its pieces\n",
		name, (unsigned)side, (unsigned)side, 100.0 * count[OF_SHIRT] / (double)texels,
		100.0 * count[OF_HAIR] / (double)texels, 100.0 * count[OF_SHORTS] / (double)texels,
		100.0 * count[OF_NOTHING] / (double)texels);
	if (count[OF_SHIRT] < (double)texels * 0.08 || count[OF_SHIRT] > (double)texels * 0.28 ||
		count[OF_HAIR] < (double)texels * 0.06 || count[OF_HAIR] > (double)texels * 0.24 ||
		count[OF_SHORTS] < (double)texels * 0.02 || count[OF_SHORTS] > (double)texels * 0.14)
		fail("the walker's picture hasn't a shirt, hair and shorts where they are looked for", name);
	// Each of the three as light as it is beside its own mean, about what a colour is laid on at.
	static const float LIGHT[OF_KINDS] = { 0.0f, 0.0f, 0.80f, 0.74f, 0.80f };
	for (size_t i = 0; i < texels; i++) {
		const uint8_t of = kind[i];
		if (of >= OF_SHIRT) {
			const uint32_t texel = image.argb[i];
			const float light = channel(texel, 16) * 0.30f + channel(texel, 8) * 0.59f + channel(texel, 0) * 0.11f;
			const float grey = fminf(light / (float)(sum[of] / count[of]) * LIGHT[of], 1.0f);
			image.argb[i] = argb_of(1.0f, grey, grey, grey);
		}
		marked.argb[i] = argb_of(1.0f, of == OF_SHIRT, of == OF_HAIR, of == OF_SHORTS);
	}
	// A piece's edge goes out a few texels over the black about it, in the picture and in the marks: the
	// halvings that follow, and the GPU's between texels, would else bring the black in at every seam.
	for (int pass = 0; pass < 8; pass++) {
		for (size_t i = 0; i < texels; i++)
			was[i] = kind[i] != OF_NOTHING;
		for (uint32_t y = 0; y < side; y++) {
			for (uint32_t x = 0; x < side; x++) {
				const size_t i = (size_t)y * side + x;
				if (was[i])
					continue;
				float colour[3] = { 0.0f, 0.0f, 0.0f };
				float mark[3] = { 0.0f, 0.0f, 0.0f };
				float near = 0.0f;
				static const int STEPS[4][2] = { { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 } };
				for (int k = 0; k < 4; k++) {
					const int nx = (int)x + STEPS[k][0];
					const int ny = (int)y + STEPS[k][1];
					if (nx < 0 || ny < 0 || nx >= (int)side || ny >= (int)side)
						continue;
					const size_t n = (size_t)ny * side + (size_t)nx;
					if (!was[n])
						continue;
					for (int c = 0; c < 3; c++) {
						colour[c] += channel(image.argb[n], 16 - c * 8);
						mark[c] += channel(marked.argb[n], 16 - c * 8);
					}
					near += 1.0f;
				}
				if (near == 0.0f)
					continue;
				image.argb[i] = argb_of(1.0f, colour[0] / near, colour[1] / near, colour[2] / near);
				marked.argb[i] = argb_of(1.0f, mark[0] / near, mark[1] / near, mark[2] / near);
				kind[i] = OF_THE_REST;
			}
		}
	}
	free(kind);
	free(was);
	while (image.width > BODY_SIDE) {
		Image half = { 0, 0, NULL };
		if (!image_halve(&half, &image))
			fail("no memory for the walker's picture", name);
		image_free(&image);
		image = half;
	}
	while (marked.width > MARKS_SIDE) {
		Image half = { 0, 0, NULL };
		if (!image_halve(&half, &marked))
			fail("no memory for the walker's picture", name);
		image_free(&marked);
		marked = half;
	}
	*picture = pack(&image, name);
	*marks = pack(&marked, name);
	image_free(&image);
	image_free(&marked);
}

static void put_u32(FILE *file, uint32_t value)
{
	const uint8_t bytes[4] = { (uint8_t)(value >> 24), (uint8_t)(value >> 16), (uint8_t)(value >> 8), (uint8_t)value };
	if (fwrite(bytes, 1, 4, file) != 4)
		fail("fleet.bin can't be written", NULL);
}

static void put_u16(FILE *file, uint32_t value)
{
	const uint8_t bytes[2] = { (uint8_t)(value >> 8), (uint8_t)value };
	if (fwrite(bytes, 1, 2, file) != 2)
		fail("fleet.bin can't be written", NULL);
}

static uint32_t hundredths(double metres)
{
	return (uint32_t)(int32_t)lround(metres * 100000.0);
}

static uint32_t share_of(double value)
{
	const double share = fmin(fmax(value, -1.0), 1.0);
	return (uint32_t)(uint16_t)(int16_t)lround(share * 32767.0);
}

static uint32_t (*vertices)[FLEET_VERTEX_WORDS];
static uint32_t vertex_count;
static uint16_t *indices;
static uint32_t index_count;

int main(int argc, char **argv)
{
	if (argc != 3)
		fail("usage: fleet <the folder of the models' files> <fleet.bin>", NULL);
	const char *const folder = argv[1];

	// A wheel's picture, and a body's that has nothing to mark, has for its marks one of nothing.
	enum { NONE_SIDE = 64 };
	Image none = { NONE_SIDE, NONE_SIDE, calloc(NONE_SIDE * NONE_SIDE, sizeof(uint32_t)) };
	if (!none.argb)
		fail("no memory", NULL);
	for (int i = 0; i < NONE_SIDE * NONE_SIDE; i++)
		none.argb[i] = 0xFF000000u;
	const uint32_t no_marks = pack(&none, "no marks");
	uint32_t picture_of[PICTURE_SOURCES];
	uint32_t marks_of[PICTURE_SOURCES];
	for (uint32_t i = 0; i < PICTURE_SOURCES; i++) {
		marks_of[i] = no_marks;
		make_pictures(folder, &PICTURES[i], &picture_of[i], &marks_of[i]);
	}

	FleetModel models[MODEL_SOURCES];
	memset(models, 0, sizeof models);
	uint32_t vertex_room = 0;
	uint32_t index_room = 0;
	static Mesh meshes[MODEL_SOURCES];
	for (uint32_t m = 0; m < MODEL_SOURCES; m++) {
		read_mesh(folder, &MODELS[m], &meshes[m]);
		vertex_room += meshes[m].corner_count;
		index_room += meshes[m].corner_count + FLEET_PARTS * 3;
	}
	// The walker is read before the room is taken: every pose of it has all its vertices.
	static Walker walker;
	read_walker(folder, WALKER_FILE, &walker);
	uint32_t walker_picture = 0;
	uint32_t walker_marks = 0;
	make_walker_pictures(folder, WALKER_PICTURE, &walker_picture, &walker_marks);
	vertex_room += WALKER_POSES * walker.vertex_count;
	index_room += walker.index_count + 3;
	vertices = malloc(vertex_room * sizeof vertices[0]);
	indices = malloc(index_room * sizeof indices[0]);
	if (!vertices || !indices)
		fail("no memory for the vertices", NULL);

	for (uint32_t m = 0; m < MODEL_SOURCES; m++) {
		const ModelSource *const source = &MODELS[m];
		const Mesh *const mesh = &meshes[m];
		FleetModel *const model = &models[m];
		// The file's places in the vehicle's axes, and what they span.
		double (*const places)[3] = malloc(mesh->place_count * sizeof places[0]);
		if (!places)
			fail("no memory for a model", source->mesh);
		double low[3] = { 1e30, 1e30, 1e30 };
		double high[3] = { -1e30, -1e30, -1e30 };
		for (uint32_t i = 0; i < mesh->place_count; i++) {
			for (int axis = 0; axis < 3; axis++) {
				places[i][axis] = mesh->places[i][source->axis[axis]] * source->sign[axis];
				low[axis] = fmin(low[axis], places[i][axis]);
				high[axis] = fmax(high[axis], places[i][axis]);
			}
		}
		// As long as a vehicle of its kind is, its middle over the ground's 0, standing on its lowest point.
		const double scale = source->length_m / (high[2] - low[2]);
		const double shift[3] = { (low[0] + high[0]) * 0.5, low[1], (low[2] + high[2]) * 0.5 };
		for (uint32_t i = 0; i < mesh->place_count; i++)
			for (int axis = 0; axis < 3; axis++)
				places[i][axis] = (places[i][axis] - shift[axis]) * scale;
		model->kind = source->kind;
		model->painted = source->painted;
		model->length_m = (float)source->length_m;
		model->width_m = (float)((high[0] - low[0]) * scale);
		model->height_m = (float)((high[1] - low[1]) * scale);
		model->share = (float)source->share / 1000.0f;
		// What a vertex's shares are of: past the vehicle's ends, for the shadow's sheet.
		model->reach_m = (float)(fmax(source->length_m * 0.5, fmax(model->width_m * 0.5, model->height_m)) + 1.0);
		model->first_vertex = vertex_count;
		const double head_from = source->length_m * 0.5 - fmax(0.25, source->length_m * 0.06);

		// The parts one after another, each vertex made once for each place, picture coordinate and normal it
		// is met with.
		uint32_t triangles[FLEET_PARTS] = { 0 };
		for (uint32_t part = 0; part < FLEET_PARTS; part++) {
			FleetPart *const to = &model->parts[part];
			to->first_index = index_count;
			to->picture = picture_of[part == FLEET_BODY ? source->body_picture : source->wheel_picture];
			to->marks = part == FLEET_BODY ? marks_of[source->body_picture] : no_marks;
			const uint32_t part_first = vertex_count;
			double part_low[3] = { 1e30, 1e30, 1e30 };
			double part_high[3] = { -1e30, -1e30, -1e30 };
			static int32_t (*made)[3];
			if (!made)
				made = malloc(vertex_room * sizeof made[0]);
			if (!made)
				fail("no memory for a model", source->mesh);
			for (uint32_t c = 0; c < mesh->corner_count; c += 3) {
				if (mesh->corner_part[c] != part)
					continue;
				// A triangle's own normal, for corners the file gives none.
				const double *const p0 = places[mesh->corners[c][0]];
				const double *const p1 = places[mesh->corners[c + 1][0]];
				const double *const p2 = places[mesh->corners[c + 2][0]];
				const double e1[3] = { p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2] };
				const double e2[3] = { p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2] };
				double flat[3] = { e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0] };
				const double flat_length = sqrt(flat[0] * flat[0] + flat[1] * flat[1] + flat[2] * flat[2]);
				if (flat_length < 1e-12)
					continue;
				for (int k = 0; k < 3; k++) {
					const int32_t *const corner = mesh->corners[c + k];
					uint32_t found = vertex_count;
					for (uint32_t v = part_first; v < vertex_count && found == vertex_count; v++)
						if (memcmp(made[v], corner, sizeof made[0]) == 0)
							found = v;
					if (found == vertex_count) {
						memcpy(made[vertex_count], corner, sizeof made[0]);
						const double *const place = places[corner[0]];
						double normal[3];
						for (int axis = 0; axis < 3; axis++) {
							normal[axis] = corner[2] >= 0 ?
								mesh->normals[corner[2]][source->axis[axis]] * source->sign[axis] : flat[axis] / flat_length;
							part_low[axis] = fmin(part_low[axis], place[axis]);
							part_high[axis] = fmax(part_high[axis], place[axis]);
						}
						const double normal_length = sqrt(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
						// Across the picture and down it: the file counts up from its bottom.
						const double u = corner[1] >= 0 ? mesh->coords[corner[1]][0] : 0.0;
						const double v = corner[1] >= 0 ? 1.0 - mesh->coords[corner[1]][1] : 0.0;
						// A headlight is at the front, as high as a headlight is.
						const bool head = part == FLEET_BODY && place[2] > head_from && place[1] > 0.38 && place[1] < 1.15;
						uint32_t *const words = vertices[vertex_count++];
						words[0] = share_of(place[0] / model->reach_m) | share_of(place[1] / model->reach_m) << 16;
						words[1] = share_of(place[2] / model->reach_m);
						words[2] = share_of(fmin(fmax(u, 0.0), 1.0)) | share_of(fmin(fmax(v, 0.0), 1.0)) << 16;
						words[3] = share_of(head ? 1.0 : 0.0);
						words[4] = 0;
						for (int axis = 0; axis < 3; axis++)
							words[4] |= (uint32_t)(uint8_t)(int8_t)lround(
								(normal_length > 1e-9 ? normal[axis] / normal_length : (axis == 1)) * 127.0) << (axis * 8);
					}
					if (found - model->first_vertex > 65535)
						fail("a model has too many vertices", source->mesh);
					indices[index_count++] = (uint16_t)(found - model->first_vertex);
				}
				triangles[part]++;
			}
			to->index_count = index_count - to->first_index;
			// A part of an odd number of triangles has one more, of no size: its indices are then an even number,
			// which a word of GPU memory holds, and parts drawn together still go three by three.
			if (index_count % 2 != 0)
				for (int k = 0; k < 3; k++)
					indices[index_count++] = 0;
			if (part != FLEET_BODY && to->index_count > 0)
				for (int axis = 0; axis < 3; axis++)
					to->middle[axis] = (float)((part_low[axis] + part_high[axis]) * 0.5);
			// The rear wheels turn about their axle, which is across the vehicle's middle.
			if (part == FLEET_WHEELS_REAR)
				to->middle[0] = 0.0f;
			if (part == FLEET_WHEEL_FRONT_LEFT && to->index_count > 0)
				model->wheel_radius = (float)((part_high[1] - part_low[1]) * 0.5);
		}
		model->vertex_count = vertex_count - model->first_vertex;
		free(places);

		printf("fleet: %s is %.2f m long, %.2f wide and %.2f high: %u triangles in its body, %u, %u and %u in its "
			"wheels, %u vertices; a wheel reaches %.2f m from its axle\n", source->name, model->length_m, model->width_m,
			model->height_m, (unsigned)triangles[0], (unsigned)triangles[1], (unsigned)triangles[2], (unsigned)triangles[3],
			(unsigned)model->vertex_count, model->wheel_radius);
		// What a vehicle is, or this is some other model, or it has been read wrongly: longer than wide, as
		// high as one is, and, if its wheels are apart, the front ones ahead of the rear ones, one to either
		// side (the hatchback's are named for the other side than they are on), and standing on the ground.
		bool right = triangles[FLEET_BODY] > 300 && model->width_m > 1.4f && model->width_m < 3.2f &&
			model->width_m < model->length_m * 0.62f && model->height_m > 1.2f && model->height_m < 4.2f;
		if (source->has_wheels) {
			const FleetPart *const front_left = &model->parts[FLEET_WHEEL_FRONT_LEFT];
			const FleetPart *const front_right = &model->parts[FLEET_WHEEL_FRONT_RIGHT];
			const FleetPart *const rear = &model->parts[FLEET_WHEELS_REAR];
			right = right && front_left->index_count > 0 && front_right->index_count > 0 && rear->index_count > 0 &&
				fabsf(front_left->middle[0]) > 0.5f && front_left->middle[0] * front_right->middle[0] < 0.0f &&
				front_left->middle[2] > rear->middle[2] + 1.5f && model->wheel_radius > 0.22f && model->wheel_radius < 0.7f &&
				fabsf(front_left->middle[1] - model->wheel_radius) < 0.08f &&
				fabsf(rear->middle[1] - model->wheel_radius) < 0.12f;
			printf("fleet: its front wheels are %.2f m ahead of its middle and %.2f to either side, its rear ones %.2f "
				"behind\n", front_left->middle[2], front_left->middle[0], -rear->middle[2]);
		}
		if (!right)
			fail("what was read isn't a vehicle standing on its wheels, facing along z", source->name);
	}


	// Somebody on foot: the same triangles for every pose, and each pose's vertices after the one before's.
	FleetWalker person;
	memset(&person, 0, sizeof person);
	person.pose_count = WALKER_POSES;
	person.vertex_count = walker.vertex_count;
	person.picture = walker_picture;
	person.marks = walker_marks;
	person.first_index = index_count;
	person.index_count = walker.index_count;
	for (uint32_t i = 0; i < walker.index_count; i++)
		indices[index_count++] = walker.indices[i];
	if (index_count % 2 != 0)
		for (int k = 0; k < 3; k++)
			indices[index_count++] = 0;
	double (*const posed)[3] = malloc(walker.vertex_count * sizeof posed[0]);
	double (*const normals)[3] = malloc(walker.vertex_count * sizeof normals[0]);
	if (!posed || !normals)
		fail("no memory for the walker's poses", WALKER_FILE);
	// Which way it faces: a toe is ahead of its ankle. A file that has it face the other way is turned about.
	enum { MOMENTS = 52 };
	uint32_t facing = 0;
	for (int i = 0; i < MOMENTS; i++) {
		double ankle[3];
		double tip[3];
		walker_joint(&walker, "Foot_L", (double)i / MOMENTS, ankle);
		walker_joint(&walker, "Toe_L", (double)i / MOMENTS, tip);
		facing += tip[2] > ankle[2];
	}
	if (facing < MOMENTS / 2)
		walker.turn = -1.0;
	// Which way round its triangles go: what they enclose is counted as more than nothing if their fronts are
	// outward.
	walker_pose(&walker, 0.0, posed, normals);
	double enclosed = 0.0;
	for (uint32_t t = 0; t < walker.index_count; t += 3) {
		const double *const p0 = posed[walker.indices[t]];
		const double *const p1 = posed[walker.indices[t + 1]];
		const double *const p2 = posed[walker.indices[t + 2]];
		enclosed += (p0[0] * (p1[1] * p2[2] - p1[2] * p2[1]) + p0[1] * (p1[2] * p2[0] - p1[0] * p2[2]) +
			p0[2] * (p1[0] * p2[1] - p1[1] * p2[0])) / 6.0;
	}
	walker.outward = enclosed < 0.0 ? -1.0 : 1.0;
	// The poses' sizes first, each standing on its lowest point, then their vertices.
	double tall = 0.0;
	double wide = 0.0;
	double deep = 0.0;
	double swing = 0.0;
	for (int pass = 0; pass < 2; pass++) {
		const double reach = fmax(tall, fmax(wide, deep)) + 0.05;
		for (uint32_t pose = 0; pose < WALKER_POSES; pose++) {
			walker_pose(&walker, (double)pose / WALKER_POSES, posed, normals);
			double lowest = 1e30;
			for (uint32_t v = 0; v < walker.vertex_count; v++)
				lowest = fmin(lowest, posed[v][1]);
			if (pass == 1)
				person.first_vertex[pose] = vertex_count;
			for (uint32_t v = 0; v < walker.vertex_count; v++) {
				const double place[3] = { posed[v][0], posed[v][1] - lowest, posed[v][2] };
				if (pass == 0) {
					wide = fmax(wide, fabs(place[0]));
					tall = fmax(tall, place[1]);
					deep = fmax(deep, fabs(place[2]));
					// How far the lowest of it, which is its feet, reaches ahead and behind.
					if (place[1] < 0.12)
						swing = fmax(swing, fabs(place[2]));
					continue;
				}
				uint32_t *const words = vertices[vertex_count++];
				words[0] = share_of(place[0] / reach) | share_of(place[1] / reach) << 16;
				words[1] = share_of(place[2] / reach);
				// Across the picture and down it: the file counts up from its bottom.
				words[2] = share_of(fmin(fmax(walker.vertex_coords[v][0], 0.0), 1.0)) |
					share_of(fmin(fmax(1.0 - walker.vertex_coords[v][1], 0.0), 1.0)) << 16;
				words[3] = 0;
				words[4] = 0;
				for (int axis = 0; axis < 3; axis++)
					words[4] |= (uint32_t)(uint8_t)(int8_t)lround(normals[v][axis] * 127.0) << (axis * 8);
			}
		}
		if (pass == 0) {
			person.height_m = (float)tall;
			person.width_m = (float)(wide * 2.0);
			person.reach_m = (float)(fmax(tall, fmax(wide, deep)) + 0.05);
		}
	}
	// How far a stride takes it: a foot that is flat on the ground goes back under the walker as fast as the
	// walker goes on, so the stride is that speed through the whole of the walk. And what a walker is, or this
	// is some other file, or it has been read wrongly: upright, as tall as a man, facing along z with its left
	// to x, its feet passing each other, and at the walk's end where it began.
	double low = 1e30;
	double left_foot[MOMENTS + 1][3];
	double right_foot[MOMENTS + 1][3];
	for (int i = 0; i <= MOMENTS; i++) {
		walker_joint(&walker, "Foot_L", (double)i / MOMENTS, left_foot[i]);
		walker_joint(&walker, "Foot_R", (double)i / MOMENTS, right_foot[i]);
		low = fmin(low, fmin(left_foot[i][1], right_foot[i][1]));
	}
	double back = 0.0;
	double flat = 0.0;
	double ahead_most = -1e30;
	double behind_most = 1e30;
	for (int i = 0; i < MOMENTS; i++) {
		double (*const feet[2])[3] = { left_foot, right_foot };
		for (int foot = 0; foot < 2; foot++) {
			if (feet[foot][i][1] < low + 0.02 && feet[foot][i + 1][1] < low + 0.02) {
				back += feet[foot][i][2] - feet[foot][i + 1][2];
				flat += 1.0;
			}
		}
		ahead_most = fmax(ahead_most, left_foot[i][2] - right_foot[i][2]);
		behind_most = fmin(behind_most, left_foot[i][2] - right_foot[i][2]);
	}
	// A stride nobody could take says the foot was never found flat: then it is what a man's is.
	const double measured = flat > 0.0 ? back / flat * MOMENTS : 0.0;
	person.stride_m = measured > 0.9 && measured < 2.2 ? (float)measured : 1.45f;
	double toe[3];
	double head[3];
	double left_arm[3];
	double right_arm[3];
	walker_joint(&walker, "Toe_L", 0.0, toe);
	walker_joint(&walker, "Head", 0.0, head);
	walker_joint(&walker, "UpperArm_L", 0.0, left_arm);
	walker_joint(&walker, "UpperArm_R", 0.0, right_arm);
	const double closes = fmax(fabs(left_foot[0][1] - left_foot[MOMENTS][1]),
		fabs(left_foot[0][2] - left_foot[MOMENTS][2]));
	printf("fleet: the walker is %.2f m tall and %.2f wide, its feet reach %.2f m ahead and behind, and a stride "
		"takes it %.2f m (%.2f as measured, by %.0f moments of a foot flat on the ground); its feet pass by %.2f "
		"and %.2f m, and the walk ends %.3f m from where it began\n", tall, wide * 2.0, swing, person.stride_m,
		measured, flat, ahead_most, -behind_most, closes);
	printf("fleet: its head is %.2f m up, its left arm %.2f m to its left and its right %.2f, its left toe %.2f m "
		"ahead of its ankle; its triangles' fronts are %s, and it was %s; %u poses of %u vertices\n", head[1],
		left_arm[0], right_arm[0], toe[2] - left_foot[0][2], enclosed < 0.0 ? "inward, and turned" : "outward",
		walker.turn < 0.0 ? "turned about, as its file has it walk backwards" : "facing the way it walks",
		(unsigned)WALKER_POSES, (unsigned)walker.vertex_count);
	uint32_t toes_ahead = 0;
	for (int i = 0; i < MOMENTS; i++) {
		walker_joint(&walker, "Toe_L", (double)i / MOMENTS, toe);
		toes_ahead += toe[2] > left_foot[i][2];
	}
	if (!(tall > 1.5 && tall < 2.05 && wide < 0.55 && deep < 0.9 && head[1] > 1.3 && left_arm[0] > 0.05 &&
		right_arm[0] < -0.05 && ahead_most > 0.25 && behind_most < -0.25 && closes < 0.08 &&
		toes_ahead >= MOMENTS * 3 / 4))
		fail("what was read isn't somebody walking upright along z", WALKER_FILE);
	free(posed);
	free(normals);

	size_t words = 0;
	for (uint32_t i = 0; i < packed_count; i++)
		words += packed[i].word_count;
	FILE *const file = fopen(argv[2], "wb");
	if (!file)
		fail("fleet.bin can't be made", argv[2]);
	if (fwrite(FLEET_MAGIC, 1, 4, file) != 4)
		fail("fleet.bin can't be written", NULL);
	put_u32(file, MODEL_SOURCES);
	put_u32(file, packed_count);
	put_u32(file, vertex_count);
	put_u32(file, index_count);
	put_u32(file, (uint32_t)words);
	put_u32(file, person.pose_count);
	for (uint32_t m = 0; m < MODEL_SOURCES; m++) {
		const FleetModel *const model = &models[m];
		put_u32(file, model->kind);
		put_u32(file, model->painted);
		put_u32(file, model->first_vertex);
		put_u32(file, model->vertex_count);
		put_u32(file, hundredths(model->length_m));
		put_u32(file, hundredths(model->width_m));
		put_u32(file, hundredths(model->height_m));
		put_u32(file, hundredths(model->reach_m));
		put_u32(file, hundredths(model->wheel_radius));
		put_u32(file, (uint32_t)lroundf(model->share * 1000.0f));
		for (uint32_t part = 0; part < FLEET_PARTS; part++) {
			const FleetPart *const from = &model->parts[part];
			put_u32(file, from->first_index);
			put_u32(file, from->index_count);
			put_u32(file, from->picture);
			put_u32(file, from->marks);
			for (int axis = 0; axis < 3; axis++)
				put_u32(file, hundredths(from->middle[axis]));
		}
	}
	put_u32(file, person.first_index);
	put_u32(file, person.index_count);
	put_u32(file, person.picture);
	put_u32(file, person.marks);
	put_u32(file, person.vertex_count);
	put_u32(file, hundredths(person.height_m));
	put_u32(file, hundredths(person.width_m));
	put_u32(file, hundredths(person.reach_m));
	put_u32(file, hundredths(person.stride_m));
	for (uint32_t pose = 0; pose < person.pose_count; pose++)
		put_u32(file, person.first_vertex[pose]);
	size_t first_word = 0;
	for (uint32_t i = 0; i < packed_count; i++) {
		put_u32(file, packed[i].width);
		put_u32(file, packed[i].height);
		put_u32(file, packed[i].levels);
		put_u32(file, (uint32_t)first_word);
		put_u32(file, (uint32_t)packed[i].word_count);
		first_word += packed[i].word_count;
	}
	for (uint32_t i = 0; i < vertex_count; i++)
		for (uint32_t word = 0; word < FLEET_VERTEX_WORDS; word++)
			put_u32(file, vertices[i][word]);
	for (uint32_t i = 0; i < index_count; i++)
		put_u16(file, indices[i]);
	for (uint32_t i = 0; i < packed_count; i++)
		for (size_t word = 0; word < packed[i].word_count; word++)
			put_u16(file, packed[i].words[word]);
	if (fclose(file) != 0)
		fail("fleet.bin can't be written", NULL);
	printf("fleet: %u models and a walker of %u poses, %u vertices, %u indices and %u pictures of %zu KB\n",
		(unsigned)MODEL_SOURCES, (unsigned)person.pose_count, (unsigned)vertex_count, (unsigned)index_count,
		(unsigned)packed_count, words * 2 / 1024);
	return 0;
}
