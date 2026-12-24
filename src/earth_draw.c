#include "earth_draw.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "app_log.h"
#include "app_shaders.h"
#include "clouds.h"
#include "image.h"
#include "leaves.h"
#include "xsdk/kernel.h"
#include "xsdk/shader.h"
#include "xsdk/texture.h"

enum {
	// The meshes' memory is handed out in units of 4 KB, which a texture must start on, from blocks of 8 MB
	// (xsdk:docs/GUIDE.md, "Allocate few, large blocks").
	UNIT_BYTES = 4096,
	CHUNK_BYTES = 8 * 1024 * 1024,
	CHUNK_UNITS = CHUNK_BYTES / UNIT_BYTES,
	// What is left of the console's memory for everything else, after the blocks are taken: the maps and the
	// clouds as they are decoded, the tree of tiles, every thread's pictures on their way to the GPU. 72 left
	// 69 once the street's photographs had theirs, and that run stopped without a word as the clouds' map
	// was decoded; the street's memory is now taken before this is measured. With 88 there were 93 after the
	// blocks and never under 58 in a run; the lines of where photographs are then took 5 MB before this, which
	// at 88 would have cost a block of 8, so it is 84, and 87 are left.
	MEMORY_LEFT_MB = 84,
	VERTEX_BYTES = EARTH_VERTEX_FLOATS * 4,
	CROWN_VERTEX_BYTES = EARTH_CROWN_FLOATS * 4,
	COORDS_OFFSET_BYTES = 12,
	// The most samples the GPU takes along a slant from a picture seen at one (xsdk:docs/HARDWARE.md,
	// "Anisotropic filtering, milestone 33": at 4, a picture squeezed 8 to 1 is read a level down, not three).
	PICTURE_ANISOTROPY = 4,
	// A mesh's memory is another's only this many frames after it was last drawn: the frames queued still read it.
	FRAMES_BEFORE_REUSE = 3,
	// What arrives is put on the GPU a few a frame, and no more once a frame has spent its time on them.
	TAKES_A_FRAME = 4,
	// A mesh drawn this lately is never given up, and one not drawn for this long is given up to keep some memory
	// and some places spare.
	KEEP_FRAMES = 20,
	IDLE_FRAMES = 300,
	UNITS_SPARE = 1536,
	HELD_SPARE = 32,
	// How many of the meshes held are weighed a frame (weigh): all of them every sixteen frames.
	WEIGHED_A_FRAME = EARTH_HELD_MAX / 16,
	// How long a mesh waits for memory before it is dropped, and how long before a file that failed, or a mesh
	// dropped, is asked for again; a file the server no longer has is never asked for again.
	ARRIVAL_WAIT_FRAMES = 30,
	RETRY_FRAMES = 240,
	GONE_FRAMES = 0x40000000,
	// A tree three quarters full forgets, every so many frames, the tile sets no view has gone under for the
	// first of these; one that is full, those of the second, before it would start again.
	PRUNE_EVERY_FRAMES = 300,
	PRUNE_IDLE_FRAMES = 900,
	PRUNE_FULL_IDLE_FRAMES = 120,
	PRUNES_LOGGED = 30,
	DROPS_LOGGED = 20,
	// xsdk draws at most 65,535 indices a call; this many are whole triangles and whole words.
	DRAW_INDICES_MOST = 65532,
};

static const float TAKE_BUDGET_MS = 4.0f;
// How many pixels a tile may be wrong by before the tiles under it are wanted, and the most that goes up to while
// the view asks for more than can be held. Google's tiles have about fourteen texels to the length they are wrong
// by, so at sixteen pixels a texel of a tile's picture is about a pixel of the screen. But a city's towers at
// sixteen are spikes and slabs, which the console's first run from low down showed, and it drew 50 tiles of the
// 320 it could: at eight they are a level finer, with four times the tiles.
static const float ERROR_BASE = 8.0f;
static const float ERROR_MOST = 128.0f;
// In Earth radii: a tile wider than the first is of a whole region and stays held, and one wider than the second
// is too coarse to stand the camera on.
static const float PIN_RADIUS = 0.05f;
static const float STAND_RADIUS = 0.001f;
// A mesh this many times finer than any view from the eye's place could want is of no use from there.
static const float SURPLUS_SURE = 2.0f;
// A tile may be wrong by more from this many times the camera's height over its ground away, and from no
// nearer than the second, Earth radii (earth.h, EarthView's relax_from).
static const float RELAX_CLEARS = 16.0f;
static const float RELAX_LEAST = (float)(400.0 / EARTH_RADIUS_M);
// What a mesh has for its tile once the tree has forgotten the tile, until the mesh's memory is free.
static const uint32_t FORGOTTEN = 0xFFFFFFFEu;

static const XsdkVertexElement layout[] = {
	{ .usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_FLOAT3, .offset_bytes = 0 },
	{ .usage = XSDK_USAGE_TEXCOORD, .format = XSDK_VERTEX_FLOAT2, .offset_bytes = COORDS_OFFSET_BYTES },
};

_Static_assert(EARTH_VERT_PUSH_REGISTERS == 8, "earth.vert takes a mat4 and four vec4");
_Static_assert(EARTH_FRAG_PUSH_REGISTERS == 6, "earth.frag takes six vec4");
// earth_road.vert takes what earth.vert does and, after it, three vec4 of the mesh's axes and nine of roads.
enum { ROAD_REGISTERS = 12 };
_Static_assert(EARTH_ROAD_VERT_PUSH_REGISTERS == EARTH_VERT_PUSH_REGISTERS + ROAD_REGISTERS,
	"earth_road.vert takes earth.vert's and twelve vec4");
_Static_assert(MINIMAP_ROADWAY_PIECES == 6, "earth_road.vert takes six pieces of road");
_Static_assert(LEAF_VERT_PUSH_REGISTERS == 10, "leaf.vert takes a mat4 and six vec4");
_Static_assert(LEAF_FRAG_PUSH_REGISTERS == 4, "leaf.frag takes four vec4");

static const XsdkVertexElement crown_layout[] = {
	{ .usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_FLOAT3, .offset_bytes = 0 },
	{ .usage = XSDK_USAGE_TEXCOORD, .format = XSDK_VERTEX_FLOAT2, .offset_bytes = COORDS_OFFSET_BYTES },
	{ .usage = XSDK_USAGE_TEXCOORD, .usage_index = 1, .format = XSDK_VERTEX_FLOAT3, .offset_bytes = VERTEX_BYTES },
};

static double seconds_now(void)
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (double)now.tv_sec + (double)now.tv_nsec / 1e9;
}

// The megabytes of memory the title has free, or 0 if the kernel won't say.
static uint32_t memory_free_mb(void)
{
	MM_QUERY_STATISTICS_RESULT statistics = { .size = sizeof(statistics) };
	const NTSTATUS status = MmQueryStatistics(&statistics);
	if (!NT_SUCCESS(status)) {
		app_log("earth: MmQueryStatistics failed: 0x%08X", (unsigned)status);
		return 0;
	}
	return statistics.title.available_pages / (1024 * 1024 / 4096);
}

static volatile uint32_t *unit_memory(const EarthDraw *earth, uint32_t unit)
{
	return earth->chunks[unit / CHUNK_UNITS] + (size_t)(unit % CHUNK_UNITS) * (UNIT_BYTES / 4);
}

// The picture the leaves about a crown are drawn with (leaves.h), as a texture that repeats. False, and
// logged, if it can't be made: the trees then have no leaves drawn about them.
static bool make_leaves_picture(EarthDraw *earth)
{
	Image picture = { .width = LEAVES_PICTURE_SIDE, .height = LEAVES_PICTURE_SIDE };
	picture.argb = malloc((size_t)LEAVES_PICTURE_SIDE * LEAVES_PICTURE_SIDE * sizeof picture.argb[0]);
	if (!picture.argb) {
		app_log("earth: no memory for the leaves' picture, so the trees have none");
		return false;
	}
	leaves_picture(picture.argb, LEAVES_PICTURE_SIDE);
	uint32_t levels = 1;
	for (uint32_t side = LEAVES_PICTURE_SIDE; side > 1; side /= 2)
		levels++;
	const NTSTATUS status = xsdk_texture_create(&earth->leaves_picture, XSDK_FORMAT_A8R8G8B8, LEAVES_PICTURE_SIDE,
		LEAVES_PICTURE_SIDE, levels, true);
	if (!NT_SUCCESS(status)) {
		app_log("earth: xsdk_texture_create failed for the leaves' picture, so the trees have none: 0x%08X",
			(unsigned)status);
		image_free(&picture);
		return false;
	}
	xsdk_texture_upload(&earth->leaves_picture, 0, picture.argb, picture.width * 4);
	bool ok = true;
	for (uint32_t level = 1; level < levels && ok; level++) {
		Image half;
		ok = image_halve(&half, &picture);
		if (!ok)
			break;
		image_free(&picture);
		picture = half;
		xsdk_texture_upload(&earth->leaves_picture, level, picture.argb, picture.width * 4);
	}
	image_free(&picture);
	xsdk_gpu_invalidate(earth->leaves_picture.address, earth->leaves_picture.size_bytes);
	if (!ok) {
		app_log("earth: no memory for the levels of the leaves' picture, so the trees have none");
		xsdk_texture_free(&earth->leaves_picture);
		return false;
	}
	const XsdkSampler sampler = {
		.mag_filter = XSDK_FILTER_LINEAR,
		.min_filter = XSDK_FILTER_LINEAR,
		.mip_filter = XSDK_FILTER_LINEAR,
		.address_u = XSDK_ADDRESS_WRAP,
		.address_v = XSDK_ADDRESS_WRAP,
	};
	xsdk_texture_sampler_state(&earth->leaves_sampler, &sampler);
	return true;
}

