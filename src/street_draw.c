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
	// Photographs taken at one spot are drawn as one, and the stencil has a bit for each such group.
	GROUPS_MAX = 8,
};

// Photographs taken this close together, metres, are one camera's, looking several ways.
static const double ONE_SPOT_M = 1.0;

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
	draw->memory = xsdk_gpu_alloc(HELD_BYTES * STREET_SHOWN_MAX);
	if (!draw->memory) {
		app_log("street: no GPU memory for its meshes, %u KB, so there is no street",
			(unsigned)(HELD_BYTES * STREET_SHOWN_MAX / 1024));
		return;
	}
	draw->memory_address = xsdk_gpu_address(draw->memory);
	for (uint32_t i = 0; i < STREET_SHOWN_MAX; i++) {
		status = xsdk_texture_create(&draw->held[i].picture, XSDK_FORMAT_DXT1, STREET_PICTURE_SIDE,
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
	if (draw->memory)
		xsdk_gpu_free(draw->memory);
	draw->memory = NULL;
	draw->ready = false;
}

void street_draw_clear(StreetDraw *draw)
{
	for (uint32_t i = 0; i < STREET_SHOWN_MAX; i++)
		draw->held[i].used = false;
}

// How far a held photograph's camera stood from a place, metres along the ground.
static double held_away(const StreetHeld *held, const double towards[3], double radius_m)
{
	return street_away(&held->photo, towards, radius_m);
}

bool street_draw_place(StreetDraw *draw, const StreetLoaded *loaded, float ground_m, double radius_m,
	const double towards[3])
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
	// A free place, or the one whose photograph was taken furthest from where they are wanted.
	uint32_t slot = STREET_SHOWN_MAX;
	double furthest = -1.0;
	for (uint32_t i = 0; i < STREET_SHOWN_MAX; i++) {
		StreetHeld *const held = &draw->held[i];
		if (held->used && strcmp(held->photo.id, loaded->photo.id) == 0)
			return false;
		const double away = held->used ? held_away(held, towards, radius_m) : 1e30;
		if (away > furthest) {
			furthest = away;
			slot = i;
		}
	}
	StreetHeld *const held = &draw->held[slot];
	held->used = false;
	held->photo = loaded->photo;
	// The signed addresses aren't kept past their use.
	memset(held->photo.picture_url, 0, sizeof held->photo.picture_url);
	memset(held->photo.mesh_url, 0, sizeof held->photo.mesh_url);
	held->ground_m = ground_m;
	held->camera_m = mesh->camera_m;
	const double lat = loaded->photo.lat;
	const double lon = loaded->photo.lon;
	const double lift = 1.0 + ((double)ground_m + (double)mesh->camera_m) / radius_m;
	held->origin[0] = cos(lat) * sin(lon) * lift;
	held->origin[1] = sin(lat) * lift;
	held->origin[2] = cos(lat) * cos(lon) * lift;
	held->vertex_count = mesh->vertex_count;
	held->index_count = mesh->index_count;
	held->across = (float)loaded->width / (float)STREET_PICTURE_SIDE;
	held->down = (float)loaded->height / (float)STREET_PICTURE_SIDE;

	volatile uint32_t *at = draw->memory + (size_t)slot * (HELD_BYTES / 4);
	for (uint32_t i = 0; i < mesh->vertex_count * STREET_VERTEX_FLOATS; i++) {
		uint32_t bits;
		memcpy(&bits, &mesh->vertices[i], sizeof bits);
		*at++ = bits;
	}
	// Two indices to a word, the first in its upper half.
	at = draw->memory + (size_t)slot * (HELD_BYTES / 4) + HELD_VERTEX_BYTES / 4;
	for (uint32_t i = 0; i < mesh->index_count; i += 2)
		*at++ = (uint32_t)mesh->indices[i] << 16 | (i + 1 < mesh->index_count ? (uint32_t)mesh->indices[i + 1] : 0u);
	xsdk_gpu_invalidate(draw->memory_address + slot * HELD_BYTES, HELD_BYTES);
	xsdk_texture_upload(&held->picture, 0, loaded->blocks, STREET_PICTURE_SIDE / 4 * 8);
	xsdk_gpu_invalidate(held->picture.address, held->picture.size_bytes);
	held->used = true;
	draw->placed++;
	return true;
}

const StreetHeld *street_draw_nearest(const StreetDraw *draw, const double towards[3], double radius_m,
	double *away_m)
{
	const StreetHeld *nearest = NULL;
	for (uint32_t i = 0; i < STREET_SHOWN_MAX; i++) {
		const StreetHeld *const held = &draw->held[i];
		if (!held->used)
			continue;
		const double away = held_away(held, towards, radius_m);
		if (!nearest || away < *away_m) {
			nearest = held;
			*away_m = away;
		}
	}
	return nearest;
}

