#include "traffic_draw.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "app_log.h"
#include "app_shaders.h"
#include "assets.h"
#include "xsdk/kernel.h"
#include "xsdk/shader.h"

enum {
	MATRIX_REGISTERS = 4,
};

// A vehicle shows from within this far, in Earth radii, 2 km; its wheels are turned and steered from within
// 90 m, and are as its model has them from further off, where nobody can tell.
static const double SHOWN_WITHIN = 0.000314;
static const double WHEELS_TURN_WITHIN = 0.0000141;
// Somebody on foot shows from within 450 m: further off they are two pixels.
static const double WALKERS_WITHIN = 0.0000706;
// What a model that has no paint of its own is given: the white its picture is.
static const float NO_PAINT[3] = { 0.93f, 0.93f, 0.92f };

// The words fleet.vert reads: the place, then across and down the picture with the headlight and the shadow,
// then the normal.
static const XsdkVertexElement layout[] = {
	{ .usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_SHORT4N, .offset_bytes = 0 },
	{ .usage = XSDK_USAGE_TEXCOORD, .format = XSDK_VERTEX_BYTE4N, .offset_bytes = 16 },
	{ .usage = XSDK_USAGE_TEXCOORD, .usage_index = 1, .format = XSDK_VERTEX_SHORT4N, .offset_bytes = 8 },
};

_Static_assert(FLEET_VERT_PUSH_REGISTERS * 4 == MATRIX_REGISTERS * 4 + FLEET_VERTEX_CONSTANTS,
	"fleet.vert takes the camera's matrix and what fleet_part_constants gives");
_Static_assert(FLEET_FRAG_PUSH_REGISTERS * 4 == FLEET_PIXEL_CONSTANTS,
	"fleet.frag takes what fleet_pixel_constants gives");

