#include "city_draw.h"

#include <math.h>
#include <string.h>
#include <time.h>

#include "app_log.h"
#include "app_shaders.h"
#include "city_loader.h"

enum {
	VERTEX_BYTES = CITY_VERTEX_WORDS * 4,
	FACE_OFFSET_BYTES = 8,
	// A wall is four vertices and six indices and a roof fewer than three indices a vertex, so a mesh has under
	// nine indices to five vertices; 16 bits each, as no mesh has more vertices than those count.
	SLOT_INDICES = CITY_VERTICES_MAX / 5 * 9,
	SLOT_VERTICES_BYTES = CITY_VERTICES_MAX * VERTEX_BYTES,
	SLOT_INDICES_BYTES = (SLOT_INDICES * 2 + 3) / 4 * 4,
	// xsdk's memory for the GPU comes in pages of 64 KiB, and a slot starts on one.
	PAGE_BYTES = 64 * 1024,
	SLOT_BYTES = (SLOT_VERTICES_BYTES + SLOT_INDICES_BYTES + PAGE_BYTES - 1) / PAGE_BYTES * PAGE_BYTES,
	// xsdk draws at most 65,535 indices at once: this many is whole triangles, and a whole number of words.
	DRAW_INDICES = 65532,
	// A slot is written again only once this many frames have gone by without its being drawn, so the GPU has
	// done with what it held.
	FRAMES_BEFORE_REUSE = 3,
};
_Static_assert(CITY_VERTICES_MAX <= 65535, "a mesh's indices are written as 16 bits each");
_Static_assert(DRAW_INDICES % 3 == 0 && DRAW_INDICES % 2 == 0, "a draw ends on a whole triangle and a whole word");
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

static volatile uint32_t *slot_memory(const CityDraw *city, uint32_t slot)
{
	return city->memory + (size_t)slot * (SLOT_BYTES / 4);
}

