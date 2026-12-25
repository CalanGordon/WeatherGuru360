#include "aircraft_draw.h"

#include <stdlib.h>
#include <string.h>

#include "aircraft_loader.h"
#include "app_log.h"
#include "app_shaders.h"
#include "xsdk/kernel.h"

enum {
	VERTEX_BYTES = AIRCRAFT_VERTEX_FLOATS * 4,
	PICTURE_BYTES = 4 * VERTEX_BYTES,
	// xsdk draws at most 65,535 indices a call (xsdk:docs/PITFALLS.md), and an index is 16 bits.
	DRAWN_AT_ONCE = 8192,
	INDICES_BYTES = DRAWN_AT_ONCE * 6 * 2,
	VERTICES_BYTES = AIRCRAFT_MAX * PICTURE_BYTES,
	// A new list is written this many aircraft a frame: all of the world's in half a second.
	WRITTEN_A_FRAME = 400,
};

static const XsdkVertexElement layout[] = {
	{ .usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_FLOAT3, .offset_bytes = 0 },
	{ .usage = XSDK_USAGE_TEXCOORD, .format = XSDK_VERTEX_FLOAT3, .offset_bytes = 12 },
	{ .usage = XSDK_USAGE_TEXCOORD, .usage_index = 1, .format = XSDK_VERTEX_FLOAT4, .offset_bytes = 24 },
};

_Static_assert(PLANE_VERT_PUSH_REGISTERS * 4 == AIRCRAFT_VERTEX_CONSTANTS, "plane.vert takes a mat4 and four vec4");
_Static_assert(PLANE_FRAG_PUSH_REGISTERS * 4 == AIRCRAFT_PIXEL_CONSTANTS, "plane.frag takes two vec4");

void aircraft_draw_create(AircraftDraw *draw)
{
	memset(draw, 0, sizeof *draw);
	NTSTATUS status = xsdk_shader_load(&draw->vertex, plane_vert.container, plane_vert.container_bytes);
	if (NT_SUCCESS(status))
		status = xsdk_shader_load(&draw->pixel, plane_frag.container, plane_frag.container_bytes);
	if (NT_SUCCESS(status))
		status = xsdk_shader_set_vertex_layout(&draw->vertex, layout, 3, (const uint32_t[]){ VERTEX_BYTES });
	if (!NT_SUCCESS(status)) {
		app_log("aircraft: their shaders couldn't be made, so none are drawn: 0x%08X", (unsigned)status);
		return;
	}
	for (uint32_t i = 0; i < 2; i++) {
		draw->lists[i] = calloc(1, sizeof *draw->lists[i]);
		if (!draw->lists[i]) {
			app_log("aircraft: no memory for a list of them, so none are drawn");
			return;
		}
	}
	const uint32_t bytes = INDICES_BYTES + 2 * VERTICES_BYTES;
	draw->memory = xsdk_gpu_alloc(bytes);
	if (!draw->memory) {
		app_log("aircraft: no GPU memory for their %u KB, so none are drawn", (unsigned)(bytes / 1024));
		return;
	}
	draw->indices_address = xsdk_gpu_address(draw->memory);
	draw->vertices_address[0] = draw->indices_address + INDICES_BYTES;
	draw->vertices_address[1] = draw->vertices_address[0] + VERTICES_BYTES;
	// Every run of pictures has the same indices. Two to a word, the first in its upper half.
	static uint16_t indices[DRAWN_AT_ONCE * 6];
	aircraft_indices(indices, DRAWN_AT_ONCE);
	for (uint32_t i = 0; i < DRAWN_AT_ONCE * 6; i += 2)
		draw->memory[i / 2] = (uint32_t)indices[i] << 16 | indices[i + 1];
	xsdk_gpu_invalidate(draw->indices_address, INDICES_BYTES);

	const XsdkDepthStencil depth_off = {
		.depth_test = false,
		.depth_write = false,
		.depth_compare = XSDK_COMPARE_ALWAYS,
	};
	xsdk_gpu_depth_stencil_state(&draw->depth_off, &depth_off);
	// The shader's colours are already times how much of them shows.
	const XsdkBlend cover = {
		.color_source = XSDK_BLEND_ONE,
		.color_dest = XSDK_BLEND_ONE_MINUS_SRC_ALPHA,
		.color_op = XSDK_BLEND_OP_ADD,
		.alpha_source = XSDK_BLEND_ONE,
		.alpha_dest = XSDK_BLEND_ONE_MINUS_SRC_ALPHA,
		.alpha_op = XSDK_BLEND_OP_ADD,
		.write_mask = XSDK_WRITE_ALL,
	};
	xsdk_gpu_blend_state(&draw->blend, &cover);
	draw->ready = true;
	app_log("aircraft: the aircraft have %u KB on the GPU, for %u of them twice over", (unsigned)(bytes / 1024),
		(unsigned)AIRCRAFT_MAX);
}

