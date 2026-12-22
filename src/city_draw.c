#include "city_draw.h"

#include <math.h>
#include <string.h>
#include <time.h>

#include "app_log.h"
#include "app_shaders.h"

enum {
	VERTEX_BYTES = CITY_VERTEX_WORDS * 4,
	FACE_OFFSET_BYTES = 8,
	// A block holds a part of a mesh at its largest: its vertices, then its indices, 16 bits each, which start where
	// the part's own vertices end. xsdk's memory for the GPU comes in pages of 64 KiB, and a block is a whole
	// number of them.
	BLOCK_BYTES = CITY_PART_BYTES,
	PAGE_BYTES = 64 * 1024,
	// A block is written again only once this many frames have gone by without its tile's being drawn, so the
	// GPU has done with what it held.
	FRAMES_BEFORE_REUSE = 3,
};
_Static_assert(BLOCK_BYTES % PAGE_BYTES == 0, "a block of the buildings' memory is whole pages");
_Static_assert(CITY_PART_VERTICES <= 65536, "a part's indices are written as 16 bits each");
_Static_assert(CITY_PART_INDICES <= 65535 && VERTEX_BYTES % 4 == 0, "xsdk draws a part's indices at once");
_Static_assert(CITY_BLOCKS <= 256 && CITY_BLOCKS % CITY_BLOCKS_TOGETHER == 0, "a slot names a block in 8 bits");
_Static_assert(CITY_VERT_PUSH_REGISTERS * 4 == 16 + CITY_PLACE_CONSTANTS, "city.vert takes a mat4 and five vec4");
_Static_assert(CITY_FRAG_PUSH_REGISTERS * 4 == CITY_LIGHT_CONSTANTS, "city.frag takes three vec4");

// Buildings show from under this height of the camera above the place it looks at, in Earth radii, 6 km, and
// stand whole from under 5 km.
static const float SHOWN_UNDER = 6000.0f / (float)CITY_EARTH_RADIUS_M;
static const float WHOLE_UNDER = 5000.0f / (float)CITY_EARTH_RADIUS_M;
// A mesh's buildings take this long to rise.
static const float RISE_SECONDS = 0.9f;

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
	return city->memory[block / CITY_BLOCKS_TOGETHER] + (size_t)(block % CITY_BLOCKS_TOGETHER) * (BLOCK_BYTES / 4);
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
	for (uint32_t i = 0; i < CITY_BLOCKS / CITY_BLOCKS_TOGETHER; i++) {
		city->memory[i] = xsdk_gpu_alloc(CITY_BLOCKS_TOGETHER * BLOCK_BYTES);
		if (!city->memory[i])
			break;
		city->blocks += CITY_BLOCKS_TOGETHER;
	}
	if (city->blocks < CITY_BLOCKS)
		app_log("city: xsdk_gpu_alloc gave %u of the buildings' %u blocks of %u KB%s", (unsigned)city->blocks,
			(unsigned)CITY_BLOCKS, (unsigned)(BLOCK_BYTES / 1024), city->blocks ? "" : ", so there are none");
	if (city->blocks == 0)
		return;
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
	app_log("city: %u blocks of %u KB for the buildings' meshes, %u MB", (unsigned)city->blocks,
		(unsigned)(BLOCK_BYTES / 1024), (unsigned)(city->blocks * (BLOCK_BYTES / 1024) / 1024));
}

void city_draw_destroy(CityDraw *city)
{
	if (city->arriving)
		city_mesh_free(&city->arrived.mesh);
	city->arriving = false;
	for (uint32_t i = 0; i < CITY_BLOCKS / CITY_BLOCKS_TOGETHER; i++) {
		if (city->memory[i])
			xsdk_gpu_free(city->memory[i]);
		city->memory[i] = NULL;
	}
	city->blocks = 0;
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
	while (city->blocks_held == city->blocks)
		if (clear_oldest(city) < 0)
			return -1;
	for (int32_t i = 0; i < (int32_t)city->blocks; i++)
		if (!city->block_held[i])
			return i;
	return -1;
}

