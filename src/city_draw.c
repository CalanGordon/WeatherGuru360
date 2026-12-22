#include "city_draw.h"

#include <math.h>
#include <string.h>
#include <time.h>

#include "app_log.h"
#include "app_shaders.h"

enum {
	VERTEX_BYTES = CITY_VERTEX_WORDS * 4,
	FACE_OFFSET_BYTES = 8,
	// A block holds a part of a mesh at its largest: its vertices, then its indices, 16 bits each. xsdk's memory for
	// the GPU comes in pages of 64 KiB, and a block is a whole number of them.
	BLOCK_VERTICES_BYTES = CITY_PART_VERTICES * VERTEX_BYTES,
	BLOCK_INDICES_BYTES = CITY_PART_INDICES * 2,
	BLOCK_BYTES = BLOCK_VERTICES_BYTES + BLOCK_INDICES_BYTES,
	PAGE_BYTES = 64 * 1024,
	// A block is written again only once this many frames have gone by without its tile's being drawn, so the
	// GPU has done with what it held.
	FRAMES_BEFORE_REUSE = 3,
};
_Static_assert(BLOCK_BYTES % PAGE_BYTES == 0, "a block of the buildings' memory is whole pages");
_Static_assert(CITY_PART_VERTICES <= 65536, "a part's indices are written as 16 bits each");
_Static_assert(CITY_PART_INDICES <= 65535 && BLOCK_INDICES_BYTES % 4 == 0, "xsdk draws a part's indices at once");
_Static_assert(CITY_BLOCKS <= 256, "a slot names a block in 8 bits");
_Static_assert(CITY_VERT_PUSH_REGISTERS == 9, "city.vert's push constants are one mat4 and five vec4");
_Static_assert(CITY_FRAG_PUSH_REGISTERS == 3, "city.frag's push constants are three vec4");

// Buildings show from under this height of the camera above the place it looks at, in Earth radii, 6 km, and
// stand whole from under 5 km.
static const float SHOWN_UNDER = 6000.0f / (float)CITY_EARTH_RADIUS_M;
static const float WHOLE_UNDER = 5000.0f / (float)CITY_EARTH_RADIUS_M;
// The tiles within this of the place looked at are asked for, metres, and within it the buildings sink into the
// ground from this far out, so the last of them are no higher than the ground past them, which has none.
static const double NEAR_M = 2600.0;
static const float SINK_FROM_M = 1900.0f;
// A mesh's buildings take this long to rise.
static const float RISE_SECONDS = 0.9f;
// Windows show to this far from the camera, metres to a pixel of a frame 720 high being then a third of one.
static const float WINDOWS_TO_M = 1100.0f;

// The vertex shader's inputs, by location: 0 a position, 2 the first texture coordinates (src/city.h has the
// words).
static const XsdkVertexElement layout[] = {
	{ .usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_SHORT4, .offset_bytes = 0 },
	{ .usage = XSDK_USAGE_TEXCOORD, .format = XSDK_VERTEX_BYTE4N, .offset_bytes = FACE_OFFSET_BYTES },
};

static double seconds_now(void)
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (double)now.tv_sec + (double)now.tv_nsec / 1e9;
}

static volatile uint32_t *block_memory(const CityDraw *city, uint32_t block)
{
	return city->memory + (size_t)block * (BLOCK_BYTES / 4);
}

