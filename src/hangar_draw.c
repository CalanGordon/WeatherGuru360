#include "hangar_draw.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "app_log.h"
#include "app_shaders.h"
#include "assets.h"
#include "fleet.h"
#include "xsdk/kernel.h"
#include "xsdk/shader.h"

enum {
	MATRIX_REGISTERS = 4,
	SHEET_VERTICES = 4,
	SHEET_INDICES = 6,
};

// The words fleet.vert reads (src/traffic_draw.c): the place, then across and down the picture, then the
// normal.
static const XsdkVertexElement layout[] = {
	{ .usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_SHORT4N, .offset_bytes = 0 },
	{ .usage = XSDK_USAGE_TEXCOORD, .format = XSDK_VERTEX_BYTE4N, .offset_bytes = 16 },
	{ .usage = XSDK_USAGE_TEXCOORD, .usage_index = 1, .format = XSDK_VERTEX_SHORT4N, .offset_bytes = 8 },
};

_Static_assert((int)HANGAR_VERTEX_BYTES == (int)FLEET_VERTEX_BYTES, "an aircraft's vertex is the traffic's");
_Static_assert((int)HANGAR_VERTEX_CONSTANTS == (int)FLEET_VERTEX_CONSTANTS,
	"an aircraft is drawn with what fleet.vert takes");
_Static_assert(FLEET_VERT_PUSH_REGISTERS * 4 == MATRIX_REGISTERS * 4 + HANGAR_VERTEX_CONSTANTS,
	"fleet.vert takes a matrix and what hangar_constants gives");
_Static_assert(FLEET_FRAG_PUSH_REGISTERS * 4 == FLEET_PIXEL_CONSTANTS, "fleet.frag takes what the traffic gives it");

// A picture of the hangar's as a texture, its levels one after another.
static bool make_picture(HangarDraw *draw, uint32_t index)
{
	const HangarPicture *const picture = &draw->hangar.pictures[index];
	uint16_t *const words = malloc((size_t)picture->word_count * sizeof words[0]);
	if (!words) {
		app_log("hangar: no memory for a picture's %u KB", (unsigned)(picture->word_count / 512));
		return false;
	}
	for (uint32_t i = 0; i < picture->word_count; i++)
		words[i] = (uint16_t)hangar_picture_word(&draw->hangar, picture->first_word + i);
	XsdkTexture *const texture = &draw->pictures[index];
	const NTSTATUS status =
		xsdk_texture_create(texture, XSDK_FORMAT_DXT1, picture->width, picture->height, picture->levels, true);
	if (!NT_SUCCESS(status)) {
		app_log("hangar: xsdk_texture_create failed for a picture of %ux%u: 0x%08X", (unsigned)picture->width,
			(unsigned)picture->height, (unsigned)status);
		free(words);
		return false;
	}
	// A row of blocks is 8 bytes for every 4 texels across, and a level's blocks follow the one before's.
	const uint16_t *blocks = words;
	for (uint32_t level = 0; level < picture->levels; level++) {
		const uint32_t across = picture->width >> level;
		xsdk_texture_upload(texture, level, blocks, across / 4 * 8);
		blocks += (size_t)across * (picture->height >> level) / 4;
	}
	xsdk_gpu_invalidate(texture->address, texture->size_bytes);
	free(words);
	return true;
}

static void free_pictures(HangarDraw *draw)
{
	for (uint32_t i = 0; i < draw->picture_count; i++)
		xsdk_texture_free(&draw->pictures[i]);
	draw->picture_count = 0;
}

