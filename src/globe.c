#include "globe.h"

#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "app_log.h"
#include "app_shaders.h"
#include "assets.h"
#include "clouds.h"
#include "forecast.h"
#include "mesh.h"
#include "sun.h"
#include "terrain_loader.h"
#include "threads.h"
#include "tile_loader.h"
#include "xsdk/shader.h"
#include "xsdk/texture.h"

enum {
	TILE_STRIDE_BYTES = TILE_VERTEX_FLOATS * 4,
	TILE_ANGLES_OFFSET_BYTES = 12,
	TILE_MESH_BYTES = TILE_VERTICES * TILE_STRIDE_BYTES,
	TILE_MESH_LEVELS = TILE_Z_MAX - TILE_Z_MIN + 1,
	TILE_INDICES_OFFSET_BYTES = TILE_MESH_LEVELS * TILE_MESH_BYTES,
	TILE_INDICES_BYTES = TILE_INDICES * 2,
	// The land's relief: a stream of its own beside a patch's mesh (terrain.h), every relief in one block of the GPU's
	// memory after one of no height at all, which a patch whose own isn't made yet is drawn with.
	RELIEF_STRIDE_BYTES = TERRAIN_VERTEX_WORDS * 4,
	RELIEF_MEMORY_BYTES = (RELIEF_SLOTS + 1) * TERRAIN_RELIEF_BYTES,
	// The reliefs made in one frame: each takes the drawing thread a fraction of a millisecond.
	RELIEFS_MADE_A_FRAME = 8,
	STAR_STRIDE_BYTES = STAR_VERTEX_FLOATS * 4,
	STAR_COLOR_OFFSET_BYTES = 12,
	STAR_VERTICES_BYTES = STARS * STAR_STRIDE_BYTES,
	QUAD_VERTICES = 4,
	QUAD_STRIDE_BYTES = 8,
	QUAD_VERTICES_BYTES = QUAD_VERTICES * QUAD_STRIDE_BYTES,
	FIELD_TEXTURES = FORECAST_FIELDS * FORECAST_STEPS,
	// The day map's copy for the check is the level this wide.
	SMALL_WIDTH = 512,
	// Until the clouds arrive: a clear sky, a small cube of one level.
	CLEAR_SKY_SIZE = 32,
	// Tipped toward the horizon the ground is squeezed many times over one way; this keeps it sharp the other.
	MAX_ANISOTROPY = 8,
	FENCE_TIMEOUT_MS = 2000,
	// The logos that go with Google's tiles: how far under the frame rate, and how far apart, in pixels.
	LOGOS_DOWN = 28,
	LOGOS_APART = 12,
	// A texture starts on 4 KB (xsdk/texture.h).
	TEXTURE_ALIGN_BYTES = 4096,
	// The tiles made into textures in one frame: each takes the drawing thread a millisecond or two.
	TILES_TAKEN_A_FRAME = 3,
	// The forecast's maps made into textures in one frame, and how many frames a field's textures are left alone
	// after they were last drawn, before newer maps go into them: the GPU may still be reading them.
	MAPS_TAKEN_A_FRAME = 2,
	FIELD_REST_FRAMES = 4,
	// The hardware thread the night map is decoded on, while the drawing thread decodes the day map (threads.h).
	DECODE_THREAD = 0,
	// The clouds' check: the frames timed for each view, the level of the map whose texels, most of a degree, say
	// what the map holds about a place, how many places it looks at each way from the middle one, the latitudes
	// and the longitudes of each it chooses its view from, the pixel of the frame's corner it reads, and the cover,
	// of 255, a covered place has at least and a clear one at most.
	CHECK_TIMED_FRAMES = 4,
	CHECK_MAP_LEVEL = 3,
	CHECK_REACH = 6,
	CHECK_LATITUDES = 3,
	CHECK_LONGITUDES = 12,
	CHECK_CORNER = 4,
	CHECK_COVERED = 128,
	CHECK_LEFT_CLEAR = 40,
};

// The shaders' constants are set as whole blocks below; a block that changes shape must change here too.
_Static_assert(TILE_VERT_PUSH_REGISTERS == 11, "tile.vert's push constants are one mat4 and seven vec4");
_Static_assert(GLOBE_FRAG_PUSH_REGISTERS == 5, "globe.frag's push constants are five vec4");
_Static_assert(ATMO_VERT_PUSH_REGISTERS == 3, "atmo.vert's push constants are three vec4");
_Static_assert(ATMO_FRAG_PUSH_REGISTERS == 3, "atmo.frag's push constants are three vec4");
_Static_assert(STAR_VERT_PUSH_REGISTERS == 4, "star.vert's push constants are one mat4");
_Static_assert(BAR_VERT_PUSH_REGISTERS == 1 && BAR_FRAG_PUSH_REGISTERS == 1, "the bar's shaders take a vec4 each");
_Static_assert(TIMELINE_FRAG_PUSH_REGISTERS == 2, "the timeline's shader takes two vec4");
_Static_assert(PANEL_FRAG_PUSH_REGISTERS == 3, "panel.frag takes three vec4");
_Static_assert(FEED_FRAG_PUSH_REGISTERS == 2, "feed.frag takes two vec4");
_Static_assert(CLOUD_FRAG_PUSH_REGISTERS * 4 == CLOUDS_CONSTANTS, "cloud.frag's push constants are clouds.h's");
_Static_assert(OVER_FRAG_PUSH_REGISTERS == 1, "over.frag's push constants are one vec4");
_Static_assert(TILE_MESH_BYTES % 4 == 0 && TILE_INDICES_OFFSET_BYTES % 4 == 0,
	"streams and index lists start on 4 bytes");

// A frame of the clouds' own is cleared to this: no colour and no cover.
static const uint32_t NO_CLOUD_ARGB = 0x00000000;
// The sizes the clouds' frame may be, the largest first, a quarter of a 1280x720 frame's pixels: it is made the
// largest that the GPU draws a frame's clouds into within this many milliseconds, or else the smallest.
enum { CLOUDS_SIZE_COUNT = 4 };
static const uint16_t CLOUDS_SIZES[CLOUDS_SIZE_COUNT][2] = {
	{ GLOBE_CLOUDS_WIDTH, GLOBE_CLOUDS_HEIGHT },
	{ 560, 315 },
	{ 480, 270 },
	{ 400, 225 },
};
static const float CLOUDS_BUDGET_MS = 6.5f;
// The clouds fade in over this long once their map has arrived.
static const float CLOUD_FADE_SECONDS = 2.5f;
// The clouds' check looks from this far out, at places this far apart, and takes the map about each of them from
// this far off it; a place counts as clear only if the map is no more than the value for clear sky, and as
// thick with cloud from this value up, over half the way from clear to full, where the shader draws a cover of
// nine tenths straight down. Its views are from over latitudes this far apart. The frames it times from inside
// the layer are from this height, tipped this far up.
static const float CHECK_ALTITUDE = 2.2f;
static const float CHECK_STEP = 6.0f * APP_DEGREES;
static const float CHECK_ABOUT = 1.5f * APP_DEGREES;
static const float CHECK_THICK = 0.55f;
static const float CHECK_LATITUDES_APART = 35.0f * APP_DEGREES;
static const float CHECK_INSIDE_ALTITUDE = 0.002f;
static const float CHECK_INSIDE_TILT = 70.0f * APP_DEGREES;
// The air's glow.
static const float AIR_STRENGTH = 0.95f;
// How much darker the frame's corners are than its middle (vignette.frag).
static const float VIGNETTE_CORNER = 0.24f;
// The borders' ribbons take the indices of as many as a draw reaches, after their vertices.
enum {
	LINE_INDICES_BYTES = ATLAS_DRAW_RIBBONS * ATLAS_RIBBON_INDICES * 2,
};
_Static_assert(LINE_VERT_PUSH_REGISTERS * 4 == ATLAS_VERTEX_CONSTANTS, "line.vert takes a mat4 and four vec4");
_Static_assert(LINE_FRAG_PUSH_REGISTERS * 4 == ATLAS_PIXEL_CONSTANTS, "line.frag takes two vec4");
_Static_assert(ROAD_VERT_PUSH_REGISTERS * 4 == ROADS_VERTEX_CONSTANTS, "road.vert takes a mat4 and two vec4");
_Static_assert(ROAD_FRAG_PUSH_REGISTERS * 4 == ROADS_PIXEL_CONSTANTS, "road.frag takes three vec4");
_Static_assert(ROADS_RIBBON_BYTES == 4 * ATLAS_VERTEX_BYTES, "a road's ribbon has a border's layout");
_Static_assert(ATLAS_VERTEX_BYTES == 28, "line_layout is of a vec3 and a vec4");
_Static_assert(LINE_INDICES_BYTES % 4 == 0, "GPU memory is written a word at a time");
// The lines of where the street's photographs are: half their width, in pixels; how much of them shows through
// what stands in front; and by what share their depths are nearer than the ground's, so a line a little under
// the ground as the GPU has it, as the heights it lies at are rougher than the mesh, still shows.
static const float ROADS_HALF_WIDTH = 3.2f;
static const float ROADS_THROUGH = 0.2f;
static const float ROADS_NEARER = 0.03f;
// How much of the clouds is taken away under a field of the forecast shown in full, so the field can be read.
static const float CLOUDS_LOST_UNDER_FIELD = 0.6f;
// Greenwich's sidereal time at the start of 2000 January 1, 12:00 UTC, in turns, and how far the stars turn a day.
static const double SIDEREAL_TURNS_AT_J2000 = 18.697374558 / 24.0;
static const double SIDEREAL_TURNS_A_DAY = 24.06570982441908 / 24.0;
static const double J2000_UNIX_SECONDS = 946728000.0;

// The vertex shaders' inputs, by location: 0 a position, 1 a colour, 2 the first texture coordinates.
static const XsdkVertexElement tile_layout[] = {
	{ .usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_FLOAT3, .offset_bytes = 0 },
	{ .usage = XSDK_USAGE_TEXCOORD, .format = XSDK_VERTEX_FLOAT4, .offset_bytes = TILE_ANGLES_OFFSET_BYTES },
	{ .usage = XSDK_USAGE_TEXCOORD, .usage_index = 1, .format = XSDK_VERTEX_SHORT4, .stream = 1 },
};
static const XsdkVertexElement star_layout[] = {
	{ .usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_FLOAT3, .offset_bytes = 0 },
	{ .usage = XSDK_USAGE_COLOR, .format = XSDK_VERTEX_FLOAT4, .offset_bytes = STAR_COLOR_OFFSET_BYTES },
};
static const XsdkVertexElement line_layout[] = {
	{ .usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_FLOAT3, .offset_bytes = 0 },
	{ .usage = XSDK_USAGE_TEXCOORD, .format = XSDK_VERTEX_FLOAT4, .offset_bytes = 12 },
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
	XsdkShader *shader, const XsdkVertexElement *elements, uint32_t count, const uint32_t *strides, const char *name)
{
	const NTSTATUS status = xsdk_shader_set_vertex_layout(shader, elements, count, strides);
	if (!NT_SUCCESS(status))
		app_log("globe: xsdk_shader_set_vertex_layout failed for %s: 0x%08X", name, (unsigned)status);
	return NT_SUCCESS(status);
}

static bool make_shaders(Globe *globe)
{
	return load_shader(&globe->tile_vertex, &tile_vert, "tile.vert") &&
		load_shader(&globe->globe_pixel, &globe_frag, "globe.frag") &&
		load_shader(&globe->atmo_vertex, &atmo_vert, "atmo.vert") &&
		load_shader(&globe->atmo_pixel, &atmo_frag, "atmo.frag") &&
		load_shader(&globe->star_vertex, &star_vert, "star.vert") &&
		load_shader(&globe->star_pixel, &star_frag, "star.frag") &&
		load_shader(&globe->bar_vertex, &bar_vert, "bar.vert") &&
		load_shader(&globe->bar_pixel, &bar_frag, "bar.frag") &&
		load_shader(&globe->cloud_pixel, &cloud_frag, "cloud.frag") &&
		load_shader(&globe->over_pixel, &over_frag, "over.frag") &&
		load_shader(&globe->vignette_pixel, &vignette_frag, "vignette.frag") &&
		load_shader(&globe->timeline_pixel, &timeline_frag, "timeline.frag") &&
		load_shader(&globe->panel_pixel, &panel_frag, "panel.frag") &&
		load_shader(&globe->feed_pixel, &feed_frag, "feed.frag") &&
		load_shader(&globe->line_vertex, &line_vert, "line.vert") &&
		load_shader(&globe->line_pixel, &line_frag, "line.frag") &&
		load_shader(&globe->road_vertex, &road_vert, "road.vert") &&
		load_shader(&globe->road_pixel, &road_frag, "road.frag") &&
		set_layout(&globe->road_vertex, line_layout, 2, (const uint32_t[]){ ATLAS_VERTEX_BYTES }, "road.vert") &&
		set_layout(&globe->tile_vertex, tile_layout, 3, (const uint32_t[]){ TILE_STRIDE_BYTES, RELIEF_STRIDE_BYTES },
			"tile.vert") &&
		set_layout(&globe->atmo_vertex, quad_layout, 1, (const uint32_t[]){ QUAD_STRIDE_BYTES }, "atmo.vert") &&
		set_layout(&globe->star_vertex, star_layout, 2, (const uint32_t[]){ STAR_STRIDE_BYTES }, "star.vert") &&
		set_layout(&globe->bar_vertex, quad_layout, 1, (const uint32_t[]){ QUAD_STRIDE_BYTES }, "bar.vert") &&
		set_layout(&globe->line_vertex, line_layout, 2, (const uint32_t[]){ ATLAS_VERTEX_BYTES }, "line.vert");
}