void city_draw_create(CityDraw *city)
{
	memset(city, 0, sizeof *city);
	for (uint32_t i = 0; i < CITY_SLOTS; i++)
		city->slots[i].key = CITY_NONE;
	for (uint32_t i = 0; i < CITY_EMPTY_MAX; i++)
		city->empty[i] = CITY_NONE;
	city->arriving_slot = -1;
	NTSTATUS status = xsdk_shader_load(&city->vertex, city_vert.container, city_vert.container_bytes);
	if (NT_SUCCESS(status))
		status = xsdk_shader_load(&city->pixel, city_frag.container, city_frag.container_bytes);
	if (NT_SUCCESS(status))
		status = xsdk_shader_set_vertex_layout(&city->vertex, layout, 2, (const uint32_t[]){ VERTEX_BYTES });
	if (!NT_SUCCESS(status)) {
		app_log("city: the buildings' shaders couldn't be made, so there are none: 0x%08X", (unsigned)status);
		return;
	}
	city->memory = xsdk_gpu_alloc(CITY_BLOCKS * BLOCK_BYTES);
	if (!city->memory) {
		app_log("city: xsdk_gpu_alloc failed for the buildings' %u MB, so there are none",
			(unsigned)(CITY_BLOCKS * BLOCK_BYTES / (1024 * 1024)));
		return;
	}
	const XsdkDepthStencil depth_on = {
		.depth_test = true,
		.depth_write = true,
		.depth_compare = XSDK_COMPARE_LESS_EQUAL,
	};
	xsdk_gpu_depth_stencil_state(&city->depth_on, &depth_on);
	const XsdkDepthStencil depth_off = {
		.depth_test = false,
		.depth_write = false,
		.depth_compare = XSDK_COMPARE_ALWAYS,
	};
	xsdk_gpu_depth_stencil_state(&city->depth_off, &depth_off);
	const XsdkBlend opaque = {
		.color_source = XSDK_BLEND_ONE,
		.color_dest = XSDK_BLEND_ZERO,
		.color_op = XSDK_BLEND_OP_ADD,
		.alpha_source = XSDK_BLEND_ONE,
		.alpha_dest = XSDK_BLEND_ZERO,
		.alpha_op = XSDK_BLEND_OP_ADD,
		.write_mask = XSDK_WRITE_ALL,
	};
	xsdk_gpu_blend_state(&city->opaque, &opaque);
	city->ready = true;
	app_log("city: %u blocks of %u KB for the buildings' meshes, %u MB", (unsigned)CITY_BLOCKS,
		(unsigned)(BLOCK_BYTES / 1024), (unsigned)(CITY_BLOCKS * BLOCK_BYTES / (1024 * 1024)));
}

void city_draw_destroy(CityDraw *city)
{
	if (city->arriving)
		city_mesh_free(&city->arrived.mesh);
	city->arriving = false;
	if (city->memory)
		xsdk_gpu_free(city->memory);
	city->memory = NULL;
	city->ready = false;
}

// The slot that holds a tile, or -1.
static int32_t slot_of(const CityDraw *city, uint32_t key)
{
	for (int32_t i = 0; i < CITY_SLOTS; i++)
		if (city->slots[i].key == key)
			return i;
	return -1;
}

static bool known_empty(const CityDraw *city, uint32_t key)
{
	for (uint32_t i = 0; i < CITY_EMPTY_MAX; i++)
		if (city->empty[i] == key)
			return true;
	return false;
}

static void note_empty(CityDraw *city, uint32_t key)
{
	city->empty[city->empty_next] = key;
	city->empty_next = (city->empty_next + 1) % CITY_EMPTY_MAX;
}

// Empties a slot: its blocks are free for other parts.
static void clear_slot(CityDraw *city, int32_t index)
{
	CitySlot *const slot = &city->slots[index];
	for (uint32_t p = 0; p < slot->part_count; p++)
		city->block_held[slot->blocks[p]] = false;
	city->blocks_held -= slot->part_count;
	slot->part_count = 0;
	slot->whole = false;
	slot->key = CITY_NONE;
}

// Empties the slot longest out of the view, if the GPU has done with one, and returns it; -1 if there is none. The
// slot a mesh is being written to is never it.
static int32_t clear_oldest(CityDraw *city)
{
	int32_t oldest = -1;
	for (int32_t i = 0; i < CITY_SLOTS; i++) {
		const CitySlot *const slot = &city->slots[i];
		if (slot->key == CITY_NONE || slot->wanted || slot->frames_unwanted < FRAMES_BEFORE_REUSE ||
			(city->arriving && i == city->arriving_slot))
			continue;
		if (oldest < 0 || slot->frames_unwanted > city->slots[oldest].frames_unwanted)
			oldest = i;
	}
	if (oldest >= 0)
		clear_slot(city, oldest);
	return oldest;
}

// A slot with nothing in it, emptying the one longest out of the view for it if need be; -1 if there is none yet.
static int32_t empty_slot(CityDraw *city)
{
	const int32_t empty = slot_of(city, CITY_NONE);
	return empty >= 0 ? empty : clear_oldest(city);
}

// A block that holds no part, emptying the slots out of the view for one, the longest out first; -1 if every block
// is of a tile the view wants.
static int32_t free_block(CityDraw *city)
{
	while (city->blocks_held == CITY_BLOCKS)
		if (clear_oldest(city) < 0)
			return -1;
	for (int32_t i = 0; i < CITY_BLOCKS; i++)
		if (!city->block_held[i])
			return i;
	return -1;
}

