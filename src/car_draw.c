#include "car_draw.h"

#include <string.h>

#include "app_log.h"
#include "app_shaders.h"
#include "assets.h"
#include "xsdk/kernel.h"
#include "xsdk/shader.h"

enum {
	// xsdk draws at most 65,535 indices a call: a part with more is drawn in several, each of whole triangles.
	DRAW_INDICES_MOST = 65535 / 3 * 3,
	MATRIX_REGISTERS = 4,
};

// The vertex shader's inputs, by location: 0 a position, 1 a colour, 2 and 3 the texture coordinates (src/car.h
// has the words).
static const XsdkVertexElement layout[] = {
	{ .usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_SHORT4N, .offset_bytes = 0 },
	{ .usage = XSDK_USAGE_TEXCOORD, .format = XSDK_VERTEX_BYTE4N, .offset_bytes = 8 },
	{ .usage = XSDK_USAGE_COLOR, .format = XSDK_VERTEX_UBYTE4N, .offset_bytes = 12 },
	{ .usage = XSDK_USAGE_TEXCOORD, .usage_index = 1, .format = XSDK_VERTEX_UBYTE4N, .offset_bytes = 16 },
};

_Static_assert(CAR_VERT_PUSH_REGISTERS * 4 == MATRIX_REGISTERS * 4 + CAR_VERTEX_CONSTANTS,
	"car.vert takes a mat4 and what car_group_constants gives");
_Static_assert(CAR_FRAG_PUSH_REGISTERS * 4 == CAR_PIXEL_CONSTANTS, "car.frag takes what car_pixel_constants gives");

void car_draw_create(CarDraw *draw)
{
	memset(draw, 0, sizeof *draw);
	if (!car_model_open(&draw->model, asset_car.bytes, asset_car.size_bytes)) {
		app_log("car: the model built in isn't one, so there is no car");
		return;
	}
	NTSTATUS status = xsdk_shader_load(&draw->vertex, car_vert.container, car_vert.container_bytes);
	if (NT_SUCCESS(status))
		status = xsdk_shader_load(&draw->pixel, car_frag.container, car_frag.container_bytes);
	if (NT_SUCCESS(status))
		status = xsdk_shader_set_vertex_layout(&draw->vertex, layout, 4, (const uint32_t[]){ CAR_VERTEX_BYTES });
	if (!NT_SUCCESS(status)) {
		app_log("car: its shaders couldn't be made, so there is no car: 0x%08X", (unsigned)status);
		return;
	}
	const CarModel *const model = &draw->model;
	const uint32_t vertex_words = (model->vertex_count + CAR_SHADOW_VERTICES) * CAR_VERTEX_WORDS;
	const uint32_t index_words = (model->index_count + CAR_SHADOW_INDICES + 1) / 2;
	draw->memory = xsdk_gpu_alloc((vertex_words + index_words) * 4);
	if (!draw->memory) {
		app_log("car: no GPU memory for its %u KB, so there is no car", (unsigned)((vertex_words + index_words) / 256));
		return;
	}
	volatile uint32_t *at = draw->memory;
	for (uint32_t vertex = 0; vertex < model->vertex_count; vertex++)
		for (uint32_t word = 0; word < CAR_VERTEX_WORDS; word++)
			*at++ = car_model_word(model, vertex, word);
	static uint32_t shadow[CAR_SHADOW_VERTICES][CAR_VERTEX_WORDS];
	static uint16_t shadow_indices[CAR_SHADOW_INDICES];
	car_shadow(model, shadow, shadow_indices);
	for (uint32_t vertex = 0; vertex < CAR_SHADOW_VERTICES; vertex++)
		for (uint32_t word = 0; word < CAR_VERTEX_WORDS; word++)
			*at++ = shadow[vertex][word];
	// Two indices to a word, the first in its upper half.
	for (uint32_t index = 0; index < model->index_count; index += 2)
		*at++ = car_model_index(model, index) << 16 | car_model_index(model, index + 1);
	for (uint32_t index = 0; index < CAR_SHADOW_INDICES; index += 2)
		*at++ = (uint32_t)shadow_indices[index] << 16 |
			(index + 1 < CAR_SHADOW_INDICES ? (uint32_t)shadow_indices[index + 1] : 0u);
	draw->vertices_address = xsdk_gpu_address(draw->memory);
	draw->indices_address = draw->vertices_address + vertex_words * 4;
	xsdk_gpu_invalidate(draw->vertices_address, (size_t)(vertex_words + index_words) * 4);

	const XsdkDepthStencil depth_on = {
		.depth_test = true,
		.depth_write = true,
		.depth_compare = XSDK_COMPARE_LESS_EQUAL,
	};
	xsdk_gpu_depth_stencil_state(&draw->depth_on, &depth_on);
	// The shadow and the glass are hidden by what is in front of them, and hide nothing themselves.
	const XsdkDepthStencil depth_read = {
		.depth_test = true,
		.depth_write = false,
		.depth_compare = XSDK_COMPARE_LESS_EQUAL,
	};
	xsdk_gpu_depth_stencil_state(&draw->depth_read, &depth_read);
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
	for (uint32_t part = 0; part < model->part_count; part++)
		draw->triangles += model->parts[part].index_count / 3;
	draw->ready = true;
	app_log("car: the model is %u triangles and %u vertices in %u parts, %u KB on the GPU", (unsigned)draw->triangles,
		(unsigned)model->vertex_count, (unsigned)model->part_count, (unsigned)((vertex_words + index_words) / 256));
}