void earth_draw_create(EarthDraw *earth)
{
	memset(earth, 0, sizeof *earth);
	earth->most_error = ERROR_BASE;
	NTSTATUS status = xsdk_shader_load(&earth->vertex, earth_vert.container, earth_vert.container_bytes);
	if (NT_SUCCESS(status))
		status = xsdk_shader_load(&earth->pixel, earth_frag.container, earth_frag.container_bytes);
	if (NT_SUCCESS(status))
		status = xsdk_shader_set_vertex_layout(&earth->vertex, layout, 2, (const uint32_t[]){ VERTEX_BYTES });
	if (!NT_SUCCESS(status)) {
		app_log("earth: the tiles' shaders couldn't be made, so there are none: 0x%08X", (unsigned)status);
		return;
	}
	earth->held = calloc(EARTH_HELD_MAX, sizeof *earth->held);
	earth->unit_owner = calloc((size_t)EARTH_CHUNKS_MAX * CHUNK_UNITS, sizeof *earth->unit_owner);
	earth->remap = malloc((size_t)EARTH_NODES_MAX * sizeof *earth->remap);
	if (!earth->held || !earth->unit_owner || !earth->remap ||
		!earth_tree_create(&earth->tree, EARTH_NODES_MAX, EARTH_NAMES_BYTES)) {
		app_log("earth: no memory for the tree of tiles, so there are none");
		return;
	}
	for (uint32_t i = 0; i < EARTH_HELD_MAX; i++)
		earth->held[i].node = EARTH_NONE;
	const uint32_t free_before = memory_free_mb();
	for (uint32_t i = 0; i < EARTH_CHUNKS_MAX; i++) {
		// With no word from the kernel the blocks are taken until one is refused.
		const uint32_t free_mb = memory_free_mb();
		if (free_mb != 0 && free_mb < MEMORY_LEFT_MB + CHUNK_BYTES / (1024 * 1024))
			break;
		earth->chunks[i] = xsdk_gpu_alloc(CHUNK_BYTES);
		if (!earth->chunks[i])
			break;
		earth->chunk_count++;
	}
	earth->units = earth->chunk_count * CHUNK_UNITS;
	app_log("earth: %u of %u blocks of %u MB for Google's meshes and their pictures; the console had %u MB free "
		"before them and has %u after", (unsigned)earth->chunk_count, (unsigned)EARTH_CHUNKS_MAX,
		(unsigned)(CHUNK_BYTES / (1024 * 1024)), (unsigned)free_before, (unsigned)memory_free_mb());
	if (earth->chunk_count == 0)
		return;

	// A mesh's picture stops at its edges. Where it has smaller levels (image_dxt1_levels) the GPU blends
	// the two nearest the size it shows at, and, seen at a slant, as the ground ahead of a car is, takes up
	// to four samples along the slant from the sharper of them, so the road keeps its detail and loses
	// its glitter.
	const XsdkSampler sampler = {
		.mag_filter = XSDK_FILTER_LINEAR,
		.min_filter = XSDK_FILTER_LINEAR,
		.mip_filter = XSDK_FILTER_LINEAR,
		.max_anisotropy = PICTURE_ANISOTROPY,
		.address_u = XSDK_ADDRESS_CLAMP,
		.address_v = XSDK_ADDRESS_CLAMP,
	};
	xsdk_texture_sampler_state(&earth->sampler, &sampler);
	// The picture a level blurrier than it shows at, and never its sharpest level: what earth.frag takes
	// the picture's edges from. A picture with the one level is read as it is, and has no edges made more of.
	const XsdkSampler soft = {
		.mag_filter = XSDK_FILTER_LINEAR,
		.min_filter = XSDK_FILTER_LINEAR,
		.mip_filter = XSDK_FILTER_LINEAR,
		.lod_bias = 1.0f,
		.min_level = 1,
		.address_u = XSDK_ADDRESS_CLAMP,
		.address_v = XSDK_ADDRESS_CLAMP,
	};
	xsdk_texture_sampler_state(&earth->soft_sampler, &soft);
	const XsdkDepthStencil depth_on = {
		.depth_test = true,
		.depth_write = true,
		.depth_compare = XSDK_COMPARE_LESS_EQUAL,
	};
	xsdk_gpu_depth_stencil_state(&earth->depth_on, &depth_on);
	const XsdkDepthStencil depth_off = {
		.depth_test = false,
		.depth_write = false,
		.depth_compare = XSDK_COMPARE_ALWAYS,
	};
	xsdk_gpu_depth_stencil_state(&earth->depth_off, &depth_off);
	const XsdkBlend opaque = {
		.color_source = XSDK_BLEND_ONE,
		.color_dest = XSDK_BLEND_ZERO,
		.color_op = XSDK_BLEND_OP_ADD,
		.alpha_source = XSDK_BLEND_ONE,
		.alpha_dest = XSDK_BLEND_ZERO,
		.alpha_op = XSDK_BLEND_OP_ADD,
		.write_mask = XSDK_WRITE_ALL,
	};
	xsdk_gpu_blend_state(&earth->opaque, &opaque);
	// The leaves about the trees' crowns have shaders of their own; without them the trees are as the meshes
	// have them.
	status = xsdk_shader_load(&earth->leaf_vertex, leaf_vert.container, leaf_vert.container_bytes);
	if (NT_SUCCESS(status))
		status = xsdk_shader_load(&earth->leaf_pixel, leaf_frag.container, leaf_frag.container_bytes);
	if (NT_SUCCESS(status))
		status = xsdk_shader_set_vertex_layout(
			&earth->leaf_vertex, crown_layout, 3, (const uint32_t[]){ CROWN_VERTEX_BYTES });
	earth->leaves_ready = NT_SUCCESS(status);
	if (!earth->leaves_ready)
		app_log("earth: the leaves' shaders couldn't be made, so the trees have none: 0x%08X", (unsigned)status);
	// The meshes about a car are drawn with the roads known, by a vertex shader of their own; without it
	// they are drawn as the others are.
	status = xsdk_shader_load(&earth->road_vertex, earth_road_vert.container, earth_road_vert.container_bytes);
	if (NT_SUCCESS(status))
		status = xsdk_shader_set_vertex_layout(&earth->road_vertex, layout, 2, (const uint32_t[]){ VERTEX_BYTES });
	earth->road_ready = NT_SUCCESS(status);
	if (!earth->road_ready)
		app_log("earth: the roads' shader couldn't be made, so what stands on a road stays: 0x%08X", (unsigned)status);
	// The leaves' picture, with every level down to a pixel, each half the one before.
	if (earth->leaves_ready)
		earth->leaves_ready = make_leaves_picture(earth);
	earth->ready = true;
}

void earth_draw_destroy(EarthDraw *earth)
{
	if (earth->arrival_waits)
		earth_loaded_free(&earth->arrived);
	for (uint32_t i = 0; i < earth->chunk_count; i++)
		xsdk_gpu_free(earth->chunks[i]);
	if (earth->tree.nodes)
		earth_tree_free(&earth->tree);
	if (earth->root.nodes)
		earth_tree_free(&earth->root);
	for (uint32_t i = 0; earth->held && i < EARTH_HELD_MAX; i++)
		free(earth->held[i].grid);
	if (earth->leaves_ready)
		xsdk_texture_free(&earth->leaves_picture);
	free(earth->held);
	free(earth->unit_owner);
	free(earth->remap);
	memset(earth, 0, sizeof *earth);
}

// A run of so many units no mesh has, all in one block, or EARTH_NONE.
static uint32_t find_units(const EarthDraw *earth, uint32_t count)
{
	if (count == 0 || count > CHUNK_UNITS)
		return EARTH_NONE;
	for (uint32_t chunk = 0; chunk < earth->chunk_count; chunk++) {
		uint32_t run = 0;
		for (uint32_t i = 0; i < CHUNK_UNITS; i++) {
			run = earth->unit_owner[chunk * CHUNK_UNITS + i] ? 0 : run + 1;
			if (run == count)
				return chunk * CHUNK_UNITS + i + 1 - count;
		}
	}
	return EARTH_NONE;
}

// Says a mesh is to go: no frame draws it from now, its tile is as if it had never arrived, and its memory is
// free once the frames queued are through with it.
static void give_up(EarthDraw *earth, EarthHeld *held)
{
	if (held->node == EARTH_NONE || held->dying)
		return;
	if (held->node < earth->tree.count && earth->tree.nodes[held->node].held == (uint32_t)(held - earth->held)) {
		earth->tree.nodes[held->node].state = EARTH_WAITING;
		earth->tree.nodes[held->node].held = EARTH_NONE;
	}
	held->dying = true;
	held->dying_frame = earth->frame;
}

// Frees the memory of the meshes that went long enough ago.
static void bury(EarthDraw *earth)
{
	for (uint32_t i = 0; i < EARTH_HELD_MAX; i++) {
		EarthHeld *const held = &earth->held[i];
		if (held->node == EARTH_NONE || !held->dying || earth->frame - held->dying_frame < FRAMES_BEFORE_REUSE)
			continue;
		memset(earth->unit_owner + held->first_unit, 0, held->unit_count * sizeof *earth->unit_owner);
		earth->units_taken -= held->unit_count;
		earth->held_count--;
		free(held->grid);
		memset(held, 0, sizeof *held);
		held->node = EARTH_NONE;
	}
}

// How readily a mesh is given up for another's room. Never one a frame drew or went through within KEEP_FRAMES,
// nor a whole region's. First those no view from where the eye is could use, whichever way it looked: finer than
// their distance asks for, or behind the Earth. Then those not drawn for a while, the longest first: they are
// what a view that turns round would draw, so they stay while there is room. Last, anything not in the frame.
enum {
	GO_SURPLUS,
	GO_IDLE,
	GO_ANY,
};