// Writes a part of a mesh into a block with volatile 32-bit stores (xsdk:docs/PITFALLS.md, "Plain stores to GPU
// memory"): its vertices as they are, then its indices, each counted from the part's first vertex, two to a word,
// the first in the word's high half, which is the order the console's memory has them in.
static void write_part(const CityDraw *city, uint32_t block, const CityMesh *mesh, const CityPart *part)
{
	volatile uint32_t *const vertices = block_memory(city, block);
	volatile uint32_t *const indices = vertices + BLOCK_VERTICES_BYTES / 4;
	const uint32_t *const words = mesh->vertices + (size_t)part->first_vertex * CITY_VERTEX_WORDS;
	const uint32_t word_count = part->vertex_count * CITY_VERTEX_WORDS;
	for (uint32_t i = 0; i < word_count; i++)
		vertices[i] = words[i];
	const uint32_t *const drawn = mesh->indices + part->first_index;
	for (uint32_t i = 0; i < part->index_count; i += 2) {
		const uint32_t first = drawn[i] - part->first_vertex;
		const uint32_t second = i + 1 < part->index_count ? drawn[i + 1] - part->first_vertex : 0;
		indices[i / 2] = first << 16 | second;
	}
	xsdk_gpu_invalidate(xsdk_gpu_address(vertices), word_count * 4);
	xsdk_gpu_invalidate(xsdk_gpu_address(indices), (part->index_count + 1) / 2 * 4);
}

// The mesh being written is done with, whole or not.
static void end_arrival(CityDraw *city)
{
	city_mesh_free(&city->arrived.mesh);
	city->arriving = false;
	city->arriving_slot = -1;
}

// Takes a mesh that has arrived, if none is being written, and writes one part of the mesh being written: a frame
// writes no more than that, as the middle of a city is a megabyte and more.
static void take_mesh(CityDraw *city)
{
	if (!city->arriving) {
		if (!city_loader_take(&city->arrived))
			return;
		city->arriving = true;
		city->arriving_slot = -1;
		if (city->arrived.mesh.vertex_count == 0)
			note_empty(city, city->arrived.key);
		if (city->arrived.mesh.vertex_count == 0 || slot_of(city, city->arrived.key) >= 0) {
			end_arrival(city);
			return;
		}
	}
	const CityMesh *const mesh = &city->arrived.mesh;
	if (city->arriving_slot < 0) {
		const int32_t index = empty_slot(city);
		if (index < 0) {
			// Every slot is of a tile the view wants, so this one's isn't wanted any more; or one will be free in
			// a frame or two.
			bool all_wanted = true;
			for (uint32_t i = 0; i < CITY_SLOTS; i++)
				all_wanted = all_wanted && city->slots[i].wanted;
			if (all_wanted)
				end_arrival(city);
			return;
		}
		CitySlot *const slot = &city->slots[index];
		double width_m = 0.0;
		city_tile_middle(
			city_key_x(city->arrived.key), city_key_y(city->arrived.key), &slot->lat, &slot->lon, &width_m);
		slot->key = city->arrived.key;
		slot->part_count = 0;
		slot->whole = false;
		slot->triangles = 0;
		slot->width = (float)(width_m / CITY_EARTH_RADIUS_M);
		slot->tallest = mesh->tallest_m / (float)CITY_EARTH_RADIUS_M;
		slot->buildings = mesh->buildings;
		slot->risen = 0.0f;
		slot->wanted = false;
		slot->frames_unwanted = 0;
		city->arriving_slot = index;
	}
	CitySlot *const slot = &city->slots[city->arriving_slot];
	const int32_t block = slot->part_count < mesh->part_count ? free_block(city) : -1;
	if (block >= 0) {
		const double start = seconds_now();
		const CityPart *const part = &mesh->parts[slot->part_count];
		write_part(city, (uint32_t)block, mesh, part);
		city->block_held[block] = true;
		city->blocks_held++;
		city->blocks_most = city->blocks_held > city->blocks_most ? city->blocks_held : city->blocks_most;
		slot->blocks[slot->part_count] = (uint8_t)block;
		slot->vertex_counts[slot->part_count] = part->vertex_count;
		slot->index_counts[slot->part_count] = part->index_count;
		slot->part_count++;
		slot->triangles += part->index_count / 3;
		const float ms = (float)((seconds_now() - start) * 1000.0);
		city->slowest_take_ms = ms > city->slowest_take_ms ? ms : city->slowest_take_ms;
		if (slot->part_count < mesh->part_count)
			return;
	}
	// The mesh is whole, or the blocks have run out: every one is of a tile the view wants. What is written is
	// drawn, and a tile with nothing written isn't asked for again.
	city->parts_without_room += mesh->part_count - slot->part_count;
	if (slot->part_count == 0) {
		note_empty(city, slot->key);
		clear_slot(city, city->arriving_slot);
	} else {
		slot->whole = true;
		city->meshes_taken++;
		city->buildings_taken += mesh->buildings;
	}
	end_arrival(city);
}

