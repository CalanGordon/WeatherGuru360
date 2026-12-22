#include "globe.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "app_log.h"
#include "app_shaders.h"
#include "assets.h"
#include "mesh.h"
#include "sun.h"
#include "xsdk/shader.h"
#include "xsdk/texture.h"

enum {
	SPHERE_STRIDE_BYTES = SPHERE_VERTEX_FLOATS * 4,
	SPHERE_UV_OFFSET_BYTES = 12,
	SPHERE_VERTICES_BYTES = SPHERE_VERTICES * SPHERE_STRIDE_BYTES,
	SPHERE_INDICES_BYTES = SPHERE_INDICES * 2,
	STAR_STRIDE_BYTES = STAR_VERTEX_FLOATS * 4,
	STAR_COLOR_OFFSET_BYTES = 12,
	STAR_VERTICES_BYTES = STARS * STAR_STRIDE_BYTES,
	QUAD_VERTICES = 4,
	QUAD_STRIDE_BYTES = 8,
	QUAD_VERTICES_BYTES = QUAD_VERTICES * QUAD_STRIDE_BYTES,
	// The day map's copy for the check is the level this wide.
	SMALL_WIDTH = 512,
	// Until a clouds map arrives: a clear sky, a tile of a tiled texture.
	CLEAR_SKY_SIZE = 32,
	MAX_ANISOTROPY = 4,
	FENCE_TIMEOUT_MS = 2000,
};

// The shaders' constants are set as whole blocks below; a block that changes shape must change here too.
_Static_assert(GLOBE_VERT_PUSH_REGISTERS == 4, "globe.vert's push constants are one mat4");
_Static_assert(GLOBE_FRAG_PUSH_REGISTERS == 3, "globe.frag's push constants are three vec4");
_Static_assert(ATMO_VERT_PUSH_REGISTERS == 3, "atmo.vert's push constants are three vec4");
_Static_assert(ATMO_FRAG_PUSH_REGISTERS == 2, "atmo.frag's push constants are two vec4");
_Static_assert(STAR_VERT_PUSH_REGISTERS == 4, "star.vert's push constants are one mat4");

// The clouds' height for their shadows, in Earth radii: far above the truth, about 25 km, so the shadows show from
// space.
static const float CLOUD_HEIGHT = 0.004f;
// The clouds map's value where the sky is clear, and where the cloud is full: it is infrared, brighter the colder, and
// clear ground and sea read from about 0.2 in the tropics to 0.45 where it is cold.
static const float CLOUD_CLEAR = 0.40f;
static const float CLOUD_FULL = 0.86f;
static const float CLOUD_FADE_SECONDS = 2.5f;
static const float AIR_STRENGTH = 0.95f;
// Greenwich's sidereal time at the start of 2000 January 1, 12:00 UTC, in turns, and how far the stars turn a day.
static const double SIDEREAL_TURNS_AT_J2000 = 18.697374558 / 24.0;
static const double SIDEREAL_TURNS_A_DAY = 24.06570982441908 / 24.0;
static const double J2000_UNIX_SECONDS = 946728000.0;

// The vertex shaders' inputs, by location: 0 a position, 1 a colour, 2 the first texture coordinates.
static const XsdkVertexElement sphere_layout[] = {
	{ .usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_FLOAT3, .offset_bytes = 0 },
	{ .usage = XSDK_USAGE_TEXCOORD, .format = XSDK_VERTEX_FLOAT2, .offset_bytes = SPHERE_UV_OFFSET_BYTES },
};
static const XsdkVertexElement star_layout[] = {
	{ .usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_FLOAT3, .offset_bytes = 0 },
	{ .usage = XSDK_USAGE_COLOR, .format = XSDK_VERTEX_FLOAT4, .offset_bytes = STAR_COLOR_OFFSET_BYTES },
};
static const XsdkVertexElement quad_layout[] = {
	{ .usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_FLOAT2, .offset_bytes = 0 },
};

