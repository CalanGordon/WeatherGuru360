#include "atlas.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "earth.h"

static const double E7_TO_RADIANS = M_PI / 180.0 * 1e-7;
static const double EARTH_M = 6371000.0;
// What the polar axis is shortened by under Google's tiles: the Earth's polar radius over its equator's.
static const double POLAR_SQUASH = EARTH_POLAR_RADIUS_M / EARTH_RADIUS_M;

// The furthest the camera is from the place it looks at for a name to show, in Earth radii, by the place's kind
// and its rank; and for a country, the nearest: from inside a country its name says little.
enum { RANKS = 11 };
static const float SHOWN_UNDER[ATLAS_PLACE_KINDS][RANKS] = {
	[ATLAS_COUNTRY] = { 3.6f, 3.6f, 3.6f, 1.7f, 0.95f, 0.5f, 0.28f, 0.28f, 0.28f, 0.28f, 0.28f },
	[ATLAS_CAPITAL] = { 0.9f, 0.9f, 0.7f, 0.6f, 0.45f, 0.4f, 0.35f, 0.35f, 0.35f, 0.35f, 0.35f },
	[ATLAS_TOWN] = { 0.42f, 0.35f, 0.2f, 0.12f, 0.07f, 0.045f, 0.035f, 0.02f, 0.012f, 0.008f, 0.008f },
	[ATLAS_AIRPORT] = { 0.03f, 0.03f, 0.03f, 0.02f, 0.014f, 0.012f, 0.008f, 0.006f, 0.006f, 0.006f, 0.006f },
	[ATLAS_PEAK] = { 0.2f, 0.2f, 0.12f, 0.07f, 0.05f, 0.03f, 0.02f, 0.012f, 0.008f, 0.008f, 0.008f },
};
static const float COUNTRY_NEAREST = 0.018f;
static const float SMALL_COUNTRY_NEAREST = 0.004f;
// A place past the horizon by less than this still has its name looked at closely: the sphere under Google's
// tiles has its places a tenth of a degree from a map's.
static const float HORIZON_SLACK = 0.004f;
// The room left about a name, in pixels, and the edge of the frame no name goes into, as a share of its size.
static const float LABEL_APART = 5.0f;
static const float FRAME_EDGE = 0.045f;
// A name shows where the ground faces the camera by at least this, the cosine of the angle between the way up
// there and the way to the camera: a share of the camera's distance from the place it looks at, between a
// least and a most.
static const double EDGE_BY_ALTITUDE = 0.35;
static const double EDGE_LEAST = 0.03;
static const double EDGE_MOST = 0.35;
// The mark before a place's name: U+25C9 for a capital, U+2022 for a town, U+25C7 for an airport, U+25B2 for a
// mountain and U+25BC for a place below the sea. All in xsdk's font.
static const char *const MARKS[ATLAS_PLACE_KINDS] = { "", "\xE2\x97\x89", "\xE2\x80\xA2", "\xE2\x97\x87",
	"\xE2\x96\xB2" };
static const char MARK_BELOW[] = "\xE2\x96\xBC";

// The borders: half a ribbon's width and half the light line's down its middle, in pixels; how dark the edge
// either side of the line is; how much of an agreed border shows, and of any other; and the share of the
// camera's height over which a border fades toward the horizon.
static const float LINE_HALF_WIDTH = 2.8f;
static const float LINE_HALF_LIGHT = 0.75f;
static const float LINE_EDGE_DARK = 0.5f;
static const float LINE_STRENGTH = 0.9f;
static const float LINE_STRENGTH_OTHER = 0.5f;
static const float LINE_HORIZON_FADE = 0.06f;
// What a batch's ball is widened by when a view's ribbons are chosen, in Earth radii, and by how much more for
// each Earth radius between the camera and the place it looks at; and how far past the sea's horizon land
// may still show, as a share of the camera's distance from the Earth's centre.
static const float RUN_SLACK = 0.0025f;
static const float RUN_SLACK_BY_ALTITUDE = 0.01f;
static const float RUN_HORIZON_SLACK = 0.003f;

static uint32_t get_u32(const uint8_t *at)
{
	return (uint32_t)at[0] << 24 | (uint32_t)at[1] << 16 | (uint32_t)at[2] << 8 | at[3];
}