// Writes a part of a mesh into a block with volatile 32-bit stores (xsdk:docs/PITFALLS.md, "Plain stores to GPU
// memory"): its vertices as they are, then its indices after them, each counted from the part's first vertex, two
// to a word,
// the first in the word's high half, which is the order the console's memory has them in.
static void write_part(const CityDraw *city, uint32_t block, const CityMesh *mesh, const CityPart *part)
{
	volatile uint32_t *const vertices = block_memory(city, block);
	volatile uint32_t *const indices = vertices + (size_t)part->vertex_count * CITY_VERTEX_WORDS;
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
		// How far from the middle on the land its buildings reach, up or down.
		slot->tallest = fmaxf(fabsf(mesh->lowest_m - (float)CITY_SINK_M), fabsf(mesh->highest_m)) /
			(float)CITY_EARTH_RADIUS_M;
		slot->ground_m = mesh->ground_m;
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
		slot->parts[slot->part_count] = *part;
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
		city->trees_taken += mesh->trees;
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
		city->shown > 0.0f ? city_tiles_near(city->near_lat, city->near_lon, CITY_NEAR_M, nearby, CITY_NEAR_MAX) : 0;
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
	float pixel_constants[CITY_LIGHT_CONSTANTS];
	city_light(city->near_lat, city->near_lon, (const float[3]){ sun.x, sun.y, sun.z }, pixel_constants);
	xsdk_gpu_set_blend(&city->opaque);
	xsdk_gpu_set_depth_stencil(&city->depth_on);
	xsdk_gpu_set_shaders(&city->vertex, &city->pixel);
	xsdk_built_shader_set_literals(&city_vert);
	xsdk_built_shader_set_literals(&city_frag);
	xsdk_gpu_set_pixel_constants(CITY_FRAG_PUSH, pixel_constants, CITY_FRAG_PUSH_REGISTERS);

	const float forward[3] = { camera->forward.x, camera->forward.y, camera->forward.z };
	const float right[3] = { camera->right.x, camera->right.y, camera->right.z };
	const float up[3] = { camera->up.x, camera->up.y, camera->up.z };
	float vertex_constants[CITY_VERT_PUSH_REGISTERS * 4];
	memcpy(vertex_constants, camera->ground_projection.m, sizeof camera->ground_projection.m);
	for (uint32_t i = 0; i < CITY_SLOTS; i++) {
		const CitySlot *const slot = &city->slots[i];
		if (slot->key == CITY_NONE || !slot->wanted || !slot->whole)
			continue;
		float *const place = &vertex_constants[16];
		city_place(slot->lat, slot->lon, (double)slot->ground_m, camera->eye_exact, city->near_lat, city->near_lon,
			slot->risen * slot->risen * (3.0f - 2.0f * slot->risen) * city->shown, place);
		// A tile wholly behind the camera or off to a side of what it sees isn't drawn.
		const Vec3 centre = { place[0], place[1], place[2] };
		const float reach = slot->width * 0.75f + slot->tallest;
		const float ahead = vec3_dot(centre, camera->forward);
		const float beside = fabsf(vec3_dot(centre, camera->right));
		const float above = fabsf(vec3_dot(centre, camera->up));
		if (ahead < -reach || beside > (ahead + reach) * camera->tan_half_fov_x + 2.0f * reach ||
			above > (ahead + reach) * camera->tan_half_fov_y + 2.0f * reach)
			continue;
		// Nor is a part of it whose buildings all stand out of the view: from low down that is most of them.
		uint32_t parts_drawn = 0;
		for (uint32_t p = 0; p < slot->part_count; p++) {
			// Nor are a part's trees, if all of them are too far from the place looked at to stand.
			const CityPart *const part = &slot->parts[p];
			if (!city_part_shows(part, place, forward, right, up, camera->tan_half_fov_x, camera->tan_half_fov_y) ||
				(part->trees && !city_part_near(part, place)))
				continue;
			if (parts_drawn == 0)
				xsdk_gpu_set_vertex_constants(CITY_VERT_PUSH, vertex_constants, CITY_VERT_PUSH_REGISTERS);
			parts_drawn++;
			city->triangles_drawn += slot->index_counts[p] / 3;
			const uint32_t address = xsdk_gpu_address(block_memory(city, slot->blocks[p]));
			xsdk_gpu_set_vertices(0, address, slot->vertex_counts[p] * VERTEX_BYTES);
			xsdk_gpu_draw_indexed(
				XSDK_PRIMITIVE_TRIANGLE_LIST, address + slot->vertex_counts[p] * VERTEX_BYTES, slot->index_counts[p],
				false);
		}
		city->tiles_drawn += parts_drawn > 0;
	}
	xsdk_gpu_set_depth_stencil(&city->depth_off);
}