// Copies words into GPU memory with volatile 32-bit stores (xsdk:docs/PITFALLS.md, "Plain stores to GPU memory"),
// then has the GPU drop what it had cached of it.
static void write_gpu(volatile uint32_t *memory, const void *data, uint32_t size_bytes)
{
	for (uint32_t i = 0; i < size_bytes / 4; i++) {
		uint32_t word;
		memcpy(&word, (const uint8_t *)data + i * 4, 4);
		memory[i] = word;
	}
	xsdk_gpu_invalidate(xsdk_gpu_address(memory), size_bytes);
}

static bool load_shader(XsdkShader *shader, const XsdkBuiltShader *built, const char *name)
{
	const NTSTATUS status = xsdk_shader_load(shader, built->container, built->container_bytes);
	if (!NT_SUCCESS(status))
		app_log("globe: xsdk_shader_load failed for %s: 0x%08X", name, (unsigned)status);
	return NT_SUCCESS(status);
}

static bool set_layout(
	XsdkShader *shader, const XsdkVertexElement *elements, uint32_t count, uint32_t stride, const char *name)
{
	const NTSTATUS status = xsdk_shader_set_vertex_layout(shader, elements, count, (const uint32_t[]){ stride });
	if (!NT_SUCCESS(status))
		app_log("globe: xsdk_shader_set_vertex_layout failed for %s: 0x%08X", name, (unsigned)status);
	return NT_SUCCESS(status);
}

static bool make_shaders(Globe *globe)
{
	return load_shader(&globe->globe_vertex, &globe_vert, "globe.vert") &&
		load_shader(&globe->globe_pixel, &globe_frag, "globe.frag") &&
		load_shader(&globe->atmo_vertex, &atmo_vert, "atmo.vert") &&
		load_shader(&globe->atmo_pixel, &atmo_frag, "atmo.frag") &&
		load_shader(&globe->star_vertex, &star_vert, "star.vert") &&
		load_shader(&globe->star_pixel, &star_frag, "star.frag") &&
		set_layout(&globe->globe_vertex, sphere_layout, 2, SPHERE_STRIDE_BYTES, "globe.vert") &&
		set_layout(&globe->atmo_vertex, quad_layout, 1, QUAD_STRIDE_BYTES, "atmo.vert") &&
		set_layout(&globe->star_vertex, star_layout, 2, STAR_STRIDE_BYTES, "star.vert");
}

static bool make_meshes(Globe *globe)
{
	globe->sphere_vertices = xsdk_gpu_alloc(SPHERE_VERTICES_BYTES);
	globe->sphere_indices = xsdk_gpu_alloc(SPHERE_INDICES_BYTES);
	globe->star_vertices = xsdk_gpu_alloc(STAR_VERTICES_BYTES);
	globe->quad_vertices = xsdk_gpu_alloc(QUAD_VERTICES_BYTES);
	float (*const sphere)[SPHERE_VERTEX_FLOATS] = malloc(SPHERE_VERTICES_BYTES);
	uint16_t *const indices = malloc(SPHERE_INDICES_BYTES);
	float (*const stars)[STAR_VERTEX_FLOATS] = malloc(STAR_VERTICES_BYTES);
	const bool got = globe->sphere_vertices && globe->sphere_indices && globe->star_vertices && globe->quad_vertices &&
		sphere && indices && stars;
	if (got) {
		mesh_sphere(sphere, indices);
		mesh_stars(stars);
		write_gpu(globe->sphere_vertices, sphere, SPHERE_VERTICES_BYTES);
		write_gpu(globe->sphere_indices, indices, SPHERE_INDICES_BYTES);
		write_gpu(globe->star_vertices, stars, STAR_VERTICES_BYTES);
		// The frame's corners in clip space, as a strip.
		static const float quad[QUAD_VERTICES][2] = { { -1, -1 }, { 1, -1 }, { -1, 1 }, { 1, 1 } };
		write_gpu(globe->quad_vertices, quad, QUAD_VERTICES_BYTES);
	} else {
		app_log("globe: no memory for the meshes");
	}
	free(stars);
	free(indices);
	free(sphere);
	return got;
}

