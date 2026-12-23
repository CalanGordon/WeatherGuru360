#include "roads_draw.h"

#include <string.h>

#include "app_log.h"
#include "street_loader.h"
#include "xsdk/gpu.h"

enum {
	RIBBON_WORDS = ROADS_RIBBON_BYTES / 4,
	RIBBONS_BYTES = ROADS_TILES * ROADS_PIECES_MAX * ROADS_RIBBON_BYTES,
	INDICES_BYTES = ROADS_DRAW_RIBBONS * ROADS_RIBBON_INDICES * 2,
};
_Static_assert(INDICES_BYTES % 4 == 0, "GPU memory is written a word at a time");

// A ribbon lies this far over the ground, in Earth radii: 0.5 m. And the ground under an end is the lower of
// what is there and what is this many of a tile's units along the piece, 3 m or so: a parked car or a kerb's
// tree at the end itself is not the road.
static const float LIFT = 0.5f / 6371000.0f;
static const int32_t ALONG_UNITS = 4;

bool roads_draw_start(RoadsDraw *roads)
{
	memset(roads, 0, sizeof *roads);
	roads->memory = xsdk_gpu_alloc(RIBBONS_BYTES + INDICES_BYTES);
	if (!roads->memory) {
		app_log("roads: no GPU memory for the lines of where photographs are, %u KB",
			(unsigned)((RIBBONS_BYTES + INDICES_BYTES) / 1024));
		return false;
	}
	roads->ribbons_address = xsdk_gpu_address(roads->memory);
	roads->indices_address = roads->ribbons_address + RIBBONS_BYTES;
	static uint16_t indices[ROADS_DRAW_RIBBONS * ROADS_RIBBON_INDICES];
	roads_ribbon_indices(indices, ROADS_DRAW_RIBBONS);
	volatile uint32_t *const to = roads->memory + RIBBONS_BYTES / 4;
	for (uint32_t i = 0; i < INDICES_BYTES / 4; i++) {
		uint32_t word;
		memcpy(&word, (const uint8_t *)indices + i * 4, 4);
		to[i] = word;
	}
	xsdk_gpu_invalidate(roads->indices_address, INDICES_BYTES);
	roads->ready = true;
	app_log("roads: room for %u tiles of the lines of where photographs are, %u ribbons each, in %u KB of GPU memory",
		(unsigned)ROADS_TILES, (unsigned)ROADS_PIECES_MAX, (unsigned)((RIBBONS_BYTES + INDICES_BYTES) / 1024));
	return true;
}

void roads_draw_free(RoadsDraw *roads)
{
	if (roads->memory)
		xsdk_gpu_free(roads->memory);
	roads->memory = NULL;
	roads->ready = false;
}

// The height of the ground under an end of a piece: the end is at (x, y) of the tile and the piece goes on
// toward (to_x, to_y).
static float under(const RoadsHeld *held, const RoadsGround *ground, void *context, int32_t x, int32_t y,
	int32_t to_x, int32_t to_y, double towards[3])
{
	double lat = 0.0;
	double lon = 0.0;
	roads_towards(&held->grid, x, y, towards, &lat, &lon);
	const float here = ground->height(context, towards, lat, lon);
	// A little way along the piece, or at its middle if it is shorter than twice that.
	const int32_t dx = to_x - x;
	const int32_t dy = to_y - y;
	const int32_t longer = (dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy) ? (dx < 0 ? -dx : dx) : (dy < 0 ? -dy : dy);
	if (longer == 0)
		return here;
	const int32_t steps = longer > 2 * ALONG_UNITS ? ALONG_UNITS : longer / 2;
	double along[3];
	roads_towards(&held->grid, x + dx * steps / longer, y + dy * steps / longer, along, &lat, &lon);
	const float there = ground->height(context, along, lat, lon);
	return here < there ? here : there;
}

