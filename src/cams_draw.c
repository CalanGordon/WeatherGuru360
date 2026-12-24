#include "cams_draw.h"

#include <string.h>

#include "app_log.h"
#include "app_shaders.h"
#include "cams_loader.h"
#include "xsdk/kernel.h"

enum {
	VERTEX_BYTES = AIRCRAFT_VERTEX_FLOATS * 4,
	MARK_BYTES = 4 * VERTEX_BYTES,
	// xsdk draws at most 65,535 indices a call (xsdk:docs/PITFALLS.md), and an index is 16 bits.
	DRAWN_AT_ONCE = 8192,
	INDICES_BYTES = DRAWN_AT_ONCE * 6 * 2,
	VERTICES_BYTES = CAMS_MAX * MARK_BYTES,
	// Marks written a frame: a list of a thousand cameras is on the globe in two frames.
	WRITTEN_A_FRAME = 600,
};

// The corners plane.vert takes (src/aircraft_draw.c).
static const XsdkVertexElement layout[] = {
	{ .usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_FLOAT3, .offset_bytes = 0 },
	{ .usage = XSDK_USAGE_TEXCOORD, .format = XSDK_VERTEX_FLOAT3, .offset_bytes = 12 },
	{ .usage = XSDK_USAGE_TEXCOORD, .usage_index = 1, .format = XSDK_VERTEX_FLOAT4, .offset_bytes = 24 },
};

_Static_assert(PLANE_VERT_PUSH_REGISTERS * 4 == AIRCRAFT_VERTEX_CONSTANTS, "plane.vert takes a mat4 and four vec4");
_Static_assert(SPOT_FRAG_PUSH_REGISTERS * 4 == CAMS_PIXEL_CONSTANTS, "spot.frag takes three vec4");

void cams_draw_create(CamsDraw *draw)
{
	memset(draw, 0, sizeof *draw);
	NTSTATUS status = xsdk_shader_load(&draw->vertex, plane_vert.container, plane_vert.container_bytes);
	if (NT_SUCCESS(status))
		status = xsdk_shader_load(&draw->pixel, spot_frag.container, spot_frag.container_bytes);
	if (NT_SUCCESS(status))
		status = xsdk_shader_set_vertex_layout(&draw->vertex, layout, 3, (const uint32_t[]){ VERTEX_BYTES });
	if (!NT_SUCCESS(status)) {
		app_log("cams: the marks' shaders couldn't be made, so none are drawn: 0x%08X", (unsigned)status);
		return;
	}
	const uint32_t bytes = INDICES_BYTES + VERTICES_BYTES;
	draw->memory = xsdk_gpu_alloc(bytes);
	if (!draw->memory) {
		app_log("cams: no GPU memory for the marks' %u KB, so none are drawn", (unsigned)(bytes / 1024));
		return;
	}
	draw->indices_address = xsdk_gpu_address(draw->memory);
	draw->vertices_address = draw->indices_address + INDICES_BYTES;
	// Every run of marks has the same indices. Two to a word, the first in its upper half.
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

	draw->pictures_ready = true;
	for (uint32_t i = 0; i < 2 && draw->pictures_ready; i++) {
		status = xsdk_texture_create(&draw->pictures[i], XSDK_FORMAT_A8R8G8B8, CAMS_PICTURE_WIDTH,
			CAMS_PICTURE_HEIGHT, 1, true);
		if (!NT_SUCCESS(status)) {
			app_log("cams: no texture for a camera's picture, so none is shown: 0x%08X", (unsigned)status);
			if (i == 1)
				xsdk_texture_free(&draw->pictures[0]);
			draw->pictures_ready = false;
		}
	}
	app_log("cams: the cameras have %u KB on the GPU for %u marks, and %u KB for a picture twice over",
		(unsigned)(bytes / 1024), (unsigned)CAMS_MAX,
		draw->pictures_ready ? (unsigned)(2 * draw->pictures[0].size_bytes / 1024) : 0u);
}

void cams_draw_destroy(CamsDraw *draw)
{
	if (draw->pictures_ready) {
		xsdk_texture_free(&draw->pictures[0]);
		xsdk_texture_free(&draw->pictures[1]);
	}
	if (draw->memory)
		xsdk_gpu_free(draw->memory);
	xsdk_shader_free(&draw->pixel);
	xsdk_shader_free(&draw->vertex);
	memset(draw, 0, sizeof *draw);
}

// The loader's picture into the texture no queued frame reads, which is then the one shown.
static void take_picture(void *context, const uint32_t *argb, uint32_t stride, uint32_t width, uint32_t height)
{
	CamsDraw *const draw = context;
	if (width == 0 || height == 0 || width > CAMS_PICTURE_WIDTH || height > CAMS_PICTURE_HEIGHT) {
		draw->width = 0;
		draw->height = 0;
		return;
	}
	const uint32_t other = draw->shown ^ 1u;
	XsdkTexture *const texture = &draw->pictures[other];
	xsdk_texture_upload_rows(texture, 0, 0, height, argb, stride * 4);
	xsdk_gpu_invalidate(texture->address, texture->size_bytes);
	draw->shown = other;
	draw->width = width;
	draw->height = height;
	draw->pictures_written++;
}