// A texture of the picture with every mip level down to 1 by 1, each half the one before. With `small`, the level
// SMALL_WIDTH wide is kept there, the caller's to free.
static bool make_texture(XsdkTexture *texture, const Image *image, Image *small, const char *name)
{
	uint32_t levels = 1;
	for (uint32_t side = image->width > image->height ? image->width : image->height; side > 1; side /= 2)
		levels++;
	const NTSTATUS status =
		xsdk_texture_create(texture, XSDK_FORMAT_A8R8G8B8, image->width, image->height, levels, true);
	if (!NT_SUCCESS(status)) {
		app_log("globe: xsdk_texture_create failed for %s, %ux%u with %u levels: 0x%08X", name,
			(unsigned)image->width, (unsigned)image->height, (unsigned)levels, (unsigned)status);
		return false;
	}
	xsdk_texture_upload(texture, 0, image->argb, image->width * 4);
	// The level before, which the next is halved from. The picture itself is the caller's; the levels are freed here.
	Image before = *image;
	bool ok = true;
	for (uint32_t i = 1; i < levels && ok; i++) {
		Image half;
		ok = image_halve(&half, &before);
		if (i > 1)
			image_free(&before);
		if (!ok)
			break;
		before = half;
		xsdk_texture_upload(texture, i, half.argb, half.width * 4);
		if (small && !small->argb && half.width <= SMALL_WIDTH) {
			const size_t bytes = (size_t)half.width * half.height * sizeof half.argb[0];
			small->argb = malloc(bytes);
			ok = small->argb != NULL;
			if (ok) {
				small->width = half.width;
				small->height = half.height;
				memcpy(small->argb, half.argb, bytes);
			}
		}
	}
	if (levels > 1 && before.argb != image->argb)
		image_free(&before);
	if (!ok) {
		app_log("globe: no memory for %s's mip levels", name);
		xsdk_texture_free(texture);
		return false;
	}
	xsdk_gpu_invalidate(texture->address, texture->size_bytes);
	return true;
}

// The same for a grey picture, a byte a pixel, which the shaders read as red.
static bool make_gray_texture(XsdkTexture *texture, const Gray *gray, const char *name)
{
	uint32_t levels = 1;
	for (uint32_t side = gray->width > gray->height ? gray->width : gray->height; side > 1; side /= 2)
		levels++;
	const NTSTATUS status = xsdk_texture_create(texture, XSDK_FORMAT_R8, gray->width, gray->height, levels, true);
	if (!NT_SUCCESS(status)) {
		app_log("globe: xsdk_texture_create failed for %s, %ux%u with %u levels: 0x%08X", name,
			(unsigned)gray->width, (unsigned)gray->height, (unsigned)levels, (unsigned)status);
		return false;
	}
	xsdk_texture_upload(texture, 0, gray->pixels, gray->width);
	Gray before = *gray;
	bool ok = true;
	for (uint32_t i = 1; i < levels && ok; i++) {
		Gray half;
		ok = gray_halve(&half, &before);
		if (i > 1)
			gray_free(&before);
		if (!ok)
			break;
		before = half;
		xsdk_texture_upload(texture, i, half.pixels, half.width);
	}
	if (levels > 1 && before.pixels != gray->pixels)
		gray_free(&before);
	if (!ok) {
		app_log("globe: no memory for %s's mip levels", name);
		xsdk_texture_free(texture);
		return false;
	}
	xsdk_gpu_invalidate(texture->address, texture->size_bytes);
	return true;
}

static double seconds_now(void)
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (double)now.tv_sec + (double)now.tv_nsec / 1e9;
}

