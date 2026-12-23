#include "minimap_draw.h"

#include <math.h>
#include <string.h>

#include "app_log.h"
#include "app_shaders.h"
#include "xsdk/kernel.h"

enum {
	VERTEX_BYTES = MINIMAP_VERTEX_FLOATS * 4,
	TONE_OFFSET_BYTES = 16,
	// The flat shapes: a square, two units a side, and the car's mark, an arrowhead, each a strip of four.
	SHAPE_VERTICES = 4,
	SHAPES = 2,
	SQUARE = 0,
	ARROW = 1,
	SHAPES_BYTES = SHAPES * SHAPE_VERTICES * VERTEX_BYTES,
	RIBBON_BYTES = 4 * VERTEX_BYTES,
	RIBBONS_BYTES = MINIMAP_SHOWN_MAX * RIBBON_BYTES,
	INDICES_BYTES = MINIMAP_SHOWN_MAX * 6 * 2,
};

static const XsdkVertexElement layout[] = {
	{ .usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_FLOAT4, .offset_bytes = 0 },
	{ .usage = XSDK_USAGE_TEXCOORD, .format = XSDK_VERTEX_FLOAT1, .offset_bytes = TONE_OFFSET_BYTES },
};

static const float shapes[SHAPES][SHAPE_VERTICES][MINIMAP_VERTEX_FLOATS] = {
	{ { -1.0f, -1.0f, 0.0f, 0.0f, 0.0f }, { 1.0f, -1.0f, 0.0f, 0.0f, 0.0f }, { -1.0f, 1.0f, 0.0f, 0.0f, 0.0f },
		{ 1.0f, 1.0f, 0.0f, 0.0f, 0.0f } },
	{ { -0.72f, -0.85f, 0.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f, 0.0f, 0.0f }, { 0.0f, -0.4f, 0.0f, 0.0f, 0.0f },
		{ 0.72f, -0.85f, 0.0f, 0.0f, 0.0f } },
};

