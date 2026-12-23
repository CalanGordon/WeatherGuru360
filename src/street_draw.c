#include "street_draw.h"

#include <math.h>
#include <string.h>

#include "app_log.h"
#include "app_shaders.h"
#include "xsdk/kernel.h"
#include "xsdk/shader.h"

enum {
	MATRIX_REGISTERS = 4,
	VERTEX_BYTES = STREET_VERTEX_FLOATS * 4,
	HELD_VERTEX_BYTES = STREET_HELD_VERTICES * VERTEX_BYTES,
	HELD_BYTES = HELD_VERTEX_BYTES + STREET_HELD_INDICES * 2,
	BLOCK_BYTES = HELD_BYTES * STREET_HELD_TOGETHER,
	FLOOR_VERTEX_BYTES = STREET_FLOOR_VERTICES * VERTEX_BYTES,
	FLOOR_BYTES = FLOOR_VERTEX_BYTES + STREET_FLOOR_INDICES * 2,
};

// Distances between photographs are taken on a sphere of this radius, metres, whichever the app draws.
static const double SPHERE_M = 6378137.0;
// The photographs about the view's own are those taken within this of the camera, in Earth radii, that looked
// at least this far from the way any other drawn did; and the floor is laid again once the place it is
// about is this far from where it was laid, metres.
static const double ABOUT_REACH = 14.0 / 6378137.0;
static const double ABOUT_APART = 40.0 * 3.14159265358979323846 / 180.0;
static const double FLOOR_AGAIN_M = 150.0;
// Or once its height is this far from what it was laid at, metres.
static const float FLOOR_AGAIN_UP_M = 0.15f;

// The vertex shader's inputs, by location: 0 a position, 2 and 3 the texture coordinates.
static const XsdkVertexElement layout[] = {
	{ .usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_FLOAT3, .offset_bytes = 0 },
	{ .usage = XSDK_USAGE_TEXCOORD, .format = XSDK_VERTEX_FLOAT3, .offset_bytes = 12 },
	{ .usage = XSDK_USAGE_TEXCOORD, .usage_index = 1, .format = XSDK_VERTEX_FLOAT2, .offset_bytes = 24 },
};

_Static_assert(STREET_VERT_PUSH_REGISTERS * 4 == MATRIX_REGISTERS * 4 + STREET_VERTEX_CONSTANTS,
	"street.vert takes a mat4 and what street_vertex_constants gives");
_Static_assert(STREET_FRAG_PUSH_REGISTERS * 4 == STREET_PIXEL_CONSTANTS,
	"street.frag takes what street_pixel_constants gives");