// A map built into the .xex, decoded on a thread of its own.
typedef struct {
	const Asset *asset;
	const char *name;
	Image image;
	bool decoded;
	double seconds;
} MapLoad;

static void *decode_map(void *context)
{
	MapLoad *const load = context;
	const double start = seconds_now();
	load->decoded = image_decode(&load->image, load->asset->bytes, load->asset->size_bytes, load->name);
	load->seconds = seconds_now() - start;
	return NULL;
}

// Decodes the day and night maps, each on a core of its own, then makes their textures on this thread, the GPU's.
static bool load_maps(Globe *globe)
{
	MapLoad day = { .asset = &asset_earth_day, .name = "the day map" };
	MapLoad night = { .asset = &asset_earth_night, .name = "the night map" };
	pthread_t night_thread;
	const bool threaded = pthread_create(&night_thread, NULL, decode_map, &night) == 0;
	decode_map(&day);
	if (threaded)
		pthread_join(night_thread, NULL);
	else
		decode_map(&night);
	const double start = seconds_now();
	const bool made = day.decoded && night.decoded &&
		make_texture(&globe->day, &day.image, &globe->day_small, day.name) &&
		make_texture(&globe->night, &night.image, NULL, night.name);
	if (day.decoded && night.decoded)
		app_log("globe: the day map is %ux%u, decoded in %.2f s, the night map %ux%u in %.2f s, both uploaded in %.2f s",
			(unsigned)day.image.width, (unsigned)day.image.height, day.seconds, (unsigned)night.image.width,
			(unsigned)night.image.height, night.seconds, seconds_now() - start);
	if (day.decoded)
		image_free(&day.image);
	if (night.decoded)
		image_free(&night.image);
	return made;
}

// Until a clouds map arrives: a clear sky.
static bool make_clear_sky(Globe *globe)
{
	static const uint8_t clear[CLEAR_SKY_SIZE][CLEAR_SKY_SIZE];
	const NTSTATUS status =
		xsdk_texture_create(&globe->clouds, XSDK_FORMAT_R8, CLEAR_SKY_SIZE, CLEAR_SKY_SIZE, 1, true);
	if (!NT_SUCCESS(status)) {
		app_log("globe: xsdk_texture_create failed for the clear sky: 0x%08X", (unsigned)status);
		return false;
	}
	xsdk_texture_upload(&globe->clouds, 0, clear, sizeof clear[0]);
	xsdk_gpu_invalidate(globe->clouds.address, globe->clouds.size_bytes);
	return true;
}

bool globe_create(Globe *globe)
{
	memset(globe, 0, sizeof *globe);
	if (!make_shaders(globe) || !make_meshes(globe) || !load_maps(globe) || !make_clear_sky(globe))
		return false;
	if (!globe->day_small.argb) {
		app_log("globe: the day map has no level %u wide for the check", (unsigned)SMALL_WIDTH);
		return false;
	}

	// The maps wrap round the Earth and stop at the poles.
	const XsdkSampler sampler = {
		.mag_filter = XSDK_FILTER_LINEAR,
		.min_filter = XSDK_FILTER_LINEAR,
		.mip_filter = XSDK_FILTER_LINEAR,
		.address_u = XSDK_ADDRESS_WRAP,
		.address_v = XSDK_ADDRESS_CLAMP,
		.max_anisotropy = MAX_ANISOTROPY,
	};
	xsdk_texture_sampler_state(&globe->map_sampler, &sampler);
	const XsdkDepthStencil depth_on = { .depth_test = true, .depth_write = true, .depth_compare = XSDK_COMPARE_LESS_EQUAL };
	xsdk_gpu_depth_stencil_state(&globe->depth_on, &depth_on);
	const XsdkDepthStencil depth_off = { .depth_test = false, .depth_write = false, .depth_compare = XSDK_COMPARE_ALWAYS };
	xsdk_gpu_depth_stencil_state(&globe->depth_off, &depth_off);
	const XsdkBlend add = {
		.color_source = XSDK_BLEND_ONE,
		.color_dest = XSDK_BLEND_ONE,
		.color_op = XSDK_BLEND_OP_ADD,
		.alpha_source = XSDK_BLEND_ONE,
		.alpha_dest = XSDK_BLEND_ONE,
		.alpha_op = XSDK_BLEND_OP_ADD,
		.write_mask = XSDK_WRITE_ALL,
	};
	xsdk_gpu_blend_state(&globe->blend_add, &add);
	return true;
}