void city_draw_prepare(CityDraw *city, const Camera *camera, float now)
{
	if (!city->ready)
		return;
	const float seconds = fminf(fmaxf(now - city->prepared_at, 0.0f), 0.1f);
	city->prepared_at = now;
	city->shown = fminf(fmaxf((SHOWN_UNDER - camera->altitude) / (SHOWN_UNDER - WHOLE_UNDER), 0.0f), 1.0f);
	city->near_lat = camera->lat;
	city->near_lon = camera->lon;
	uint32_t nearby[CITY_NEAR_MAX];
	const uint32_t near_count =
		city->shown > 0.0f ? city_tiles_near(city->near_lat, city->near_lon, NEAR_M, nearby, CITY_NEAR_MAX) : 0;
	for (uint32_t i = 0; i < CITY_SLOTS; i++) {
		CitySlot *const slot = &city->slots[i];
		slot->wanted = false;
		slot->frames_unwanted++;
	}
	// What the view wants and no slot holds is asked for, the nearest first.
	uint32_t asked[CITY_NEAR_MAX];
	uint32_t asked_count = 0;
	for (uint32_t i = 0; i < near_count; i++) {
		const int32_t held = slot_of(city, nearby[i]);
		if (held >= 0) {
			city->slots[held].wanted = true;
			city->slots[held].frames_unwanted = 0;
		} else if (!known_empty(city, nearby[i])) {
			asked[asked_count++] = nearby[i];
		}
	}
	city_loader_want(asked, asked_count);
	take_mesh(city);
	city->buildings_shown = 0;
	city->standing = city->shown >= 1.0f && asked_count == 0;
	for (uint32_t i = 0; i < CITY_SLOTS; i++) {
		CitySlot *const slot = &city->slots[i];
		if (slot->key == CITY_NONE || !slot->wanted)
			continue;
		if (slot->whole) {
			slot->risen = fminf(slot->risen + seconds / RISE_SECONDS, 1.0f);
			city->buildings_shown += slot->buildings;
		}
		city->standing = city->standing && slot->risen >= 1.0f;
	}
}

bool city_draw_any(const CityDraw *city)
{
	if (!city->ready || city->shown <= 0.0f)
		return false;
	for (uint32_t i = 0; i < CITY_SLOTS; i++)
		if (city->slots[i].key != CITY_NONE && city->slots[i].wanted && city->slots[i].whole)
			return true;
	return false;
}

