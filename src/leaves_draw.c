#include "leaves_draw.h"

#include <math.h>
#include <string.h>

#include "app_log.h"
#include "app_shaders.h"
#include "xsdk/kernel.h"

enum {
	VERTEX_BYTES = LEAVES_VERTEX_FLOATS * 4,
	LEAF_OFFSET_BYTES = 12,
	VERTICES_BYTES = LEAVES_FALLEN * 4 * VERTEX_BYTES,
	INDICES_BYTES = LEAVES_FALLEN * 6 * 2,
};

// A leaf that lies is drawn this much nearer the camera than it is, metres (litter.vert).
static const float NEARER_M = 0.20f;

static const XsdkVertexElement layout[] = {
	{ .usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_FLOAT3, .offset_bytes = 0 },
	{ .usage = XSDK_USAGE_TEXCOORD, .format = XSDK_VERTEX_FLOAT3, .offset_bytes = LEAF_OFFSET_BYTES },
};

_Static_assert(LITTER_VERT_PUSH_REGISTERS == 8, "litter.vert takes a mat4 and four vec4");
_Static_assert(LITTER_FRAG_PUSH_REGISTERS == 2, "litter.frag takes two vec4");

void leaves_draw_create(LeavesDraw *draw)
{
	memset(draw, 0, sizeof *draw);
	NTSTATUS status = xsdk_shader_load(&draw->vertex, litter_vert.container, litter_vert.container_bytes);
	if (NT_SUCCESS(status))
		status = xsdk_shader_load(&draw->pixel, litter_frag.container, litter_frag.container_bytes);
	if (NT_SUCCESS(status))
		status = xsdk_shader_set_vertex_layout(&draw->vertex, layout, 2, (const uint32_t[]){ VERTEX_BYTES });
	if (!NT_SUCCESS(status)) {
		app_log("leaves: their shaders couldn't be made, so no leaves lie on the road: 0x%08X", (unsigned)status);
		return;
	}
	const uint32_t bytes = INDICES_BYTES + 2 * VERTICES_BYTES;
	draw->memory = xsdk_gpu_alloc(bytes);
	if (!draw->memory) {
		app_log("leaves: no GPU memory for their %u KB, so no leaves lie on the road", (unsigned)(bytes / 1024));
		return;
	}
	draw->indices_address = xsdk_gpu_address(draw->memory);
	draw->vertices_address[0] = draw->indices_address + INDICES_BYTES;
	draw->vertices_address[1] = draw->vertices_address[0] + VERTICES_BYTES;
	// Every frame's leaves have the same indices. Two to a word, the first in its upper half.
	static uint16_t indices[LEAVES_FALLEN * 6];
	leaves_indices(indices, LEAVES_FALLEN);
	for (uint32_t i = 0; i < LEAVES_FALLEN * 6; i += 2)
		draw->memory[i / 2] = (uint32_t)indices[i] << 16 | indices[i + 1];
	xsdk_gpu_invalidate(draw->indices_address, INDICES_BYTES);

	// The ground and the car hide a leaf behind them; a leaf hides nothing drawn after it.
	const XsdkDepthStencil depth_on = {
		.depth_test = true,
		.depth_write = false,
		.depth_compare = XSDK_COMPARE_LESS_EQUAL,
	};
	xsdk_gpu_depth_stencil_state(&draw->depth_on, &depth_on);
	const XsdkDepthStencil depth_off = {
		.depth_test = false,
		.depth_write = false,
		.depth_compare = XSDK_COMPARE_ALWAYS,
	};
	xsdk_gpu_depth_stencil_state(&draw->depth_off, &depth_off);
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
	draw->ready = true;
	app_log("leaves: the leaves on the road have %u KB on the GPU, for %u of them twice over",
		(unsigned)(bytes / 1024), (unsigned)LEAVES_FALLEN);
}

void leaves_draw_destroy(LeavesDraw *draw)
{
	if (draw->memory)
		xsdk_gpu_free(draw->memory);
	xsdk_shader_free(&draw->pixel);
	xsdk_shader_free(&draw->vertex);
	memset(draw, 0, sizeof *draw);
}