void cams_draw_update(CamsDraw *draw, bool squashed)
{
	if (draw->pictures_ready)
		(void)cams_loader_take(&draw->serial, take_picture, draw);
	const Cams *const cams = cams_loader_table();
	if (!draw->ready || !cams)
		return;
	if (squashed != draw->squashed) {
		// Every mark has another place on the other sphere: they are written again from the first.
		draw->squashed = squashed;
		draw->written = 0;
		draw->stills = 0;
		draw->videos = 0;
	}
	const uint32_t held = cams_loader_count();
	const uint32_t count = held < CAMS_MAX ? held : CAMS_MAX;
	const uint32_t first = draw->written;
	const uint32_t end = count - first < WRITTEN_A_FRAME ? count : first + WRITTEN_A_FRAME;
	if (end <= first)
		return;
	volatile uint32_t *const memory = draw->memory + INDICES_BYTES / 4;
	const uint32_t stills_before = draw->stills;
	const uint32_t videos_before = draw->videos;
	for (uint32_t i = first; i < end; i++) {
		float vertices[4 * AIRCRAFT_VERTEX_FLOATS];
		cams_vertices(&cams->list[i], squashed, vertices);
		// A camera of stills takes the next place from the front, one with video the next from the back.
		const uint32_t slot = cams->list[i].video != 0 ? CAMS_MAX - 1 - draw->videos++ : draw->stills++;
		volatile uint32_t *const to = memory + slot * (MARK_BYTES / 4);
		for (uint32_t word = 0; word < MARK_BYTES / 4; word++) {
			uint32_t bits;
			memcpy(&bits, &vertices[word], sizeof bits);
			to[word] = bits;
		}
	}
	if (draw->stills > stills_before)
		xsdk_gpu_invalidate(draw->vertices_address + stills_before * MARK_BYTES,
			(draw->stills - stills_before) * MARK_BYTES);
	if (draw->videos > videos_before)
		xsdk_gpu_invalidate(draw->vertices_address + (CAMS_MAX - draw->videos) * MARK_BYTES,
			(draw->videos - videos_before) * MARK_BYTES);
	draw->written = end;
}

void cams_draw_marks(CamsDraw *draw, const Camera *camera, float width, float height, float shown)
{
	if (!draw->ready || draw->written == 0 || shown <= 0.0f)
		return;
	float vertex_constants[AIRCRAFT_VERTEX_CONSTANTS];
	float pixel_constants[CAMS_PIXEL_CONSTANTS];
	cams_vertex_constants(camera, width, height, vertex_constants);
	xsdk_gpu_set_depth_stencil(&draw->depth_off);
	xsdk_gpu_set_blend(&draw->blend);
	xsdk_gpu_set_shaders(&draw->vertex, &draw->pixel);
	xsdk_built_shader_set_literals(&plane_vert);
	xsdk_built_shader_set_literals(&spot_frag);
	xsdk_gpu_set_vertex_constants(PLANE_VERT_PUSH, vertex_constants, PLANE_VERT_PUSH_REGISTERS);
	// The stills' marks, then those with video over them, as they are the fewer and the ones looked for.
	for (uint32_t live = 0; live < 2; live++) {
		const uint32_t from = live ? CAMS_MAX - draw->videos : 0;
		const uint32_t marks = live ? draw->videos : draw->stills;
		if (marks == 0)
			continue;
		cams_pixel_constants(shown, live != 0, pixel_constants);
		xsdk_gpu_set_pixel_constants(SPOT_FRAG_PUSH, pixel_constants, SPOT_FRAG_PUSH_REGISTERS);
		for (uint32_t first = 0; first < marks; first += DRAWN_AT_ONCE) {
			const uint32_t count = marks - first < DRAWN_AT_ONCE ? marks - first : DRAWN_AT_ONCE;
			xsdk_gpu_set_vertices(0, draw->vertices_address + (from + first) * MARK_BYTES, count * MARK_BYTES);
			xsdk_gpu_draw_indexed(XSDK_PRIMITIVE_TRIANGLE_LIST, draw->indices_address, count * 6, false);
		}
	}
	draw->frames++;
}

const XsdkTexture *cams_draw_picture(const CamsDraw *draw, uint32_t *width, uint32_t *height)
{
	if (!draw->pictures_ready || draw->width == 0 || draw->height == 0)
		return NULL;
	*width = draw->width;
	*height = draw->height;
	return &draw->pictures[draw->shown];
}