static double get_angle(const uint8_t *at)
{
	return (double)(int32_t)get_u32(at) * E7_TO_RADIANS;
}

void atlas_towards(double lon, double lat, double towards[3])
{
	const double cos_lat = cos(lat);
	towards[0] = cos_lat * sin(lon);
	towards[1] = sin(lat);
	towards[2] = cos_lat * cos(lon);
}

void atlas_squash(double towards[3])
{
	towards[1] *= POLAR_SQUASH;
	const double length = sqrt(towards[0] * towards[0] + towards[1] * towards[1] + towards[2] * towards[2]);
	towards[0] /= length;
	towards[1] /= length;
	towards[2] /= length;
}

void atlas_squash_series(bool squashed, float series[4])
{
	// A unit vector with its y shortened by k is 1 - (1 - k^2) y^2 long, squared: one over that length is
	// 1 + e y^2 / 2 + 3 e^2 y^4 / 8 + 5 e^3 y^6 / 16, with e = 1 - k^2, and the next term is under 1e-9.
	const double e = squashed ? 1.0 - POLAR_SQUASH * POLAR_SQUASH : 0.0;
	series[0] = squashed ? (float)POLAR_SQUASH : 1.0f;
	series[1] = (float)(e / 2.0);
	series[2] = (float)(3.0 * e * e / 8.0);
	series[3] = (float)(5.0 * e * e * e / 16.0);
}

AtlasPlace atlas_place(const Atlas *atlas, uint32_t index)
{
	const uint8_t *const at = atlas->places + (size_t)index * ATLAS_PLACE_BYTES;
	const uint32_t word = get_u32(at + 12);
	return (AtlasPlace){
		.lon = get_angle(at),
		.lat = get_angle(at + 4),
		.name = atlas->names + get_u32(at + 8),
		.kind = (uint8_t)(word >> 24),
		.rank = (uint8_t)(word >> 16),
		.number = (int16_t)(uint16_t)word,
	};
}

// The places in the order their names are given room: by how much a place weighs, a capital before a country
// before a town of the same weight, and the town of more people first.
static int by_weight(const void *a, const void *b)
{
	const AtlasEntry *const one = a;
	const AtlasEntry *const other = b;
	if (one->weight != other->weight)
		return one->weight < other->weight ? -1 : 1;
	// As qsort keeps no order of its own: the file's, which has a kind's places together.
	return one->place < other->place ? -1 : one->place > other->place;
}

static uint8_t weight_of(const AtlasPlace *place)
{
	static const uint8_t KIND_AFTER[ATLAS_PLACE_KINDS] = { 1, 0, 2, 4, 3 };
	uint32_t rank = place->rank;
	// A country's ranks start at 2, and a capital counts as a town two ranks greater.
	if (place->kind == ATLAS_COUNTRY || place->kind == ATLAS_CAPITAL)
		rank = rank > 2 ? rank - 2 : 0;
	if (place->kind == ATLAS_AIRPORT)
		rank += 2;
	return (uint8_t)((rank > 15 ? 15 : rank) * 8 + KIND_AFTER[place->kind]);
}

// The ball a batch's ribbons lie in, from the ends gathered for it.
static void close_batch(AtlasBatch *batch, double (*ends)[3], uint32_t end_count)
{
	double middle[3] = { 0.0, 0.0, 0.0 };
	for (uint32_t i = 0; i < end_count; i++) {
		for (int axis = 0; axis < 3; axis++)
			middle[axis] += ends[i][axis];
	}
	const double length = sqrt(middle[0] * middle[0] + middle[1] * middle[1] + middle[2] * middle[2]);
	// Ends that lie about the Earth's middle have no middle of their own on it: any will do, the ball being as
	// wide as they need.
	if (length > 1e-9) {
		for (int axis = 0; axis < 3; axis++)
			middle[axis] /= length;
	} else {
		middle[0] = 1.0;
	}
	double reach = 0.0;
	for (uint32_t i = 0; i < end_count; i++) {
		double off = 0.0;
		for (int axis = 0; axis < 3; axis++)
			off += (ends[i][axis] - middle[axis]) * (ends[i][axis] - middle[axis]);
		reach = fmax(reach, sqrt(off));
	}
	for (int axis = 0; axis < 3; axis++)
		batch->towards[axis] = (float)middle[axis];
	batch->reach = (float)reach;
}