static bool can_go(const EarthDraw *earth, const EarthHeld *held, uint32_t how)
{
	if (held->node == EARTH_NONE || held->dying || held->pinned)
		return false;
	const uint32_t idle = earth->frame - held->last_frame;
	if (idle < KEEP_FRAMES)
		return false;
	return how == GO_ANY || (how == GO_IDLE && idle >= IDLE_FRAMES) || held->surplus >= SURPLUS_SURE;
}

// Gives up meshes, the readiest to go first and none less ready than `how`, until so many units and so many
// places are free or on their way to being. False if that many can't be had.
static bool make_room(EarthDraw *earth, uint32_t units, uint32_t places, uint32_t how)
{
	uint32_t units_coming = earth->units - earth->units_taken;
	uint32_t places_coming = EARTH_HELD_MAX - earth->held_count;
	for (uint32_t i = 0; i < EARTH_HELD_MAX; i++) {
		if (earth->held[i].node != EARTH_NONE && earth->held[i].dying) {
			units_coming += earth->held[i].unit_count;
			places_coming++;
		}
	}
	while (units_coming < units || places_coming < places) {
		EarthHeld *goes = NULL;
		bool surplus = false;
		for (uint32_t i = 0; i < EARTH_HELD_MAX; i++) {
			EarthHeld *const held = &earth->held[i];
			if (!can_go(earth, held, how))
				continue;
			const bool spare = held->surplus >= SURPLUS_SURE;
			if (!goes || (spare && !surplus) || (spare == surplus &&
				(spare ? held->surplus > goes->surplus : held->last_frame < goes->last_frame))) {
				goes = held;
				surplus = spare;
			}
		}
		if (!goes)
			return false;
		units_coming += goes->unit_count;
		places_coming++;
		give_up(earth, goes);
		earth->evicted++;
		earth->evicted_surplus += surplus;
	}
	return true;
}

// Gives up the meshes in the first run of so many units, all in one block, that are free or of meshes as ready
// to go as `how`, so the run is free once the frames queued are through with them. A mesh needs its memory in
// one piece, and a pool that has been full for a while has its free units scattered: making room by the total
// alone left meshes waiting for a piece that never came. False if there is no such run.
static bool free_run(EarthDraw *earth, uint32_t count, uint32_t how)
{
	for (uint32_t chunk = 0; chunk < earth->chunk_count; chunk++) {
		uint32_t run = 0;
		for (uint32_t i = 0; i < CHUNK_UNITS; i++) {
			const uint32_t owner = earth->unit_owner[chunk * CHUNK_UNITS + i];
			bool goes = owner == 0;
			if (!goes) {
				const EarthHeld *const held = &earth->held[owner - 1];
				goes = held->dying || can_go(earth, held, how);
			}
			run = goes ? run + 1 : 0;
			if (run < count)
				continue;
			for (uint32_t unit = chunk * CHUNK_UNITS + i + 1 - count; unit <= chunk * CHUNK_UNITS + i; unit++) {
				const uint32_t in_it = earth->unit_owner[unit];
				if (in_it == 0 || earth->held[in_it - 1].dying)
					continue;
				earth->evicted_surplus += earth->held[in_it - 1].surplus >= SURPLUS_SURE;
				give_up(earth, &earth->held[in_it - 1]);
				earth->evicted++;
			}
			return true;
		}
	}
	return false;
}

// Works out anew, for a few of the meshes held each frame, how much finer each is than the eye's place has any
// use for; and says of those it has a use for that their tile sets are to stay, though the view may not have
// gone under them: a view that turns round then finds them as it left them.
static void weigh(EarthDraw *earth)
{
	if (!earth->has_view)
		return;
	for (uint32_t i = 0; i < WEIGHED_A_FRAME; i++) {
		EarthHeld *const held = &earth->held[earth->weigh_at];
		earth->weigh_at = (earth->weigh_at + 1) % EARTH_HELD_MAX;
		if (held->node == EARTH_NONE || held->dying || held->node >= earth->tree.count)
			continue;
		held->surplus = earth_surplus(&earth->tree.nodes[held->node], &earth->view);
		if (held->surplus < SURPLUS_SURE)
			earth_tree_keep(&earth->tree, held->node, earth->frame);
	}
}

// Starts the tree again from the first tile set: every mesh goes, and what is on its way for the old tree is
// known by the tree's number and dropped.
static void start_tree(EarthDraw *earth)
{
	for (uint32_t i = 0; i < EARTH_HELD_MAX; i++)
		give_up(earth, &earth->held[i]);
	earth_tree_clear(&earth->tree);
	earth->generation++;
	if (earth->has_root && !earth_tree_graft(&earth->tree, EARTH_NONE, &earth->root))
		app_log("earth: the first tile set has %u tiles, more than the tree holds", (unsigned)earth->root.count);
}

// Forgets the tile sets no view has gone under for so many frames, and the meshes under them, so the tree has
// room again without starting anew. What is on its way for a tile that stays is told where the tile is now; the
// rest is known by the tree's number and dropped. False if nothing went.
static bool prune_tree(EarthDraw *earth, uint32_t idle)
{
	const uint32_t before = earth->tree.count;
	earth->prune_frame = earth->frame;
	const uint32_t gone = earth->remap ? earth_tree_prune(&earth->tree, earth->frame, idle, earth->remap) : 0;
	if (gone == 0)
		return false;
	for (uint32_t i = 0; i < EARTH_HELD_MAX; i++) {
		EarthHeld *const held = &earth->held[i];
		// Neither a place with no mesh nor one whose tile went before.
		if (held->node >= before)
			continue;
		held->node = earth->remap[held->node];
		if (held->node != EARTH_NONE)
			continue;
		// Its tile is forgotten: the mesh goes as one given up does, with no tile to tell.
		held->node = FORGOTTEN;
		if (!held->dying) {
			held->dying = true;
			held->dying_frame = earth->frame;
		}
	}
	const uint32_t generation = earth->generation++;
	earth_loader_moved(earth->remap, before, generation, earth->generation);
	EarthLoaded *const arrived = &earth->arrived;
	if (earth->arrival_waits && arrived->kind != EARTH_LOADED_ROOT && arrived->generation == generation &&
		arrived->node < before && earth->remap[arrived->node] != EARTH_NONE) {
		arrived->node = earth->remap[arrived->node];
		arrived->generation = earth->generation;
	}
	earth->prunes++;
	earth->pruned += gone;
	if (earth->prunes <= PRUNES_LOGGED)
		app_log("earth: the tree of tiles neared full at %u tiles, and forgot the %u under tile sets no view had gone "
			"under for %u frames", (unsigned)before, (unsigned)gone, (unsigned)idle);
	return true;
}

// Copies words into GPU memory with volatile 32-bit stores (xsdk:docs/PITFALLS.md, "Plain stores to GPU memory").
static void write_words(volatile uint32_t *memory, const void *data, uint32_t count)
{
	const uint8_t *const bytes = data;
	for (uint32_t i = 0; i < count; i++) {
		uint32_t word;
		memcpy(&word, bytes + (size_t)i * 4, sizeof word);
		memory[i] = word;
	}
}

static uint32_t units_for(uint32_t size_bytes)
{
	return (size_bytes + UNIT_BYTES - 1) / UNIT_BYTES;
}

// How many bytes a part's vertices and indices take, its crowns' after its own: the indices are 16 bits each,
// two to a word.
static uint32_t mesh_bytes(const EarthLoadedPart *part)
{
	return part->vertex_count * VERTEX_BYTES + (part->index_count + 1) / 2 * 4 +
		part->crown.vertex_count * CROWN_VERTEX_BYTES + (part->crown.index_count + 1) / 2 * 4;
}

// The names a mesh gives for whose its pictures are, parted by semicolons, as a bit each: a name not met before
// is kept, while there is room for it.
static uint32_t owners_of(EarthDraw *earth, const char *copyright)
{
	uint32_t owners = 0;
	const char *at = copyright;
	while (*at) {
		while (*at == ' ' || *at == ';')
			at++;
		const char *end = at;
		while (*end && *end != ';')
			end++;
		size_t length = (size_t)(end - at);
		while (length > 0 && at[length - 1] == ' ')
			length--;
		if (length > 0 && length < EARTH_OWNER_MAX) {
			uint32_t found = EARTH_OWNERS_MAX;
			for (uint32_t i = 0; i < earth->owner_count && found == EARTH_OWNERS_MAX; i++)
				if (strlen(earth->owners[i]) == length && memcmp(earth->owners[i], at, length) == 0)
					found = i;
			if (found == EARTH_OWNERS_MAX && earth->owner_count < EARTH_OWNERS_MAX) {
				found = earth->owner_count++;
				memcpy(earth->owners[found], at, length);
				earth->owners[found][length] = '\0';
			}
			if (found < EARTH_OWNERS_MAX)
				owners |= 1u << found;
		}
		at = end;
	}
	return owners;
}

typedef enum {
	PLACED,
	NO_ROOM,
	REFUSED,
} Placing;