void street_draw_create(StreetDraw *draw)
{
	memset(draw, 0, sizeof *draw);
	NTSTATUS status = xsdk_shader_load(&draw->vertex, street_vert.container, street_vert.container_bytes);
	if (NT_SUCCESS(status))
		status = xsdk_shader_load(&draw->pixel, street_frag.container, street_frag.container_bytes);
	if (NT_SUCCESS(status))
		status = xsdk_shader_set_vertex_layout(&draw->vertex, layout, 3, (const uint32_t[]){ VERTEX_BYTES });
	if (!NT_SUCCESS(status)) {
		app_log("street: its shaders couldn't be made, so there is no street: 0x%08X", (unsigned)status);
		return;
	}
	draw->floor_memory = xsdk_gpu_alloc(FLOOR_BYTES);
	bool all = draw->floor_memory != NULL;
	for (uint32_t i = 0; i < STREET_HELD_BLOCKS && all; i++) {
		draw->memory[i] = xsdk_gpu_alloc(BLOCK_BYTES);
		all = draw->memory[i] != NULL;
		if (all)
			draw->memory_address[i] = xsdk_gpu_address(draw->memory[i]);
	}
	if (!all) {
		app_log("street: no GPU memory for its meshes, %u blocks of %u KB, so there is no street",
			(unsigned)STREET_HELD_BLOCKS, (unsigned)(BLOCK_BYTES / 1024));
		street_draw_destroy(draw);
		return;
	}
	draw->floor_address = xsdk_gpu_address(draw->floor_memory);
	for (uint32_t i = 0; i < STREET_SHOWN_MAX; i++) {
		status = xsdk_texture_create(&draw->held[i].picture, XSDK_FORMAT_DXT1, STREET_PICTURE_ACROSS,
			STREET_PICTURE_SIDE, 1, true);
		if (!NT_SUCCESS(status)) {
			app_log("street: no texture for a photograph, so there is no street: 0x%08X", (unsigned)status);
			return;
		}
	}
	const XsdkSampler sampler = {
		.mag_filter = XSDK_FILTER_LINEAR,
		.min_filter = XSDK_FILTER_LINEAR,
		.mip_filter = XSDK_FILTER_POINT,
		.address_u = XSDK_ADDRESS_CLAMP,
		.address_v = XSDK_ADDRESS_CLAMP,
	};
	xsdk_texture_sampler_state(&draw->sampler, &sampler);
	const XsdkBlend opaque = {
		.color_source = XSDK_BLEND_ONE,
		.color_dest = XSDK_BLEND_ZERO,
		.color_op = XSDK_BLEND_OP_ADD,
		.alpha_source = XSDK_BLEND_ONE,
		.alpha_dest = XSDK_BLEND_ZERO,
		.alpha_op = XSDK_BLEND_OP_ADD,
		.write_mask = XSDK_WRITE_ALL,
	};
	xsdk_gpu_blend_state(&draw->opaque, &opaque);
	const XsdkDepthStencil depth_on = {
		.depth_test = true,
		.depth_write = true,
		.depth_compare = XSDK_COMPARE_LESS_EQUAL,
	};
	xsdk_gpu_depth_stencil_state(&draw->depth_on, &depth_on);
	// A colour multiplied by its cover already, over what is there.
	const XsdkBlend cover = {
		.color_source = XSDK_BLEND_ONE,
		.color_dest = XSDK_BLEND_ONE_MINUS_SRC_ALPHA,
		.color_op = XSDK_BLEND_OP_ADD,
		.alpha_source = XSDK_BLEND_ONE,
		.alpha_dest = XSDK_BLEND_ONE_MINUS_SRC_ALPHA,
		.alpha_op = XSDK_BLEND_OP_ADD,
		.write_mask = XSDK_WRITE_ALL,
	};
	xsdk_gpu_blend_state(&draw->cover, &cover);
	const XsdkDepthStencil depth_off = {
		.depth_test = false,
		.depth_write = false,
		.depth_compare = XSDK_COMPARE_ALWAYS,
	};
	xsdk_gpu_depth_stencil_state(&draw->depth_off, &depth_off);
	draw->ready = true;
	app_log("street: room for %u photographs, %u KB of meshes and %u KB of pictures on the GPU",
		(unsigned)STREET_SHOWN_MAX, (unsigned)(HELD_BYTES * STREET_SHOWN_MAX / 1024),
		(unsigned)(draw->held[0].picture.size_bytes / 1024 * STREET_SHOWN_MAX));
}

void street_draw_destroy(StreetDraw *draw)
{
	for (uint32_t i = 0; i < STREET_HELD_BLOCKS; i++) {
		if (draw->memory[i])
			xsdk_gpu_free(draw->memory[i]);
		draw->memory[i] = NULL;
	}
	if (draw->floor_memory)
		xsdk_gpu_free(draw->floor_memory);
	draw->floor_memory = NULL;
	draw->ready = false;
}

void street_draw_clear(StreetDraw *draw)
{
	for (uint32_t i = 0; i < STREET_SHOWN_MAX; i++)
		draw->held[i].used = false;
}

// Writes vertices and indices to the GPU's memory from a byte of it: floats as they are, and two indices to a
// word, the first in its upper half.
static void write_mesh(volatile uint32_t *memory, uint32_t at_bytes, const float *vertices, uint32_t vertex_count,
	uint32_t indices_at_bytes, const uint16_t *indices, uint32_t index_count)
{
	volatile uint32_t *at = memory + at_bytes / 4;
	for (uint32_t i = 0; i < vertex_count * STREET_VERTEX_FLOATS; i++) {
		uint32_t bits;
		memcpy(&bits, &vertices[i], sizeof bits);
		*at++ = bits;
	}
	at = memory + indices_at_bytes / 4;
	for (uint32_t i = 0; i < index_count; i += 2)
		*at++ = (uint32_t)indices[i] << 16 | (i + 1 < index_count ? (uint32_t)indices[i + 1] : 0u);
}