// Puts the ribbons into batches, in their order. A batch ends where a level does or its agreed borders do, when
// it is full, and at a line's end once it is half full, as the next line may be a long way off.
static bool make_batches(Atlas *atlas, const uint32_t level_lines[ATLAS_LEVELS])
{
	atlas->batches = malloc(((size_t)atlas->ribbon_count / (ATLAS_BATCH_RIBBONS / 2) + atlas->line_count +
		ATLAS_LEVELS * ATLAS_LINE_KINDS + 1) * sizeof *atlas->batches);
	if (!atlas->batches)
		return false;
	static double ends[ATLAS_BATCH_RIBBONS * 2][3];
	uint32_t ribbon = 0;
	uint32_t line = 0;
	AtlasBatch *batch = NULL;
	for (uint32_t level = 0; level < ATLAS_LEVELS; level++) {
		atlas->level_batch[level] = atlas->batch_count;
		const uint32_t agreed_end = atlas->level_first[level] + atlas->level_agreed[level];
		for (uint32_t i = 0; i < level_lines[level]; i++, line++) {
			const uint32_t first = get_u32(atlas->lines + (size_t)line * ATLAS_LINE_BYTES);
			const uint32_t count = get_u32(atlas->lines + (size_t)line * ATLAS_LINE_BYTES + 4);
			const uint8_t *at = atlas->points + (size_t)first * ATLAS_POINT_BYTES;
			double from[3];
			atlas_towards(get_angle(at), get_angle(at + 4), from);
			for (uint32_t corner = 1; corner < count; corner++, ribbon++) {
				double to[3];
				at += ATLAS_POINT_BYTES;
				atlas_towards(get_angle(at), get_angle(at + 4), to);
				if (batch && (batch->count == ATLAS_BATCH_RIBBONS || ribbon == agreed_end)) {
					close_batch(batch, ends, batch->count * 2);
					batch = NULL;
				}
				if (!batch) {
					batch = &atlas->batches[atlas->batch_count++];
					*batch = (AtlasBatch){ .first = ribbon };
				}
				memcpy(ends[batch->count * 2], from, sizeof from);
				memcpy(ends[batch->count * 2 + 1], to, sizeof to);
				batch->count++;
				memcpy(from, to, sizeof from);
			}
			if (batch && batch->count >= ATLAS_BATCH_RIBBONS / 2) {
				close_batch(batch, ends, batch->count * 2);
				batch = NULL;
			}
		}
		if (batch) {
			close_batch(batch, ends, batch->count * 2);
			batch = NULL;
		}
	}
	atlas->level_batch[ATLAS_LEVELS] = atlas->batch_count;
	return true;
}