// Puts the mesh that has arrived on the GPU, in a place and memory of its own.
static Placing place_mesh(EarthDraw *earth, uint32_t node, uint32_t *units_wanted)
{
	const EarthLoaded *const loaded = &earth->arrived;
	XsdkTexture pictures[EARTH_PARTS_MAX];
	uint32_t units = 0;
	for (uint32_t i = 0; i < loaded->part_count; i++) {
		const EarthLoadedPart *const part = &loaded->parts[i];
		const NTSTATUS status =
			xsdk_texture_init(&pictures[i], XSDK_FORMAT_DXT1, part->width, part->height, part->levels, true);
		if (!NT_SUCCESS(status)) {
			app_log("earth: xsdk_texture_init failed for a picture of %ux%u: 0x%08X", (unsigned)part->width,
				(unsigned)part->height, (unsigned)status);
			return REFUSED;
		}
		units += units_for(mesh_bytes(part)) + units_for(pictures[i].size_bytes);
	}
	*units_wanted = units;
	if (units > CHUNK_UNITS)
		return REFUSED;
	uint32_t place = EARTH_NONE;
	for (uint32_t i = 0; i < EARTH_HELD_MAX && place == EARTH_NONE; i++)
		if (earth->held[i].node == EARTH_NONE)
			place = i;
	const uint32_t first = place == EARTH_NONE ? EARTH_NONE : find_units(earth, units);
	if (first == EARTH_NONE)
		return NO_ROOM;

	EarthHeld *const held = &earth->held[place];
	memset(held, 0, sizeof *held);
	held->node = node;
	held->last_frame = earth->frame;
	held->pinned = earth->tree.nodes[node].radius > PIN_RADIUS;
	held->first_unit = first;
	held->unit_count = units;
	memcpy(held->origin, loaded->origin, sizeof held->origin);
	held->mean_radius = loaded->mean_radius;
	held->highest = loaded->highest;
	held->reach = loaded->reach;
	// The mesh's heights are its own from here.
	held->grid = earth->arrived.grid;
	earth->arrived.grid = NULL;
	held->part_count = loaded->part_count;
	held->triangles = loaded->triangles;
	uint32_t unit = first;
	for (uint32_t i = 0; i < loaded->part_count; i++) {
		const EarthLoadedPart *const part = &loaded->parts[i];
		EarthHeldPart *const to = &held->parts[i];
		volatile uint32_t *const vertices = unit_memory(earth, unit);
		const uint32_t vertex_words = part->vertex_count * EARTH_VERTEX_FLOATS;
		write_words(vertices, part->vertices, vertex_words);
		// Two indices to a word, the first in its high half.
		volatile uint32_t *const indices = vertices + vertex_words;
		for (uint32_t k = 0; k < part->index_count; k += 2) {
			const uint32_t second = k + 1 < part->index_count ? part->indices[k + 1] : 0;
			indices[k / 2] = (uint32_t)part->indices[k] << 16 | second;
		}
		to->vertex_address = xsdk_gpu_address(vertices);
		to->vertex_bytes = part->vertex_count * VERTEX_BYTES;
		to->index_address = to->vertex_address + to->vertex_bytes;
		to->index_count = part->index_count;
		// The part's crowns after it, for the leaves: their vertices, then their indices.
		volatile uint32_t *const crown = indices + (part->index_count + 1) / 2;
		const uint32_t crown_words = part->crown.vertex_count * EARTH_CROWN_FLOATS;
		write_words(crown, part->crown.vertices, crown_words);
		for (uint32_t k = 0; k < part->crown.index_count; k += 2) {
			const uint32_t second = k + 1 < part->crown.index_count ? part->crown.indices[k + 1] : 0;
			crown[crown_words + k / 2] = (uint32_t)part->crown.indices[k] << 16 | second;
		}
		to->crown_address = to->index_address + (part->index_count + 1) / 2 * 4;
		to->crown_bytes = part->crown.vertex_count * CROWN_VERTEX_BYTES;
		to->crown_index_address = to->crown_address + to->crown_bytes;
		to->crown_index_count = part->crown.index_count;
		held->crown_triangles += part->crown.index_count / 3;
		xsdk_gpu_invalidate(to->vertex_address, mesh_bytes(part));
		unit += units_for(mesh_bytes(part));

		to->picture = pictures[i];
		xsdk_texture_attach(&to->picture, unit_memory(earth, unit));
		// A row of blocks is 8 bytes for every 4 texels across, and a level's blocks follow the one before's.
		const uint16_t *blocks = part->blocks;
		for (uint32_t level = 0; level < part->levels; level++) {
			const uint32_t across = part->width >> level;
			xsdk_texture_upload(&to->picture, level, blocks, across / 4 * 8);
			blocks += (size_t)across * (part->height >> level) / 4;
		}
		static bool said;
		if (part->levels > 1 && !said) {
			said = true;
			app_log("earth: the first picture with %u levels, %ux%u, takes %u KB on the GPU, of which %u its first level",
				(unsigned)part->levels, (unsigned)part->width, (unsigned)part->height,
				(unsigned)(to->picture.size_bytes / 1024), (unsigned)(to->picture.mip_offset_bytes / 1024));
		}
		xsdk_gpu_invalidate(to->picture.address, to->picture.size_bytes);
		unit += units_for(to->picture.size_bytes);
	}
	for (uint32_t i = 0; i < units; i++)
		earth->unit_owner[first + i] = (uint16_t)(place + 1);
	earth->units_taken += units;
	earth->held_count++;
	earth->units_most = earth->units_taken > earth->units_most ? earth->units_taken : earth->units_most;
	earth->held_most = earth->held_count > earth->held_most ? earth->held_count : earth->held_most;
	earth->tree.nodes[node].state = EARTH_HELD;
	earth->tree.nodes[node].held = place;
	earth->meshes_taken++;
	earth->crown_triangles += held->crown_triangles;
	held->lumps = loaded->lumps.vertices;
	memcpy(held->grey, loaded->lumps.grey, sizeof held->grey);
	held->roadway_known = false;
	held->roadway.count = 0;
	if (loaded->adrift_looked) {
		earth->adrift_looked++;
		earth->adrift_s += loaded->adrift_s;
		earth->adrift_pieces += loaded->adrift.adrift;
		earth->adrift_triangles += loaded->adrift.triangles;
		earth->adrift_touching += loaded->adrift.touching;
		earth->adrift_at_edge += loaded->adrift.at_edge;
		earth->adrift_green += loaded->adrift.green;
		earth->adrift_spared += loaded->adrift.spared;
		if (loaded->adrift.adrift > 0 && earth->adrift_meshes++ == 0)
			app_log("earth: the first mesh with a piece that hangs in the air: of its %u pieces %u are small; %u "
				"touch nothing and are left out, %u triangles of its %u; %u are kept as they touch something, %u "
				"at its edge and %u green; the looking took %.1f ms", (unsigned)loaded->adrift.pieces,
				(unsigned)loaded->adrift.small, (unsigned)loaded->adrift.adrift, (unsigned)loaded->adrift.triangles,
				(unsigned)(loaded->triangles + loaded->adrift.triangles), (unsigned)loaded->adrift.touching,
				(unsigned)loaded->adrift.at_edge, (unsigned)loaded->adrift.green, (double)loaded->adrift_s * 1000.0);
	}
	if (loaded->lumps.vertices > 0) {
		earth->lump_vertices += loaded->lumps.vertices;
		if (earth->lump_meshes++ == 0)
			app_log("earth: the first mesh with a lump on its ground, a parked car or the like: %u of its vertices "
				"stand over the ground, whose grey is %.2f %.2f %.2f", (unsigned)loaded->lumps.vertices,
				(double)loaded->lumps.grey[0], (double)loaded->lumps.grey[1], (double)loaded->lumps.grey[2]);
	}
	if (loaded->leaves > 0) {
		earth->leafy_vertices += loaded->leaves;
		if (earth->leafy_meshes++ == 0)
			app_log("earth: the first mesh with a tree in it: %u of its vertices sway", (unsigned)loaded->leaves);
	}
	held->owners = owners_of(earth, loaded->copyright);
	return PLACED;
}

static void fail_node(EarthDraw *earth, uint32_t node, uint32_t frames)
{
	earth->tree.nodes[node].state = EARTH_FAILED;
	earth->tree.nodes[node].retry_frame = earth->frame + frames;
}

// Deals with what has arrived. False if it has to wait for memory, and is kept for the next frame.
static bool take_arrival(EarthDraw *earth)
{
	EarthLoaded *const loaded = &earth->arrived;
	if (loaded->kind == EARTH_LOADED_ROOT) {
		// A new session: the old one's files are no longer to be had under their names.
		if (earth->root.nodes)
			earth_tree_free(&earth->root);
		earth->root = loaded->set;
		memset(&loaded->set, 0, sizeof loaded->set);
		earth->has_root = true;
		start_tree(earth);
		return true;
	}
	const uint32_t node = loaded->node;
	const uint8_t content = loaded->kind == EARTH_LOADED_SET ? EARTH_CONTENT_TILESET : EARTH_CONTENT_MESH;
	// What was asked of a tree since started again is no longer anyone's, and nor is what arrived twice.
	const bool ours = loaded->generation == earth->generation && node < earth->tree.count &&
		earth->tree.nodes[node].state != EARTH_HELD &&
		(loaded->kind == EARTH_LOADED_FAILED || earth->tree.nodes[node].content == content);
	if (!ours)
		return true;
	if (loaded->kind == EARTH_LOADED_FAILED) {
		fail_node(earth, node, loaded->gone ? GONE_FRAMES : RETRY_FRAMES);
	} else if (loaded->kind == EARTH_LOADED_SET) {
		if (earth_tree_graft(&earth->tree, node, &loaded->set)) {
			earth->tree.nodes[node].seen_frame = earth->frame;
			earth->sets_taken++;
		} else if (earth->tree.full && prune_tree(earth, PRUNE_FULL_IDLE_FRAMES)) {
			// With room made, the set is taken the next frame, under its tile where that is now.
			return false;
		} else if (earth->tree.full) {
			earth->restarts++;
			app_log("earth: the tree of tiles is full at %u tiles and %u bytes of names, and starts again from its "
				"first tile set", (unsigned)earth->tree.count, (unsigned)earth->tree.names_bytes);
			start_tree(earth);
		} else {
			fail_node(earth, node, GONE_FRAMES);
		}
	} else {
		const double start = seconds_now();
		uint32_t units = 0;
		const Placing placing = place_mesh(earth, node, &units);
		// With no place or no piece of memory for it, the meshes drawn longest ago go, and it waits the few
		// frames until their memory is free: first those not drawn for a while, then any not in the frame.
		if (placing == NO_ROOM && earth->arrival_frames < ARRIVAL_WAIT_FRAMES) {
			const bool asked = earth->arrival_frames % (FRAMES_BEFORE_REUSE + 2) != 0;
			if (asked || (make_room(earth, 0, 1, GO_ANY) && (free_run(earth, units, GO_SURPLUS) ||
				free_run(earth, units, GO_IDLE) || free_run(earth, units, GO_ANY)))) {
				earth->arrival_frames++;
				return false;
			}
		}
		if (placing == PLACED) {
			const float ms = (float)((seconds_now() - start) * 1000.0);
			earth->slowest_take_ms = ms > earth->slowest_take_ms ? ms : earth->slowest_take_ms;
		} else {
			// Everything held is in the frame, or the mesh is like none of Google's: the view asks for less.
			if (earth->drops_logged < DROPS_LOGGED) {
				earth->drops_logged++;
				app_log("earth: a mesh of %u KB was dropped for want of room after %u frames, with %u MB of %u "
					"taken and %u meshes held; the view asks for tiles wrong by %.0f pixels", (unsigned)(units * 4),
					(unsigned)earth->arrival_frames, (unsigned)(earth->units_taken / 256),
					(unsigned)(earth->units / 256), (unsigned)earth->held_count, (double)earth->most_error);
			}
			earth->dropped++;
			fail_node(earth, node, placing == REFUSED ? GONE_FRAMES : RETRY_FRAMES);
			earth->most_error = fminf(earth->most_error * 1.15f, ERROR_MOST);
		}
	}
	return true;
}