static bool make_meshes(Globe *globe)
{
	globe->tile_meshes = xsdk_gpu_alloc(TILE_INDICES_OFFSET_BYTES + TILE_INDICES_BYTES);
	globe->star_vertices = xsdk_gpu_alloc(STAR_VERTICES_BYTES);
	globe->quad_vertices = xsdk_gpu_alloc(QUAD_VERTICES_BYTES);
	globe->relief_memory = xsdk_gpu_alloc(RELIEF_MEMORY_BYTES);
	float (*const patch)[TILE_VERTEX_FLOATS] = malloc(TILE_MESH_BYTES);
	uint16_t *const indices = malloc(TILE_INDICES_BYTES);
	float (*const stars)[STAR_VERTEX_FLOATS] = malloc(STAR_VERTICES_BYTES);
	const bool got = globe->tile_meshes && globe->star_vertices && globe->quad_vertices && globe->relief_memory &&
		patch && indices && stars;
	if (got) {
		for (uint32_t level = 0; level < TILE_MESH_LEVELS; level++) {
			tile_grid_vertices(TILE_Z_MIN + level, patch);
			write_gpu(globe->tile_meshes + level * (TILE_MESH_BYTES / 4), patch, TILE_MESH_BYTES);
		}
		tile_grid_indices(indices);
		write_gpu(globe->tile_meshes + TILE_INDICES_OFFSET_BYTES / 4, indices, TILE_INDICES_BYTES);
		mesh_stars(stars);
		write_gpu(globe->star_vertices, stars, STAR_VERTICES_BYTES);
		// The frame's corners in clip space, as a strip.
		static const float quad[QUAD_VERTICES][2] = { { -1, -1 }, { 1, -1 }, { -1, 1 }, { 1, 1 } };
		write_gpu(globe->quad_vertices, quad, QUAD_VERTICES_BYTES);
		// The relief of no height, before the others.
		for (uint32_t i = 0; i < TERRAIN_RELIEF_WORDS; i++)
			globe->relief_memory[i] = 0;
		xsdk_gpu_invalidate(xsdk_gpu_address(globe->relief_memory), TERRAIN_RELIEF_BYTES);
	} else {
		app_log("globe: no memory for the meshes");
	}
	free(stars);
	free(indices);
	free(patch);
	return got;
}

// The borders as ribbons, and after them the indices of as many ribbons as a draw takes, in one block of GPU
// memory. Without them the globe still shows: the reason is logged.
static void make_borders(Globe *globe)
{
	Atlas *const atlas = &globe->atlas;
	if (!atlas_open(atlas, asset_atlas.bytes, asset_atlas.size_bytes) || atlas->ribbon_count == 0) {
		app_log("globe: the atlas built in can't be read, so there are no borders and no names");
		return;
	}
	const uint32_t vertices_bytes = atlas->ribbon_count * ATLAS_RIBBON_BYTES;
	float (*const vertices)[ATLAS_VERTEX_FLOATS] = malloc(vertices_bytes);
	uint16_t *const indices = malloc(LINE_INDICES_BYTES);
	globe->line_memory = xsdk_gpu_alloc(vertices_bytes + LINE_INDICES_BYTES);
	if (vertices && indices && globe->line_memory) {
		atlas_ribbons(atlas, vertices);
		atlas_ribbon_indices(indices, ATLAS_DRAW_RIBBONS);
		write_gpu(globe->line_memory, vertices, vertices_bytes);
		write_gpu(globe->line_memory + vertices_bytes / 4, indices, LINE_INDICES_BYTES);
		app_log("globe: the borders are %u ribbons, %u of them the finest, in %u KB, and %u places have names",
			(unsigned)atlas->ribbon_count, (unsigned)(atlas->level_first[1] - atlas->level_first[0]),
			(unsigned)((vertices_bytes + LINE_INDICES_BYTES) / 1024), (unsigned)atlas->place_count);
	} else {
		app_log("globe: no memory for the borders' %u ribbons", (unsigned)atlas->ribbon_count);
		if (globe->line_memory)
			xsdk_gpu_free(globe->line_memory);
		globe->line_memory = NULL;
	}
	free(indices);
	free(vertices);
}

// The textures the tiles are made into, all alike, their memory in a few blocks.
static bool make_tile_textures(Globe *globe)
{
	XsdkTexture first;
	const NTSTATUS status =
		xsdk_texture_init(&first, XSDK_FORMAT_A8R8G8B8, TILE_PIXELS, TILE_PIXELS, TILE_LEVELS, true);
	if (!NT_SUCCESS(status)) {
		app_log("globe: xsdk_texture_init failed for the tile textures: 0x%08X", (unsigned)status);
		return false;
	}
	const uint32_t slot_bytes = (first.size_bytes + TEXTURE_ALIGN_BYTES - 1) / TEXTURE_ALIGN_BYTES * TEXTURE_ALIGN_BYTES;
	for (uint32_t block = 0; block < GLOBE_TILE_BLOCKS; block++) {
		globe->tile_memory[block] = xsdk_gpu_alloc(slot_bytes * GLOBE_TILE_BLOCK_SLOTS);
		if (!globe->tile_memory[block]) {
			app_log("globe: no memory for tile textures, block %u of %u, %u bytes each", (unsigned)block,
				(unsigned)GLOBE_TILE_BLOCKS, (unsigned)(slot_bytes * GLOBE_TILE_BLOCK_SLOTS));
			return false;
		}
		for (uint32_t i = 0; i < GLOBE_TILE_BLOCK_SLOTS; i++) {
			XsdkTexture *const texture = &globe->tile_textures[block * GLOBE_TILE_BLOCK_SLOTS + i];
			*texture = first;
			xsdk_texture_attach(texture, globe->tile_memory[block] + i * (slot_bytes / 4));
		}
	}
	app_log("globe: %u tile textures of %u bytes each", (unsigned)TILE_SLOTS, (unsigned)slot_bytes);
	return true;
}

// The textures the forecast's maps are made into, all alike, their memory in one block: a byte a pixel.
static bool make_field_textures(Globe *globe)
{
	XsdkTexture first;
	const NTSTATUS status = xsdk_texture_init(
		&first, XSDK_FORMAT_R8, FORECAST_MAP_WIDTH, FORECAST_MAP_HEIGHT, FORECAST_MAP_LEVELS, true);
	if (!NT_SUCCESS(status)) {
		app_log("globe: xsdk_texture_init failed for the forecast's textures: 0x%08X", (unsigned)status);
		return false;
	}
	const uint32_t slot_bytes = (first.size_bytes + TEXTURE_ALIGN_BYTES - 1) / TEXTURE_ALIGN_BYTES * TEXTURE_ALIGN_BYTES;
	globe->field_memory = xsdk_gpu_alloc(slot_bytes * FIELD_TEXTURES);
	if (!globe->field_memory) {
		app_log("globe: no memory for the forecast's %u textures of %u bytes each", (unsigned)FIELD_TEXTURES,
			(unsigned)slot_bytes);
		return false;
	}
	for (uint32_t i = 0; i < FIELD_TEXTURES; i++) {
		XsdkTexture *const texture = &globe->field_textures[i / FORECAST_STEPS][i % FORECAST_STEPS];
		*texture = first;
		xsdk_texture_attach(texture, globe->field_memory + i * (slot_bytes / 4));
	}
	return true;
}

// The forecast's colours: each field's from its least value at the left to its most at the right, in a band of rows.
static bool make_ramp(Globe *globe)
{
	static uint32_t ramp[GLOBE_RAMP_BANDS * GLOBE_RAMP_BAND_ROWS][FORECAST_RAMP_SIZE];
	for (uint32_t band = 0; band < GLOBE_RAMP_BANDS; band++) {
		// The band to spare repeats the last field's.
		const ForecastField field = band < FORECAST_FIELDS ? (ForecastField)band : (ForecastField)(FORECAST_FIELDS - 1);
		forecast_ramp(field, ramp[band * GLOBE_RAMP_BAND_ROWS]);
		for (uint32_t row = 1; row < GLOBE_RAMP_BAND_ROWS; row++)
			memcpy(ramp[band * GLOBE_RAMP_BAND_ROWS + row], ramp[band * GLOBE_RAMP_BAND_ROWS], sizeof ramp[0]);
	}
	const NTSTATUS status = xsdk_texture_create(
		&globe->ramp, XSDK_FORMAT_A8R8G8B8, FORECAST_RAMP_SIZE, GLOBE_RAMP_BANDS * GLOBE_RAMP_BAND_ROWS, 1, true);
	if (!NT_SUCCESS(status)) {
		app_log("globe: xsdk_texture_create failed for the forecast's colours: 0x%08X", (unsigned)status);
		return false;
	}
	xsdk_texture_upload(&globe->ramp, 0, ramp, sizeof ramp[0]);
	xsdk_gpu_invalidate(globe->ramp.address, globe->ramp.size_bytes);
	return true;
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
	// Whether it decodes on a thread of its own, which then moves off the drawing thread's core.
	bool on_thread;
	double seconds;
} MapLoad;

static void *decode_map(void *context)
{
	MapLoad *const load = context;
	if (load->on_thread)
		threads_move(DECODE_THREAD, "the night map's decoding");
	const double start = seconds_now();
	load->decoded = image_decode(&load->image, load->asset->bytes, load->asset->size_bytes, load->name);
	load->seconds = seconds_now() - start;
	return NULL;
}