void city_draw_create(CityDraw *city)
{
	memset(city, 0, sizeof *city);
	for (uint32_t i = 0; i < CITY_SLOTS; i++)
		city->slots[i].key = CITY_NONE;
	for (uint32_t i = 0; i < CITY_EMPTY_MAX; i++)
		city->empty[i] = CITY_NONE;
	NTSTATUS status = xsdk_shader_load(&city->vertex, city_vert.container, city_vert.container_bytes);
	if (NT_SUCCESS(status))
		status = xsdk_shader_load(&city->pixel, city_frag.container, city_frag.container_bytes);
	if (NT_SUCCESS(status))
		status = xsdk_shader_set_vertex_layout(&city->vertex, layout, 2, (const uint32_t[]){ VERTEX_BYTES });
	if (!NT_SUCCESS(status)) {
		app_log("city: the buildings' shaders couldn't be made, so there are none: 0x%08X", (unsigned)status);
		return;
	}
	city->memory = xsdk_gpu_alloc(CITY_SLOTS * SLOT_BYTES);
	if (!city->memory) {
		app_log("city: xsdk_gpu_alloc failed for the buildings' %u MB, so there are none",
			(unsigned)(CITY_SLOTS * SLOT_BYTES / (1024 * 1024)));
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
	app_log("city: %u slots of %u KB for the buildings' meshes", (unsigned)CITY_SLOTS, (unsigned)(SLOT_BYTES / 1024));
}

void city_draw_destroy(CityDraw *city)
{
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

// A slot a mesh may be written to: one with nothing in it, else the one longest out of the view, if the GPU has
// done with it. -1 if there is none yet.
static int32_t slot_to_write(const CityDraw *city)
{
	int32_t best = -1;
	for (int32_t i = 0; i < CITY_SLOTS; i++) {
		const CitySlot *const slot = &city->slots[i];
		if (slot->wanted || slot->frames_unwanted < FRAMES_BEFORE_REUSE)
			continue;
		if (slot->key == CITY_NONE)
			return i;
		if (best < 0 || slot->frames_unwanted > city->slots[best].frames_unwanted)
			best = i;
	}
	return best;
}

// Writes a mesh into a slot's memory with volatile 32-bit stores (xsdk:docs/PITFALLS.md, "Plain stores to GPU
// memory"): its vertices as they are, then its indices two to a word, the first in the word's high half, which is
// the order the console's memory has them in.
static void write_mesh(const CityDraw *city, uint32_t slot, const CityMesh *mesh, uint32_t index_count)
{
	volatile uint32_t *const vertices = slot_memory(city, slot);
	volatile uint32_t *const indices = vertices + SLOT_VERTICES_BYTES / 4;
	const uint32_t vertex_words = mesh->vertex_count * CITY_VERTEX_WORDS;
	for (uint32_t i = 0; i < vertex_words; i++)
		vertices[i] = mesh->vertices[i];
	for (uint32_t i = 0; i < index_count; i += 2) {
		const uint32_t second = i + 1 < index_count ? mesh->indices[i + 1] : 0;
		indices[i / 2] = mesh->indices[i] << 16 | second;
	}
	xsdk_gpu_invalidate(xsdk_gpu_address(vertices), vertex_words * 4);
	xsdk_gpu_invalidate(xsdk_gpu_address(indices), (index_count + 1) / 2 * 4);
}

// Puts a mesh that has arrived in a slot, if a slot is free for one.
static void take_mesh(CityDraw *city)
{
	const int32_t free_slot = slot_to_write(city);
	CityLoaded loaded;
	if (free_slot < 0 || !city_loader_take(&loaded))
		return;
	if (loaded.mesh.vertex_count == 0) {
		city->empty[city->empty_next] = loaded.key;
		city->empty_next = (city->empty_next + 1) % CITY_EMPTY_MAX;
	} else if (slot_of(city, loaded.key) < 0) {
		const double start = seconds_now();
		// A mesh has no more indices than a slot holds by the count above; were one to, its last triangles
		// would be left out.
		const uint32_t index_count =
			loaded.mesh.index_count <= SLOT_INDICES ? loaded.mesh.index_count : SLOT_INDICES / 3 * 3;
		write_mesh(city, (uint32_t)free_slot, &loaded.mesh, index_count);
		CitySlot *const slot = &city->slots[free_slot];
		double width_m = 0.0;
		city_tile_middle(city_key_x(loaded.key), city_key_y(loaded.key), &slot->lat, &slot->lon, &width_m);
		slot->key = loaded.key;
		slot->vertex_count = loaded.mesh.vertex_count;
		slot->index_count = index_count;
		slot->width = (float)(width_m / CITY_EARTH_RADIUS_M);
		slot->tallest = loaded.mesh.tallest_m / (float)CITY_EARTH_RADIUS_M;
		slot->buildings = loaded.mesh.buildings;
		slot->risen = 0.0f;
		slot->wanted = false;
		slot->frames_unwanted = 0;
		const float ms = (float)((seconds_now() - start) * 1000.0);
		city->slowest_take_ms = ms > city->slowest_take_ms ? ms : city->slowest_take_ms;
		city->meshes_taken++;
		city->buildings_taken += loaded.mesh.buildings;
	}
	city_mesh_free(&loaded.mesh);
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
		slot->risen = fminf(slot->risen + seconds / RISE_SECONDS, 1.0f);
		city->buildings_shown += slot->buildings;
		city->standing = city->standing && slot->risen >= 1.0f;
	}
}

bool city_draw_any(const CityDraw *city)
{
	if (!city->ready || city->shown <= 0.0f)
		return false;
	for (uint32_t i = 0; i < CITY_SLOTS; i++)
		if (city->slots[i].key != CITY_NONE && city->slots[i].wanted)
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
		if (slot->key == CITY_NONE || !slot->wanted)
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
		const uint32_t vertices = xsdk_gpu_address(slot_memory(city, i));
		xsdk_gpu_set_vertices(0, vertices, slot->vertex_count * VERTEX_BYTES);
		for (uint32_t first = 0; first < slot->index_count; first += DRAW_INDICES) {
			const uint32_t count =
				slot->index_count - first < DRAW_INDICES ? slot->index_count - first : DRAW_INDICES;
			xsdk_gpu_draw_indexed(
				XSDK_PRIMITIVE_TRIANGLE_LIST, vertices + SLOT_VERTICES_BYTES + first * 2, count, false);
		}
		city->tiles_drawn++;
		city->triangles_drawn += slot->index_count / 3;
	}
	xsdk_gpu_set_depth_stencil(&city->depth_off);
}