void city_draw(CityDraw *city, const Camera *camera, Vec3 sun)
{
	city->tiles_drawn = 0;
	city->triangles_drawn = 0;
	if (!city_draw_any(city))
		return;
	// The light is the same on all of them: the sun's height at the place looked at, as the ground's shader has
	// it (src/shaders/globe.frag).
	const Vec3 ground = sphere_point((float)city->near_lat, (float)city->near_lon);
	const float height = vec3_dot(ground, sun);
	const float day = fminf(fmaxf((height + 0.10f) / 0.32f, 0.0f), 1.0f);
	const float daylight = day * day * (3.0f - 2.0f * day);
	const float rising = fminf(fmaxf((height + 0.10f) / 0.12f, 0.0f), 1.0f);
	const float risen = fminf(fmaxf((height - 0.02f) / 0.28f, 0.0f), 1.0f);
	const float dusk = rising * rising * (3.0f - 2.0f * rising) * (1.0f - risen * risen * (3.0f - 2.0f * risen));
	const float pixel_constants[CITY_FRAG_PUSH_REGISTERS * 4] = {
		sun.x, sun.y, sun.z, daylight,
		ground.x, ground.y, ground.z, 1.0f - daylight,
		1.0f, 1.0f - 0.38f * dusk, 1.0f - 0.62f * dusk, (float)CITY_EARTH_RADIUS_M / WINDOWS_TO_M,
	};
	xsdk_gpu_set_blend(&city->opaque);
	xsdk_gpu_set_depth_stencil(&city->depth_on);
	xsdk_gpu_set_shaders(&city->vertex, &city->pixel);
	xsdk_built_shader_set_literals(&city_vert);
	xsdk_built_shader_set_literals(&city_frag);
	xsdk_gpu_set_pixel_constants(CITY_FRAG_PUSH, pixel_constants, CITY_FRAG_PUSH_REGISTERS);

	const float units = 1.0f / ((float)CITY_UNITS_PER_METRE * (float)CITY_EARTH_RADIUS_M);
	float vertex_constants[CITY_VERT_PUSH_REGISTERS * 4];
	memcpy(vertex_constants, camera->ground_projection.m, sizeof camera->ground_projection.m);
	for (uint32_t i = 0; i < CITY_SLOTS; i++) {
		const CitySlot *const slot = &city->slots[i];
		if (slot->key == CITY_NONE || !slot->wanted || !slot->whole)
			continue;
		// The tile's middle from the camera, in doubles, as close to the ground a float of either has too few
		// digits for their difference; and the ground's axes there.
		const double sin_lat = sin(slot->lat);
		const double cos_lat = cos(slot->lat);
		const double sin_lon = sin(slot->lon);
		const double cos_lon = cos(slot->lon);
		const Vec3 centre = {
			(float)(cos_lat * sin_lon - camera->eye_exact[0]),
			(float)(sin_lat - camera->eye_exact[1]),
			(float)(cos_lat * cos_lon - camera->eye_exact[2]),
		};
		const Vec3 east = { (float)cos_lon, 0.0f, (float)-sin_lon };
		const Vec3 north = { (float)(-sin_lat * sin_lon), (float)cos_lat, (float)(-sin_lat * cos_lon) };
		const Vec3 up = { (float)(cos_lat * sin_lon), (float)sin_lat, (float)(cos_lat * cos_lon) };
		// A tile wholly behind the camera or off to a side of what it sees isn't drawn.
		const float reach = slot->width * 0.75f + slot->tallest;
		const float ahead = vec3_dot(centre, camera->forward);
		const float beside = fabsf(vec3_dot(centre, camera->right));
		const float above = fabsf(vec3_dot(centre, camera->up));
		if (ahead < -reach || beside > (ahead + reach) * camera->tan_half_fov_x + 2.0f * reach ||
			above > (ahead + reach) * camera->tan_half_fov_y + 2.0f * reach)
			continue;
		// The place looked at, east and north of the middle, in the mesh's units.
		const double per_radian = (double)CITY_UNITS_PER_METRE * CITY_EARTH_RADIUS_M;
		const float near_east = (float)((city->near_lon - slot->lon) * cos_lat * per_radian);
		const float near_north = (float)((city->near_lat - slot->lat) * per_radian);
		const float sink_from = SINK_FROM_M * (float)CITY_UNITS_PER_METRE;
		const float sink_over = ((float)NEAR_M - SINK_FROM_M) * (float)CITY_UNITS_PER_METRE;
		const float place[20] = {
			centre.x, centre.y, centre.z, units,
			east.x, east.y, east.z, slot->risen * slot->risen * (3.0f - 2.0f * slot->risen) * city->shown,
			north.x, north.y, north.z, 1.0f / (float)CITY_UNITS_PER_METRE,
			up.x, up.y, up.z, units * 0.5f,
			near_east, near_north, sink_from, 1.0f / sink_over,
		};
		memcpy(&vertex_constants[16], place, sizeof place);
		xsdk_gpu_set_vertex_constants(CITY_VERT_PUSH, vertex_constants, CITY_VERT_PUSH_REGISTERS);
		for (uint32_t p = 0; p < slot->part_count; p++) {
			const uint32_t address = xsdk_gpu_address(block_memory(city, slot->blocks[p]));
			xsdk_gpu_set_vertices(0, address, slot->vertex_counts[p] * VERTEX_BYTES);
			xsdk_gpu_draw_indexed(
				XSDK_PRIMITIVE_TRIANGLE_LIST, address + BLOCK_VERTICES_BYTES, slot->index_counts[p], false);
		}
		city->tiles_drawn++;
		city->triangles_drawn += slot->triangles;
	}
	xsdk_gpu_set_depth_stencil(&city->depth_off);
}