// Decodes the day and night maps, each on a core of its own, then makes their textures on this thread, the GPU's.
static bool load_maps(Globe *globe)
{
	MapLoad day = { .asset = &asset_earth_day, .name = "the day map" };
	MapLoad night = { .asset = &asset_earth_night, .name = "the night map", .on_thread = true };
	pthread_t night_thread;
	const bool threaded = pthread_create(&night_thread, NULL, decode_map, &night) == 0;
	decode_map(&day);
	if (threaded) {
		pthread_join(night_thread, NULL);
	} else {
		night.on_thread = false;
		decode_map(&night);
	}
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

// The clouds' map as a cube texture; with no cube, a small one of clear sky, for until the clouds arrive.
// The two cubes the forecast model's clouds are written to, a moment's map at a time (globe_set_cast).
static bool make_cast_textures(Globe *globe)
{
	for (uint32_t i = 0; i < 2; i++) {
		XsdkTexture *const texture = &globe->cast[i];
		const NTSTATUS status =
			xsdk_texture_init_cube(texture, XSDK_FORMAT_R8, CLOUDCAST_FACE_SIZE, CLOUDCAST_FACE_LEVELS);
		volatile uint32_t *const texels = NT_SUCCESS(status) ? xsdk_gpu_alloc(texture->size_bytes) : NULL;
		if (!texels) {
			app_log("globe: no cube texture for the forecast model's clouds, %u texels a side: 0x%08X",
				(unsigned)CLOUDCAST_FACE_SIZE, (unsigned)status);
			return false;
		}
		xsdk_texture_attach(texture, texels);
	}
	return true;
}

static bool make_cover_texture(XsdkTexture *texture, const CloudsCube *cube)
{
	static const uint8_t clear_sky[CLEAR_SKY_SIZE * CLEAR_SKY_SIZE];
	const uint32_t size = cube ? CLOUDS_FACE_SIZE : CLEAR_SKY_SIZE;
	const uint32_t levels = cube ? CLOUDS_FACE_LEVELS : 1;
	const NTSTATUS status = xsdk_texture_init_cube(texture, XSDK_FORMAT_R8, size, levels);
	volatile uint32_t *const texels = NT_SUCCESS(status) ? xsdk_gpu_alloc(texture->size_bytes) : NULL;
	if (!texels) {
		app_log("globe: no cube texture for the clouds, %u texels a side with %u levels: 0x%08X", (unsigned)size,
			(unsigned)levels, (unsigned)status);
		return false;
	}
	xsdk_texture_attach(texture, texels);
	for (uint32_t level = 0; level < levels; level++) {
		const uint32_t side = size >> level;
		for (uint32_t face = 0; face < CLOUDS_FACES; face++) {
			const uint8_t *const data = cube ? cube->levels[level] + (size_t)face * side * side : clear_sky;
			xsdk_texture_upload_slice_rows(texture, level, face, 0, side, data, side);
		}
	}
	xsdk_gpu_invalidate(texture->address, texture->size_bytes);
	return true;
}

// The noise that gives the clouds their billows, as a texture with depth.
static bool make_noise(Globe *globe)
{
	const uint32_t side = CLOUDS_NOISE_SIZE;
	uint8_t *const values = malloc((size_t)side * side * side);
	const NTSTATUS status = xsdk_texture_init_3d(&globe->noise, XSDK_FORMAT_R8, side, side, side);
	volatile uint32_t *const texels = values && NT_SUCCESS(status) ? xsdk_gpu_alloc(globe->noise.size_bytes) : NULL;
	if (!texels) {
		app_log("globe: no texture for the clouds' noise, %u a side: 0x%08X", (unsigned)side, (unsigned)status);
		free(values);
		return false;
	}
	xsdk_texture_attach(&globe->noise, texels);
	const double start = seconds_now();
	clouds_noise(values);
	// Its middle value, which the ground's grain is measured from (earth.frag).
	uint64_t sum = 0;
	for (size_t i = 0; i < (size_t)side * side * side; i++)
		sum += values[i];
	globe->noise_middle = (float)sum / ((float)side * (float)side * (float)side * 255.0f);
	for (uint32_t slice = 0; slice < side; slice++)
		xsdk_texture_upload_slice_rows(&globe->noise, 0, slice, 0, side, values + (size_t)slice * side * side, side);
	xsdk_gpu_invalidate(globe->noise.address, globe->noise.size_bytes);
	free(values);
	app_log("globe: the clouds' noise, %u a side, made in %.2f s, its middle value %.3f", (unsigned)side,
		seconds_now() - start, (double)globe->noise_middle);
	return true;
}

// The clouds' frame as the draws' target: its colour past the display's frame in eDRAM, then its depth, which nothing
// is drawn to.
static void set_clouds_target(const Globe *globe)
{
	xsdk_gpu_set_target_at(
		globe->clouds_width, globe->clouds_height, globe->clouds_tile, globe->clouds_tile + globe->clouds_tiles);
}

// Makes the clouds' frame a texture, and clears the frame's colour in eDRAM to no cloud at all for the next. Its
// depth is left alone.
static void resolve_clouds(const Globe *globe)
{
	xsdk_gpu_set_resolve_clears(true, false);
	xsdk_gpu_resolve_texture(&globe->clouds_frame, NO_CLOUD_ARGB);
	xsdk_gpu_set_resolve_clears(true, true);
}

// Makes the clouds' frame this size, in place of the one there is, if any: its texture, and its tiles of eDRAM
// cleared. The GPU must be done with the old one.
static bool size_clouds_frame(Globe *globe, uint32_t width, uint32_t height)
{
	if (globe->clouds_tiles)
		xsdk_texture_free(&globe->clouds_frame);
	globe->clouds_tiles = 0;
	const NTSTATUS status = xsdk_texture_create(&globe->clouds_frame, XSDK_FORMAT_A8R8G8B8, width, height, 1, true);
	if (!NT_SUCCESS(status)) {
		app_log("globe: xsdk_texture_create failed for the clouds' frame: 0x%08X", (unsigned)status);
		return false;
	}
	globe->clouds_width = width;
	globe->clouds_height = height;
	globe->clouds_tiles = xsdk_gpu_target_tiles(width, height);
	// eDRAM holds whatever was drawn there last until a resolve clears it.
	set_clouds_target(globe);
	resolve_clouds(globe);
	app_log("globe: the clouds' frame is %ux%u, in eDRAM's tiles %u to %u", (unsigned)width, (unsigned)height,
		(unsigned)globe->clouds_tile, (unsigned)(globe->clouds_tile + 2 * globe->clouds_tiles - 1));
	return true;
}

bool globe_make_clouds_frame(Globe *globe, uint32_t width, uint32_t height)
{
	// The display's frame takes eDRAM's first tiles, for its colour and as many again for its depth.
	const uint32_t first = 2 * xsdk_gpu_target_tiles(width, height);
	const uint32_t tiles = xsdk_gpu_target_tiles(CLOUDS_SIZES[0][0], CLOUDS_SIZES[0][1]);
	if (first + 2 * tiles > XSDK_EDRAM_TILES) {
		app_log("globe: eDRAM has no room for the clouds' frame past a %ux%u display's %u tiles: no clouds are drawn",
			(unsigned)width, (unsigned)height, (unsigned)first);
		return true;
	}
	globe->clouds_tile = first;
	return size_clouds_frame(globe, CLOUDS_SIZES[0][0], CLOUDS_SIZES[0][1]);
}

bool globe_create(Globe *globe, bool with_earth, bool with_street)
{
	memset(globe, 0, sizeof *globe);
	globe->with_earth = with_earth;
	tile_cache_init(&globe->cache);
	relief_cache_init(&globe->reliefs);
	// With Google's tiles the ground's own never arrive, and their textures' memory is left for Google's.
	if (!make_shaders(globe) || !make_meshes(globe) || (!with_earth && !make_tile_textures(globe)) ||
		!make_field_textures(globe) || !make_ramp(globe) || !load_maps(globe) ||
		!make_cover_texture(&globe->cover, NULL) || !make_cast_textures(globe) || !make_noise(globe))
		return false;
	make_borders(globe);
	car_draw_create(&globe->car);
	traffic_draw_create(&globe->traffic);
	minimap_draw_create(&globe->minimap);
	leaves_draw_create(&globe->fallen);
	// Before Google's blocks are taken, which take what memory is left over (earth_draw.c).
	aircraft_draw_create(&globe->aircraft);
	hangar_draw_create(&globe->hangar);
	cams_draw_create(&globe->cams);
	if (with_street) {
		street_draw_create(&globe->street);
		(void)roads_draw_start(&globe->roads);
	}
	// Without its buildings, or without Google's tiles, the globe still shows: the reason is logged.
	if (with_earth)
		earth_draw_create(&globe->earth);
	else
		city_draw_create(&globe->city);
	if (!globe->day_small.argb) {
		app_log("globe: the day map has no level %u wide for the check", (unsigned)SMALL_WIDTH);
		return false;
	}

	// The maps wrap round the Earth and stop at the poles; a tile stops at its edges.
	XsdkSampler sampler = {
		.mag_filter = XSDK_FILTER_LINEAR,
		.min_filter = XSDK_FILTER_LINEAR,
		.mip_filter = XSDK_FILTER_LINEAR,
		.address_u = XSDK_ADDRESS_WRAP,
		.address_v = XSDK_ADDRESS_CLAMP,
		.max_anisotropy = MAX_ANISOTROPY,
	};
	xsdk_texture_sampler_state(&globe->map_sampler, &sampler);
	sampler.address_u = XSDK_ADDRESS_CLAMP;
	xsdk_texture_sampler_state(&globe->tile_sampler, &sampler);
	// The colours are read by value across and by field down, and stop at their ends.
	const XsdkSampler ramp_sampler = {
		.mag_filter = XSDK_FILTER_LINEAR,
		.min_filter = XSDK_FILTER_LINEAR,
		.mip_filter = XSDK_FILTER_POINT,
		.address_u = XSDK_ADDRESS_CLAMP,
		.address_v = XSDK_ADDRESS_CLAMP,
	};
	xsdk_texture_sampler_state(&globe->ramp_sampler, &ramp_sampler);
	// The clouds' cube is read by direction and at the level the shader asks for; the noise repeats every way; and
	// the clouds' frame stops at its edges.
	const XsdkSampler cover_sampler = {
		.mag_filter = XSDK_FILTER_LINEAR,
		.min_filter = XSDK_FILTER_LINEAR,
		.mip_filter = XSDK_FILTER_LINEAR,
		.address_u = XSDK_ADDRESS_CLAMP,
		.address_v = XSDK_ADDRESS_CLAMP,
		.address_w = XSDK_ADDRESS_CLAMP,
	};
	xsdk_texture_sampler_state(&globe->cover_sampler, &cover_sampler);
	const XsdkSampler noise_sampler = {
		.mag_filter = XSDK_FILTER_LINEAR,
		.min_filter = XSDK_FILTER_LINEAR,
		.mip_filter = XSDK_FILTER_POINT,
		.address_u = XSDK_ADDRESS_WRAP,
		.address_v = XSDK_ADDRESS_WRAP,
		.address_w = XSDK_ADDRESS_WRAP,
	};
	xsdk_texture_sampler_state(&globe->noise_sampler, &noise_sampler);
	xsdk_texture_sampler_state(&globe->frame_sampler, &ramp_sampler);
	const XsdkDepthStencil depth_on = {
		.depth_test = true,
		.depth_write = true,
		.depth_compare = XSDK_COMPARE_LESS_EQUAL,
	};
	xsdk_gpu_depth_stencil_state(&globe->depth_on, &depth_on);
	const XsdkDepthStencil depth_off = {
		.depth_test = false,
		.depth_write = false,
		.depth_compare = XSDK_COMPARE_ALWAYS,
	};
	xsdk_gpu_depth_stencil_state(&globe->depth_off, &depth_off);
	// What is drawn over the ground and hidden by what stands in front of it.
	const XsdkDepthStencil depth_read = {
		.depth_test = true,
		.depth_write = false,
		.depth_compare = XSDK_COMPARE_LESS_EQUAL,
	};
	xsdk_gpu_depth_stencil_state(&globe->depth_read, &depth_read);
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
	const XsdkBlend over = {
		.color_source = XSDK_BLEND_ONE,
		.color_dest = XSDK_BLEND_ZERO,
		.color_op = XSDK_BLEND_OP_ADD,
		.alpha_source = XSDK_BLEND_ONE,
		.alpha_dest = XSDK_BLEND_ZERO,
		.alpha_op = XSDK_BLEND_OP_ADD,
		.write_mask = XSDK_WRITE_ALL,
	};
	xsdk_gpu_blend_state(&globe->blend_over, &over);
	// For a colour already multiplied by its cover: it is added to what the cover leaves of the frame.
	const XsdkBlend cover = {
		.color_source = XSDK_BLEND_ONE,
		.color_dest = XSDK_BLEND_ONE_MINUS_SRC_ALPHA,
		.color_op = XSDK_BLEND_OP_ADD,
		.alpha_source = XSDK_BLEND_ONE,
		.alpha_dest = XSDK_BLEND_ONE_MINUS_SRC_ALPHA,
		.alpha_op = XSDK_BLEND_OP_ADD,
		.write_mask = XSDK_WRITE_ALL,
	};
	xsdk_gpu_blend_state(&globe->blend_cover, &cover);
	// For a colour the frame is multiplied by.
	const XsdkBlend multiply = {
		.color_source = XSDK_BLEND_ZERO,
		.color_dest = XSDK_BLEND_SRC_COLOR,
		.color_op = XSDK_BLEND_OP_ADD,
		.alpha_source = XSDK_BLEND_ZERO,
		.alpha_dest = XSDK_BLEND_ONE,
		.alpha_op = XSDK_BLEND_OP_ADD,
		.write_mask = XSDK_WRITE_ALL,
	};
	xsdk_gpu_blend_state(&globe->blend_multiply, &multiply);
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

// A patch's texture, the sampler it is read with, and where the patch lies in it: a tile's, or the built-in map's.
static void patch_texture(const Globe *globe, TileKey key, int32_t slot, const XsdkTexture **texture,
	const XsdkSamplerState **sampler, float rect[4])
{
	const TileRect in = slot >= 0 ? tile_rect_in(key, globe->cache.slots[slot].key) : tile_rect_in_map(key);
	*texture = slot >= 0 ? &globe->tile_textures[slot] : &globe->day;
	*sampler = slot >= 0 ? &globe->tile_sampler : &globe->map_sampler;
	rect[0] = in.x;
	rect[1] = in.y;
	rect[2] = in.w;
	rect[3] = in.h;
}

// Whether a field of the forecast is painted over the frame's ground: one is chosen and all its steps are textures.
static bool field_shown(const Globe *globe, const GlobeFrame *frame)
{
	return !frame->plain && frame->field >= 0 && frame->field < FORECAST_FIELDS && frame->field_amount > 0.0f &&
		globe_field_ready(globe, (ForecastField)frame->field);
}

// A field's row of the colours' texture: the middle of its band.
static float ramp_row(int32_t field)
{
	return ((float)field + 0.5f) / GLOBE_RAMP_BANDS;
}

// The rays from the camera through the frame's corners, for the shaders that draw over the whole frame.
static void set_rays(const Camera *camera)
{
	const Vec3 right = vec3_scale(camera->right, camera->tan_half_fov_x);
	const Vec3 up = vec3_scale(camera->up, camera->tan_half_fov_y);
	const float vertex_constants[ATMO_VERT_PUSH_REGISTERS * 4] = {
		camera->forward.x, camera->forward.y, camera->forward.z, 0.0f,
		right.x, right.y, right.z, 0.0f,
		up.x, up.y, up.z, 0.0f,
	};
	xsdk_gpu_set_vertex_constants(ATMO_VERT_PUSH, vertex_constants, ATMO_VERT_PUSH_REGISTERS);
}

// How much of the clouds a frame shows, 0 to 1: none in the check's plain frames or without a frame of their own,
// and less under a field of the forecast, so the field can be read.
// The map the frame's clouds are of: the satellites', or the forecast model's of the moment shown.
static const XsdkTexture *cover_of(const Globe *globe, const GlobeFrame *frame)
{
	return frame->clouds_model && globe->has_cast ? &globe->cast[globe->cast_at] : &globe->cover;
}

static float clouds_shown(const Globe *globe, const GlobeFrame *frame)
{
	if (frame->plain || !globe->clouds_tiles)
		return 0.0f;
	const float field = field_shown(globe, frame) ? frame->field_amount : 0.0f;
	// The satellites' fade in as they arrive; the model's are the app's to fade.
	const float held = frame->clouds_model ? (globe->has_cast ? 1.0f : 0.0f) : globe->cloud_amount;
	return held * frame->clouds * (1.0f - CLOUDS_LOST_UNDER_FIELD * field);
}

// On a frame that is timed, waits for the GPU to have done all that is queued and counts the time since the
// last such wait as the pass's; with GLOBE_PASSES for the pass, only starts the count. A timed frame takes
// as long as its passes take one after another, so there is one only now and then.
static void pass_done(Globe *globe, const GlobeFrame *frame, uint32_t pass)
{
	if (!frame->timed)
		return;
	const NTSTATUS status = xsdk_gpu_wait(xsdk_gpu_fence(), FENCE_TIMEOUT_MS);
	const double now = seconds_now();
	if (NT_SUCCESS(status) && pass < GLOBE_PASSES)
		globe->pass_ms[pass] += (float)((now - globe->pass_from) * 1000.0);
	globe->pass_from = now;
}

// Draws the clouds a camera sees into their own frame, `amount` of them showing, and makes a texture of it.
// Where no ray of the frame can come to a cloud, as from a street looking down, nothing is drawn and
// the texture is left as it was: `clouds_in_frame` says whether it is this frame's.
static void draw_clouds_frame(Globe *globe, const Camera *camera, const GlobeFrame *frame, float amount)
{
	const Vec3 sun = sun_direction(frame->utc);
	CloudsLayer layer;
	clouds_layer_for(camera, &layer);
	// The model's map is on a smaller cube, which the shader's choice of its levels goes by.
	if (frame->clouds_model && globe->has_cast)
		layer.face = (float)CLOUDCAST_FACE_SIZE;
	// Only the part of the frame the layer can show in is drawn: from far out, the Earth's disc and not the space
	// about it.
	uint32_t part[4] = { 0 };
	const bool in_view = clouds_bounds(&layer, camera, globe->clouds_width, globe->clouds_height, part);
	globe->clouds_in_frame = in_view;
	memcpy(globe->clouds_part, part, sizeof globe->clouds_part);
	if (!in_view)
		return;
	set_clouds_target(globe);
	if (in_view) {
		float pixel_constants[CLOUDS_CONSTANTS];
		clouds_constants(&layer, camera, sun, amount, globe->clouds_height, pixel_constants);
		xsdk_gpu_set_scissor(part[0], part[1], part[2], part[3]);
		xsdk_gpu_set_shaders(&globe->atmo_vertex, &globe->cloud_pixel);
		xsdk_built_shader_set_literals(&atmo_vert);
		xsdk_built_shader_set_literals(&cloud_frag);
		set_rays(camera);
		xsdk_gpu_set_pixel_constants(CLOUD_FRAG_PUSH, pixel_constants, CLOUD_FRAG_PUSH_REGISTERS);
		xsdk_gpu_set_texture(CLOUD_FRAG_SAMPLER_0_0, cover_of(globe, frame), &globe->cover_sampler);
		xsdk_gpu_set_texture(CLOUD_FRAG_SAMPLER_0_1, &globe->noise, &globe->noise_sampler);
		xsdk_gpu_set_vertices(0, xsdk_gpu_address(globe->quad_vertices), QUAD_VERTICES_BYTES);
		xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_STRIP, QUAD_VERTICES);
	}
	resolve_clouds(globe);
}

void globe_draw_clouds(Globe *globe, const Camera *camera, const GlobeFrame *frame)
{
	globe->clouds_in_frame = false;
	if (frame->timed)
		memset(globe->pass_ms, 0, sizeof globe->pass_ms);
	pass_done(globe, frame, GLOBE_PASSES);
	// From the street no cloud is drawn: a photograph has its own sky.
	if (globe->street_drawn)
		return;
	const float amount = clouds_shown(globe, frame);
	if (amount > 0.0f)
		draw_clouds_frame(globe, camera, frame, amount);
	pass_done(globe, frame, GLOBE_PASS_CLOUDS);
}

// Lays the clouds' frame over the frame being drawn: what it covers of the ground and the stars, it replaces.
static void draw_clouds_over(const Globe *globe, const GlobeFrame *frame)
{
	const float whole_frame[BAR_VERT_PUSH_REGISTERS * 4] = { 0.0f, 0.0f, 1.0f, 1.0f };
	// To four readings about each pixel, half a texel of the clouds' frame off it each way: together they weigh
	// the four pixels of any square of the frame alike, whose steps cloud.frag started a quarter apart.
	const float across = 0.5f / (float)globe->clouds_width;
	const float down = 0.5f / (float)globe->clouds_height;
	const float pixel_constants[OVER_FRAG_PUSH_REGISTERS * 4] = { across, down, across, -down };
	xsdk_gpu_set_blend(&globe->blend_cover);
	xsdk_gpu_set_shaders(&globe->bar_vertex, &globe->over_pixel);
	xsdk_built_shader_set_literals(&bar_vert);
	xsdk_built_shader_set_literals(&over_frag);
	xsdk_gpu_set_vertex_constants(BAR_VERT_PUSH, whole_frame, BAR_VERT_PUSH_REGISTERS);
	xsdk_gpu_set_pixel_constants(OVER_FRAG_PUSH, pixel_constants, OVER_FRAG_PUSH_REGISTERS);
	xsdk_gpu_set_texture(OVER_FRAG_SAMPLER_0_0, &globe->clouds_frame, &globe->frame_sampler);
	// Only over the part of the frame the clouds were drawn in, with their frame's pixel to spare all round.
	const float across_by = frame->width / (float)globe->clouds_width;
	const float down_by = frame->height / (float)globe->clouds_height;
	const float left = fmaxf(((float)globe->clouds_part[0] - 1.0f) * across_by, 0.0f);
	const float top = fmaxf(((float)globe->clouds_part[1] - 1.0f) * down_by, 0.0f);
	const float right =
		fminf(((float)(globe->clouds_part[0] + globe->clouds_part[2]) + 1.0f) * across_by, frame->width);
	const float bottom =
		fminf(((float)(globe->clouds_part[1] + globe->clouds_part[3]) + 1.0f) * down_by, frame->height);
	xsdk_gpu_set_scissor((uint32_t)left, (uint32_t)top, (uint32_t)(right - left), (uint32_t)(bottom - top));
	xsdk_gpu_set_vertices(0, xsdk_gpu_address(globe->quad_vertices), QUAD_VERTICES_BYTES);
	xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_STRIP, QUAD_VERTICES);
	xsdk_gpu_set_scissor(0, 0, (uint32_t)frame->width, (uint32_t)frame->height);
}