void earth_draw_prepare(EarthDraw *earth, const Camera *camera, uint32_t frame, float height_pixels)
{
	if (!earth->ready)
		return;
	earth->frame = frame;
	bury(earth);
	const EarthTree *const tree = &earth->tree;
	const bool nearly_full = tree->count > tree->nodes_max / 4 * 3 || tree->names_bytes > tree->names_max / 4 * 3 ||
		(tree->grafts_max > 0 && tree->graft_count > tree->grafts_max / 4 * 3);
	if (nearly_full && frame - earth->prune_frame >= PRUNE_EVERY_FRAMES)
		(void)prune_tree(earth, PRUNE_IDLE_FRAMES);
	const double start = seconds_now();
	for (uint32_t taken = 0; taken < TAKES_A_FRAME; taken++) {
		if (!earth->arrival_waits) {
			if (!earth_loader_take(&earth->arrived))
				break;
			earth->arrival_waits = true;
			earth->arrival_frames = 0;
		}
		if (!take_arrival(earth))
			break;
		earth_loaded_free(&earth->arrived);
		earth->arrival_waits = false;
		if ((seconds_now() - start) * 1000.0 > (double)TAKE_BUDGET_MS)
			break;
	}
	// Some memory and some places are kept spare: of what the eye's place has no use for, then of what hasn't
	// been drawn for a while.
	weigh(earth);
	(void)make_room(earth, UNITS_SPARE, HELD_SPARE, GO_IDLE);

	const EarthView view = {
		.eye = { camera->eye_exact[0], camera->eye_exact[1], camera->eye_exact[2] },
		.forward = { camera->forward.x, camera->forward.y, camera->forward.z },
		.right = { camera->right.x, camera->right.y, camera->right.z },
		.up = { camera->up.x, camera->up.y, camera->up.z },
		.tan_half_x = camera->tan_half_fov_x,
		.tan_half_y = camera->tan_half_fov_y,
		.pixels = height_pixels / (2.0f * camera->tan_half_fov_y),
		.most_error = earth->most_error,
		.relax_from = fmaxf(camera->clear * RELAX_CLEARS, RELAX_LEAST),
	};
	EarthChosen *const chosen = &earth->chosen;
	earth_select(&earth->tree, &view, frame, chosen);
	earth->view = view;
	earth->has_view = true;
	// The tiles the view went through to finer ones are kept as those drawn are: they stand in the moment
	// the view turns to where the finer ones aren't.
	for (uint32_t i = 0; i < chosen->passed_count; i++) {
		const uint32_t held = earth->tree.nodes[chosen->passed[i]].held;
		if (held < EARTH_HELD_MAX)
			earth->held[held].last_frame = frame;
	}
	// What the frame's own tiles take of the memory: the rest is of tiles drawn before, kept while there is room.
	uint32_t drawn_units = 0;
	for (uint32_t i = 0; i < chosen->drawn_count; i++) {
		const uint32_t held = earth->tree.nodes[chosen->drawn[i]].held;
		if (held < EARTH_HELD_MAX) {
			earth->held[held].last_frame = frame;
			drawn_units += earth->held[held].unit_count;
		}
	}
	// More tiles than a frame draws, or tiles that take most of the memory: the view asks for less. With room
	// again it goes back to asking for all. The room is counted by what the frame draws, not by what is held:
	// the memory is full of tiles drawn before whenever the app has run for a while, and counting those kept
	// a view that once asked for less asking for less ever after, which the console showed as places that
	// never sharpened again.
	if (chosen->too_many)
		earth->most_error = fminf(earth->most_error * 1.05f, ERROR_MOST);
	else if (drawn_units > earth->units / 4 * 3)
		earth->most_error = fminf(earth->most_error * 1.02f, ERROR_MOST);
	else if (chosen->drawn_count < EARTH_DRAWN_MAX / 2 && drawn_units < earth->units / 2)
		earth->most_error = fmaxf(earth->most_error * 0.99f, ERROR_BASE);
	// For the app to check: how long a view with room for the finest tiles went on asking for coarser ones.
	const bool with_room = !chosen->too_many && chosen->drawn_count < EARTH_DRAWN_MAX / 2 &&
		drawn_units < earth->units / 2;
	earth->coarse_frames = with_room && earth->most_error > ERROR_BASE * 2.0f ? earth->coarse_frames + 1 : 0;
	earth->coarse_most = earth->coarse_frames > earth->coarse_most ? earth->coarse_frames : earth->coarse_most;
	earth->shown = earth->shown || (chosen->whole && chosen->drawn_count > 0);

	static EarthWant wants[EARTH_WANTS_MAX];
	uint32_t want_count = 0;
	for (uint32_t i = 0; i < chosen->want_count; i++) {
		const uint32_t node = chosen->wants[i];
		// What has arrived and waits here for memory isn't asked for again.
		if (earth->arrival_waits && earth->arrived.kind != EARTH_LOADED_ROOT && earth->arrived.node == node &&
			earth->arrived.generation == earth->generation)
			continue;
		EarthWant *const want = &wants[want_count++];
		want->node = node;
		want->generation = earth->generation;
		want->content = earth->tree.nodes[node].content;
		(void)snprintf(want->uri, sizeof want->uri, "%s", earth_uri(&earth->tree, node));
	}
	earth_loader_want(wants, want_count);
}

bool earth_draw_shows(const EarthDraw *earth)
{
	return earth->ready && earth->shown && earth->chosen.drawn_count > 0;
}

// The wind on the trees' crowns, for earth.vert and leaf.vert: a slow swing along the ground to the east of the
// camera and a quicker, smaller one to its north, each so far through its time.
static void wind_constants(const Camera *camera, const EarthLook *look, float wind[8])
{
	const Vec3 up = vec3_normalize(camera->eye);
	float east[3] = { up.z, 0.0f, -up.x };
	const float level = sqrtf(east[0] * east[0] + east[2] * east[2]);
	east[0] = level > 1e-6f ? east[0] / level : 1.0f;
	east[2] = level > 1e-6f ? east[2] / level : 0.0f;
	const float north[3] = { up.y * east[2] - up.z * east[1], up.z * east[0] - up.x * east[2],
		up.x * east[1] - up.y * east[0] };
	const float swing = (float)(EARTH_SWAY_M / EARTH_RADIUS_M);
	const float gust = (float)(EARTH_GUST_M / EARTH_RADIUS_M);
	wind[0] = east[0] * swing;
	wind[1] = east[1] * swing;
	wind[2] = east[2] * swing;
	wind[3] = fmodf(look->seconds / (float)EARTH_SWAY_SECONDS, 1.0f);
	wind[4] = north[0] * gust;
	wind[5] = north[1] * gust;
	wind[6] = north[2] * gust;
	wind[7] = fmodf(look->seconds / (float)EARTH_GUST_SECONDS, 1.0f);
}

// The roads over a mesh near the car (minimap.h, the roadway), which earth_road.vert presses the mesh's lumps
// down onto. A mesh's are worked out when it is first drawn near the car and again for each new window of
// roads, a few meshes a frame; until then it keeps those it had, which are from its own middle and so as
// good as they were. False for a mesh too far from the car, too coarse to have a grid, or with no road.
static bool take_roadway(EarthHeld *held, const EarthLook *look, uint32_t *left)
{
	if (!look->roads || !look->roads->known || !held->grid)
		return false;
	double away_squared = 0.0;
	double length_squared = 0.0;
	for (uint32_t axis = 0; axis < 3; axis++) {
		const double away = held->origin[axis] - look->roads_about[axis];
		away_squared += away * away;
		length_squared += held->origin[axis] * held->origin[axis];
	}
	const double within = (double)look->roads_within + (double)held->reach;
	if (away_squared > within * within || length_squared <= 0.0)
		return false;
	if ((!held->roadway_known || held->roadway_number != look->roads_number) && *left > 0) {
		(*left)--;
		// Where the mesh's middle is in the window, by its place as a map has it.
		const double sphere_lat = asin(fmin(fmax(held->origin[1] / sqrt(length_squared), -1.0), 1.0));
		float east = 0.0f;
		float north = 0.0f;
		minimap_place(look->roads, earth_latitude(sphere_lat), atan2(held->origin[0], held->origin[2]), &east,
			&north);
		(void)minimap_roadway(look->roads, east, north, held->reach * (float)EARTH_RADIUS_M, &held->roadway);
		held->roadway_known = true;
		held->roadway_number = look->roads_number;
	}
	return held->roadway_known && held->roadway.count > 0;
}