// The stars' turn about the Earth's axis at a moment: they lie in the sky's axes, right ascension where the globe has
// longitude, and Greenwich's sidereal time is the right ascension over longitude 0.
static Mat4 sky_turn(time_t utc)
{
	const double days = ((double)utc - J2000_UNIX_SECONDS) / 86400.0;
	double turns = SIDEREAL_TURNS_AT_J2000 + SIDEREAL_TURNS_A_DAY * days;
	turns -= floor(turns);
	const float angle = -(float)turns * 2.0f * APP_PI;
	const float c = cosf(angle);
	const float s = sinf(angle);
	// About y, a turn that adds `angle` to a longitude.
	return (Mat4){ { c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0, 0, 0, 0, 1 } };
}

static void draw_stars(const Globe *globe, const Camera *camera, time_t utc)
{
	const Mat4 turn = sky_turn(utc);
	const Mat4 matrix = mat4_multiply(&camera->sky_projection, &turn);
	xsdk_gpu_set_shaders(&globe->star_vertex, &globe->star_pixel);
	xsdk_built_shader_set_literals(&star_vert);
	xsdk_built_shader_set_literals(&star_frag);
	xsdk_gpu_set_vertex_constants(STAR_VERT_PUSH, matrix.m, STAR_VERT_PUSH_REGISTERS);
	xsdk_gpu_set_vertices(0, xsdk_gpu_address(globe->star_vertices), STAR_VERTICES_BYTES);
	xsdk_gpu_draw(XSDK_PRIMITIVE_POINT_LIST, STARS);
}

static void draw_sphere(const Globe *globe, const Camera *camera, Vec3 sun, bool plain)
{
	const float constants[GLOBE_FRAG_PUSH_REGISTERS * 4] = {
		sun.x, sun.y, sun.z, plain ? 1.0f : 0.0f,
		camera->eye.x, camera->eye.y, camera->eye.z, 0.0f,
		globe->cloud_amount, CLOUD_HEIGHT, CLOUD_CLEAR, 1.0f / (CLOUD_FULL - CLOUD_CLEAR),
	};
	xsdk_gpu_set_depth_stencil(&globe->depth_on);
	xsdk_gpu_set_shaders(&globe->globe_vertex, &globe->globe_pixel);
	xsdk_built_shader_set_literals(&globe_vert);
	xsdk_built_shader_set_literals(&globe_frag);
	xsdk_gpu_set_vertex_constants(GLOBE_VERT_PUSH, camera->view_projection.m, GLOBE_VERT_PUSH_REGISTERS);
	xsdk_gpu_set_pixel_constants(GLOBE_FRAG_PUSH, constants, GLOBE_FRAG_PUSH_REGISTERS);
	xsdk_gpu_set_texture(GLOBE_FRAG_SAMPLER_0_0, &globe->day, &globe->map_sampler);
	xsdk_gpu_set_texture(GLOBE_FRAG_SAMPLER_0_1, &globe->night, &globe->map_sampler);
	xsdk_gpu_set_texture(GLOBE_FRAG_SAMPLER_0_2, &globe->clouds, &globe->map_sampler);
	xsdk_gpu_set_vertices(0, xsdk_gpu_address(globe->sphere_vertices), SPHERE_VERTICES_BYTES);
	xsdk_gpu_draw_indexed(
		XSDK_PRIMITIVE_TRIANGLE_LIST, xsdk_gpu_address(globe->sphere_indices), SPHERE_INDICES, false);
	xsdk_gpu_set_depth_stencil(&globe->depth_off);
}