static void draw_ground(const Globe *globe, const Camera *camera, Vec3 sun, const GlobeFrame *frame)
{
	// The forecast's field, if one shows: the maps of the steps about the frame's moment, and how far between them.
	const bool field = field_shown(globe, frame);
	const float field_amount = field ? frame->field_amount : 0.0f;
	uint32_t step = 0;
	float between = 0.0f;
	// With none, the shader still reads the three textures, and takes nothing from them.
	const XsdkTexture *field_before = &globe->night;
	const XsdkTexture *field_after = &globe->night;
	if (field) {
		const GlobeField *const held = &globe->fields[frame->field];
		(void)forecast_step_at(held->times, held->steps, (double)frame->utc, &step, &between);
		field_before = &globe->field_textures[frame->field][step];
		field_after = &globe->field_textures[frame->field][step + 1];
	}
	// The clouds' shadows fall from where the layer drawn for this height has its clouds.
	CloudsLayer layer;
	clouds_layer_for(camera, &layer);
	const float shadows = clouds_shadow(camera->height) * clouds_shown(globe, frame);
	const float low = camera_low(camera);
	const float pixel_constants[GLOBE_FRAG_PUSH_REGISTERS * 4] = {
		sun.x, sun.y, sun.z, frame->plain ? 1.0f : 0.0f,
		camera->eye.x, camera->eye.y, camera->eye.z, 0.0f,
		shadows, clouds_shadow_height(&layer), CLOUDS_CLEAR, 1.0f / (CLOUDS_FULL - CLOUDS_CLEAR),
		1.0f, camera_low(camera), 0.0f, 0.0f,
		between, field ? ramp_row(frame->field) : 0.0f, field_amount, 0.0f,
	};
	xsdk_gpu_set_depth_stencil(&globe->depth_on);
	xsdk_gpu_set_shaders(&globe->tile_vertex, &globe->globe_pixel);
	xsdk_built_shader_set_literals(&tile_vert);
	xsdk_built_shader_set_literals(&globe_frag);
	xsdk_gpu_set_pixel_constants(GLOBE_FRAG_PUSH, pixel_constants, GLOBE_FRAG_PUSH_REGISTERS);
	xsdk_gpu_set_texture(GLOBE_FRAG_SAMPLER_0_1, &globe->night, &globe->map_sampler);
	xsdk_gpu_set_texture(GLOBE_FRAG_SAMPLER_0_2, cover_of(globe, frame), &globe->cover_sampler);
	xsdk_gpu_set_texture(GLOBE_FRAG_SAMPLER_0_4, field_before, &globe->map_sampler);
	xsdk_gpu_set_texture(GLOBE_FRAG_SAMPLER_0_5, field_after, &globe->map_sampler);
	xsdk_gpu_set_texture(GLOBE_FRAG_SAMPLER_0_6, &globe->ramp, &globe->ramp_sampler);

	const uint32_t meshes = xsdk_gpu_address(globe->tile_meshes);
	const uint32_t reliefs = xsdk_gpu_address(globe->relief_memory);
	// The vertex shader's block: the matrix, then seven vec4, of which the patch's place fills two. The check's plain
	// frame is of a plain sphere.
	float vertex_constants[TILE_VERT_PUSH_REGISTERS * 4];
	memcpy(vertex_constants, camera->ground_projection.m, sizeof camera->ground_projection.m);
	const float to_sun[3] = { sun.x, sun.y, sun.z };
	float lit[TERRAIN_LIT_CONSTANTS];
	terrain_lit(to_sun, frame->plain, lit);
	memcpy(&vertex_constants[36], lit, sizeof lit);
	_Static_assert(sizeof(TilePlace) == 8 * sizeof(float), "a patch's place is two vec4");
	for (uint32_t i = 0; i < globe->patch_count; i++) {
		const TilePatch *const patch = &globe->patches[i];
		TilePlace place;
		tile_place_exact(patch->key, camera->eye_exact, &place);
		memcpy(&vertex_constants[16], &place, sizeof place);
		const TileRect in_map = tile_rect_in_map(patch->key);
		vertex_constants[24] = in_map.x;
		vertex_constants[25] = in_map.y;
		vertex_constants[26] = in_map.w;
		vertex_constants[27] = in_map.h;
		const XsdkTexture *own;
		const XsdkTexture *under;
		const XsdkSamplerState *own_sampler;
		const XsdkSamplerState *under_sampler;
		patch_texture(globe, patch->key, patch->own, &own, &own_sampler, &vertex_constants[28]);
		patch_texture(globe, patch->key, patch->under, &under, &under_sampler, &vertex_constants[32]);
		const int32_t relief = globe->patch_relief[i];
		vertex_constants[43] = relief < 0 ? globe->patch_lift[i] : 0.0f;
		xsdk_gpu_set_vertex_constants(TILE_VERT_PUSH, vertex_constants, TILE_VERT_PUSH_REGISTERS);
		const float fade[4] = { patch->fade, low, 0.0f, 0.0f };
		xsdk_gpu_set_pixel_constants(GLOBE_FRAG_PUSH + 3, fade, 1);
		xsdk_gpu_set_texture(GLOBE_FRAG_SAMPLER_0_0, own, own_sampler);
		xsdk_gpu_set_texture(GLOBE_FRAG_SAMPLER_0_3, under, under_sampler);
		xsdk_gpu_set_vertices(0, meshes + (tile_z(patch->key) - TILE_Z_MIN) * TILE_MESH_BYTES, TILE_MESH_BYTES);
		xsdk_gpu_set_vertices(1, reliefs + (uint32_t)(relief + 1) * TERRAIN_RELIEF_BYTES, TERRAIN_RELIEF_BYTES);
		xsdk_gpu_draw_indexed(XSDK_PRIMITIVE_TRIANGLE_LIST, meshes + TILE_INDICES_OFFSET_BYTES, TILE_INDICES, false);
	}
	xsdk_gpu_set_depth_stencil(&globe->depth_off);
}