void aircraft_draw_destroy(AircraftDraw *draw)
{
	if (draw->memory)
		xsdk_gpu_free(draw->memory);
	free(draw->lists[0]);
	free(draw->lists[1]);
	xsdk_shader_free(&draw->pixel);
	xsdk_shader_free(&draw->vertex);
	memset(draw, 0, sizeof *draw);
}

void aircraft_draw_update(AircraftDraw *draw)
{
	if (!draw->ready)
		return;
	const uint32_t other = draw->drawn ^ 1u;
	AircraftShown *const next = draw->lists[other];
	if (!draw->writing) {
		if (!aircraft_loader_take(next, &draw->number))
			return;
		draw->writing = true;
		draw->written = 0;
	}
	const uint32_t first = draw->written;
	const uint32_t end = next->count - first < WRITTEN_A_FRAME ? next->count : first + WRITTEN_A_FRAME;
	const uint32_t address = draw->vertices_address[other];
	volatile uint32_t *const memory = draw->memory + (address - draw->indices_address) / 4;
	for (uint32_t i = first; i < end; i++) {
		float vertices[4 * AIRCRAFT_VERTEX_FLOATS];
		aircraft_vertices(next->fix[i], vertices);
		volatile uint32_t *const to = memory + i * (PICTURE_BYTES / 4);
		for (uint32_t word = 0; word < PICTURE_BYTES / 4; word++) {
			uint32_t bits;
			memcpy(&bits, &vertices[word], sizeof bits);
			to[word] = bits;
		}
	}
	if (end > first)
		xsdk_gpu_invalidate(address + first * PICTURE_BYTES, (end - first) * PICTURE_BYTES);
	draw->written = end;
	if (end < next->count)
		return;
	// All of it is written: it is the list drawn from the next frame on.
	draw->writing = false;
	draw->drawn = other;
	draw->lists_drawn++;
	draw->most = next->count > draw->most ? next->count : draw->most;
}

const AircraftShown *aircraft_draw_shown(const AircraftDraw *draw)
{
	return draw->ready && draw->lists_drawn > 0 ? draw->lists[draw->drawn] : NULL;
}

void aircraft_draw(AircraftDraw *draw, const Camera *camera, double now, float width, float height, float shown,
	float models_within)
{
	const AircraftShown *const list = aircraft_draw_shown(draw);
	if (!list || list->count == 0 || shown <= 0.0f)
		return;
	float vertex_constants[AIRCRAFT_VERTEX_CONSTANTS];
	float pixel_constants[AIRCRAFT_PIXEL_CONSTANTS];
	aircraft_vertex_constants(camera, (float)(now - list->base), width, height, models_within, vertex_constants);
	aircraft_pixel_constants(shown, pixel_constants);
	xsdk_gpu_set_depth_stencil(&draw->depth_off);
	xsdk_gpu_set_blend(&draw->blend);
	xsdk_gpu_set_shaders(&draw->vertex, &draw->pixel);
	xsdk_built_shader_set_literals(&plane_vert);
	xsdk_built_shader_set_literals(&plane_frag);
	xsdk_gpu_set_vertex_constants(PLANE_VERT_PUSH, vertex_constants, PLANE_VERT_PUSH_REGISTERS);
	xsdk_gpu_set_pixel_constants(PLANE_FRAG_PUSH, pixel_constants, PLANE_FRAG_PUSH_REGISTERS);
	const uint32_t address = draw->vertices_address[draw->drawn];
	for (uint32_t first = 0; first < list->count; first += DRAWN_AT_ONCE) {
		const uint32_t count = list->count - first < DRAWN_AT_ONCE ? list->count - first : DRAWN_AT_ONCE;
		xsdk_gpu_set_vertices(0, address + first * PICTURE_BYTES, count * PICTURE_BYTES);
		xsdk_gpu_draw_indexed(XSDK_PRIMITIVE_TRIANGLE_LIST, draw->indices_address, count * 6, false);
	}
	draw->frames++;
}