// What earth_road.vert takes after the mesh's middle and its grain: east and north at the mesh, by the
// metres in an Earth radius; a level of a lump as a step up; and the roadway's pieces.
static void road_constants(const EarthHeld *held, float constants[ROAD_REGISTERS * 4])
{
	memset(constants, 0, (size_t)ROAD_REGISTERS * 4 * sizeof constants[0]);
	const double length = sqrt(held->origin[0] * held->origin[0] + held->origin[1] * held->origin[1] +
		held->origin[2] * held->origin[2]);
	for (uint32_t axis = 0; axis < 3; axis++) {
		constants[axis] = (float)(held->grid->east[axis] * EARTH_RADIUS_M);
		constants[4 + axis] = (float)(held->grid->north[axis] * EARTH_RADIUS_M);
		constants[8 + axis] = (float)(held->origin[axis] / length * (EARTH_LUMP_STEP_M / EARTH_RADIUS_M));
	}
	constants[11] = (float)EARTH_LUMP_STEP_M;
	for (uint32_t i = 0; i < MINIMAP_ROADWAY_PIECES; i++) {
		const float *const piece = held->roadway.pieces[i];
		const bool has = i < held->roadway.count;
		float *const size = constants + 36 + i / 2 * 4 + i % 2 * 2;
		if (has)
			memcpy(constants + 12 + i * 4, piece, 4 * sizeof piece[0]);
		size[0] = has ? piece[4] : 0.0f;
		// A piece there isn't is further than any road reaches.
		size[1] = has ? piece[5] : -1000.0f;
	}
}

// With a tile standing in, every tile writes its mark to the frame's stencil where it is seen, and one
// standing in is drawn only where the stencil is no more than its own mark: not through the finer tiles
// over its own ground (earth.h, EarthChosen).
static void set_mark(const EarthChosen *chosen, uint32_t i)
{
	const XsdkDepthStencil setting = {
		.depth_test = true,
		.depth_write = true,
		.depth_compare = XSDK_COMPARE_LESS_EQUAL,
		.stencil_test = true,
		.stencil_compare = chosen->standing[i] ? XSDK_COMPARE_GREATER_EQUAL : XSDK_COMPARE_ALWAYS,
		.stencil_fail = XSDK_STENCIL_KEEP,
		.stencil_depth_fail = XSDK_STENCIL_KEEP,
		.stencil_pass = XSDK_STENCIL_REPLACE,
		.stencil_reference = chosen->marks[i],
		.stencil_read_mask = 0xFF,
		.stencil_write_mask = 0xFF,
	};
	XsdkDepthStencilState state;
	xsdk_gpu_depth_stencil_state(&state, &setting);
	xsdk_gpu_set_depth_stencil(&state);
}

void earth_draw(EarthDraw *earth, const Camera *camera, Vec3 sun, const EarthLook *look)
{
	earth->tiles_drawn = 0;
	earth->triangles_drawn = 0;
	memset(earth->owner_tiles, 0, sizeof earth->owner_tiles);
	if (!earth_draw_shows(earth))
		return;
	const float pixel_constants[EARTH_FRAG_PUSH_REGISTERS * 4] = {
		sun.x, sun.y, sun.z, 0.0f,
		camera->eye.x, camera->eye.y, camera->eye.z, 0.0f,
		look->shadows, look->shadow_height, CLOUDS_CLEAR, 1.0f / (CLOUDS_FULL - CLOUDS_CLEAR),
		(float)(EARTH_RADIUS_M / EARTH_GRAIN_GONE_M), (float)(EARTH_RADIUS_M / EARTH_GRAIN_FINE_GONE_M),
		(float)EARTH_GRAIN_FINER, (float)EARTH_GRAIN_STRENGTH,
		look->grain_middle, (float)(EARTH_RADIUS_M / EARTH_GLINT_WHOLE_M), 0.0f, 0.0f,
	};
	xsdk_gpu_set_blend(&earth->opaque);
	xsdk_gpu_set_depth_stencil(&earth->depth_on);
	xsdk_gpu_set_shaders(&earth->vertex, &earth->pixel);
	xsdk_built_shader_set_literals(&earth_vert);
	xsdk_built_shader_set_literals(&earth_frag);
	xsdk_gpu_set_pixel_constants(EARTH_FRAG_PUSH, pixel_constants, EARTH_FRAG_PUSH_REGISTERS);
	xsdk_gpu_set_texture(EARTH_FRAG_SAMPLER_0_1, look->cover, look->cover_sampler);
	xsdk_gpu_set_texture(EARTH_FRAG_SAMPLER_0_2, look->grain, look->grain_sampler);
	xsdk_gpu_set_vertex_constants(EARTH_VERT_PUSH, camera->ground_projection.m, 4);
	float wind[8];
	wind_constants(camera, look, wind);
	xsdk_gpu_set_vertex_constants(EARTH_VERT_PUSH + 6, wind, 2);

	const EarthChosen *const chosen = &earth->chosen;
	// Which tiles stand in for finer ones, and so are kept off those by the stencil (set_mark).
	const bool marked = chosen->standing_count > 0;
	uint32_t state_of = 0xFFFFFFFFu;
	earth->standing_drawn = 0;
	// Which vertex shader is set: the meshes' own, or the one that knows the roads as well, which the
	// meshes about a car are drawn with.
	bool with_road = false;
	uint32_t roadways_left = EARTH_ROADWAYS_A_FRAME;
	uint32_t road_lumps = 0;
	earth->road_meshes = 0;
	uint32_t finest = 0;
	for (uint32_t i = 0; i < chosen->drawn_count; i++) {
		const EarthNode *const node = &earth->tree.nodes[chosen->drawn[i]];
		if (node->state != EARTH_HELD || node->held >= EARTH_HELD_MAX)
			continue;
		EarthHeld *const held = &earth->held[node->held];
		if (held->dying || held->node != chosen->drawn[i])
			continue;
		const uint32_t state_wanted = (uint32_t)chosen->marks[i] | (uint32_t)chosen->standing[i] << 8;
		if (marked && state_wanted != state_of) {
			set_mark(chosen, i);
			state_of = state_wanted;
		}
		earth->standing_drawn += chosen->standing[i];
		// The mesh's middle from the camera, in doubles: close to the ground a float of either is a metre out.
		// And where that middle is in the grain: its place in repeats, less the whole ones, in doubles too.
		const double repeats = EARTH_RADIUS_M / EARTH_GRAIN_REPEAT_M;
		const float centre[8] = {
			(float)(held->origin[0] - camera->eye_exact[0]),
			(float)(held->origin[1] - camera->eye_exact[1]),
			(float)(held->origin[2] - camera->eye_exact[2]),
			0.0f,
			(float)fmod(held->origin[0] * repeats, 1.0),
			(float)fmod(held->origin[1] * repeats, 1.0),
			(float)fmod(held->origin[2] * repeats, 1.0),
			(float)repeats,
		};
		const bool road = earth->road_ready && take_roadway(held, look, &roadways_left);
		if (road != with_road) {
			with_road = road;
			xsdk_gpu_set_shaders(road ? &earth->road_vertex : &earth->vertex, &earth->pixel);
			xsdk_built_shader_set_literals(road ? &earth_road_vert : &earth_vert);
			xsdk_gpu_set_vertex_constants(road ? EARTH_ROAD_VERT_PUSH : EARTH_VERT_PUSH,
				camera->ground_projection.m, 4);
			xsdk_gpu_set_vertex_constants((road ? EARTH_ROAD_VERT_PUSH : EARTH_VERT_PUSH) + 6, wind, 2);
		}
		xsdk_gpu_set_vertex_constants((road ? EARTH_ROAD_VERT_PUSH : EARTH_VERT_PUSH) + 4, centre, 2);
		if (road) {
			float constants[ROAD_REGISTERS * 4];
			road_constants(held, constants);
			xsdk_gpu_set_vertex_constants(EARTH_ROAD_VERT_PUSH + 8, constants, ROAD_REGISTERS);
			earth->road_meshes++;
			road_lumps += held->lumps;
		}
		const float grey[4] = { held->grey[0], held->grey[1], held->grey[2], 0.0f };
		xsdk_gpu_set_pixel_constants(EARTH_FRAG_PUSH + 5, grey, 1);
		for (uint32_t p = 0; p < held->part_count; p++) {
			const EarthHeldPart *const part = &held->parts[p];
			xsdk_gpu_set_texture(EARTH_FRAG_SAMPLER_0_0, &part->picture, &earth->sampler);
			xsdk_gpu_set_texture(EARTH_FRAG_SAMPLER_0_3, &part->picture, &earth->soft_sampler);
			xsdk_gpu_set_vertices(0, part->vertex_address, part->vertex_bytes);
			for (uint32_t first = 0; first < part->index_count; first += DRAW_INDICES_MOST) {
				const uint32_t left = part->index_count - first;
				xsdk_gpu_draw_indexed(XSDK_PRIMITIVE_TRIANGLE_LIST, part->index_address + first * 2,
					left < DRAW_INDICES_MOST ? left : DRAW_INDICES_MOST, false);
			}
		}
		earth->tiles_drawn++;
		earth->triangles_drawn += held->triangles;
		for (uint32_t owner = 0; owner < earth->owner_count; owner++)
			earth->owner_tiles[owner] += held->owners >> owner & 1u;
		finest = node->depth > finest ? node->depth : finest;
	}
	xsdk_gpu_set_depth_stencil(&earth->depth_off);
	earth->frames_drawn++;
	earth->road_frames += earth->road_meshes > 0;
	earth->road_meshes_most =
		earth->road_meshes > earth->road_meshes_most ? earth->road_meshes : earth->road_meshes_most;
	earth->road_lumps_most = road_lumps > earth->road_lumps_most ? road_lumps : earth->road_lumps_most;
	earth->tiles_most = earth->tiles_drawn > earth->tiles_most ? earth->tiles_drawn : earth->tiles_most;
	earth->triangles_most =
		earth->triangles_drawn > earth->triangles_most ? earth->triangles_drawn : earth->triangles_most;
	earth->finest_most = finest > earth->finest_most ? finest : earth->finest_most;
}