static void draw_air(const Globe *globe, const Camera *camera, Vec3 sun, const GlobeFrame *frame)
{
	// Where the clouds cover the frame, they hide the air behind them: their frame says where, if it was drawn.
	CloudsLayer layer;
	clouds_layer_for(camera, &layer);
	const bool clouds = clouds_shown(globe, frame) > 0.0f && globe->clouds_in_frame;
	const float pixel_constants[ATMO_FRAG_PUSH_REGISTERS * 4] = {
		camera->eye.x, camera->eye.y, camera->eye.z, camera->height * (2.0f + camera->height),
		sun.x, sun.y, sun.z, AIR_STRENGTH,
		1.0f / frame->width, 1.0f / frame->height, clouds ? clouds_hide_air(&layer, camera->height) : 0.0f,
		0.5f * frame->width / (float)globe->clouds_width,
	};
	xsdk_gpu_set_blend(&globe->blend_add);
	xsdk_gpu_set_shaders(&globe->atmo_vertex, &globe->atmo_pixel);
	xsdk_built_shader_set_literals(&atmo_vert);
	xsdk_built_shader_set_literals(&atmo_frag);
	set_rays(camera);
	xsdk_gpu_set_pixel_constants(ATMO_FRAG_PUSH, pixel_constants, ATMO_FRAG_PUSH_REGISTERS);
	xsdk_gpu_set_texture(
		ATMO_FRAG_SAMPLER_0_0, clouds ? &globe->clouds_frame : &globe->night, &globe->frame_sampler);
	xsdk_gpu_set_vertices(0, xsdk_gpu_address(globe->quad_vertices), QUAD_VERTICES_BYTES);
	xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_STRIP, QUAD_VERTICES);
}

// The aircraft: those nearest the camera as models, each in place of its picture, and the pictures of the
// rest. The models take the frame's depth where they are, so nothing after them is hidden by the ground.
static void draw_aircraft(Globe *globe, const Camera *camera, Vec3 sun, const GlobeFrame *frame)
{
	const AircraftShown *const sky = aircraft_draw_shown(&globe->aircraft);
	const float models_within =
		hangar_draw_choose(&globe->hangar, sky, camera, frame->aircraft_now, frame->height, frame->aircraft);
	aircraft_draw(&globe->aircraft, camera, frame->aircraft_now, frame->width, frame->height, frame->aircraft,
		models_within);
	hangar_draw(&globe->hangar, sky, camera, sun, frame->width, frame->height, frame->aircraft);
}

// The frame's corners a little darker than its middle, as a lens leaves them (vignette.frag).
static void draw_vignette(const Globe *globe)
{
	const float whole_frame[BAR_VERT_PUSH_REGISTERS * 4] = { 0.0f, 0.0f, 1.0f, 1.0f };
	const float pixel_constants[VIGNETTE_FRAG_PUSH_REGISTERS * 4] = { VIGNETTE_CORNER, 0.0f, 0.0f, 0.0f };
	xsdk_gpu_set_blend(&globe->blend_multiply);
	xsdk_gpu_set_shaders(&globe->bar_vertex, &globe->vignette_pixel);
	xsdk_built_shader_set_literals(&bar_vert);
	xsdk_built_shader_set_literals(&vignette_frag);
	xsdk_gpu_set_vertex_constants(BAR_VERT_PUSH, whole_frame, BAR_VERT_PUSH_REGISTERS);
	xsdk_gpu_set_pixel_constants(VIGNETTE_FRAG_PUSH, pixel_constants, VIGNETTE_FRAG_PUSH_REGISTERS);
	xsdk_gpu_set_vertices(0, xsdk_gpu_address(globe->quad_vertices), QUAD_VERTICES_BYTES);
	xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_STRIP, QUAD_VERTICES);
}

// The borders, over the ground, the clouds and the air: lines on a map, which nothing hides but the Earth
// itself. They lie as high as the land looked at stands, so close to the ground they are on it there.
static void draw_borders(Globe *globe, const Camera *camera, const GlobeFrame *frame)
{
	globe->ribbons_drawn = 0;
	const float shown = frame->borders * atlas_borders_shown(camera->clear);
	if (!globe->line_memory || shown <= 0.0f)
		return;
	const Atlas *const atlas = &globe->atlas;
	float vertex_constants[ATLAS_VERTEX_CONSTANTS];
	// Under Google's tiles the sphere has other latitudes than a map's.
	atlas_vertex_constants(camera, globe->earth_drawn, frame->width, frame->height, vertex_constants);
	xsdk_gpu_set_depth_stencil(&globe->depth_off);
	xsdk_gpu_set_blend(&globe->blend_cover);
	xsdk_gpu_set_shaders(&globe->line_vertex, &globe->line_pixel);
	xsdk_built_shader_set_literals(&line_vert);
	xsdk_built_shader_set_literals(&line_frag);
	xsdk_gpu_set_vertex_constants(LINE_VERT_PUSH, vertex_constants, LINE_VERT_PUSH_REGISTERS);
	const uint32_t indices = xsdk_gpu_address(globe->line_memory) + atlas->ribbon_count * ATLAS_RIBBON_BYTES;
	// The level of detail for this height: its borders both sides agree on, then the others, fainter. Of each,
	// only the ribbons the view may show (atlas_runs).
	const uint32_t level = atlas_level(camera->clear);
	static AtlasRun runs[ATLAS_RUNS_MAX];
	uint32_t drawn = 0;
	for (uint32_t kind = 0; kind < ATLAS_LINE_KINDS; kind++) {
		const uint32_t run_count = atlas_runs(atlas, camera, level, kind, runs, ATLAS_RUNS_MAX);
		if (run_count == 0)
			continue;
		float pixel_constants[ATLAS_PIXEL_CONSTANTS];
		atlas_pixel_constants(kind, shown, pixel_constants);
		xsdk_gpu_set_pixel_constants(LINE_FRAG_PUSH, pixel_constants, LINE_FRAG_PUSH_REGISTERS);
		for (uint32_t run = 0; run < run_count; run++) {
			uint32_t ribbon = runs[run].first;
			const uint32_t end = ribbon + runs[run].count;
			while (ribbon < end) {
				const uint32_t count = end - ribbon < ATLAS_DRAW_RIBBONS ? end - ribbon : ATLAS_DRAW_RIBBONS;
				xsdk_gpu_set_vertices(0, xsdk_gpu_address(globe->line_memory) + ribbon * ATLAS_RIBBON_BYTES,
					count * ATLAS_RIBBON_BYTES);
				xsdk_gpu_draw_indexed(XSDK_PRIMITIVE_TRIANGLE_LIST, indices, count * ATLAS_RIBBON_INDICES, false);
				ribbon += count;
				drawn += count;
			}
		}
	}
	globe->ribbons_drawn = drawn;
}

// Draws the lines of where the street's photographs are: once through everything, faint, so a street behind a
// house is still known to have them, and once where nothing is in front, whole.
static void draw_roads(Globe *globe, const Camera *camera, const GlobeFrame *frame)
{
	RoadsDraw *const roads = &globe->roads;
	roads->drawn = 0;
	if (!roads->ready || frame->roads <= 0.0f)
		return;
	xsdk_gpu_set_blend(&globe->blend_cover);
	xsdk_gpu_set_shaders(&globe->road_vertex, &globe->road_pixel);
	xsdk_built_shader_set_literals(&road_vert);
	xsdk_built_shader_set_literals(&road_frag);
	for (uint32_t pass = 0; pass < 2; pass++) {
		xsdk_gpu_set_depth_stencil(pass == 0 ? &globe->depth_off : &globe->depth_read);
		float pixel_constants[ROADS_PIXEL_CONSTANTS];
		roads_pixel_constants(frame->roads * (pass == 0 ? ROADS_THROUGH : 1.0f), ROADS_HALF_WIDTH, pixel_constants);
		xsdk_gpu_set_pixel_constants(ROAD_FRAG_PUSH, pixel_constants, ROAD_FRAG_PUSH_REGISTERS);
		for (uint32_t place = 0; place < ROADS_TILES; place++) {
			const RoadsHeld *const held = &roads->held[place];
			if (!held->held || held->built == 0)
				continue;
			float vertex_constants[ROADS_VERTEX_CONSTANTS];
			roads_vertex_constants(camera, &held->grid, frame->width, frame->height, ROADS_HALF_WIDTH, ROADS_NEARER,
				vertex_constants);
			xsdk_gpu_set_vertex_constants(ROAD_VERT_PUSH, vertex_constants, ROAD_VERT_PUSH_REGISTERS);
			for (uint32_t first = 0; first < held->built; first += ROADS_DRAW_RIBBONS) {
				const uint32_t count =
					held->built - first < ROADS_DRAW_RIBBONS ? held->built - first : ROADS_DRAW_RIBBONS;
				xsdk_gpu_set_vertices(0,
					roads->ribbons_address + (place * ROADS_PIECES_MAX + first) * ROADS_RIBBON_BYTES,
					count * ROADS_RIBBON_BYTES);
				xsdk_gpu_draw_indexed(XSDK_PRIMITIVE_TRIANGLE_LIST, roads->indices_address,
					count * ROADS_RIBBON_INDICES, false);
				roads->drawn += pass == 1 ? count : 0;
			}
		}
	}
}

// The shown field's colours as a bar, where the frame says, for the text beside it to put numbers to.
static void draw_legend(const Globe *globe, const GlobeFrame *frame)
{
	if (!field_shown(globe, frame) || frame->legend[2] <= 0.0f)
		return;
	// From pixels, down from the top left, to clip space, up from the middle.
	const float half_width = frame->legend[2] / frame->width;
	const float half_height = frame->legend[3] / frame->height;
	const float vertex_constants[BAR_VERT_PUSH_REGISTERS * 4] = {
		frame->legend[0] / frame->width * 2.0f - 1.0f + half_width,
		1.0f - frame->legend[1] / frame->height * 2.0f - half_height,
		half_width,
		half_height,
	};
	const float pixel_constants[BAR_FRAG_PUSH_REGISTERS * 4] = { ramp_row(frame->field), 0.0f, 0.0f, 0.0f };
	xsdk_gpu_set_blend(&globe->blend_over);
	xsdk_gpu_set_shaders(&globe->bar_vertex, &globe->bar_pixel);
	xsdk_built_shader_set_literals(&bar_vert);
	xsdk_built_shader_set_literals(&bar_frag);
	xsdk_gpu_set_vertex_constants(BAR_VERT_PUSH, vertex_constants, BAR_VERT_PUSH_REGISTERS);
	xsdk_gpu_set_pixel_constants(BAR_FRAG_PUSH, pixel_constants, BAR_FRAG_PUSH_REGISTERS);
	xsdk_gpu_set_texture(BAR_FRAG_SAMPLER_0_0, &globe->ramp, &globe->ramp_sampler);
	xsdk_gpu_set_vertices(0, xsdk_gpu_address(globe->quad_vertices), QUAD_VERTICES_BYTES);
	xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_STRIP, QUAD_VERTICES);
}

// The hours the clock can show as a bar, where the frame says, for the text about it to put words to.
// A colour as a shader takes it over the frame: each part times how much of the colour shows, then that.
static void premultiplied(uint32_t argb, float colour[4])
{
	const float alpha = (float)(argb >> 24) / 255.0f;
	colour[0] = (float)((argb >> 16) & 0xFF) / 255.0f * alpha;
	colour[1] = (float)((argb >> 8) & 0xFF) / 255.0f * alpha;
	colour[2] = (float)(argb & 0xFF) / 255.0f * alpha;
	colour[3] = alpha;
}