bool atlas_open(Atlas *atlas, const void *file, size_t size_bytes)
{
	memset(atlas, 0, sizeof *atlas);
	const uint8_t *const bytes = file;
	if (size_bytes < ATLAS_HEADER_BYTES || memcmp(bytes, ATLAS_MAGIC, 4) != 0)
		return false;
	uint32_t level_lines[ATLAS_LEVELS];
	uint32_t level_agreed_lines[ATLAS_LEVELS];
	uint64_t lines_in_all = 0;
	for (uint32_t level = 0; level < ATLAS_LEVELS; level++) {
		level_lines[level] = get_u32(bytes + 4 + level * 8);
		level_agreed_lines[level] = get_u32(bytes + 8 + level * 8);
		if (level_agreed_lines[level] > level_lines[level])
			return false;
		lines_in_all += level_lines[level];
	}
	if (lines_in_all > UINT32_MAX / ATLAS_LINE_BYTES)
		return false;
	const uint32_t line_count = (uint32_t)lines_in_all;
	const uint8_t *const counts = bytes + 4 + ATLAS_LEVELS * 8;
	const uint32_t point_count = get_u32(counts);
	const uint32_t place_count = get_u32(counts + 4);
	const uint32_t names_bytes = get_u32(counts + 8);
	const uint64_t size = ATLAS_HEADER_BYTES + (uint64_t)line_count * ATLAS_LINE_BYTES +
		(uint64_t)point_count * ATLAS_POINT_BYTES + (uint64_t)place_count * ATLAS_PLACE_BYTES + names_bytes;
	if (size != size_bytes || place_count > UINT16_MAX || names_bytes == 0)
		return false;
	atlas->lines = bytes + ATLAS_HEADER_BYTES;
	atlas->points = atlas->lines + (size_t)line_count * ATLAS_LINE_BYTES;
	atlas->places = atlas->points + (size_t)point_count * ATLAS_POINT_BYTES;
	atlas->names = (const char *)(atlas->places + (size_t)place_count * ATLAS_PLACE_BYTES);
	// The last name ends in the file, so every name does.
	if (atlas->names[names_bytes - 1] != 0)
		return false;
	// Each line's corners are in the file, two or more of them.
	uint32_t ribbons = 0;
	uint32_t line = 0;
	for (uint32_t level = 0; level < ATLAS_LEVELS; level++) {
		atlas->level_first[level] = ribbons;
		for (uint32_t i = 0; i < level_lines[level]; i++, line++) {
			const uint32_t first = get_u32(atlas->lines + (size_t)line * ATLAS_LINE_BYTES);
			const uint32_t count = get_u32(atlas->lines + (size_t)line * ATLAS_LINE_BYTES + 4);
			if (count < 2 || first > point_count || count > point_count - first) {
				memset(atlas, 0, sizeof *atlas);
				return false;
			}
			ribbons += count - 1;
			if (i < level_agreed_lines[level])
				atlas->level_agreed[level] += count - 1;
		}
	}
	atlas->level_first[ATLAS_LEVELS] = ribbons;
	atlas->line_count = line_count;
	atlas->point_count = point_count;
	atlas->place_count = place_count;
	atlas->names_bytes = names_bytes;
	atlas->ribbon_count = ribbons;
	atlas->entries = malloc((size_t)(place_count ? place_count : 1) * sizeof *atlas->entries);
	if (!atlas->entries || !make_batches(atlas, level_lines)) {
		free(atlas->entries);
		free(atlas->batches);
		memset(atlas, 0, sizeof *atlas);
		return false;
	}
	for (uint32_t i = 0; i < place_count; i++) {
		const uint8_t *const at = atlas->places + (size_t)i * ATLAS_PLACE_BYTES;
		const uint32_t word = get_u32(at + 12);
		if (get_u32(at + 8) >= names_bytes || word >> 24 >= ATLAS_PLACE_KINDS) {
			atlas_close(atlas);
			return false;
		}
		const AtlasPlace place = atlas_place(atlas, i);
		const uint32_t rank = place.rank < RANKS ? place.rank : RANKS - 1;
		double towards[3];
		atlas_towards(place.lon, place.lat, towards);
		AtlasEntry *const entry = &atlas->entries[i];
		*entry = (AtlasEntry){
			.towards = { (float)towards[0], (float)towards[1], (float)towards[2] },
			.furthest = SHOWN_UNDER[place.kind][rank],
			.place = (uint16_t)i,
			.kind = place.kind,
			.weight = weight_of(&place),
		};
		if (place.kind == ATLAS_COUNTRY)
			entry->nearest = place.rank >= 5 ? SMALL_COUNTRY_NEAREST : COUNTRY_NEAREST;
	}
	qsort(atlas->entries, place_count, sizeof *atlas->entries, by_weight);
	return true;
}

void atlas_close(Atlas *atlas)
{
	free(atlas->entries);
	free(atlas->batches);
	memset(atlas, 0, sizeof *atlas);
}

void atlas_ribbons(const Atlas *atlas, float (*vertices)[ATLAS_VERTEX_FLOATS])
{
	// The corners of a ribbon: which side of the line, and which end.
	static const float CORNERS[ATLAS_RIBBON_VERTICES] = { 1.0f, -1.0f, 2.0f, -2.0f };
	uint32_t vertex = 0;
	for (uint32_t i = 0; i < atlas->line_count; i++) {
		const uint32_t first = get_u32(atlas->lines + (size_t)i * ATLAS_LINE_BYTES);
		const uint32_t count = get_u32(atlas->lines + (size_t)i * ATLAS_LINE_BYTES + 4);
		double from[3];
		const uint8_t *at = atlas->points + (size_t)first * ATLAS_POINT_BYTES;
		atlas_towards(get_angle(at), get_angle(at + 4), from);
		for (uint32_t corner = 1; corner < count; corner++) {
			double to[3];
			at += ATLAS_POINT_BYTES;
			atlas_towards(get_angle(at), get_angle(at + 4), to);
			for (uint32_t j = 0; j < ATLAS_RIBBON_VERTICES; j++, vertex++) {
				for (uint32_t axis = 0; axis < 3; axis++) {
					vertices[vertex][axis] = (float)from[axis];
					vertices[vertex][3 + axis] = (float)to[axis];
				}
				vertices[vertex][6] = CORNERS[j];
			}
			memcpy(from, to, sizeof from);
		}
	}
}