// What a layer of leaves is: how far out of the crown it stands, metres; how many times further than the crown
// it goes with the gust; how much of the noise that says where leaves clump it leaves out, over the noise's
// middle; and how light it is.
// The outer layers have fewer leaves, lighter, that move more.
static const float LEAF_LAYERS[EARTH_LEAF_LAYERS][4] = {
	{ 0.14f, 1.4f, -0.15f, 0.76f },
	{ 0.28f, 1.9f, -0.02f, 0.88f },
	{ 0.43f, 2.5f, 0.10f, 1.00f },
};

void earth_draw_leaves(EarthDraw *earth, const Camera *camera, Vec3 sun, const EarthLook *look)
{
	earth->leaf_meshes = 0;
	earth->leaf_triangles = 0;
	if (!earth->leaves_ready || !earth_draw_shows(earth))
		return;
	const EarthChosen *const chosen = &earth->chosen;
	const float whole = (float)(EARTH_LEAVES_WHOLE_M / EARTH_RADIUS_M);
	const float gone = (float)(EARTH_LEAVES_GONE_M / EARTH_RADIUS_M);
	const bool marked = chosen->standing_count > 0;
	uint32_t state_of = 0xFFFFFFFFu;
	bool set = false;
	for (uint32_t i = 0; i < chosen->drawn_count; i++) {
		const EarthNode *const node = &earth->tree.nodes[chosen->drawn[i]];
		if (node->state != EARTH_HELD || node->held >= EARTH_HELD_MAX)
			continue;
		const EarthHeld *const held = &earth->held[node->held];
		if (held->dying || held->node != chosen->drawn[i] || held->crown_triangles == 0)
			continue;
		// The mesh's middle from the camera, as the mesh's own drawing has it; a mesh all further off than the
		// leaves are gone by has none.
		const float centre[8] = {
			(float)(held->origin[0] - camera->eye_exact[0]),
			(float)(held->origin[1] - camera->eye_exact[1]),
			(float)(held->origin[2] - camera->eye_exact[2]),
			0.0f,
			(float)fmod(held->origin[0] * (EARTH_RADIUS_M / EARTH_GRAIN_REPEAT_M), 1.0),
			(float)fmod(held->origin[1] * (EARTH_RADIUS_M / EARTH_GRAIN_REPEAT_M), 1.0),
			(float)fmod(held->origin[2] * (EARTH_RADIUS_M / EARTH_GRAIN_REPEAT_M), 1.0),
			(float)(EARTH_RADIUS_M / EARTH_GRAIN_REPEAT_M),
		};
		const float away = sqrtf(centre[0] * centre[0] + centre[1] * centre[1] + centre[2] * centre[2]);
		if (away - held->reach > gone)
			continue;
		if (!set) {
			set = true;
			const float pixel_constants[(LEAF_FRAG_PUSH_REGISTERS - 1) * 4] = {
				sun.x, sun.y, sun.z, 0.0f,
				camera->eye.x, camera->eye.y, camera->eye.z, 0.0f,
				look->shadows, look->shadow_height, CLOUDS_CLEAR, 1.0f / (CLOUDS_FULL - CLOUDS_CLEAR),
			};
			xsdk_gpu_set_blend(&earth->opaque);
			xsdk_gpu_set_depth_stencil(&earth->depth_on);
			xsdk_gpu_set_shaders(&earth->leaf_vertex, &earth->leaf_pixel);
			xsdk_built_shader_set_literals(&leaf_vert);
			xsdk_built_shader_set_literals(&leaf_frag);
			xsdk_gpu_set_pixel_constants(LEAF_FRAG_PUSH, pixel_constants, LEAF_FRAG_PUSH_REGISTERS - 1);
			xsdk_gpu_set_texture(LEAF_FRAG_SAMPLER_0_1, look->cover, look->cover_sampler);
			xsdk_gpu_set_texture(LEAF_FRAG_SAMPLER_0_2, look->grain, look->grain_sampler);
			xsdk_gpu_set_texture(LEAF_FRAG_SAMPLER_0_3, &earth->leaves_picture, &earth->leaves_sampler);
			xsdk_gpu_set_vertex_constants(LEAF_VERT_PUSH, camera->ground_projection.m, 4);
			float wind[8];
			wind_constants(camera, look, wind);
			xsdk_gpu_set_vertex_constants(LEAF_VERT_PUSH + 6, wind, 2);
			// How many texels of the leaves' picture a pixel is, at a distance of an Earth radius: the level
			// of the picture a leaf is read at is the logarithm of that by the leaf's distance.
			const float detail[4] = { (float)(LEAVES_PICTURE_SIDE * EARTH_LEAF_FINER / EARTH_GRAIN_REPEAT_M *
				EARTH_RADIUS_M) * look->pixel, 0.0f, 0.0f, 0.0f };
			xsdk_gpu_set_vertex_constants(LEAF_VERT_PUSH + 9, detail, 1);
		}
		// A mesh's leaves keep to where the mesh itself may show (earth_draw).
		if (marked) {
			const uint32_t state_wanted = (uint32_t)chosen->marks[i] | (uint32_t)chosen->standing[i] << 8;
			if (state_wanted != state_of)
				set_mark(chosen, i);
			state_of = state_wanted;
		}
		xsdk_gpu_set_vertex_constants(LEAF_VERT_PUSH + 4, centre, 2);
		for (uint32_t p = 0; p < held->part_count; p++) {
			const EarthHeldPart *const part = &held->parts[p];
			if (part->crown_index_count == 0)
				continue;
			xsdk_gpu_set_texture(LEAF_FRAG_SAMPLER_0_0, &part->picture, &earth->sampler);
			xsdk_gpu_set_vertices(0, part->crown_address, part->crown_bytes);
			for (uint32_t layer = 0; layer < EARTH_LEAF_LAYERS; layer++) {
				const float *const of = LEAF_LAYERS[layer];
				const float out[4] = { of[0] / (float)EARTH_RADIUS_M, of[1], gone / (gone - whole),
					1.0f / (gone - whole) };
				const float leaves[4] = { (float)EARTH_LEAF_FINER, (float)EARTH_LEAF_CLUMP_FINER,
					look->grain_middle + of[2], of[3] };
				xsdk_gpu_set_vertex_constants(LEAF_VERT_PUSH + 8, out, 1);
				xsdk_gpu_set_pixel_constants(LEAF_FRAG_PUSH + 3, leaves, 1);
				xsdk_gpu_draw_indexed(XSDK_PRIMITIVE_TRIANGLE_LIST, part->crown_index_address,
					part->crown_index_count, false);
			}
			earth->leaf_triangles += part->crown_index_count / 3 * EARTH_LEAF_LAYERS;
		}
		earth->leaf_meshes++;
	}
	if (set)
		xsdk_gpu_set_depth_stencil(&earth->depth_off);
	earth->leaf_frames += earth->leaf_triangles > 0;
	earth->leaf_triangles_most =
		earth->leaf_triangles > earth->leaf_triangles_most ? earth->leaf_triangles : earth->leaf_triangles_most;
}

// The map's eye is this far over its place, and the frame's depth runs this far down from the eye: no tower
// is over the eye, and no valley under the far end. Earth radii.
static const float MAP_EYE_OVER = (float)(1500.0 / EARTH_RADIUS_M);
static const float MAP_DEPTH = (float)(3000.0 / EARTH_RADIUS_M);
// A tile is fine enough for the map when it is wrong by no more than so many of the map's pixels: Google's
// tiles have twenty texels or so to their error, so the map then has two texels to a pixel.
static const float MAP_ERROR_PIXELS = 10.0f;