bool street_draw_place(StreetDraw *draw, const StreetLoaded *loaded, float eye_m, double radius_m,
	const StreetPhoto *keep, uint32_t keep_count, const double towards[3])
{
	if (!draw->ready)
		return false;
	const StreetMesh *const mesh = &loaded->mesh;
	if (mesh->vertex_count > STREET_HELD_VERTICES || mesh->index_count > STREET_HELD_INDICES) {
		if (draw->too_large++ < 5)
			app_log("street: a photograph's mesh of %u vertices and %u triangles is too large to hold",
				(unsigned)mesh->vertex_count, (unsigned)(mesh->index_count / 3));
		return false;
	}
	// A free place, or that of the photograph taken furthest from where they are wanted, of those not to keep.
	uint32_t slot = STREET_SHOWN_MAX;
	double furthest = -1.0;
	for (uint32_t i = 0; i < STREET_SHOWN_MAX; i++) {
		const StreetHeld *const held = &draw->held[i];
		if (held->used && strcmp(held->photo.id, loaded->photo.id) == 0)
			return false;
		bool kept = false;
		for (uint32_t k = 0; held->used && k < keep_count && !kept; k++)
			kept = strcmp(held->photo.id, keep[k].id) == 0;
		if (kept)
			continue;
		const double away = held->used ? street_away(&held->photo, towards, radius_m) : 1e30;
		if (away > furthest) {
			furthest = away;
			slot = i;
		}
	}
	if (slot == STREET_SHOWN_MAX)
		return false;
	StreetHeld *const held = &draw->held[slot];
	held->used = false;
	held->photo = loaded->photo;
	held->camera_m = mesh->camera_m;
	held->facing = street_facing(&loaded->photo);
	const double lat = loaded->photo.lat;
	const double lon = loaded->photo.lon;
	const double lift = 1.0 + (double)eye_m / radius_m;
	held->origin[0] = cos(lat) * sin(lon) * lift;
	held->origin[1] = sin(lat) * lift;
	held->origin[2] = cos(lat) * cos(lon) * lift;
	held->vertex_count = mesh->vertex_count;
	held->index_count = mesh->index_count;
	held->across = (float)loaded->width / (float)STREET_PICTURE_ACROSS;
	held->down = (float)loaded->height / (float)STREET_PICTURE_SIDE;
	const uint32_t block = slot / STREET_HELD_TOGETHER;
	const uint32_t at_bytes = slot % STREET_HELD_TOGETHER * HELD_BYTES;
	write_mesh(draw->memory[block], at_bytes, mesh->vertices, mesh->vertex_count, at_bytes + HELD_VERTEX_BYTES,
		mesh->indices, mesh->index_count);
	xsdk_gpu_invalidate(draw->memory_address[block] + at_bytes, HELD_BYTES);
	xsdk_texture_upload(&held->picture, 0, loaded->blocks, STREET_PICTURE_ACROSS / 4 * 8);
	xsdk_gpu_invalidate(held->picture.address, held->picture.size_bytes);
	held->used = true;
	draw->placed++;
	return true;
}

const StreetHeld *street_draw_find(const StreetDraw *draw, const char *id)
{
	for (uint32_t i = 0; i < STREET_SHOWN_MAX; i++)
		if (draw->held[i].used && strcmp(draw->held[i].photo.id, id) == 0)
			return &draw->held[i];
	return NULL;
}

void street_draw_level(StreetDraw *draw, float eye_m, double radius_m)
{
	const double lift = 1.0 + (double)eye_m / radius_m;
	for (uint32_t i = 0; i < STREET_SHOWN_MAX; i++) {
		StreetHeld *const held = &draw->held[i];
		const double lat = held->photo.lat;
		const double lon = held->photo.lon;
		held->origin[0] = cos(lat) * sin(lon) * lift;
		held->origin[1] = sin(lat) * lift;
		held->origin[2] = cos(lat) * cos(lon) * lift;
	}
}

void street_draw_floor(StreetDraw *draw, const double towards[3], float ground_m, double radius_m)
{
	if (!draw->ready)
		return;
	const double moved[3] = { towards[0] - draw->floor_towards[0], towards[1] - draw->floor_towards[1],
		towards[2] - draw->floor_towards[2] };
	const double moved_m = sqrt(moved[0] * moved[0] + moved[1] * moved[1] + moved[2] * moved[2]) * radius_m;
	if (draw->floor_made && moved_m < FLOOR_AGAIN_M && fabsf(ground_m - draw->floor_m) < FLOOR_AGAIN_UP_M)
		return;
	static float vertices[STREET_FLOOR_VERTICES * STREET_VERTEX_FLOATS];
	static uint16_t indices[STREET_FLOOR_INDICES];
	street_floor_make(towards, ground_m, radius_m, vertices, indices, draw->floor_origin);
	write_mesh(draw->floor_memory, 0, vertices, STREET_FLOOR_VERTICES, FLOOR_VERTEX_BYTES, indices,
		STREET_FLOOR_INDICES);
	xsdk_gpu_invalidate(draw->floor_address, FLOOR_BYTES);
	memcpy(draw->floor_towards, towards, sizeof draw->floor_towards);
	draw->floor_m = ground_m;
	draw->floor_made = true;
}