// The app's panels, under everything else that lies over the frame.
// The picture of the camera watched (cams_draw.h), in its rectangle of the frame, over the panel under it,
// and then the panels that lie over the picture.
static void draw_feed_picture(const Globe *globe, const GlobeFrame *frame)
{
	uint32_t width = 0;
	uint32_t height = 0;
	const XsdkTexture *const picture = cams_draw_picture(&globe->cams, &width, &height);
	if (!picture || frame->feed[2] <= 0.0f || frame->feed[3] <= 0.0f || frame->feed_shown <= 0.0f)
		return;
	const float half_width = frame->feed[2] / frame->width;
	const float half_height = frame->feed[3] / frame->height;
	const float vertex_constants[BAR_VERT_PUSH_REGISTERS * 4] = {
		frame->feed[0] / frame->width * 2.0f - 1.0f + half_width,
		1.0f - frame->feed[1] / frame->height * 2.0f - half_height,
		half_width,
		half_height,
	};
	const float pixel_constants[FEED_FRAG_PUSH_REGISTERS * 4] = {
		(float)width / (float)CAMS_PICTURE_WIDTH, (float)height / (float)CAMS_PICTURE_HEIGHT,
		0.5f / (float)CAMS_PICTURE_WIDTH, 0.5f / (float)CAMS_PICTURE_HEIGHT,
		fminf(frame->feed_shown, 1.0f), 0.0f, 0.0f, 0.0f,
	};
	xsdk_gpu_set_blend(&globe->blend_cover);
	xsdk_gpu_set_shaders(&globe->bar_vertex, &globe->feed_pixel);
	xsdk_built_shader_set_literals(&bar_vert);
	xsdk_built_shader_set_literals(&feed_frag);
	xsdk_gpu_set_vertex_constants(BAR_VERT_PUSH, vertex_constants, BAR_VERT_PUSH_REGISTERS);
	xsdk_gpu_set_pixel_constants(FEED_FRAG_PUSH, pixel_constants, FEED_FRAG_PUSH_REGISTERS);
	xsdk_gpu_set_texture(FEED_FRAG_SAMPLER_0_0, picture, &globe->frame_sampler);
	xsdk_gpu_set_vertices(0, xsdk_gpu_address(globe->quad_vertices), QUAD_VERTICES_BYTES);
	xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_STRIP, QUAD_VERTICES);
}

static void draw_panel_list(const Globe *globe, const GlobeFrame *frame, const GlobePanel *panels,
	uint32_t panel_count)
{
	if (!panels || panel_count == 0)
		return;
	xsdk_gpu_set_blend(&globe->blend_cover);
	xsdk_gpu_set_shaders(&globe->bar_vertex, &globe->panel_pixel);
	xsdk_built_shader_set_literals(&bar_vert);
	xsdk_built_shader_set_literals(&panel_frag);
	xsdk_gpu_set_vertices(0, xsdk_gpu_address(globe->quad_vertices), QUAD_VERTICES_BYTES);
	for (uint32_t i = 0; i < panel_count && i < GLOBE_PANELS_MAX; i++) {
		const GlobePanel *const panel = &panels[i];
		if (panel->width <= 0.0f || panel->height <= 0.0f)
			continue;
		const float half_width = panel->width / frame->width;
		const float half_height = panel->height / frame->height;
		const float vertex_constants[BAR_VERT_PUSH_REGISTERS * 4] = {
			panel->x / frame->width * 2.0f - 1.0f + half_width,
			1.0f - panel->y / frame->height * 2.0f - half_height,
			half_width,
			half_height,
		};
		float pixel_constants[PANEL_FRAG_PUSH_REGISTERS * 4] = {
			panel->width / 2.0f, panel->height / 2.0f,
			fminf(panel->radius, fminf(panel->width, panel->height) / 2.0f), panel->edge,
		};
		premultiplied(panel->fill_argb, pixel_constants + 4);
		premultiplied(panel->edge > 0.0f ? panel->edge_argb : panel->fill_argb, pixel_constants + 8);
		xsdk_gpu_set_vertex_constants(BAR_VERT_PUSH, vertex_constants, BAR_VERT_PUSH_REGISTERS);
		xsdk_gpu_set_pixel_constants(PANEL_FRAG_PUSH, pixel_constants, PANEL_FRAG_PUSH_REGISTERS);
		xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_STRIP, QUAD_VERTICES);
	}
}

static void draw_panels(const Globe *globe, const GlobeFrame *frame)
{
	draw_panel_list(globe, frame, frame->panels, frame->panel_count);
}

static void draw_feed(const Globe *globe, const GlobeFrame *frame)
{
	draw_feed_picture(globe, frame);
	draw_panel_list(globe, frame, frame->panels_over, frame->panel_over_count);
}

static void draw_timeline(const Globe *globe, const GlobeFrame *frame)
{
	if (frame->timeline[2] <= 0.0f || frame->timeline_hours[0] <= 0.0f || frame->timeline_hours[1] <= 0.0f)
		return;
	const float half_width = frame->timeline[2] / frame->width;
	const float half_height = frame->timeline[3] / frame->height;
	const float vertex_constants[BAR_VERT_PUSH_REGISTERS * 4] = {
		frame->timeline[0] / frame->width * 2.0f - 1.0f + half_width,
		1.0f - frame->timeline[1] / frame->height * 2.0f - half_height,
		half_width,
		half_height,
	};
	const float pixel_constants[TIMELINE_FRAG_PUSH_REGISTERS * 4] = {
		frame->timeline[2], frame->timeline[3], frame->timeline_hours[0], frame->timeline_hours[1],
		frame->timeline_marks[0], frame->timeline_marks[1], frame->timeline_marks[2], frame->timeline_marks[3],
	};
	xsdk_gpu_set_blend(&globe->blend_cover);
	xsdk_gpu_set_shaders(&globe->bar_vertex, &globe->timeline_pixel);
	xsdk_built_shader_set_literals(&bar_vert);
	xsdk_built_shader_set_literals(&timeline_frag);
	xsdk_gpu_set_vertex_constants(BAR_VERT_PUSH, vertex_constants, BAR_VERT_PUSH_REGISTERS);
	xsdk_gpu_set_pixel_constants(TIMELINE_FRAG_PUSH, pixel_constants, TIMELINE_FRAG_PUSH_REGISTERS);
	xsdk_gpu_set_vertices(0, xsdk_gpu_address(globe->quad_vertices), QUAD_VERTICES_BYTES);
	xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_STRIP, QUAD_VERTICES);
}

// The forecast's maps that have been painted become textures, a couple a frame.
static void take_maps(Globe *globe, const GlobeFrame *frame)
{
	// A field that is showing is being read by the GPU, this frame and the few before it.
	if (field_shown(globe, frame))
		globe->fields[frame->field].shown_at = frame->number;
	for (uint32_t taken = 0; taken < MAPS_TAKEN_A_FRAME; taken++) {
		if (!globe->map_waiting && !weather_take(&globe->waiting_map))
			return;
		globe->map_waiting = true;
		const WeatherMap *const map = &globe->waiting_map;
		GlobeField *const field = &globe->fields[map->field];
		if (field->generation != map->generation) {
			// Newer steps: the field is hidden from this frame on, until all of them are textures.
			field->generation = map->generation;
			field->steps = map->steps;
			field->ready = 0;
		}
		if (field->shown_at != 0 && frame->number < field->shown_at + FIELD_REST_FRAMES)
			return;
		XsdkTexture *const texture = &globe->field_textures[map->field][map->step];
		for (uint32_t level = 0; level < FORECAST_MAP_LEVELS; level++)
			xsdk_texture_upload(texture, level, map->levels[level].pixels, map->levels[level].width);
		xsdk_gpu_invalidate(texture->address, texture->size_bytes);
		field->times[map->step] = map->time;
		field->ready++;
		weather_free(&globe->waiting_map);
		globe->map_waiting = false;
	}
}

// How high a tile's land stands, if its relief is held: which also counts the relief as used this frame, so
// that of a tile the view is spared stays known.
static bool relief_heights(void *context, TileKey key, float *low, float *high)
{
	Globe *const globe = context;
	const int32_t slot = relief_cache_find(&globe->reliefs, key);
	if (slot < 0)
		return false;
	ReliefSlot *const held = &globe->reliefs.slots[slot];
	held->used_frame = globe->reliefs_frame;
	*low = held->made.low;
	*high = held->made.high;
	return true;
}

// Gives each of the frame's patches its relief, makes a few of those not made yet or made of coarser heights than
// are now held, the nearest first, and asks for the tiles of heights the patches are made of.
static void plan_reliefs(Globe *globe, const TileSeen *seen, const GlobeFrame *frame)
{
	enum { NEEDS_NOTHING, NEEDS_BETTER, NEEDS_ANY };
	static uint8_t needs[TILE_PATCHES_MAX];
	static TileKey keys[TILE_PATCHES_MAX];
	static uint32_t words[TERRAIN_RELIEF_WORDS];
	const uint32_t generation = terrain_loader_generation();
	for (uint32_t i = 0; i < globe->patch_count; i++) {
		const TileKey key = globe->patches[i].key;
		keys[i] = key;
		needs[i] = NEEDS_NOTHING;
		globe->patch_relief[i] = -1;
		globe->patch_lift[i] = 0.0f;
		if (frame->plain)
			continue;
		const int32_t slot = relief_cache_find(&globe->reliefs, key);
		globe->patch_relief[i] = (int16_t)slot;
		needs[i] = NEEDS_ANY;
		if (slot >= 0) {
			ReliefSlot *const held = &globe->reliefs.slots[slot];
			held->used_frame = frame->number;
			needs[i] = NEEDS_NOTHING;
			if (held->checked != generation) {
				if (terrain_loader_coarsest(key) > held->made.coarsest)
					needs[i] = NEEDS_BETTER;
				else
					held->checked = generation;
			}
		}
	}
	for (uint32_t made = 0; made < RELIEFS_MADE_A_FRAME; made++) {
		int32_t next = -1;
		for (uint32_t i = 0; i < globe->patch_count; i++) {
			if (needs[i] == NEEDS_NOTHING)
				continue;
			if (next < 0 || needs[i] > needs[next] ||
				(needs[i] == needs[next] && seen[i].distance < seen[next].distance))
				next = (int32_t)i;
		}
		const int32_t slot = next < 0 ? -1 : relief_cache_take(&globe->reliefs, keys[next], frame->number);
		if (slot < 0)
			break;
		ReliefSlot *const held = &globe->reliefs.slots[slot];
		terrain_loader_relief(keys[next], words, &held->made);
		held->checked = generation;
		write_gpu(globe->relief_memory + (size_t)(slot + 1) * TERRAIN_RELIEF_WORDS, words, TERRAIN_RELIEF_BYTES);
		globe->patch_relief[next] = (int16_t)slot;
		needs[next] = NEEDS_NOTHING;
		globe->reliefs_made++;
	}
	// A patch still without one is drawn flat, at the height the land has at its middle.
	for (uint32_t i = 0; i < globe->patch_count; i++) {
		if (frame->plain || globe->patch_relief[i] >= 0)
			continue;
		double lat = 0.0;
		double lon = 0.0;
		tile_center(keys[i], &lat, &lon);
		globe->patch_lift[i] = terrain_loader_height(lat, lon) / (float)TERRAIN_EARTH_RADIUS_M;
	}
	if (!frame->plain) {
		TerrainKey wanted[TERRAIN_WANTED_MAX];
		terrain_loader_want(wanted, terrain_wanted(keys, globe->patch_count, wanted, TERRAIN_WANTED_MAX));
	}
}

// The logos that have arrived become textures.
static void take_logos(Globe *globe)
{
	for (uint32_t i = 0; i < EARTH_LOGOS; i++) {
		Image logo;
		if (globe->logo_width[i] != 0 || !earth_loader_take_logo(i, &logo))
			continue;
		const NTSTATUS status =
			xsdk_texture_create(&globe->logos[i], XSDK_FORMAT_A8R8G8B8, logo.width, logo.height, 1, true);
		if (NT_SUCCESS(status)) {
			xsdk_texture_upload(&globe->logos[i], 0, logo.argb, logo.width * 4);
			xsdk_gpu_invalidate(globe->logos[i].address, globe->logos[i].size_bytes);
			globe->logo_width[i] = logo.width;
			globe->logo_height[i] = logo.height;
		} else {
			app_log("globe: xsdk_texture_create failed for a logo of %ux%u: 0x%08X", (unsigned)logo.width,
				(unsigned)logo.height, (unsigned)status);
		}
		image_free(&logo);
	}
}