uint32_t earth_draw_map(EarthDraw *earth, const EarthMapView *map, const EarthLook *look)
{
	earth->map_tiles = 0;
	earth->map_triangles = 0;
	if (!earth->ready || earth->tree.count == 0)
		return 0;
	uint32_t nodes[EARTH_MAP_TILES_MAX];
	uint8_t marks[EARTH_MAP_TILES_MAX];
	const float error_most = map->half * 2.0f / map->side * MAP_ERROR_PIXELS;
	const uint32_t count = earth_map_tiles(&earth->tree, map->place, map->half * 1.4143f, error_most, nodes, marks,
		EARTH_MAP_TILES_MAX);
	if (count == 0)
		return 0;

	// The map's axes at its place: up, north and east, then the map's own up and right, turned from those.
	const double length = sqrt(map->place[0] * map->place[0] + map->place[1] * map->place[1] +
		map->place[2] * map->place[2]);
	const float up[3] = { (float)(map->place[0] / length), (float)(map->place[1] / length),
		(float)(map->place[2] / length) };
	float north[3] = { -up[0] * up[1], 1.0f - up[1] * up[1], -up[2] * up[1] };
	const float north_length = sqrtf(north[0] * north[0] + north[1] * north[1] + north[2] * north[2]);
	if (north_length < 1e-6f)
		return 0;
	for (uint32_t k = 0; k < 3; k++)
		north[k] /= north_length;
	const float east[3] = { north[1] * up[2] - north[2] * up[1], north[2] * up[0] - north[0] * up[2],
		north[0] * up[1] - north[1] * up[0] };
	const float c = cosf(map->heading);
	const float s = sinf(map->heading);
	// Clip space from the eye's own: right and ahead over half the map's side, and down over the depth.
	Mat4 projection = { { 0.0f } };
	double eye[3];
	for (uint32_t k = 0; k < 3; k++) {
		projection.m[k * 4 + 0] = (east[k] * c - north[k] * s) / map->half;
		projection.m[k * 4 + 1] = (north[k] * c + east[k] * s) / map->half;
		projection.m[k * 4 + 2] = -up[k] / MAP_DEPTH;
		eye[k] = map->place[k] + (double)up[k] * MAP_EYE_OVER;
	}
	projection.m[15] = 1.0f;
	// The photographs as they are by day, whatever the hour: the sun straight over the place, no cloud's
	// shadow, no grain and no glint.
	const float pixel_constants[EARTH_FRAG_PUSH_REGISTERS * 4] = {
		up[0], up[1], up[2], 0.0f,
		(float)eye[0], (float)eye[1], (float)eye[2], 0.0f,
		0.0f, look->shadow_height, CLOUDS_CLEAR, 1.0f / (CLOUDS_FULL - CLOUDS_CLEAR),
		(float)(EARTH_RADIUS_M / EARTH_GRAIN_GONE_M), (float)(EARTH_RADIUS_M / EARTH_GRAIN_FINE_GONE_M),
		(float)EARTH_GRAIN_FINER, 0.0f,
		look->grain_middle, 0.0f, 0.0f, 0.0f,
	};
	xsdk_gpu_set_viewport(map->x, map->y, map->side, map->side, 0.0f, 1.0f);
	xsdk_gpu_set_blend(&earth->opaque);
	xsdk_gpu_set_shaders(&earth->vertex, &earth->pixel);
	xsdk_built_shader_set_literals(&earth_vert);
	xsdk_built_shader_set_literals(&earth_frag);
	xsdk_gpu_set_pixel_constants(EARTH_FRAG_PUSH, pixel_constants, EARTH_FRAG_PUSH_REGISTERS);
	xsdk_gpu_set_texture(EARTH_FRAG_SAMPLER_0_1, look->cover, look->cover_sampler);
	xsdk_gpu_set_texture(EARTH_FRAG_SAMPLER_0_2, look->grain, look->grain_sampler);
	xsdk_gpu_set_vertex_constants(EARTH_VERT_PUSH, projection.m, 4);
	// The map's trees stand still.
	const float no_wind[8] = { 0.0f };
	xsdk_gpu_set_vertex_constants(EARTH_VERT_PUSH + 6, no_wind, 2);

	uint32_t mark_of = 0xFFFFFFFFu;
	for (uint32_t i = 0; i < count; i++) {
		const EarthNode *const node = &earth->tree.nodes[nodes[i]];
		if (node->held >= EARTH_HELD_MAX)
			continue;
		EarthHeld *const held = &earth->held[node->held];
		if (held->dying || held->node != nodes[i] ||
			earth->map_triangles + held->triangles > EARTH_MAP_TRIANGLES_MOST)
			continue;
		// A tile is drawn only where no tile of a greater mark has been: a coarse one under the finer ones
		// shows where they don't reach, and nowhere through them.
		if (marks[i] != mark_of) {
			const XsdkDepthStencil setting = {
				.depth_test = true,
				.depth_write = true,
				.depth_compare = XSDK_COMPARE_LESS_EQUAL,
				.stencil_test = true,
				.stencil_compare = XSDK_COMPARE_GREATER_EQUAL,
				.stencil_fail = XSDK_STENCIL_KEEP,
				.stencil_depth_fail = XSDK_STENCIL_KEEP,
				.stencil_pass = XSDK_STENCIL_REPLACE,
				.stencil_reference = marks[i],
				.stencil_read_mask = 0xFF,
				.stencil_write_mask = 0xFF,
			};
			XsdkDepthStencilState state;
			xsdk_gpu_depth_stencil_state(&state, &setting);
			xsdk_gpu_set_depth_stencil(&state);
			mark_of = marks[i];
		}
		const float centre[8] = {
			(float)(held->origin[0] - eye[0]), (float)(held->origin[1] - eye[1]), (float)(held->origin[2] - eye[2]),
			0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
		};
		xsdk_gpu_set_vertex_constants(EARTH_VERT_PUSH + 4, centre, 2);
		for (uint32_t p = 0; p < held->part_count; p++) {
			const EarthHeldPart *const part = &held->parts[p];
			xsdk_gpu_set_texture(EARTH_FRAG_SAMPLER_0_0, &part->picture, &earth->sampler);
			xsdk_gpu_set_texture(EARTH_FRAG_SAMPLER_0_3, &part->picture, &earth->soft_sampler);
			xsdk_gpu_set_vertices(0, part->vertex_address, part->vertex_bytes);
			for (uint32_t first = 0; first < part->index_count; first += DRAW_INDICES_MOST) {
				const uint32_t left = part->index_count - first;
				xsdk_gpu_draw_indexed(XSDK_PRIMITIVE_TRIANGLE_LIST, part->index_address + first * 2,
					left < DRAW_INDICES_MOST ? left : DRAW_INDICES_MOST, false);
			}
		}
		// The map has a use for the tile, so it is kept as one that is drawn.
		held->last_frame = earth->frame;
		earth->map_tiles++;
		earth->map_triangles += held->triangles;
	}
	xsdk_gpu_set_depth_stencil(&earth->depth_off);
	xsdk_gpu_set_viewport(0.0f, 0.0f, map->width, map->height, 0.0f, 1.0f);
	earth->map_tiles_most = earth->map_tiles > earth->map_tiles_most ? earth->map_tiles : earth->map_tiles_most;
	earth->map_triangles_most =
		earth->map_triangles > earth->map_triangles_most ? earth->map_triangles : earth->map_triangles_most;
	earth->map_frames += earth->map_tiles > 0;
	return earth->map_tiles;
}

bool earth_draw_ground(const EarthDraw *earth, const double direction[3], float *height, float *highest)
{
	if (!earth->ready)
		return false;
	const uint32_t node = earth_find(&earth->tree, direction);
	if (node == EARTH_NONE || earth->tree.nodes[node].radius > STAND_RADIUS ||
		earth->tree.nodes[node].held >= EARTH_HELD_MAX)
		return false;
	const EarthHeld *const held = &earth->held[earth->tree.nodes[node].held];
	*height = held->mean_radius - 1.0f;
	*highest = held->highest - 1.0f;
	return true;
}


uint32_t earth_draw_near(const EarthDraw *earth, const double direction[3], float reach, uint16_t *found,
	uint32_t room)
{
	uint32_t count = 0;
	if (!earth->ready || room == 0)
		return 0;
	for (uint32_t i = 0; i < EARTH_HELD_MAX; i++) {
		const EarthHeld *const held = &earth->held[i];
		if (held->node == EARTH_NONE || held->dying || !held->grid || held->grid->span <= 0.0f)
			continue;
		// How far the place is from the mesh's middle, along the ground.
		const double *const origin = held->origin;
		const double along = direction[0] * origin[0] + direction[1] * origin[1] + direction[2] * origin[2];
		const double away_squared =
			origin[0] * origin[0] + origin[1] * origin[1] + origin[2] * origin[2] - along * along;
		const double within = (double)held->reach + (double)reach;
		if (along <= 0.0 || away_squared > within * within)
			continue;
		// Among those found, by how fine its grid is; the coarsest falls off a list that is full.
		const float fine = held->grid->cells_per[0];
		uint32_t at = count;
		if (count == room) {
			if (earth->held[found[count - 1]].grid->cells_per[0] >= fine)
				continue;
			at = count - 1;
		} else {
			count++;
		}
		for (; at > 0 && earth->held[found[at - 1]].grid->cells_per[0] < fine; at--)
			found[at] = found[at - 1];
		found[at] = (uint16_t)i;
	}
	return count;
}

bool earth_draw_top(const EarthDraw *earth, const uint16_t *found, uint32_t count, const double direction[3],
	float *height)
{
	for (uint32_t i = 0; i < count; i++) {
		const EarthHeld *const held = &earth->held[found[i]];
		if (held->node != EARTH_NONE && !held->dying && held->grid && earth_grid_height(held->grid, direction, height))
			return true;
	}
	return false;
}

uint32_t earth_draw_grids(const EarthDraw *earth)
{
	uint32_t count = 0;
	for (uint32_t i = 0; earth->held && i < EARTH_HELD_MAX; i++)
		count += earth->held[i].node != EARTH_NONE && earth->held[i].grid != NULL;
	return count;
}

void earth_draw_owners(const EarthDraw *earth, char *text, size_t room)
{
	bool used[EARTH_OWNERS_MAX] = { false };
	size_t length = 0;
	if (room > 0)
		text[0] = '\0';
	for (;;) {
		uint32_t most = EARTH_OWNERS_MAX;
		for (uint32_t i = 0; i < earth->owner_count; i++)
			if (!used[i] && earth->owner_tiles[i] > 0 &&
				(most == EARTH_OWNERS_MAX || earth->owner_tiles[i] > earth->owner_tiles[most]))
				most = i;
		if (most == EARTH_OWNERS_MAX)
			break;
		used[most] = true;
		const int more = snprintf(text + length, room - length, "%s%s", length ? "; " : "", earth->owners[most]);
		if (more < 0 || (size_t)more >= room - length) {
			text[length] = '\0';
			break;
		}
		length += (size_t)more;
	}
}