void car_draw_destroy(CarDraw *draw)
{
	if (draw->memory)
		xsdk_gpu_free(draw->memory);
	memset(draw, 0, sizeof *draw);
}

// Draws the model's parts that are glass, or those that aren't, each with its group's place and axes.
static void draw_parts(const CarDraw *draw, const Car *car, const Camera *camera, bool glass)
{
	const CarModel *const model = &draw->model;
	uint32_t group_set = CAR_GROUPS;
	for (uint32_t i = 0; i < model->part_count; i++) {
		const CarPart *const part = &model->parts[i];
		if (part->glass != glass)
			continue;
		if (part->group != group_set) {
			float constants[CAR_VERTEX_CONSTANTS];
			car_group_constants(car, model, part->group, camera->eye_exact, constants);
			xsdk_gpu_set_vertex_constants(CAR_VERT_PUSH + MATRIX_REGISTERS, constants, CAR_VERTEX_CONSTANTS / 4);
			group_set = part->group;
		}
		xsdk_gpu_set_vertices(0, draw->vertices_address + part->first_vertex * CAR_VERTEX_BYTES,
			part->vertex_count * CAR_VERTEX_BYTES);
		for (uint32_t first = 0; first < part->index_count; first += DRAW_INDICES_MOST) {
			const uint32_t left = part->index_count - first;
			xsdk_gpu_draw_indexed(XSDK_PRIMITIVE_TRIANGLE_LIST, draw->indices_address + (part->first_index + first) * 2,
				left < DRAW_INDICES_MOST ? left : DRAW_INDICES_MOST, false);
		}
	}
}

void car_draw(CarDraw *draw, const Car *car, const Camera *camera, Vec3 sun)
{
	if (!draw->ready || !car->placed)
		return;
	const CarModel *const model = &draw->model;
	const float to_sun[3] = { sun.x, sun.y, sun.z };
	float pixel_constants[CAR_PIXEL_CONSTANTS];
	float constants[CAR_VERTEX_CONSTANTS];
	xsdk_gpu_set_shaders(&draw->vertex, &draw->pixel);
	xsdk_built_shader_set_literals(&car_vert);
	xsdk_built_shader_set_literals(&car_frag);
	xsdk_gpu_set_vertex_constants(CAR_VERT_PUSH, camera->ground_projection.m, MATRIX_REGISTERS);

	// The shadow, a sheet under the body that follows it.
	car_pixel_constants(car, to_sun, true, pixel_constants);
	xsdk_gpu_set_pixel_constants(CAR_FRAG_PUSH, pixel_constants, CAR_FRAG_PUSH_REGISTERS);
	car_group_constants(car, model, CAR_GROUP_BODY, camera->eye_exact, constants);
	xsdk_gpu_set_vertex_constants(CAR_VERT_PUSH + MATRIX_REGISTERS, constants, CAR_VERTEX_CONSTANTS / 4);
	xsdk_gpu_set_blend(&draw->cover);
	xsdk_gpu_set_depth_stencil(&draw->depth_read);
	xsdk_gpu_set_vertices(0, draw->vertices_address + model->vertex_count * CAR_VERTEX_BYTES,
		CAR_SHADOW_VERTICES * CAR_VERTEX_BYTES);
	xsdk_gpu_draw_indexed(XSDK_PRIMITIVE_TRIANGLE_LIST, draw->indices_address + model->index_count * 2,
		CAR_SHADOW_INDICES, false);

	car_pixel_constants(car, to_sun, false, pixel_constants);
	xsdk_gpu_set_pixel_constants(CAR_FRAG_PUSH, pixel_constants, CAR_FRAG_PUSH_REGISTERS);
	xsdk_gpu_set_blend(&draw->opaque);
	xsdk_gpu_set_depth_stencil(&draw->depth_on);
	draw_parts(draw, car, camera, false);
	xsdk_gpu_set_blend(&draw->cover);
	xsdk_gpu_set_depth_stencil(&draw->depth_read);
	draw_parts(draw, car, camera, true);
	xsdk_gpu_set_depth_stencil(&draw->depth_off);
	draw->frames_drawn++;
}