// A picture of the fleet's as a texture, its levels one after another.
static bool make_picture(TrafficDraw *draw, uint32_t index)
{
	const FleetPicture *const picture = &draw->fleet.pictures[index];
	uint16_t *const words = malloc((size_t)picture->word_count * sizeof words[0]);
	if (!words) {
		app_log("traffic: no memory for a picture's %u KB", (unsigned)(picture->word_count / 512));
		return false;
	}
	for (uint32_t i = 0; i < picture->word_count; i++)
		words[i] = fleet_picture_word(&draw->fleet, picture->first_word + i);
	XsdkTexture *const texture = &draw->pictures[index];
	const NTSTATUS status =
		xsdk_texture_create(texture, XSDK_FORMAT_DXT1, picture->width, picture->height, picture->levels, true);
	if (!NT_SUCCESS(status)) {
		app_log("traffic: xsdk_texture_create failed for a picture of %ux%u: 0x%08X", (unsigned)picture->width,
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

void traffic_draw_create(TrafficDraw *draw)
{
	memset(draw, 0, sizeof *draw);
	if (!fleet_open(&draw->fleet, asset_fleet.bytes, asset_fleet.size_bytes)) {
		app_log("traffic: the fleet built in isn't one, so there is no traffic");
		return;
	}
	const Fleet *const fleet = &draw->fleet;
	NTSTATUS status = xsdk_shader_load(&draw->vertex, fleet_vert.container, fleet_vert.container_bytes);
	if (NT_SUCCESS(status))
		status = xsdk_shader_load(&draw->pixel, fleet_frag.container, fleet_frag.container_bytes);
	if (NT_SUCCESS(status))
		status = xsdk_shader_set_vertex_layout(&draw->vertex, layout, 3, (const uint32_t[]){ FLEET_VERTEX_BYTES });
	if (!NT_SUCCESS(status)) {
		app_log("traffic: its shaders couldn't be made, so there is none: 0x%08X", (unsigned)status);
		return;
	}
	uint32_t picture_bytes = 0;
	for (uint32_t i = 0; i < fleet->picture_count; i++) {
		if (!make_picture(draw, i)) {
			for (uint32_t made = 0; made < i; made++)
				xsdk_texture_free(&draw->pictures[made]);
			return;
		}
		draw->picture_count = i + 1;
		picture_bytes += draw->pictures[i].size_bytes;
	}
	// A sheet for each model, and one more for whoever is on foot.
	const uint32_t shadow_vertices = (fleet->model_count + 1) * FLEET_SHADOW_VERTICES;
	const uint32_t vertex_words = (fleet->vertex_count + shadow_vertices) * FLEET_VERTEX_WORDS;
	const uint32_t index_words = (fleet->index_count + 1) / 2 + (FLEET_SHADOW_INDICES + 1) / 2;
	draw->memory = xsdk_gpu_alloc((vertex_words + index_words) * 4);
	if (!draw->memory) {
		app_log("traffic: no GPU memory for the models' %u KB, so there is none",
			(unsigned)((vertex_words + index_words) / 256));
		for (uint32_t made = 0; made < draw->picture_count; made++)
			xsdk_texture_free(&draw->pictures[made]);
		return;
	}
	volatile uint32_t *at = draw->memory;
	for (uint32_t vertex = 0; vertex < fleet->vertex_count; vertex++)
		for (uint32_t word = 0; word < FLEET_VERTEX_WORDS; word++)
			*at++ = fleet_word(fleet, vertex, word);
	static uint32_t shadow[FLEET_SHADOW_VERTICES][FLEET_VERTEX_WORDS];
	static uint16_t shadow_indices[FLEET_SHADOW_INDICES];
	for (uint32_t model = 0; model < fleet->model_count; model++) {
		fleet_shadow(&fleet->models[model], shadow, shadow_indices);
		for (uint32_t vertex = 0; vertex < FLEET_SHADOW_VERTICES; vertex++)
			for (uint32_t word = 0; word < FLEET_VERTEX_WORDS; word++)
				*at++ = shadow[vertex][word];
	}
	if (fleet->walker.pose_count > 0)
		fleet_walker_shadow(&fleet->walker, shadow, shadow_indices);
	for (uint32_t vertex = 0; vertex < FLEET_SHADOW_VERTICES; vertex++)
		for (uint32_t word = 0; word < FLEET_VERTEX_WORDS; word++)
			*at++ = shadow[vertex][word];
	// Two indices to a word, the first in its upper half. Every sheet has the same triangles.
	for (uint32_t index = 0; index < fleet->index_count; index += 2)
		*at++ = fleet_index(fleet, index) << 16 | (index + 1 < fleet->index_count ? fleet_index(fleet, index + 1) : 0u);
	for (uint32_t index = 0; index < FLEET_SHADOW_INDICES; index += 2)
		*at++ = (uint32_t)shadow_indices[index] << 16 |
			(index + 1 < FLEET_SHADOW_INDICES ? (uint32_t)shadow_indices[index + 1] : 0u);
	draw->vertices_address = xsdk_gpu_address(draw->memory);
	draw->indices_address = draw->vertices_address + vertex_words * 4;
	xsdk_gpu_invalidate(draw->vertices_address, (size_t)(vertex_words + index_words) * 4);

	// A vehicle's picture stops at its edges, and its smaller levels are blended as it shrinks.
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
	// The shadows are hidden by what is in front of them, and hide nothing themselves.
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
	draw->ready = true;
	uint32_t triangles = 0;
	for (uint32_t model = 0; model < fleet->model_count; model++)
		for (uint32_t part = 0; part < FLEET_PARTS; part++)
			triangles += fleet->models[model].parts[part].index_count / 3;
	app_log("traffic: %u models of %u triangles and somebody on foot of %u in %u poses, %u vertices, %u KB on the "
		"GPU, and %u pictures, %u KB", (unsigned)fleet->model_count, (unsigned)triangles,
		(unsigned)(fleet->walker.index_count / 3), (unsigned)fleet->walker.pose_count, (unsigned)fleet->vertex_count,
		(unsigned)((vertex_words + index_words) / 256), (unsigned)fleet->picture_count,
		(unsigned)(picture_bytes / 1024));
}

void traffic_draw_destroy(TrafficDraw *draw)
{
	for (uint32_t i = 0; i < draw->picture_count; i++)
		xsdk_texture_free(&draw->pictures[i]);
	if (draw->memory)
		xsdk_gpu_free(draw->memory);
	memset(draw, 0, sizeof *draw);
}

// What of somebody on foot a frame needs to draw them.
typedef struct {
	uint8_t index;
	uint8_t pose;
	FleetStand stand;
} Walking;

// What of a vehicle a frame needs to draw it.
typedef struct {
	uint8_t index;
	bool near;
	FleetStand stand;
} Seen;

void traffic_draw(TrafficDraw *draw, const TrafficFrame *frame, const Camera *camera, Vec3 sun)
{
	draw->vehicles_drawn = 0;
	draw->walkers_drawn = 0;
	draw->triangles_drawn = 0;
	if (!draw->ready || !frame || !frame->traffic || !frame->traffic->known || frame->shown <= 0.0f)
		return;
	const Traffic *const traffic = frame->traffic;
	const Fleet *const fleet = &draw->fleet;
	const float to_sun[3] = { sun.x, sun.y, sun.z };

	// Those that show: alive, on a road whose height is known, near enough, and in the view or nearly.
	static Seen seen[TRAFFIC_VEHICLES_MAX];
	uint32_t seen_count = 0;
	for (uint32_t i = 0; i < TRAFFIC_VEHICLES_MAX; i++) {
		const TrafficVehicle *const vehicle = &traffic->vehicles[i];
		if (!vehicle->alive || !vehicle->height_known || vehicle->shown <= 0.0f || vehicle->model >= fleet->model_count)
			continue;
		const FleetModel *const model = &fleet->models[vehicle->model];
		double towards[3];
		fleet_towards(&frame->ground, vehicle->at[0], vehicle->at[1], towards);
		const double lift = 1.0 + (double)vehicle->height / frame->ground.radius_m;
		const Vec3 away = { (float)(towards[0] * lift - camera->eye_exact[0]),
			(float)(towards[1] * lift - camera->eye_exact[1]), (float)(towards[2] * lift - camera->eye_exact[2]) };
		const double far = sqrt((double)vec3_dot(away, away));
		if (far > SHOWN_WITHIN)
			continue;
		const float reach = (float)((double)model->reach_m / frame->ground.radius_m);
		const float ahead = vec3_dot(away, camera->forward);
		if (ahead < -reach || fabsf(vec3_dot(away, camera->right)) > (ahead + reach) * camera->tan_half_fov_x + reach ||
			fabsf(vec3_dot(away, camera->up)) > (ahead + reach) * camera->tan_half_fov_y + reach)
			continue;
		Seen *const one = &seen[seen_count++];
		one->index = (uint8_t)i;
		one->near = far < WHEELS_TURN_WITHIN;
		one->stand = (FleetStand){ .east = vehicle->at[0], .north = vehicle->at[1], .height = vehicle->height,
			.heading = vehicle->heading, .pitch = vehicle->pitch, .steer = vehicle->steer, .rolled = vehicle->rolled };
	}
	// And the people: alive, where the ground's height is known, nearer than a vehicle need be, in the view.
	static Walking walking[TRAFFIC_WALKERS_MAX];
	uint32_t walking_count = 0;
	for (uint32_t i = 0; i < TRAFFIC_WALKERS_MAX && fleet->walker.pose_count > 0; i++) {
		const TrafficWalker *const who = &traffic->walkers[i];
		if (!who->alive || !who->height_known || who->shown <= 0.0f)
			continue;
		double towards[3];
		fleet_towards(&frame->ground, who->at[0], who->at[1], towards);
		const double lift = 1.0 + (double)who->height / frame->ground.radius_m;
		const Vec3 away = { (float)(towards[0] * lift - camera->eye_exact[0]),
			(float)(towards[1] * lift - camera->eye_exact[1]), (float)(towards[2] * lift - camera->eye_exact[2]) };
		if (sqrt((double)vec3_dot(away, away)) > WALKERS_WITHIN)
			continue;
		const float reach = (float)((double)fleet->walker.reach_m * 1.1 / frame->ground.radius_m);
		const float ahead = vec3_dot(away, camera->forward);
		if (ahead < -reach || fabsf(vec3_dot(away, camera->right)) > (ahead + reach) * camera->tan_half_fov_x + reach ||
			fabsf(vec3_dot(away, camera->up)) > (ahead + reach) * camera->tan_half_fov_y + reach)
			continue;
		Walking *const one = &walking[walking_count++];
		one->index = (uint8_t)i;
		one->pose = (uint8_t)fleet_walker_pose(&fleet->walker, who->stride);
		one->stand = (FleetStand){ .east = who->at[0], .north = who->at[1], .height = who->height,
			.heading = who->heading };
	}
	if (seen_count == 0 && walking_count == 0)
		return;

	float pixel_constants[FLEET_PIXEL_CONSTANTS];
	float constants[FLEET_VERTEX_CONSTANTS];
	xsdk_gpu_set_shaders(&draw->vertex, &draw->pixel);
	xsdk_built_shader_set_literals(&fleet_vert);
	xsdk_built_shader_set_literals(&fleet_frag);
	xsdk_gpu_set_vertex_constants(FLEET_VERT_PUSH, camera->ground_projection.m, MATRIX_REGISTERS);
	xsdk_gpu_set_blend(&draw->cover);

	// The shadows first, sheets under the bodies that follow them. Their pictures are whatever the first
	// model's are: a sheet is black.
	xsdk_gpu_set_depth_stencil(&draw->depth_read);
	xsdk_gpu_set_texture(FLEET_FRAG_SAMPLER_0_0, &draw->pictures[fleet->models[0].parts[FLEET_BODY].picture],
		&draw->sampler);
	xsdk_gpu_set_texture(FLEET_FRAG_SAMPLER_0_1, &draw->pictures[fleet->models[0].parts[FLEET_BODY].marks],
		&draw->sampler);
	const uint32_t sheets_address = draw->vertices_address + fleet->vertex_count * FLEET_VERTEX_BYTES;
	const uint32_t sheet_indices_address = draw->indices_address + (fleet->index_count + 1) / 2 * 4;
	for (uint32_t k = 0; k < seen_count; k++) {
		const TrafficVehicle *const vehicle = &traffic->vehicles[seen[k].index];
		const FleetModel *const model = &fleet->models[vehicle->model];
		double towards[3];
		fleet_towards(&frame->ground, vehicle->at[0], vehicle->at[1], towards);
		fleet_pixel_constants(towards, to_sun, NO_PAINT, vehicle->shown * frame->shown, false, true, pixel_constants);
		xsdk_gpu_set_pixel_constants(FLEET_FRAG_PUSH, pixel_constants, FLEET_FRAG_PUSH_REGISTERS);
		fleet_part_constants(&frame->ground, model, FLEET_BODY, &seen[k].stand, false, camera->eye_exact, constants);
		xsdk_gpu_set_vertex_constants(FLEET_VERT_PUSH + MATRIX_REGISTERS, constants, FLEET_VERTEX_CONSTANTS / 4);
		xsdk_gpu_set_vertices(0, sheets_address + vehicle->model * FLEET_SHADOW_VERTICES * FLEET_VERTEX_BYTES,
			FLEET_SHADOW_VERTICES * FLEET_VERTEX_BYTES);
		xsdk_gpu_draw_indexed(XSDK_PRIMITIVE_TRIANGLE_LIST, sheet_indices_address, FLEET_SHADOW_INDICES, false);
	}

	// Then the vehicles, a model after another, so a model's vertices and pictures are set once for all of it.
	xsdk_gpu_set_depth_stencil(&draw->depth_on);
	for (uint32_t m = 0; m < fleet->model_count; m++) {
		const FleetModel *const model = &fleet->models[m];
		const FleetPart *const body = &model->parts[FLEET_BODY];
		const FleetPart *const first_wheel = &model->parts[FLEET_WHEEL_FRONT_LEFT];
		const FleetPart *const last_wheel = &model->parts[FLEET_WHEELS_REAR];
		const bool wheels = first_wheel->index_count > 0 && last_wheel->index_count > 0;
		bool set = false;
		for (uint32_t pass = 0; pass < 2; pass++) {
			// The bodies, then the wheels, which have another picture.
			if (pass == 1 && !wheels)
				break;
			bool pictures_set = false;
			for (uint32_t k = 0; k < seen_count; k++) {
				const TrafficVehicle *const vehicle = &traffic->vehicles[seen[k].index];
				if (vehicle->model != m)
					continue;
				if (!set) {
					xsdk_gpu_set_vertices(0, draw->vertices_address + model->first_vertex * FLEET_VERTEX_BYTES,
						model->vertex_count * FLEET_VERTEX_BYTES);
					set = true;
				}
				if (!pictures_set) {
					const FleetPart *const part = pass == 0 ? body : first_wheel;
					xsdk_gpu_set_texture(FLEET_FRAG_SAMPLER_0_0, &draw->pictures[part->picture], &draw->sampler);
					xsdk_gpu_set_texture(FLEET_FRAG_SAMPLER_0_1, &draw->pictures[part->marks], &draw->sampler);
					pictures_set = true;
				}
				double towards[3];
				fleet_towards(&frame->ground, vehicle->at[0], vehicle->at[1], towards);
				float paint[3];
				if (model->painted)
					traffic_colour(vehicle->colour, paint);
				else
					memcpy(paint, NO_PAINT, sizeof paint);
				fleet_pixel_constants(towards, to_sun, paint, vehicle->shown * frame->shown, vehicle->braking, false,
					pixel_constants);
				xsdk_gpu_set_pixel_constants(FLEET_FRAG_PUSH, pixel_constants, FLEET_FRAG_PUSH_REGISTERS);
				if (pass == 0) {
					fleet_part_constants(&frame->ground, model, FLEET_BODY, &seen[k].stand, false, camera->eye_exact,
						constants);
					xsdk_gpu_set_vertex_constants(FLEET_VERT_PUSH + MATRIX_REGISTERS, constants, FLEET_VERTEX_CONSTANTS / 4);
					xsdk_gpu_draw_indexed(XSDK_PRIMITIVE_TRIANGLE_LIST, draw->indices_address + body->first_index * 2,
						body->index_count, false);
					draw->vehicles_drawn++;
					draw->triangles_drawn += body->index_count / 3;
				} else if (seen[k].near) {
					// Each wheel turned about its own middle, the front ones steered.
					for (uint32_t part = FLEET_WHEEL_FRONT_LEFT; part < FLEET_PARTS; part++) {
						const FleetPart *const wheel = &model->parts[part];
						fleet_part_constants(&frame->ground, model, part, &seen[k].stand, true, camera->eye_exact, constants);
						xsdk_gpu_set_vertex_constants(FLEET_VERT_PUSH + MATRIX_REGISTERS, constants,
							FLEET_VERTEX_CONSTANTS / 4);
						xsdk_gpu_draw_indexed(XSDK_PRIMITIVE_TRIANGLE_LIST, draw->indices_address + wheel->first_index * 2,
							wheel->index_count, false);
						draw->triangles_drawn += wheel->index_count / 3;
					}
				} else {
					// All the wheels at once, as the model has them: their indices are one after another, with
					// triangles of no size between where a part's were an odd number.
					const uint32_t count = last_wheel->first_index + last_wheel->index_count - first_wheel->first_index;
					fleet_part_constants(&frame->ground, model, FLEET_BODY, &seen[k].stand, false, camera->eye_exact,
						constants);
					xsdk_gpu_set_vertex_constants(FLEET_VERT_PUSH + MATRIX_REGISTERS, constants, FLEET_VERTEX_CONSTANTS / 4);
					xsdk_gpu_draw_indexed(XSDK_PRIMITIVE_TRIANGLE_LIST,
						draw->indices_address + first_wheel->first_index * 2, count, false);
					draw->triangles_drawn += count / 3;
				}
			}
		}
	}

	// The people on foot, after the vehicles: the dark under each, then each as the pose their stride has come
	// to, a pose after another so that its vertices are set once for all who are at it.
	const FleetWalker *const walker = &fleet->walker;
	if (walking_count > 0) {
		xsdk_gpu_set_texture(FLEET_FRAG_SAMPLER_0_0, &draw->pictures[walker->picture], &draw->sampler);
		xsdk_gpu_set_texture(FLEET_FRAG_SAMPLER_0_1, &draw->pictures[walker->marks], &draw->sampler);
		xsdk_gpu_set_depth_stencil(&draw->depth_read);
		xsdk_gpu_set_vertices(0, sheets_address + fleet->model_count * FLEET_SHADOW_VERTICES * FLEET_VERTEX_BYTES,
			FLEET_SHADOW_VERTICES * FLEET_VERTEX_BYTES);
		for (uint32_t pass = 0; pass <= walker->pose_count; pass++) {
			// The first pass is the sheets', the others a pose's each.
			if (pass == 1)
				xsdk_gpu_set_depth_stencil(&draw->depth_on);
			bool set = pass == 0;
			for (uint32_t k = 0; k < walking_count; k++) {
				const Walking *const one = &walking[k];
				if (pass > 0 && one->pose != pass - 1)
					continue;
				if (!set) {
					xsdk_gpu_set_vertices(0, draw->vertices_address + walker->first_vertex[pass - 1] * FLEET_VERTEX_BYTES,
						walker->vertex_count * FLEET_VERTEX_BYTES);
					set = true;
				}
				const TrafficWalker *const who = &traffic->walkers[one->index];
				FleetLook look;
				fleet_walker_look(who->look, &look);
				double towards[3];
				fleet_towards(&frame->ground, who->at[0], who->at[1], towards);
				fleet_walker_pixel_constants(towards, to_sun, &look, who->shown * frame->shown, pass == 0, pixel_constants);
				xsdk_gpu_set_pixel_constants(FLEET_FRAG_PUSH, pixel_constants, FLEET_FRAG_PUSH_REGISTERS);
				fleet_walker_constants(&frame->ground, walker, &one->stand, look.scale, camera->eye_exact, constants);
				xsdk_gpu_set_vertex_constants(FLEET_VERT_PUSH + MATRIX_REGISTERS, constants, FLEET_VERTEX_CONSTANTS / 4);
				if (pass == 0) {
					xsdk_gpu_draw_indexed(XSDK_PRIMITIVE_TRIANGLE_LIST, sheet_indices_address, FLEET_SHADOW_INDICES, false);
				} else {
					xsdk_gpu_draw_indexed(XSDK_PRIMITIVE_TRIANGLE_LIST, draw->indices_address + walker->first_index * 2,
						walker->index_count, false);
					draw->walkers_drawn++;
					draw->triangles_drawn += walker->index_count / 3;
				}
			}
		}
	}
	xsdk_gpu_set_depth_stencil(&draw->depth_off);
	draw->vehicles_most = draw->vehicles_drawn > draw->vehicles_most ? draw->vehicles_drawn : draw->vehicles_most;
	draw->walkers_most = draw->walkers_drawn > draw->walkers_most ? draw->walkers_drawn : draw->walkers_most;
	draw->frames_drawn++;
}
