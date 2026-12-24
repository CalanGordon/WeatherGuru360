// Makes fleet.bin, the traffic's vehicles the app has built in (src/fleet.h), from models the Open Source
// Robotics Foundation made for its simulator Gazebo: a hatchback, an SUV and a coach (github.com/osrf/
// gazebo_models, CC BY 3.0, Copyright 2012 Nathan Koenig) and a box truck (Open Robotics, "TruckBox", CC BY
// 4.0, from fuel.gazebosim.org). The build runs it on GitHub's machine, never the console:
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
	printf("fleet: %u models, %u vertices, %u indices and %u pictures of %zu KB\n", (unsigned)MODEL_SOURCES,
		(unsigned)vertex_count, (unsigned)index_count, (unsigned)packed_count, words * 2 / 1024);
	return 0;
}