// Cesium's logo and Google's, at the frame's top right under the frame rate, the later to the left: their
// terms ask for them wherever Google's tiles show. A logo's colours are already multiplied by its cover.
static void draw_logos(const Globe *globe, const GlobeFrame *frame)
{
	const float no_reach[OVER_FRAG_PUSH_REGISTERS * 4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	float right = frame->width - floorf(frame->width / 20.0f);
	const float top = floorf(frame->height / 18.0f) + LOGOS_DOWN;
	for (uint32_t i = 0; i < EARTH_LOGOS; i++) {
		if (globe->logo_width[i] == 0)
			continue;
		const float width = (float)globe->logo_width[i];
		const float height = (float)globe->logo_height[i];
		// From pixels, down from the top left, to clip space, up from the middle.
		const float vertex_constants[BAR_VERT_PUSH_REGISTERS * 4] = {
			(right - width * 0.5f) / frame->width * 2.0f - 1.0f,
			1.0f - (top + height * 0.5f) / frame->height * 2.0f,
			width / frame->width,
			height / frame->height,
		};
		xsdk_gpu_set_blend(&globe->blend_cover);
		xsdk_gpu_set_shaders(&globe->bar_vertex, &globe->over_pixel);
		xsdk_built_shader_set_literals(&bar_vert);
		xsdk_built_shader_set_literals(&over_frag);
		xsdk_gpu_set_vertex_constants(BAR_VERT_PUSH, vertex_constants, BAR_VERT_PUSH_REGISTERS);
		xsdk_gpu_set_pixel_constants(OVER_FRAG_PUSH, no_reach, OVER_FRAG_PUSH_REGISTERS);
		xsdk_gpu_set_texture(OVER_FRAG_SAMPLER_0_0, &globe->logos[i], &globe->frame_sampler);
		xsdk_gpu_set_vertices(0, xsdk_gpu_address(globe->quad_vertices), QUAD_VERTICES_BYTES);
		xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_STRIP, QUAD_VERTICES);
		right -= width + LOGOS_APART;
	}
}

void globe_prepare(Globe *globe, const Camera *camera, const GlobeFrame *frame)
{
	globe->street_drawn = frame->street && globe->street.ready;
	if (globe->with_earth) {
		earth_draw_prepare(&globe->earth, frame->earth_camera ? frame->earth_camera : camera, frame->number,
			frame->height);
		take_logos(globe);
	}
	// From far out the ground stays the globe's own, and between the two heights it stays what it was.
	if (camera->height < GLOBE_EARTH_UNDER || globe->street_drawn)
		globe->earth_near = true;
	else if (camera->height > GLOBE_EARTH_OVER)
		globe->earth_near = false;
	// Google's tiles are the ground and what stands on it both, once they cover the view. A field of the forecast
	// is painted on the globe's own ground, as their terms keep other maps off them.
	globe->earth_drawn =
		globe->with_earth && !frame->plain && frame->field < 0 && globe->earth_near && earth_draw_shows(&globe->earth);
	take_maps(globe, frame);
	if (globe->earth_drawn) {
		// The globe's own ground isn't drawn then, and none of it is chosen or made.
		globe->patch_count = 0;
		globe->patches_spared = 0;
		globe->patches_sharp = 0;
		globe->finest_shown = 0;
		return;
	}
	city_draw_prepare(&globe->city, camera, frame->seconds);
	// The tiles that have arrived become textures, a few a frame. A tile with no slot to take is dropped, and is
	// asked for again if it is still wanted.
	TileLoaded loaded;
	for (uint32_t taken = 0; taken < TILES_TAKEN_A_FRAME && tile_loader_take(&loaded); taken++) {
		const double start = seconds_now();
		const int32_t slot = tile_cache_take(&globe->cache, loaded.key, frame->number, frame->seconds);
		if (slot >= 0) {
			XsdkTexture *const texture = &globe->tile_textures[slot];
			for (uint32_t level = 0; level < TILE_LEVELS; level++)
				xsdk_texture_upload(texture, level, loaded.levels[level].argb, loaded.levels[level].width * 4);
			xsdk_gpu_invalidate(texture->address, texture->size_bytes);
			globe->tiles_taken++;
		}
		tile_loader_free(&loaded);
		globe->take_seconds += seconds_now() - start;
	}

	static TileSeen seen[TILE_PATCHES_MAX];
	// Chosen for land as high as any, less those whose own is known and doesn't reach the view.
	globe->reliefs_frame = frame->number;
	globe->patches_spared = 0;
	globe->patch_count = tiles_select(camera, frame->height, frame->plain ? 0.0f : TERRAIN_HIGHEST,
		frame->plain ? NULL : relief_heights, globe, seen, TILE_PATCHES_MAX, &globe->patches_spared);
	TileKey wanted[TILE_WANTED_MAX];
	uint32_t wanted_count = 0;
	tiles_plan(&globe->cache, seen, globe->patch_count, frame->number, frame->seconds, frame->plain, globe->patches,
		wanted, &wanted_count);
	tile_loader_want(wanted, wanted_count);
	plan_reliefs(globe, seen, frame);

	globe->patches_sharp = 0;
	globe->finest_shown = 0;
	for (uint32_t i = 0; i < globe->patch_count; i++) {
		const TilePatch *const patch = &globe->patches[i];
		if (patch->own < 0)
			continue;
		const TileKey shown = globe->cache.slots[patch->own].key;
		globe->patches_sharp += shown == patch->key;
		globe->finest_shown = tile_z(shown) > globe->finest_shown ? tile_z(shown) : globe->finest_shown;
	}
}

// The car shows from within this far, in Earth radii, 800 m: from further off it is a few pixels, and
// 200,000 triangles all the same.
static const float CAR_SHOWN_WITHIN = 0.000125f;

// The traffic and the car, over the ground and whatever stands on it, which hide what of them is behind
// it. From further off than it shows as more than a few pixels the car isn't drawn. The traffic is drawn
// first, so the car's glass has it behind it; on the street's photographs there is none.
static void draw_car(Globe *globe, const Camera *camera, Vec3 sun, const GlobeFrame *frame)
{
	if (frame->traffic && !globe->street_drawn)
		traffic_draw(&globe->traffic, frame->traffic, camera, sun);
	if (!frame->car || !frame->car->placed)
		return;
	// The car is as far from the centre as its ground is high.
	const double lift = 1.0 + (double)frame->car->height / frame->car->radius_m;
	double away_squared = 0.0;
	for (int axis = 0; axis < 3; axis++) {
		const double away = frame->car->towards[axis] * lift - camera->eye_exact[axis];
		away_squared += away * away;
	}
	if (away_squared < (double)CAR_SHOWN_WITHIN * (double)CAR_SHOWN_WITHIN) {
		car_draw(&globe->car, frame->car, camera, sun);
		// The leaves on the road about it, after the car: it hides those behind it, and one in the air
		// before it shows.
		if (frame->leaves)
			leaves_draw(&globe->fallen, frame->leaves, camera, sun);
	}
}

// The little map, over everything else of the frame. Over Google's tiles its ground is those tiles, drawn
// from straight over the car; the roads and the car's mark are the app's own, over them.
static void draw_map(Globe *globe, const GlobeFrame *frame, const EarthLook *look)
{
	if (!frame->map || !globe->minimap.ready || !frame->car || !frame->car->placed)
		return;
	MinimapFrame map = *frame->map;
	map.ground = false;
	minimap_draw_under(&globe->minimap, &map);
	if (look) {
		const double lift = 1.0 + (double)frame->car->height / frame->car->radius_m;
		const EarthMapView view = {
			.place = { frame->car->towards[0] * lift, frame->car->towards[1] * lift, frame->car->towards[2] * lift },
			.heading = map.heading,
			.half = (float)(map.half_m / frame->car->radius_m),
			.x = map.x,
			.y = map.y,
			.side = map.side,
			.width = map.width,
			.height = map.height,
		};
		map.ground = earth_draw_map(&globe->earth, &view, look) > 0;
	}
	minimap_draw_over(&globe->minimap, &map);
}

void globe_take_map(Globe *globe, const MinimapWindow *window)
{
	minimap_draw_take(&globe->minimap, window);
}

void globe_draw(Globe *globe, const Camera *camera, const GlobeFrame *frame)
{
	const Vec3 sun = sun_direction(frame->utc);
	pass_done(globe, frame, GLOBE_PASSES);
	if (!frame->plain)
		draw_stars(globe, camera, frame->utc);
	CloudsLayer layer;
	clouds_layer_for(camera, &layer);
	const bool under_clouds = camera->height < layer.base;
	// From the street, the photographs of it are the ground and all that stands on it, under the air's own sky
	// where they show none. None of Google's tiles are drawn then, nor their logos, nor the clouds, which a
	// photograph has its own of.
	if (globe->street_drawn) {
		GlobeFrame clear = *frame;
		clear.clouds = 0.0f;
		draw_air(globe, camera, sun, &clear);
		const Vec3 up = vec3_normalize(camera->eye);
		const float high = sun.x * up.x + sun.y * up.y + sun.z * up.z;
		street_draw(&globe->street, camera, fminf(fmaxf(high * 4.0f + 0.3f, 0.0f), 1.0f), frame->street_from,
			frame->street_to, frame->street_arrived);
		draw_car(globe, camera, sun, frame);
		pass_done(globe, frame, GLOBE_PASS_GROUND);
		draw_vignette(globe);
		draw_panels(globe, frame);
		draw_feed(globe, frame);
		draw_timeline(globe, frame);
		draw_map(globe, frame, NULL);
		pass_done(globe, frame, GLOBE_PASS_MAP);
		return;
	}
	if (globe->earth_drawn) {
		const float shown = clouds_shown(globe, frame);
		EarthLook look = {
			.grain = &globe->noise,
			.grain_sampler = &globe->noise_sampler,
			.grain_middle = globe->noise_middle,
			.cover = cover_of(globe, frame),
			.cover_sampler = &globe->cover_sampler,
			.shadows = clouds_shadow(camera->height) * shown,
			.shadow_height = clouds_shadow_height(&layer),
			.seconds = frame->seconds,
			.pixel = 2.0f * camera->tan_half_fov_y / fmaxf(frame->height, 1.0f),
			.roads = frame->car && frame->car->placed ? frame->road_map : NULL,
			.roads_number = frame->road_map_number,
			.roads_within = (float)(EARTH_ROADS_WITHIN_M / EARTH_RADIUS_M),
		};
		if (look.roads) {
			const double lift = 1.0 + (double)frame->car->height / frame->car->radius_m;
			for (int axis = 0; axis < 3; axis++)
				look.roads_about[axis] = frame->car->towards[axis] * lift;
		}
		// From under the clouds' base the land hides whatever cloud is behind it, so it is drawn over the clouds;
		// from over it the clouds lie over the land.
		if (!under_clouds) {
			earth_draw(&globe->earth, camera, sun, &look);
			pass_done(globe, frame, GLOBE_PASS_GROUND);
			earth_draw_leaves(&globe->earth, camera, sun, &look);
			pass_done(globe, frame, GLOBE_PASS_LEAVES);
			draw_car(globe, camera, sun, frame);
			pass_done(globe, frame, GLOBE_PASS_CAR);
		}
		if (shown > 0.0f && globe->clouds_in_frame)
			draw_clouds_over(globe, frame);
		pass_done(globe, frame, GLOBE_PASS_OVER);
		if (under_clouds) {
			earth_draw(&globe->earth, camera, sun, &look);
			pass_done(globe, frame, GLOBE_PASS_GROUND);
			earth_draw_leaves(&globe->earth, camera, sun, &look);
			pass_done(globe, frame, GLOBE_PASS_LEAVES);
			draw_car(globe, camera, sun, frame);
			pass_done(globe, frame, GLOBE_PASS_CAR);
		}
		draw_air(globe, camera, sun, frame);
		draw_vignette(globe);
		pass_done(globe, frame, GLOBE_PASS_AIR);
		draw_roads(globe, camera, frame);
		draw_borders(globe, camera, frame);
		cams_draw_marks(&globe->cams, camera, frame->width, frame->height, frame->cams);
		draw_aircraft(globe, camera, sun, frame);
		draw_logos(globe, frame);
		pass_done(globe, frame, GLOBE_PASS_LINES);
		draw_panels(globe, frame);
		draw_feed(globe, frame);
		draw_timeline(globe, frame);
		draw_map(globe, frame, &look);
		pass_done(globe, frame, GLOBE_PASS_MAP);
		return;
	}
	draw_ground(globe, camera, sun, frame);
	// Buildings stand under the clouds' base. From under it they hide whatever cloud is behind them, so they are
	// drawn over the clouds; from over it the clouds lie over them as over the ground.
	if (!frame->plain && !under_clouds) {
		city_draw(&globe->city, camera, sun);
		draw_car(globe, camera, sun, frame);
	}
	pass_done(globe, frame, GLOBE_PASS_GROUND);
	if (clouds_shown(globe, frame) > 0.0f && globe->clouds_in_frame)
		draw_clouds_over(globe, frame);
	pass_done(globe, frame, GLOBE_PASS_OVER);
	if (!frame->plain && under_clouds) {
		city_draw(&globe->city, camera, sun);
		draw_car(globe, camera, sun, frame);
	}
	if (!frame->plain) {
		pass_done(globe, frame, GLOBE_PASS_GROUND);
		draw_air(globe, camera, sun, frame);
		draw_vignette(globe);
		pass_done(globe, frame, GLOBE_PASS_AIR);
		draw_roads(globe, camera, frame);
	}
	if (!frame->plain) {
		draw_borders(globe, camera, frame);
		cams_draw_marks(&globe->cams, camera, frame->width, frame->height, frame->cams);
		draw_aircraft(globe, camera, sun, frame);
	}
	draw_panels(globe, frame);
	draw_feed(globe, frame);
	draw_legend(globe, frame);
	draw_timeline(globe, frame);
	pass_done(globe, frame, GLOBE_PASS_LINES);
	if (!frame->plain)
		draw_map(globe, frame, NULL);
	pass_done(globe, frame, GLOBE_PASS_MAP);
}