// Writes the ribbons of up to `pieces` of a tile's pieces, from the one it was at. Returns how many it wrote.
static uint32_t write_ribbons(RoadsDraw *roads, uint32_t place, const RoadsGround *ground, void *context,
	uint32_t pieces)
{
	RoadsHeld *const held = &roads->held[place];
	const RoadsLines *const lines = &held->lines;
	if (lines->count == 0)
		return 0;
	if (held->next >= lines->count) {
		held->next = 0;
		held->square = 0;
	}
	const uint32_t first = held->next;
	const uint32_t end = first + pieces < lines->count ? first + pieces : lines->count;
	volatile uint32_t *const memory = roads->memory + (size_t)place * ROADS_PIECES_MAX * RIBBON_WORDS;
	bool asked = false;
	for (uint32_t i = first; i < end; i++) {
		// The square the piece is in, and the ground about that square, asked for as the square is come to.
		while (held->square + 1 < ROADS_SQUARE_COUNT && i >= lines->square_first[held->square + 1]) {
			held->square++;
			asked = false;
		}
		if (!asked) {
			double middle[3];
			const float reach = roads_square(&held->grid, held->square, middle);
			ground->about(context, middle, reach);
			asked = true;
		}
		const RoadsPiece *const piece = &lines->pieces[i];
		double from[3];
		double to[3];
		const float from_height =
			under(held, ground, context, piece->from[0], piece->from[1], piece->to[0], piece->to[1], from);
		const float to_height =
			under(held, ground, context, piece->to[0], piece->to[1], piece->from[0], piece->from[1], to);
		float vertices[ROADS_RIBBON_VERTICES][ROADS_VERTEX_FLOATS];
		roads_ribbon(&held->grid, from, from_height + LIFT, to, to_height + LIFT, piece->round != 0, vertices);
		uint32_t words[RIBBON_WORDS];
		memcpy(words, vertices, sizeof words);
		for (uint32_t word = 0; word < RIBBON_WORDS; word++)
			memory[(size_t)i * RIBBON_WORDS + word] = words[word];
	}
	if (end > first)
		xsdk_gpu_invalidate(roads->ribbons_address + (place * ROADS_PIECES_MAX + first) * ROADS_RIBBON_BYTES,
			(end - first) * ROADS_RIBBON_BYTES);
	held->next = end;
	held->built = end > held->built ? end : held->built;
	roads->written += end - first;
	return end - first;
}

void roads_draw_prepare(RoadsDraw *roads, bool squashed, const RoadsGround *ground, void *context, uint32_t pieces)
{
	if (!roads->ready)
		return;
	for (uint32_t place = 0; place < ROADS_TILES; place++) {
		RoadsHeld *const held = &roads->held[place];
		const bool arrived = street_loader_lines(place, &held->number, &held->lines);
		if (arrived) {
			held->held = true;
			roads->taken++;
		}
		// A tile that is new, or was made for the other sphere, has no ribbon yet.
		if (held->held && (arrived || held->squashed != squashed)) {
			held->squashed = squashed;
			roads_grid(held->lines.tile, squashed, &held->grid);
			held->built = 0;
			held->next = 0;
			held->square = 0;
		}
	}
	// A tile with pieces that have no ribbon yet first; then each tile in its turn, a frame's worth at a time.
	uint32_t left = pieces;
	for (uint32_t place = 0; place < ROADS_TILES && left > 0; place++) {
		const RoadsHeld *const held = &roads->held[place];
		if (held->held && held->built < held->lines.count)
			left -= write_ribbons(roads, place, ground, context, left);
	}
	for (uint32_t tries = 0; tries < ROADS_TILES && left > 0; tries++) {
		const uint32_t place = roads->turn++ % ROADS_TILES;
		if (roads->held[place].held)
			left -= write_ribbons(roads, place, ground, context, left);
	}
}

uint32_t roads_draw_built(const RoadsDraw *roads)
{
	uint32_t built = 0;
	for (uint32_t place = 0; place < ROADS_TILES; place++)
		built += roads->held[place].held ? roads->held[place].built : 0;
	return built;
}