static float smooth(float from, float to, float value)
{
	const float share = fminf(fmaxf((value - from) / (to - from), 0.0f), 1.0f);
	return share * share * (3.0f - 2.0f * share);
}

void leaves_draw(LeavesDraw *draw, const Leaves *leaves, const Camera *camera, Vec3 sun)
{
	draw->drawn = 0;
	if (!draw->ready || !leaves || !leaves->placed)
		return;
	static float vertices[LEAVES_FALLEN * 4 * LEAVES_VERTEX_FLOATS];
	const uint32_t count = leaves_vertices(leaves, vertices);
	if (count == 0)
		return;
	draw->written ^= 1u;
	const uint32_t address = draw->vertices_address[draw->written];
	volatile uint32_t *const memory = draw->memory + (address - draw->indices_address) / 4;
	const uint32_t words = count * 4 * LEAVES_VERTEX_FLOATS;
	for (uint32_t i = 0; i < words; i++) {
		uint32_t word;
		memcpy(&word, &vertices[i], sizeof word);
		memory[i] = word;
	}
	xsdk_gpu_invalidate(address, words * 4);

	// The leaves' middle from the camera, in doubles, at the height their own are measured from; and a metre
	// east, north and up there.
	const double lift = 1.0 + (double)leaves->base / leaves->radius_m;
	float vertex_constants[16];
	for (uint32_t axis = 0; axis < 3; axis++) {
		vertex_constants[axis] = (float)(leaves->centre[axis] * lift - camera->eye_exact[axis]);
		vertex_constants[4 + axis] = (float)(leaves->east[axis] / leaves->radius_m);
		vertex_constants[8 + axis] = (float)(leaves->north[axis] / leaves->radius_m);
		vertex_constants[12 + axis] = (float)(leaves->centre[axis] / leaves->radius_m);
	}
	vertex_constants[3] = 0.0f;
	vertex_constants[7] = 0.0f;
	vertex_constants[11] = 0.0f;
	vertex_constants[15] = (float)((double)NEARER_M / leaves->radius_m);
	// The hour's light there, as the ground has it (earth.frag).
	const float height = (float)(leaves->centre[0] * (double)sun.x + leaves->centre[1] * (double)sun.y +
		leaves->centre[2] * (double)sun.z);
	const float daylight = smooth(-0.10f, 0.22f, height);
	const float dusk = smooth(-0.10f, 0.02f, height) * (1.0f - smooth(0.02f, 0.30f, height));
	const float lit = 0.02f + 1.02f * daylight;
	const float pixel_constants[8] = {
		lit, lit * (1.0f - 0.38f * dusk), lit * (1.0f - 0.62f * dusk), 0.0f,
		0.050f * (1.0f - daylight), 0.068f * (1.0f - daylight), 0.120f * (1.0f - daylight), 0.0f,
	};
	xsdk_gpu_set_blend(&draw->opaque);
	xsdk_gpu_set_depth_stencil(&draw->depth_on);
	xsdk_gpu_set_shaders(&draw->vertex, &draw->pixel);
	xsdk_built_shader_set_literals(&litter_vert);
	xsdk_built_shader_set_literals(&litter_frag);
	xsdk_gpu_set_vertex_constants(LITTER_VERT_PUSH, camera->ground_projection.m, 4);
	xsdk_gpu_set_vertex_constants(LITTER_VERT_PUSH + 4, vertex_constants, 4);
	xsdk_gpu_set_pixel_constants(LITTER_FRAG_PUSH, pixel_constants, LITTER_FRAG_PUSH_REGISTERS);
	xsdk_gpu_set_vertices(0, address, count * 4 * VERTEX_BYTES);
	xsdk_gpu_draw_indexed(XSDK_PRIMITIVE_TRIANGLE_LIST, draw->indices_address, count * 6, false);
	xsdk_gpu_set_depth_stencil(&draw->depth_off);
	draw->drawn = count;
	draw->most = count > draw->most ? count : draw->most;
	draw->frames++;
}