void globe_set_cast(Globe *globe, const CloudcastCube *cube)
{
	const uint32_t to = globe->has_cast ? globe->cast_at ^ 1u : 0;
	XsdkTexture *const texture = &globe->cast[to];
	for (uint32_t level = 0; level < CLOUDCAST_FACE_LEVELS; level++) {
		const uint32_t side = CLOUDCAST_FACE_SIZE >> level;
		for (uint32_t face = 0; face < CLOUDCAST_FACES; face++)
			xsdk_texture_upload_slice_rows(texture, level, face, 0, side, cube->levels[level] + (size_t)face * side * side,
				side);
	}
	xsdk_gpu_invalidate(texture->address, texture->size_bytes);
	globe->cast_at = to;
	globe->has_cast = true;
}

bool globe_set_clouds(Globe *globe, const CloudsCube *clouds)
{
	XsdkTexture texture;
	if (!make_cover_texture(&texture, clouds))
		return false;
	// The frames already queued still read the old texture.
	const NTSTATUS status = xsdk_gpu_wait(xsdk_gpu_fence(), FENCE_TIMEOUT_MS);
	if (!NT_SUCCESS(status))
		app_log("globe: xsdk_gpu_wait failed before the clouds changed: 0x%08X", (unsigned)status);
	xsdk_texture_free(&globe->cover);
	globe->cover = texture;
	if (!globe->has_clouds)
		globe->cloud_amount = 0.0f;
	globe->has_clouds = true;
	return true;
}

// The milliseconds the GPU takes over one frame of clouds from a camera, from a few of them.
static float time_clouds(Globe *globe, const Camera *camera, const GlobeFrame *frame)
{
	const double start = seconds_now();
	for (uint32_t i = 0; i < CHECK_TIMED_FRAMES; i++)
		draw_clouds_frame(globe, camera, frame, 1.0f);
	const NTSTATUS status = xsdk_gpu_wait(xsdk_gpu_fence(), FENCE_TIMEOUT_MS);
	if (!NT_SUCCESS(status)) {
		app_log("globe: xsdk_gpu_wait failed while the clouds were timed: 0x%08X", (unsigned)status);
		return 0.0f;
	}
	return (float)((seconds_now() - start) * 1000.0 / CHECK_TIMED_FRAMES);
}

// What the map holds all about a place, read at a level whose texels are most of a degree: 1 where it is thick
// with cloud, -1 where it is clear, and 0 where it is neither or not the same all about.
static int32_t map_about(const CloudsCube *clouds, float lat, float lon)
{
	static const float about[5][2] = { { 0, 0 }, { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
	bool thick = true;
	bool clear = true;
	for (uint32_t i = 0; i < 5; i++) {
		const Vec3 direction = sphere_point(lat + about[i][0] * CHECK_ABOUT, lon + about[i][1] * CHECK_ABOUT);
		const float value = clouds_cube_at(clouds, direction, CHECK_MAP_LEVEL);
		thick = thick && value >= CHECK_THICK;
		clear = clear && value <= CLOUDS_CLEAR;
	}
	return thick ? 1 : clear ? -1 : 0;
}

// The fewer of the thick and of the clear places the check would look at about a latitude and longitude.
static uint32_t places_to_judge(const CloudsCube *clouds, float lat, float lon)
{
	uint32_t thick = 0;
	uint32_t clear = 0;
	for (int32_t north = -CHECK_REACH; north <= CHECK_REACH; north++) {
		for (int32_t east = -CHECK_REACH; east <= CHECK_REACH; east++) {
			const int32_t held = map_about(clouds, lat + (float)north * CHECK_STEP, lon + (float)east * CHECK_STEP);
			thick += held > 0;
			clear += held < 0;
		}
	}
	return thick < clear ? thick : clear;
}

bool globe_check_clouds(Globe *globe, const CloudsCube *clouds, time_t utc, GlobeCloudsCheck *found)
{
	memset(found, 0, sizeof *found);
	const bool largest = globe->clouds_width == GLOBE_CLOUDS_WIDTH && globe->clouds_height == GLOBE_CLOUDS_HEIGHT;
	if (!globe->clouds_tiles || !largest)
		return false;
	// From over the place, of a few round the equator and round each side's storms, with the most to judge by: both
	// thick cloud and clear sky. Over the equator alone an hour's map can have next to no cloud that is thick all
	// about a place, and the console's first map had one.
	uint32_t most = 0;
	for (uint32_t i = 0; i < CHECK_LATITUDES * CHECK_LONGITUDES; i++) {
		const float lat = ((float)(i / CHECK_LONGITUDES) - (float)(CHECK_LATITUDES / 2)) * CHECK_LATITUDES_APART;
		const float lon = (float)(i % CHECK_LONGITUDES) * (2.0f * APP_PI / CHECK_LONGITUDES) - APP_PI;
		const uint32_t places = places_to_judge(clouds, lat, lon);
		if (i == 0 || places > most) {
			most = places;
			found->lat = lat;
			found->lon = lon;
		}
	}
	const float aspect = (float)GLOBE_CLOUDS_WIDTH / GLOBE_CLOUDS_HEIGHT;
	// The satellites' clouds, under the sun of the moment.
	const GlobeFrame frame = { .utc = utc };
	Camera camera = { .lat = found->lat, .lon = found->lon, .altitude = CHECK_ALTITUDE };
	camera_update(&camera, aspect);
	draw_clouds_frame(globe, &camera, &frame, 1.0f);
	const NTSTATUS status = xsdk_gpu_wait(xsdk_gpu_fence(), FENCE_TIMEOUT_MS);
	if (!NT_SUCCESS(status)) {
		app_log("globe: xsdk_gpu_wait failed before the clouds' frame was read: 0x%08X", (unsigned)status);
		return false;
	}
	// The frame's texels come back as they would be uploaded: alpha, the cover, in each word's top byte.
	static uint32_t rows[GLOBE_CLOUDS_HEIGHT][GLOBE_CLOUDS_WIDTH];
	xsdk_texture_download_rows(&globe->clouds_frame, 0, 0, GLOBE_CLOUDS_HEIGHT, rows, sizeof rows[0]);
	found->corner = rows[CHECK_CORNER][CHECK_CORNER] >> 24;

	CloudsLayer layer;
	clouds_layer(camera.height, &layer);
	const float middle = 1.0f + (layer.base + layer.top) / 2.0f;
	for (int32_t north = -CHECK_REACH; north <= CHECK_REACH; north++) {
		for (int32_t east = -CHECK_REACH; east <= CHECK_REACH; east++) {
			const float lat = found->lat + (float)north * CHECK_STEP;
			const float lon = found->lon + (float)east * CHECK_STEP;
			const int32_t held = map_about(clouds, lat, lon);
			float x = 0.0f;
			float y = 0.0f;
			// The place is looked for half way up the layer over it.
			const Vec3 point = vec3_scale(sphere_point(lat, lon), middle);
			if (held == 0 || !camera_project(&camera, point, GLOBE_CLOUDS_WIDTH, GLOBE_CLOUDS_HEIGHT, &x, &y) ||
				x < 0.0f || y < 0.0f || x >= GLOBE_CLOUDS_WIDTH || y >= GLOBE_CLOUDS_HEIGHT)
				continue;
			const uint32_t cover = rows[(uint32_t)y][(uint32_t)x] >> 24;
			found->thick += held > 0;
			found->thick_covered += held > 0 && cover >= CHECK_COVERED;
			found->clear += held < 0;
			found->clear_left += held < 0 && cover <= CHECK_LEFT_CLEAR;
		}
	}

	found->far_ms = time_clouds(globe, &camera, &frame);
	Camera inside = {
		.lat = found->lat, .lon = found->lon, .altitude = CHECK_INSIDE_ALTITUDE, .tilt = CHECK_INSIDE_TILT,
	};
	camera_update(&inside, aspect);
	found->near_ms = time_clouds(globe, &inside, &frame);
	found->fitted_ms = fmaxf(found->far_ms, found->near_ms);
	// Over what the clouds may take of a frame, their frame is made smaller, by as much as they are over.
	uint32_t size = 0;
	while (size + 1 < CLOUDS_SIZE_COUNT &&
		found->fitted_ms * (float)(CLOUDS_SIZES[size][0] * CLOUDS_SIZES[size][1]) >
			CLOUDS_BUDGET_MS * (float)(GLOBE_CLOUDS_WIDTH * GLOBE_CLOUDS_HEIGHT))
		size++;
	if (size > 0) {
		if (!size_clouds_frame(globe, CLOUDS_SIZES[size][0], CLOUDS_SIZES[size][1]))
			return false;
		found->fitted_ms = fmaxf(time_clouds(globe, &camera, &frame), time_clouds(globe, &inside, &frame));
	}
	found->width = globe->clouds_width;
	found->height = globe->clouds_height;
	return true;
}

bool globe_field_ready(const Globe *globe, ForecastField field)
{
	const GlobeField *const held = &globe->fields[field];
	return held->steps >= 2 && held->ready == held->steps;
}

void globe_field_span(const Globe *globe, ForecastField field, double *first, double *last)
{
	const GlobeField *const held = &globe->fields[field];
	*first = held->times[0];
	*last = held->times[held->steps ? held->steps - 1 : 0];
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
	roads_draw_free(&globe->roads);
	city_draw_destroy(&globe->city);
	car_draw_destroy(&globe->car);
	traffic_draw_destroy(&globe->traffic);
	minimap_draw_destroy(&globe->minimap);
	leaves_draw_destroy(&globe->fallen);
	aircraft_draw_destroy(&globe->aircraft);
	hangar_draw_destroy(&globe->hangar);
	cams_draw_destroy(&globe->cams);
	street_draw_destroy(&globe->street);
	if (globe->with_earth)
		earth_draw_destroy(&globe->earth);
	for (uint32_t i = 0; i < EARTH_LOGOS; i++)
		if (globe->logo_width[i] != 0)
			xsdk_texture_free(&globe->logos[i]);
	if (globe->map_waiting)
		weather_free(&globe->waiting_map);
	image_free(&globe->day_small);
	xsdk_texture_free(&globe->ramp);
	xsdk_gpu_free(globe->field_memory);
	xsdk_texture_free(&globe->clouds_frame);
	xsdk_texture_free(&globe->noise);
	xsdk_texture_free(&globe->cover);
	xsdk_texture_free(&globe->cast[0]);
	xsdk_texture_free(&globe->cast[1]);
	xsdk_texture_free(&globe->night);
	xsdk_texture_free(&globe->day);
	for (uint32_t block = 0; block < GLOBE_TILE_BLOCKS; block++)
		xsdk_gpu_free(globe->tile_memory[block]);
	if (globe->line_memory)
		xsdk_gpu_free(globe->line_memory);
	atlas_close(&globe->atlas);
	xsdk_gpu_free(globe->relief_memory);
	xsdk_gpu_free(globe->quad_vertices);
	xsdk_gpu_free(globe->star_vertices);
	xsdk_gpu_free(globe->tile_meshes);
	xsdk_shader_free(&globe->line_pixel);
	xsdk_shader_free(&globe->road_pixel);
	xsdk_shader_free(&globe->road_vertex);
	xsdk_shader_free(&globe->line_vertex);
	xsdk_shader_free(&globe->over_pixel);
	xsdk_shader_free(&globe->vignette_pixel);
	xsdk_shader_free(&globe->timeline_pixel);
	xsdk_shader_free(&globe->panel_pixel);
	xsdk_shader_free(&globe->feed_pixel);
	xsdk_shader_free(&globe->cloud_pixel);
	xsdk_shader_free(&globe->bar_pixel);
	xsdk_shader_free(&globe->bar_vertex);
	xsdk_shader_free(&globe->star_pixel);
	xsdk_shader_free(&globe->star_vertex);
	xsdk_shader_free(&globe->atmo_pixel);
	xsdk_shader_free(&globe->atmo_vertex);
	xsdk_shader_free(&globe->globe_pixel);
	xsdk_shader_free(&globe->tile_vertex);
}