void hangar_draw_create(HangarDraw *draw)
{
	memset(draw, 0, sizeof *draw);
	if (!hangar_open(&draw->hangar, asset_hangar.bytes, asset_hangar.size_bytes)) {
		app_log("hangar: the models built in aren't any, so every aircraft stays a picture");
		return;
	}
	const Hangar *const hangar = &draw->hangar;
	NTSTATUS status = xsdk_shader_load(&draw->vertex, fleet_vert.container, fleet_vert.container_bytes);
	if (NT_SUCCESS(status))
		status = xsdk_shader_load(&draw->pixel, fleet_frag.container, fleet_frag.container_bytes);
	if (NT_SUCCESS(status))
		status = xsdk_shader_set_vertex_layout(&draw->vertex, layout, 3, (const uint32_t[]){ HANGAR_VERTEX_BYTES });
	if (!NT_SUCCESS(status)) {
		app_log("hangar: its shaders couldn't be made, so every aircraft stays a picture: 0x%08X", (unsigned)status);
		return;
	}
	uint32_t picture_bytes = 0;
	for (uint32_t i = 0; i < hangar->picture_count; i++) {
		if (!make_picture(draw, i)) {
			free_pictures(draw);
			return;
		}
		draw->picture_count = i + 1;
		picture_bytes += draw->pictures[i].size_bytes;
	}
	const uint32_t vertex_words = (hangar->vertex_count + SHEET_VERTICES) * HANGAR_VERTEX_WORDS;
	const uint32_t index_words = (hangar->index_count + 1) / 2 + SHEET_INDICES / 2;
	draw->memory = xsdk_gpu_alloc((vertex_words + index_words) * 4);
	if (!draw->memory) {
		app_log("hangar: no GPU memory for the models' %u KB, so every aircraft stays a picture",
			(unsigned)((vertex_words + index_words) / 256));
		free_pictures(draw);
		return;
	}
	volatile uint32_t *at = draw->memory;
	for (uint32_t vertex = 0; vertex < hangar->vertex_count; vertex++)
		for (uint32_t word = 0; word < HANGAR_VERTEX_WORDS; word++)
			*at++ = hangar_word(hangar, vertex, word);
	// The sheet: its corners at 1 and -1 across and up, as a vertex's first word has them, and nothing more.
	static const int32_t corners[SHEET_VERTICES][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
	for (uint32_t corner = 0; corner < SHEET_VERTICES; corner++) {
		const uint32_t across = (uint32_t)(uint16_t)(int16_t)(corners[corner][0] * 32767);
		const uint32_t up = (uint32_t)(uint16_t)(int16_t)(corners[corner][1] * 32767);
		*at++ = across | up << 16;
		for (uint32_t word = 1; word + 1 < HANGAR_VERTEX_WORDS; word++)
			*at++ = 0;
		// A normal that is one, straight up, as fleet.frag makes a length of it.
		*at++ = 127u << 8;
	}
	// Two indices to a word, the first in its upper half.
	for (uint32_t index = 0; index < hangar->index_count; index += 2)
		*at++ = hangar_index(hangar, index) << 16 | (index + 1 < hangar->index_count ? hangar_index(hangar, index + 1) : 0u);
	static const uint32_t sheet[SHEET_INDICES] = { 0, 1, 2, 0, 2, 3 };
	for (uint32_t index = 0; index < SHEET_INDICES; index += 2)
		*at++ = sheet[index] << 16 | sheet[index + 1];
	draw->vertices_address = xsdk_gpu_address(draw->memory);
	draw->indices_address = draw->vertices_address + vertex_words * 4;
	xsdk_gpu_invalidate(draw->vertices_address, (size_t)(vertex_words + index_words) * 4);

	const XsdkSampler sampler = {
		.mag_filter = XSDK_FILTER_LINEAR,
		.min_filter = XSDK_FILTER_LINEAR,
		.mip_filter = XSDK_FILTER_LINEAR,
		.address_u = XSDK_ADDRESS_CLAMP,
		.address_v = XSDK_ADDRESS_CLAMP,
	};
	xsdk_texture_sampler_state(&draw->sampler, &sampler);
	const XsdkDepthStencil depth_on = {
		.depth_test = true,
		.depth_write = true,
		.depth_compare = XSDK_COMPARE_LESS_EQUAL,
	};
	xsdk_gpu_depth_stencil_state(&draw->depth_on, &depth_on);
	const XsdkDepthStencil depth_set = {
		.depth_test = true,
		.depth_write = true,
		.depth_compare = XSDK_COMPARE_ALWAYS,
	};
	xsdk_gpu_depth_stencil_state(&draw->depth_set, &depth_set);
	const XsdkDepthStencil depth_off = {
		.depth_test = false,
		.depth_write = false,
		.depth_compare = XSDK_COMPARE_ALWAYS,
	};
	xsdk_gpu_depth_stencil_state(&draw->depth_off, &depth_off);
	// A colour multiplied by how much of it shows already, over what is there.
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
	// None of what is drawn and all of what is there: the sheet leaves the frame's colours as they are.
	const XsdkBlend nothing = {
		.color_source = XSDK_BLEND_ZERO,
		.color_dest = XSDK_BLEND_ONE,
		.color_op = XSDK_BLEND_OP_ADD,
		.alpha_source = XSDK_BLEND_ZERO,
		.alpha_dest = XSDK_BLEND_ONE,
		.alpha_op = XSDK_BLEND_OP_ADD,
		.write_mask = XSDK_WRITE_ALL,
	};
	xsdk_gpu_blend_state(&draw->nothing, &nothing);
	draw->ready = true;
	app_log("hangar: %u models of %u triangles, %u vertices, %u KB on the GPU, and %u pictures, %u KB",
		(unsigned)HANGAR_MODELS, (unsigned)(hangar->index_count / 3), (unsigned)hangar->vertex_count,
		(unsigned)((vertex_words + index_words) / 256), (unsigned)hangar->picture_count,
		(unsigned)(picture_bytes / 1024));
}

void hangar_draw_destroy(HangarDraw *draw)
{
	free_pictures(draw);
	if (draw->memory)
		xsdk_gpu_free(draw->memory);
	memset(draw, 0, sizeof *draw);
}

float hangar_draw_choose(HangarDraw *draw, const AircraftShown *list, const Camera *camera, double now,
	float height, float shown)
{
	draw->chosen_count = 0;
	draw->within = 0.0f;
	if (!draw->ready || !list || list->count == 0 || shown <= 0.0f)
		return 0.0f;
	draw->seconds = (float)(now - list->base);
	draw->chosen_count =
		hangar_choose(&draw->hangar, list, camera, draw->seconds, height, draw->chosen, &draw->within);
	return draw->within;
}

void hangar_draw(HangarDraw *draw, const AircraftShown *list, const Camera *camera, Vec3 sun, float width,
	float height, float shown)
{
	draw->drawn = 0;
	draw->triangles_drawn = 0;
	if (!draw->ready || !list || draw->chosen_count == 0 || shown <= 0.0f || height <= 0.0f)
		return;
	const Hangar *const hangar = &draw->hangar;
	const float to_sun[3] = { sun.x, sun.y, sun.z };
	const float aspect = width / height;
	const uint32_t sheet_address = draw->vertices_address + hangar->vertex_count * HANGAR_VERTEX_BYTES;
	const uint32_t sheet_indices_address = draw->indices_address + (hangar->index_count + 1) / 2 * 4;
	float matrix[HANGAR_MATRIX_FLOATS];
	float constants[HANGAR_VERTEX_CONSTANTS];
	float pixel_constants[FLEET_PIXEL_CONSTANTS];
	xsdk_gpu_set_shaders(&draw->vertex, &draw->pixel);
	xsdk_built_shader_set_literals(&fleet_vert);
	xsdk_built_shader_set_literals(&fleet_frag);
	// The furthest first, each over those before it.
	for (uint32_t k = 0; k < draw->chosen_count; k++) {
		const HangarChosen *const one = &draw->chosen[k];
		if (one->index >= list->count || (uint32_t)one->model >= HANGAR_MODELS)
			continue;
		const HangarModel *const model = &hangar->models[one->model];
		float nearest = 0.0f;
		float furthest = 1.0f;
		hangar_slice(k, draw->chosen_count, &nearest, &furthest);
		hangar_constants(model, &one->stand, camera, aspect, nearest, furthest, matrix, constants);
		xsdk_gpu_set_vertex_constants(FLEET_VERT_PUSH, matrix, MATRIX_REGISTERS);
		// The hour's light where it is.
		float place[3];
		aircraft_place(list->fix[one->index], draw->seconds, place);
		hangar_pixel_constants(place, to_sun, shown, pixel_constants);
		xsdk_gpu_set_pixel_constants(FLEET_FRAG_PUSH, pixel_constants, FLEET_FRAG_PUSH_REGISTERS);
		xsdk_gpu_set_texture(FLEET_FRAG_SAMPLER_0_0, &draw->pictures[model->picture], &draw->sampler);
		xsdk_gpu_set_texture(FLEET_FRAG_SAMPLER_0_1, &draw->pictures[model->marks], &draw->sampler);

		// The sheet behind it: no colour, and the depth of the far end of its slice.
		float sheet[HANGAR_VERTEX_CONSTANTS];
		hangar_cover(model, &one->stand, camera, sheet);
		xsdk_gpu_set_vertex_constants(FLEET_VERT_PUSH + MATRIX_REGISTERS, sheet, HANGAR_VERTEX_CONSTANTS / 4);
		xsdk_gpu_set_depth_stencil(&draw->depth_set);
		xsdk_gpu_set_blend(&draw->nothing);
		xsdk_gpu_set_vertices(0, sheet_address, SHEET_VERTICES * HANGAR_VERTEX_BYTES);
		xsdk_gpu_draw_indexed(XSDK_PRIMITIVE_TRIANGLE_LIST, sheet_indices_address, SHEET_INDICES, false);

		xsdk_gpu_set_vertex_constants(FLEET_VERT_PUSH + MATRIX_REGISTERS, constants, HANGAR_VERTEX_CONSTANTS / 4);
		xsdk_gpu_set_depth_stencil(&draw->depth_on);
		xsdk_gpu_set_blend(&draw->cover);
		xsdk_gpu_set_vertices(0, draw->vertices_address + model->first_vertex * HANGAR_VERTEX_BYTES,
			model->vertex_count * HANGAR_VERTEX_BYTES);
		xsdk_gpu_draw_indexed(XSDK_PRIMITIVE_TRIANGLE_LIST, draw->indices_address + model->first_index * 2,
			model->index_count, false);
		draw->drawn++;
		draw->triangles_drawn += model->index_count / 3;
		draw->models_seen |= 1u << one->model;
	}
	xsdk_gpu_set_depth_stencil(&draw->depth_off);
	draw->most = draw->drawn > draw->most ? draw->drawn : draw->most;
	if (draw->drawn > 0)
		draw->frames_drawn++;
}