static void draw_air(const Globe *globe, const Camera *camera, Vec3 sun)
{
	const Vec3 right = vec3_scale(camera->right, camera->tan_half_fov_x);
	const Vec3 up = vec3_scale(camera->up, camera->tan_half_fov_y);
	const float vertex_constants[ATMO_VERT_PUSH_REGISTERS * 4] = {
		camera->forward.x, camera->forward.y, camera->forward.z, 0.0f,
		right.x, right.y, right.z, 0.0f,
		up.x, up.y, up.z, 0.0f,
	};
	const float pixel_constants[ATMO_FRAG_PUSH_REGISTERS * 4] = {
		camera->eye.x, camera->eye.y, camera->eye.z, 0.0f,
		sun.x, sun.y, sun.z, AIR_STRENGTH,
	};
	xsdk_gpu_set_blend(&globe->blend_add);
	xsdk_gpu_set_shaders(&globe->atmo_vertex, &globe->atmo_pixel);
	xsdk_built_shader_set_literals(&atmo_vert);
	xsdk_built_shader_set_literals(&atmo_frag);
	xsdk_gpu_set_vertex_constants(ATMO_VERT_PUSH, vertex_constants, ATMO_VERT_PUSH_REGISTERS);
	xsdk_gpu_set_pixel_constants(ATMO_FRAG_PUSH, pixel_constants, ATMO_FRAG_PUSH_REGISTERS);
	xsdk_gpu_set_vertices(0, xsdk_gpu_address(globe->quad_vertices), QUAD_VERTICES_BYTES);
	xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_STRIP, QUAD_VERTICES);
}

void globe_draw(const Globe *globe, const Camera *camera, const GlobeFrame *frame)
{
	const Vec3 sun = sun_direction(frame->utc);
	if (!frame->plain)
		draw_stars(globe, camera, frame->utc);
	draw_sphere(globe, camera, sun, frame->plain);
	if (!frame->plain)
		draw_air(globe, camera, sun);
}

bool globe_set_clouds(Globe *globe, const Gray *clouds)
{
	XsdkTexture texture;
	if (!make_gray_texture(&texture, clouds, "the clouds map"))
		return false;
	// The frames already queued still read the old texture.
	const NTSTATUS status = xsdk_gpu_wait(xsdk_gpu_fence(), FENCE_TIMEOUT_MS);
	if (!NT_SUCCESS(status))
		app_log("globe: xsdk_gpu_wait failed before the clouds changed: 0x%08X", (unsigned)status);
	xsdk_texture_free(&globe->clouds);
	globe->clouds = texture;
	if (!globe->has_clouds)
		globe->cloud_amount = 0.0f;
	globe->has_clouds = true;
	return true;
}

void globe_advance(Globe *globe, float seconds)
{
	if (globe->has_clouds && globe->cloud_amount < 1.0f) {
		globe->cloud_amount += seconds / CLOUD_FADE_SECONDS;
		if (globe->cloud_amount > 1.0f)
			globe->cloud_amount = 1.0f;
	}
}

void globe_destroy(Globe *globe)
{
	image_free(&globe->day_small);
	xsdk_texture_free(&globe->clouds);
	xsdk_texture_free(&globe->night);
	xsdk_texture_free(&globe->day);
	xsdk_gpu_free(globe->quad_vertices);
	xsdk_gpu_free(globe->star_vertices);
	xsdk_gpu_free(globe->sphere_indices);
	xsdk_gpu_free(globe->sphere_vertices);
	xsdk_shader_free(&globe->star_pixel);
	xsdk_shader_free(&globe->star_vertex);
	xsdk_shader_free(&globe->atmo_pixel);
	xsdk_shader_free(&globe->atmo_vertex);
	xsdk_shader_free(&globe->globe_pixel);
	xsdk_shader_free(&globe->globe_vertex);
}