void atlas_ribbon_indices(uint16_t *indices, uint32_t count)
{
	static const uint16_t ONE[ATLAS_RIBBON_INDICES] = { 0, 1, 2, 2, 1, 3 };
	for (uint32_t i = 0; i < count; i++) {
		for (uint32_t j = 0; j < ATLAS_RIBBON_INDICES; j++)
			indices[i * ATLAS_RIBBON_INDICES + j] = (uint16_t)(i * ATLAS_RIBBON_VERTICES + ONE[j]);
	}
}

void atlas_vertex_constants(const Camera *camera, bool squashed, float width, float height,
	float constants[ATLAS_VERTEX_CONSTANTS])
{
	memcpy(constants, camera->ground_projection.m, sizeof camera->ground_projection.m);
	float *const rest = constants + 16;
	// The camera's place in two parts, the float nearest it and what that float leaves; the lines lie as high as
	// the land looked at stands.
	rest[0] = camera->eye.x;
	rest[1] = camera->eye.y;
	rest[2] = camera->eye.z;
	rest[3] = camera->ground;
	rest[4] = (float)(camera->eye_exact[0] - (double)camera->eye.x);
	rest[5] = (float)(camera->eye_exact[1] - (double)camera->eye.y);
	rest[6] = (float)(camera->eye_exact[2] - (double)camera->eye.z);
	rest[7] = 1.0f / fmaxf((camera->height - camera->ground) * LINE_HORIZON_FADE, 1e-8f);
	atlas_squash_series(squashed, rest + 8);
	rest[12] = width * 0.5f;
	rest[13] = height * 0.5f;
	rest[14] = LINE_HALF_WIDTH / (width * 0.5f);
	rest[15] = LINE_HALF_WIDTH / (height * 0.5f);
}

void atlas_pixel_constants(uint32_t line_kind, float shown, float constants[ATLAS_PIXEL_CONSTANTS])
{
	// A warm white.
	constants[0] = 1.0f;
	constants[1] = 0.93f;
	constants[2] = 0.72f;
	constants[3] = shown * (line_kind == ATLAS_LINE_AGREED ? LINE_STRENGTH : LINE_STRENGTH_OTHER);
	constants[4] = LINE_HALF_WIDTH;
	constants[5] = LINE_HALF_LIGHT;
	constants[6] = LINE_EDGE_DARK;
	constants[7] = 0.0f;
}

float atlas_ribbon_half_width(void)
{
	return LINE_HALF_WIDTH;
}