// Draws one held photograph on its mesh, into its own part of the depth.
static void draw_held(StreetDraw *draw, const Camera *camera, float daylight, uint32_t slot, float depth, float cover)
{
	const StreetHeld *const held = &draw->held[slot];
	float constants[STREET_VERTEX_CONSTANTS];
	street_vertex_constants(held->origin, camera->eye_exact, depth, constants);
	xsdk_gpu_set_vertex_constants(STREET_VERT_PUSH + MATRIX_REGISTERS, constants, STREET_VERTEX_CONSTANTS / 4);
	float lens[STREET_PIXEL_CONSTANTS];
	street_pixel_constants(&held->photo, daylight, held->across, held->down, cover, lens);
	xsdk_gpu_set_pixel_constants(STREET_FRAG_PUSH, lens, STREET_FRAG_PUSH_REGISTERS);
	xsdk_gpu_set_texture(STREET_FRAG_SAMPLER_0_0, &held->picture, &draw->sampler);
	const uint32_t address = draw->memory_address[slot / STREET_HELD_TOGETHER] +
		slot % STREET_HELD_TOGETHER * HELD_BYTES;
	xsdk_gpu_set_vertices(0, address, held->vertex_count * VERTEX_BYTES);
	xsdk_gpu_draw_indexed(XSDK_PRIMITIVE_TRIANGLE_LIST, address + HELD_VERTEX_BYTES, held->index_count, false);
	draw->drawn++;
	draw->triangles += held->index_count / 3;
}

// Whether a held photograph is of a spot: the photograph itself or a mate of it.
static bool of_spot(const StreetHeld *held, const StreetPhoto *spot)
{
	return spot && (strcmp(held->photo.id, spot->id) == 0 || street_mates(&held->photo, spot, SPHERE_M));
}

static double turn_between(double a, double b)
{
	return fabs(remainder(a - b, 2.0 * 3.14159265358979323846));
}