// The map's colours, each multiplied by its cover: its edge, what shows where there is no ground, the shade
// over a photograph, a road's edge, a lane, a motorway, and the car's mark with its own edge.
static const float EDGE[4] = { 0.02f, 0.03f, 0.04f, 1.0f };
static const float BARE[4] = { 0.10f, 0.12f, 0.14f, 1.0f };
static const float SHADE[4] = { 0.0f, 0.0f, 0.0f, 0.38f };
static const float ROAD_EDGE[4] = { 0.05f, 0.06f, 0.08f, 1.0f };
static const float LANE[4] = { 0.74f, 0.77f, 0.80f, 1.0f };
static const float HIGHWAY[4] = { 1.0f, 0.80f, 0.28f, 1.0f };
static const float MARK[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
static const float MARK_EDGE[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
// The edge's width and the car's mark, pixels from its middle to its tip, with its edge; and how much wider
// than a road its dark edge is.
static const float EDGE_PX = 3.0f;
static const float MARK_PX = 9.0f;
static const float MARK_EDGE_PX = 12.5f;
static const float ROAD_EDGE_WIDER = 1.5f;

_Static_assert(MAP_VERT_PUSH_REGISTERS == 3, "map.vert takes three vec4s");
_Static_assert(MAP_FRAG_PUSH_REGISTERS == 2, "map.frag takes two vec4s");

static void write_floats(volatile uint32_t *memory, const float *floats, uint32_t count)
{
	for (uint32_t i = 0; i < count; i++) {
		uint32_t word;
		memcpy(&word, &floats[i], sizeof word);
		memory[i] = word;
	}
}

void minimap_draw_create(MinimapDraw *draw)
{
	memset(draw, 0, sizeof *draw);
	NTSTATUS status = xsdk_shader_load(&draw->vertex, map_vert.container, map_vert.container_bytes);
	if (NT_SUCCESS(status))
		status = xsdk_shader_load(&draw->pixel, map_frag.container, map_frag.container_bytes);
	if (NT_SUCCESS(status))
		status = xsdk_shader_set_vertex_layout(&draw->vertex, layout, 2, (const uint32_t[]){ VERTEX_BYTES });
	if (!NT_SUCCESS(status)) {
		app_log("map: its shaders couldn't be made, so there is no little map: 0x%08X", (unsigned)status);
		return;
	}
	const uint32_t bytes = SHAPES_BYTES + INDICES_BYTES + 2 * RIBBONS_BYTES;
	draw->memory = xsdk_gpu_alloc(bytes);
	if (!draw->memory) {
		app_log("map: no GPU memory for its %u KB, so there is no little map", (unsigned)(bytes / 1024));
		return;
	}
	draw->shapes_address = xsdk_gpu_address(draw->memory);
	draw->indices_address = draw->shapes_address + SHAPES_BYTES;
	draw->ribbons_address[0] = draw->indices_address + INDICES_BYTES;
	draw->ribbons_address[1] = draw->ribbons_address[0] + RIBBONS_BYTES;
	write_floats(draw->memory, &shapes[0][0][0], SHAPES_BYTES / 4);
	// Every window's ribbons have the same indices. Two to a word, the first in its upper half.
	static uint16_t indices[MINIMAP_SHOWN_MAX * 6];
	minimap_ribbon_indices(indices, MINIMAP_SHOWN_MAX);
	volatile uint32_t *const index_words = draw->memory + SHAPES_BYTES / 4;
	for (uint32_t i = 0; i < MINIMAP_SHOWN_MAX * 6; i += 2)
		index_words[i / 2] = (uint32_t)indices[i] << 16 | indices[i + 1];
	xsdk_gpu_invalidate(draw->shapes_address, SHAPES_BYTES + INDICES_BYTES);

	const XsdkDepthStencil depth_off = {
		.depth_test = false,
		.depth_write = false,
		.depth_compare = XSDK_COMPARE_ALWAYS,
	};
	xsdk_gpu_depth_stencil_state(&draw->depth_off, &depth_off);
	// Whatever the frame left in the square, its depth becomes the far plane's and its stencil 0.
	const XsdkDepthStencil depth_clear = {
		.depth_test = true,
		.depth_write = true,
		.depth_compare = XSDK_COMPARE_ALWAYS,
		.stencil_test = true,
		.stencil_compare = XSDK_COMPARE_ALWAYS,
		.stencil_fail = XSDK_STENCIL_REPLACE,
		.stencil_depth_fail = XSDK_STENCIL_REPLACE,
		.stencil_pass = XSDK_STENCIL_REPLACE,
		.stencil_reference = 0,
		.stencil_read_mask = 0xFF,
		.stencil_write_mask = 0xFF,
	};
	xsdk_gpu_depth_stencil_state(&draw->depth_clear, &depth_clear);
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
	draw->ready = true;
	app_log("map: the little map has %u KB on the GPU, for %u pieces of road twice over", (unsigned)(bytes / 1024),
		(unsigned)MINIMAP_SHOWN_MAX);
}

void minimap_draw_destroy(MinimapDraw *draw)
{
	if (draw->memory)
		xsdk_gpu_free(draw->memory);
	xsdk_shader_free(&draw->pixel);
	xsdk_shader_free(&draw->vertex);
	memset(draw, 0, sizeof *draw);
}

void minimap_draw_take(MinimapDraw *draw, const MinimapWindow *window)
{
	if (!draw->ready)
		return;
	static float vertices[MINIMAP_SHOWN_MAX * 4 * MINIMAP_VERTEX_FLOATS];
	const uint32_t pieces = minimap_ribbons(window, vertices);
	const uint32_t other = draw->shown ^ 1u;
	volatile uint32_t *const memory =
		draw->memory + (draw->ribbons_address[other] - draw->shapes_address) / 4;
	write_floats(memory, vertices, pieces * 4 * MINIMAP_VERTEX_FLOATS);
	if (pieces > 0)
		xsdk_gpu_invalidate(draw->ribbons_address[other], (size_t)pieces * RIBBON_BYTES);
	draw->shown = other;
	draw->pieces = pieces;
	draw->taken++;
}

// The constants a shape is drawn with: turned by an angle, its own middle so far from the map's, so many
// pixels to one of its units, so much of each vertex's step taken, at a depth.
static void place(const MinimapFrame *frame, float angle, float east, float north, float unit_px, float step,
	float depth)
{
	const float constants[MAP_VERT_PUSH_REGISTERS * 4] = {
		cosf(angle), sinf(angle), east, north,
		(frame->x + frame->side / 2.0f) / frame->width * 2.0f - 1.0f,
		1.0f - (frame->y + frame->side / 2.0f) / frame->height * 2.0f,
		unit_px * 2.0f / frame->width, unit_px * 2.0f / frame->height,
		step, depth, 0.0f, 0.0f,
	};
	xsdk_gpu_set_vertex_constants(MAP_VERT_PUSH, constants, MAP_VERT_PUSH_REGISTERS);
}

static void paint(const float lane[4], const float highway[4])
{
	const float constants[MAP_FRAG_PUSH_REGISTERS * 4] = {
		lane[0], lane[1], lane[2], lane[3], highway[0], highway[1], highway[2], highway[3],
	};
	xsdk_gpu_set_pixel_constants(MAP_FRAG_PUSH, constants, MAP_FRAG_PUSH_REGISTERS);
}

static void draw_shape(const MinimapDraw *draw, uint32_t shape)
{
	xsdk_gpu_set_vertices(0, draw->shapes_address + shape * SHAPE_VERTICES * VERTEX_BYTES,
		SHAPE_VERTICES * VERTEX_BYTES);
	xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_STRIP, SHAPE_VERTICES);
}

static void begin(const MinimapDraw *draw)
{
	xsdk_gpu_set_shaders(&draw->vertex, &draw->pixel);
	xsdk_built_shader_set_literals(&map_vert);
	xsdk_built_shader_set_literals(&map_frag);
}

void minimap_draw_under(MinimapDraw *draw, const MinimapFrame *frame)
{
	if (!draw->ready)
		return;
	begin(draw);
	xsdk_gpu_set_blend(&draw->opaque);
	xsdk_gpu_set_depth_stencil(&draw->depth_off);
	paint(EDGE, EDGE);
	place(frame, 0.0f, 0.0f, 0.0f, frame->side / 2.0f + EDGE_PX, 0.0f, 0.0f);
	draw_shape(draw, SQUARE);
	xsdk_gpu_set_depth_stencil(&draw->depth_clear);
	paint(BARE, BARE);
	place(frame, 0.0f, 0.0f, 0.0f, frame->side / 2.0f, 0.0f, 1.0f);
	draw_shape(draw, SQUARE);
	xsdk_gpu_set_depth_stencil(&draw->depth_off);
	xsdk_gpu_set_scissor((uint32_t)frame->x, (uint32_t)frame->y, (uint32_t)frame->side, (uint32_t)frame->side);
}

void minimap_draw_over(MinimapDraw *draw, const MinimapFrame *frame)
{
	if (!draw->ready)
		return;
	begin(draw);
	xsdk_gpu_set_depth_stencil(&draw->depth_off);
	if (frame->ground) {
		xsdk_gpu_set_blend(&draw->cover);
		paint(SHADE, SHADE);
		place(frame, 0.0f, 0.0f, 0.0f, frame->side / 2.0f, 0.0f, 0.0f);
		draw_shape(draw, SQUARE);
	}
	xsdk_gpu_set_blend(&draw->opaque);
	if (draw->pieces > 0) {
		const float metre_px = frame->side / 2.0f / frame->half_m;
		xsdk_gpu_set_vertices(0, draw->ribbons_address[draw->shown], draw->pieces * RIBBON_BYTES);
		paint(ROAD_EDGE, ROAD_EDGE);
		place(frame, frame->heading, -frame->east, -frame->north, metre_px, ROAD_EDGE_WIDER, 0.0f);
		xsdk_gpu_draw_indexed(XSDK_PRIMITIVE_TRIANGLE_LIST, draw->indices_address, draw->pieces * 6, false);
		paint(LANE, HIGHWAY);
		place(frame, frame->heading, -frame->east, -frame->north, metre_px, 1.0f, 0.0f);
		xsdk_gpu_draw_indexed(XSDK_PRIMITIVE_TRIANGLE_LIST, draw->indices_address, draw->pieces * 6, false);
	}
	// The car's mark points the way the car faces, on a map whose up is the camera's way.
	const float turned = frame->heading - frame->car_heading;
	paint(MARK_EDGE, MARK_EDGE);
	place(frame, turned, 0.0f, 0.0f, MARK_EDGE_PX, 0.0f, 0.0f);
	draw_shape(draw, ARROW);
	paint(MARK, MARK);
	place(frame, turned, 0.0f, 0.0f, MARK_PX, 0.0f, 0.0f);
	draw_shape(draw, ARROW);
	xsdk_gpu_set_scissor(0, 0, (uint32_t)frame->width, (uint32_t)frame->height);
	draw->frames++;
}