uint32_t atlas_runs(const Atlas *atlas, const Camera *camera, uint32_t level, uint32_t kind, AtlasRun *runs,
	uint32_t room)
{
	if (level >= ATLAS_LEVELS || room == 0)
		return 0;
	const uint32_t agreed_end = atlas->level_first[level] + atlas->level_agreed[level];
	const float eye[3] = { (float)camera->eye_exact[0], (float)camera->eye_exact[1], (float)camera->eye_exact[2] };
	const float eye_from_centre = sqrtf(eye[0] * eye[0] + eye[1] * eye[1] + eye[2] * eye[2]);
	// How far past the frame's side a ball's middle may be, for each Earth radius of its reach.
	const float slant_x = sqrtf(1.0f + camera->tan_half_fov_x * camera->tan_half_fov_x);
	const float slant_y = sqrtf(1.0f + camera->tan_half_fov_y * camera->tan_half_fov_y);
	uint32_t count = 0;
	for (uint32_t i = atlas->level_batch[level]; i < atlas->level_batch[level + 1]; i++) {
		const AtlasBatch *const batch = &atlas->batches[i];
		if ((batch->first < agreed_end) != (kind == ATLAS_LINE_AGREED))
			continue;
		// The sphere under Google's tiles has its places up to a tenth of a degree from a map's, and the ribbons
		// are some pixels wide: so a ball is taken as a little wider than it is.
		const float reach = batch->reach + RUN_SLACK + camera->altitude * RUN_SLACK_BY_ALTITUDE;
		// Past the horizon: no point of the ball is over the plane that touches the Earth below it and holds
		// the camera. Land that stands high shows from a little further.
		const float over = batch->towards[0] * eye[0] + batch->towards[1] * eye[1] + batch->towards[2] * eye[2];
		if (over + reach * eye_from_centre < 1.0f - RUN_HORIZON_SLACK * eye_from_centre)
			continue;
		// Off the frame's sides: the ball's middle, from the camera, by the camera's own axes.
		const float from_eye[3] = { batch->towards[0] - eye[0], batch->towards[1] - eye[1],
			batch->towards[2] - eye[2] };
		const float ahead = from_eye[0] * camera->forward.x + from_eye[1] * camera->forward.y +
			from_eye[2] * camera->forward.z;
		const float across = from_eye[0] * camera->right.x + from_eye[1] * camera->right.y +
			from_eye[2] * camera->right.z;
		const float upward = from_eye[0] * camera->up.x + from_eye[1] * camera->up.y + from_eye[2] * camera->up.z;
		if (fabsf(across) - ahead * camera->tan_half_fov_x > reach * slant_x ||
			fabsf(upward) - ahead * camera->tan_half_fov_y > reach * slant_y)
			continue;
		if (count > 0 && runs[count - 1].first + runs[count - 1].count == batch->first)
			runs[count - 1].count += batch->count;
		else if (count < room)
			runs[count++] = (AtlasRun){ batch->first, batch->count };
		else
			// No room for a run of its own: the last run is drawn on to here, with what lies between.
			runs[count - 1].count = batch->first + batch->count - runs[count - 1].first;
	}
	return count;
}

uint32_t atlas_level(float clear)
{
	// A level's lines are good to under a pixel of a frame 720 high from its height up.
	const float fine_under = (float)(1500000.0 / EARTH_M);
	const float coarse_over = (float)(10000000.0 / EARTH_M);
	return clear < fine_under ? 0 : clear < coarse_over ? 1 : 2;
}

float atlas_borders_shown(float clear)
{
	const float none = (float)(1500.0 / EARTH_M);
	const float all = (float)(6000.0 / EARTH_M);
	const float t = fminf(fmaxf((clear - none) / (all - none), 0.0f), 1.0f);
	return t * t * (3.0f - 2.0f * t);
}

uint32_t atlas_label_argb(uint8_t kind)
{
	// A country's name in the borders' warm white, a capital's in white, a town's a little under it, an airport's
	// in the sky's blue and a mountain's in a pale green.
	static const uint32_t ARGB[ATLAS_PLACE_KINDS] = { 0xFFFFE9A8, 0xFFFFFFFF, 0xFFE2EAF2, 0xFFA8D0FF, 0xFFCFEFC0 };
	return kind < ATLAS_PLACE_KINDS ? ARGB[kind] : 0xFFFFFFFF;
}

// How many letters a text has: the bytes of UTF-8 that start one.
static uint32_t letters(const char *text)
{
	uint32_t count = 0;
	for (; *text; text++)
		count += ((unsigned char)*text & 0xC0) != 0x80;
	return count;
}

static bool boxes_meet(const AtlasBox *a, const AtlasBox *b)
{
	return a->left < b->right && b->left < a->right && a->top < b->bottom && b->top < a->bottom;
}