void street_draw(StreetDraw *draw, const Camera *camera, float daylight, const StreetPhoto *from,
	const StreetPhoto *to, float arrived)
{
	draw->drawn = 0;
	draw->triangles = 0;
	draw->about = 0;
	if (!draw->ready || !from)
		return;

	// The spots' own photographs, the ways they looked, and whether one of them shows every way.
	uint32_t spots[STREET_SHOWN_MAX];
	bool to_spot[STREET_SHOWN_MAX];
	bool chosen[STREET_SHOWN_MAX] = { false };
	double ways[STREET_SHOWN_MAX + STREET_ABOUT_MAX];
	uint32_t spot_count = 0;
	uint32_t way_count = 0;
	bool all_round = false;
	for (uint32_t i = 0; i < STREET_SHOWN_MAX; i++) {
		const StreetHeld *const held = &draw->held[i];
		if (!held->used)
			continue;
		const bool of_from = of_spot(held, from);
		const bool of_to = !of_from && arrived > 0.0f && of_spot(held, to);
		if (!of_from && !of_to)
			continue;
		// One of the spot ahead may be about this one too, and is then drawn as that as well, so that it is
		// there before the way to it starts.
		chosen[i] = of_from;
		spots[spot_count] = i;
		to_spot[spot_count] = of_to;
		spot_count++;
		if (of_from)
			ways[way_count++] = held->facing;
		all_round = all_round || (of_from && held->photo.spherical);
	}
	// What is about them, each in a part of the depth behind the one before. First the nearest photographs
	// that looked other ways, or the nearest panorama, which shows every way.
	uint32_t layers[STREET_ABOUT_MAX];
	uint32_t layer_count = 0;
	while (layer_count < STREET_ABOUT_MAX - STREET_BEHIND_MAX + 1 && !all_round) {
		uint32_t best = STREET_SHOWN_MAX;
		double nearest = ABOUT_REACH;
		for (uint32_t i = 0; i < STREET_SHOWN_MAX; i++) {
			const StreetHeld *const held = &draw->held[i];
			if (!held->used || chosen[i])
				continue;
			const double apart[3] = { held->origin[0] - camera->eye_exact[0], held->origin[1] - camera->eye_exact[1],
				held->origin[2] - camera->eye_exact[2] };
			const double away = sqrt(apart[0] * apart[0] + apart[1] * apart[1] + apart[2] * apart[2]);
			if (away >= nearest)
				continue;
			bool fresh = true;
			for (uint32_t k = 0; k < way_count && fresh && !held->photo.spherical; k++)
				fresh = turn_between(held->facing, ways[k]) >= ABOUT_APART;
			if (!fresh)
				continue;
			best = i;
			nearest = away;
		}
		if (best == STREET_SHOWN_MAX)
			break;
		chosen[best] = true;
		ways[way_count++] = draw->held[best].facing;
		layers[layer_count++] = best;
		all_round = draw->held[best].photo.spherical;
	}
	// Then those taken behind the spot, whose pictures have in them what is beside it (street_behind).
	double further = 0.0;
	for (uint32_t behind = 0; behind < STREET_BEHIND_MAX && layer_count < STREET_ABOUT_MAX && !all_round; behind++) {
		uint32_t best = STREET_SHOWN_MAX;
		double best_score = 0.0;
		double best_m = 0.0;
		for (uint32_t i = 0; i < STREET_SHOWN_MAX; i++) {
			const StreetHeld *const held = &draw->held[i];
			double metres = 0.0;
			double score = 0.0;
			if (!held->used || chosen[i] || !street_behind(&held->photo, from, SPHERE_M, &metres, &score) ||
				metres < further)
				continue;
			if (best == STREET_SHOWN_MAX || score < best_score) {
				best = i;
				best_score = score;
				best_m = metres;
			}
		}
		if (best == STREET_SHOWN_MAX)
			break;
		chosen[best] = true;
		layers[layer_count++] = best;
		further = best_m + STREET_BEHIND_APART_M;
	}
	draw->about = layer_count;
	draw->about_most = draw->about > draw->about_most ? draw->about : draw->about_most;

	// From the front to the back, so that the GPU passes over what is hidden: the spot's own, what is about
	// it, and the floor. The spot the camera is going to comes last, as it is laid over what is there.
	xsdk_gpu_set_shaders(&draw->vertex, &draw->pixel);
	xsdk_built_shader_set_literals(&street_vert);
	xsdk_built_shader_set_literals(&street_frag);
	xsdk_gpu_set_vertex_constants(STREET_VERT_PUSH, camera->ground_projection.m, MATRIX_REGISTERS);
	xsdk_gpu_set_depth_stencil(&draw->depth_on);
	xsdk_gpu_set_blend(&draw->opaque);
	for (uint32_t i = 0; i < spot_count; i++)
		if (!to_spot[i])
			draw_held(draw, camera, daylight, spots[i], STREET_DEPTH_UNDER, 1.0f);
	for (uint32_t i = 0; i < layer_count; i++)
		draw_held(draw, camera, daylight, layers[i], STREET_DEPTH_ABOUT + 0.01f * (float)i, 1.0f);
	if (draw->floor_made) {
		float constants[STREET_VERTEX_CONSTANTS];
		street_vertex_constants(draw->floor_origin, camera->eye_exact, STREET_DEPTH_FLOOR, constants);
		xsdk_gpu_set_vertex_constants(STREET_VERT_PUSH + MATRIX_REGISTERS, constants, STREET_VERTEX_CONSTANTS / 4);
		float plain[STREET_PIXEL_CONSTANTS];
		street_floor_constants(daylight, plain);
		xsdk_gpu_set_pixel_constants(STREET_FRAG_PUSH, plain, STREET_FRAG_PUSH_REGISTERS);
		// The shader reads a texture whatever it paints: any will do.
		xsdk_gpu_set_texture(STREET_FRAG_SAMPLER_0_0, &draw->held[0].picture, &draw->sampler);
		const uint32_t address = draw->floor_address;
		xsdk_gpu_set_vertices(0, address, FLOOR_VERTEX_BYTES);
		xsdk_gpu_draw_indexed(XSDK_PRIMITIVE_TRIANGLE_LIST, address + FLOOR_VERTEX_BYTES, STREET_FLOOR_INDICES, false);
	}
	xsdk_gpu_set_blend(&draw->cover);
	for (uint32_t i = 0; i < spot_count; i++)
		if (to_spot[i])
			draw_held(draw, camera, daylight, spots[i], STREET_DEPTH_OVER, arrived);
	xsdk_gpu_set_blend(&draw->opaque);
	xsdk_gpu_set_depth_stencil(&draw->depth_off);
	draw->frames_drawn++;
}