uint32_t street_draw_ids(const StreetDraw *draw, char ids[STREET_SHOWN_MAX][STREET_ID_MAX])
{
	uint32_t count = 0;
	for (uint32_t i = 0; i < STREET_SHOWN_MAX; i++)
		if (draw->held[i].used)
			memcpy(ids[count++], draw->held[i].photo.id, STREET_ID_MAX);
	return count;
}

void street_draw(StreetDraw *draw, const Camera *camera, float daylight)
{
	draw->drawn = 0;
	draw->triangles = 0;
	if (!draw->ready)
		return;
	// The photographs, those taken nearest the camera first.
	uint32_t order[STREET_SHOWN_MAX];
	double away[STREET_SHOWN_MAX];
	uint32_t count = 0;
	for (uint32_t i = 0; i < STREET_SHOWN_MAX; i++) {
		const StreetHeld *const held = &draw->held[i];
		if (!held->used)
			continue;
		double squared = 0.0;
		for (int axis = 0; axis < 3; axis++)
			squared += (held->origin[axis] - camera->eye_exact[axis]) * (held->origin[axis] - camera->eye_exact[axis]);
		uint32_t place = count;
		for (; place > 0 && away[place - 1] > squared; place--) {
			order[place] = order[place - 1];
			away[place] = away[place - 1];
		}
		order[place] = i;
		away[place] = squared;
		count++;
	}
	if (count == 0)
		return;
	xsdk_gpu_set_shaders(&draw->vertex, &draw->pixel);
	xsdk_built_shader_set_literals(&street_vert);
	xsdk_built_shader_set_literals(&street_frag);
	xsdk_gpu_set_vertex_constants(STREET_VERT_PUSH, camera->ground_projection.m, MATRIX_REGISTERS);
	xsdk_gpu_set_blend(&draw->opaque);
	// A group draws where no nearer group has: the stencil has a bit for each, a draw passes where no other
	// group's bit is set, and sets its own. Within a group the depth decides, as between the triangles of a mesh.
	uint32_t group = 0;
	const StreetHeld *first_of_group = NULL;
	for (uint32_t i = 0; i < count; i++) {
		const StreetHeld *const held = &draw->held[order[i]];
		const double at[3] = { cos(held->photo.lat) * sin(held->photo.lon), sin(held->photo.lat),
			cos(held->photo.lat) * cos(held->photo.lon) };
		if (!first_of_group) {
			first_of_group = held;
		} else if (group + 1 < GROUPS_MAX && street_away(&first_of_group->photo, at, 6378137.0) > ONE_SPOT_M) {
			group++;
			first_of_group = held;
		}
		const uint8_t bit = (uint8_t)(1u << group);
		const XsdkDepthStencil setting = {
			.depth_test = true,
			.depth_write = true,
			.depth_compare = XSDK_COMPARE_LESS_EQUAL,
			.stencil_test = true,
			.stencil_compare = XSDK_COMPARE_EQUAL,
			.stencil_fail = XSDK_STENCIL_KEEP,
			.stencil_depth_fail = XSDK_STENCIL_KEEP,
			.stencil_pass = XSDK_STENCIL_REPLACE,
			.stencil_reference = bit,
			.stencil_read_mask = (uint8_t)~bit,
			.stencil_write_mask = bit,
		};
		XsdkDepthStencilState state;
		xsdk_gpu_depth_stencil_state(&state, &setting);
		xsdk_gpu_set_depth_stencil(&state);
		float constants[STREET_VERTEX_CONSTANTS];
		for (int axis = 0; axis < 3; axis++)
			constants[axis] = (float)(held->origin[axis] - camera->eye_exact[axis]);
		constants[3] = 0.0f;
		xsdk_gpu_set_vertex_constants(STREET_VERT_PUSH + MATRIX_REGISTERS, constants, STREET_VERTEX_CONSTANTS / 4);
		float lens[STREET_PIXEL_CONSTANTS];
		street_pixel_constants(&held->photo, daylight, held->across, held->down, lens);
		xsdk_gpu_set_pixel_constants(STREET_FRAG_PUSH, lens, STREET_FRAG_PUSH_REGISTERS);
		xsdk_gpu_set_texture(STREET_FRAG_SAMPLER_0_0, &held->picture, &draw->sampler);
		const uint32_t address = draw->memory_address + order[i] * HELD_BYTES;
		xsdk_gpu_set_vertices(0, address, held->vertex_count * VERTEX_BYTES);
		xsdk_gpu_draw_indexed(XSDK_PRIMITIVE_TRIANGLE_LIST, address + HELD_VERTEX_BYTES, held->index_count, false);
		draw->drawn++;
		draw->triangles += held->index_count / 3;
	}
	xsdk_gpu_set_depth_stencil(&draw->depth_off);
	draw->frames_drawn++;
}