uint32_t atlas_labels(const Atlas *atlas, const Camera *camera, const AtlasView *view, AtlasLabel *labels,
	uint32_t room)
{
	static AtlasBox boxes[ATLAS_LABELS_MAX];
	if (room > ATLAS_LABELS_MAX)
		room = ATLAS_LABELS_MAX;
	const double eye_from_centre = sqrt(camera->eye_exact[0] * camera->eye_exact[0] +
		camera->eye_exact[1] * camera->eye_exact[1] + camera->eye_exact[2] * camera->eye_exact[2]);
	if (eye_from_centre <= 0.0)
		return 0;
	const float up[3] = { (float)(camera->eye_exact[0] / eye_from_centre),
		(float)(camera->eye_exact[1] / eye_from_centre), (float)(camera->eye_exact[2] / eye_from_centre) };
	// A place on the sphere shows if it is nearer the camera's own place than the horizon is.
	const float horizon = (float)(1.0 / eye_from_centre) - HORIZON_SLACK;
	const float edge_x = view->width * FRAME_EDGE;
	const float edge_y = view->height * FRAME_EDGE;
	const float *const m = camera->ground_projection.m;
	uint32_t count = 0;
	for (uint32_t i = 0; i < atlas->place_count && count < room; i++) {
		const AtlasEntry *const entry = &atlas->entries[i];
		if (camera->altitude > entry->furthest || camera->altitude < entry->nearest)
			continue;
		if (entry->towards[0] * up[0] + entry->towards[1] * up[1] + entry->towards[2] * up[2] < horizon)
			continue;
		const AtlasPlace place = atlas_place(atlas, entry->place);
		double towards[3];
		atlas_towards(place.lon, place.lat, towards);
		if (view->squashed)
			atlas_squash(towards);
		// A mountain's name at its top, any other on the land as high as the place looked at stands.
		const double lift = 1.0 + (place.kind == ATLAS_PEAK ? fmax((double)place.number, 0.0) / EARTH_M :
			(double)camera->ground);
		const double from_eye[3] = { towards[0] * lift - camera->eye_exact[0],
			towards[1] * lift - camera->eye_exact[1], towards[2] * lift - camera->eye_exact[2] };
		// Past the horizon the Earth hides it, and close to the Earth's edge its name would hang over the sky:
		// the further out the camera, the more of the edge is left bare.
		const double away = sqrt(from_eye[0] * from_eye[0] + from_eye[1] * from_eye[1] + from_eye[2] * from_eye[2]);
		const double edge = fmin(fmax((double)camera->altitude * EDGE_BY_ALTITUDE, EDGE_LEAST), EDGE_MOST);
		if (towards[0] * from_eye[0] + towards[1] * from_eye[1] + towards[2] * from_eye[2] > -edge * away)
			continue;
		const float x = (float)from_eye[0];
		const float y = (float)from_eye[1];
		const float z = (float)from_eye[2];
		const float clip_w = m[3] * x + m[7] * y + m[11] * z + m[15];
		if (clip_w <= 0.0f)
			continue;
		const float at_x = ((m[0] * x + m[4] * y + m[8] * z + m[12]) / clip_w * 0.5f + 0.5f) * view->width;
		const float at_y = (0.5f - (m[1] * x + m[5] * y + m[9] * z + m[13]) / clip_w * 0.5f) * view->height;
		if (at_x < edge_x || at_x > view->width - edge_x || at_y < edge_y || at_y > view->height - edge_y)
			continue;

		AtlasLabel *const label = &labels[count];
		label->kind = place.kind;
		if (place.kind == ATLAS_PEAK)
			(void)snprintf(label->text, sizeof label->text, "%s %.48s %d m", place.number < 0 ? MARK_BELOW :
				MARKS[ATLAS_PEAK], place.name, (int)place.number);
		else if (place.kind == ATLAS_COUNTRY)
			(void)snprintf(label->text, sizeof label->text, "%.48s", place.name);
		else
			(void)snprintf(label->text, sizeof label->text, "%s %.48s", MARKS[place.kind], place.name);
		const float text_width = (float)letters(label->text) * view->cell_width;
		// A country's name has its middle at the place; any other has its mark there, the name after it.
		const float left = place.kind == ATLAS_COUNTRY ? at_x - text_width * 0.5f : at_x - view->cell_width * 0.5f;
		const float top = at_y - view->cell_height * 0.5f;
		const AtlasBox box = { left - LABEL_APART, top - LABEL_APART * 0.5f, left + text_width + LABEL_APART,
			top + view->cell_height + LABEL_APART * 0.5f };
		if (box.left < edge_x || box.right > view->width - edge_x)
			continue;
		bool is_free = true;
		for (uint32_t j = 0; j < view->taken_count && is_free; j++)
			is_free = !boxes_meet(&box, &view->taken[j]);
		for (uint32_t j = 0; j < count && is_free; j++)
			is_free = !boxes_meet(&box, &boxes[j]);
		if (!is_free)
			continue;
		label->x = (int32_t)floorf(left);
		label->y = (int32_t)floorf(top);
		boxes[count++] = box;
	}
	return count;
}
