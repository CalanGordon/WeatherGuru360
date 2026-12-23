#include "roads.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "earth.h"

enum {
	TILES_ACROSS = 1 << ROADS_ZOOM,
	// A vector tile's fields (the Mapbox Vector Tile specification, 2.1): a tile's layers; a layer's name, its
	// features and how many units its side has; a feature's kind and its geometry.
	TILE_LAYERS = 3,
	LAYER_NAME = 1,
	LAYER_FEATURES = 2,
	// A layer's names of what its features are tagged with, and the values; a feature's tags, a name's number
	// and a value's by turns; and a value that is true or false.
	LAYER_KEYS = 3,
	LAYER_VALUES = 4,
	FEATURE_TAGS = 2,
	VALUE_BOOL = 7,
	// The most of a layer's values that are a plain "true": an encoder keeps one.
	ROUND_VALUES = 8,
	LAYER_EXTENT = 5,
	FEATURE_KIND = 3,
	FEATURE_GEOMETRY = 4,
	KIND_LINE = 2,
	// The commands of a geometry: go to a place, draw a line to one, close a ring.
	MOVE_TO = 1,
	LINE_TO = 2,
	CLOSE = 7,
	// A piece is left out by cells of this many units first, and, if the tile's pieces don't fit, of each of the
	// next; a piece is twice a cell long at the most.
	COARSER = 4,
	DIRECTIONS = 4,
	SQUARE_UNITS = ROADS_EXTENT / ROADS_SQUARES,
	GRID_UNITS = ROADS_EXTENT / ROADS_GRID,
};

static const uint32_t CELLS[COARSER] = { ROADS_CELL_LEAST, 32, 48, 64 };
static const char LAYER[] = "sequence";
// The tag of a line whose photographs are panoramas.
static const char ROUND_KEY[] = "is_pano";
static const double PI = 3.14159265358979323846;
static const double AROUND_M = 40075016.686;
// The line: yellow, or blue where the photographs are panoramas, with an edge this dark, and its light part
// this share of its width.
static const float COLOR[3] = { 1.0f, 0.84f, 0.08f };
static const float ROUND_COLOR[3] = { 0.25f, 0.7f, 1.0f };
static const float EDGE_DARK = 0.55f;
static const float LIGHT_SHARE = 0.55f;

RoadsTile roads_tile(double lat, double lon)
{
	const double most = 85.0511 * PI / 180.0;
	const double within = fmin(fmax(lat, -most), most);
	const double across = (lon + PI) / (2.0 * PI);
	const double down = (1.0 - log(tan(within) + 1.0 / cos(within)) / PI) / 2.0;
	RoadsTile tile = { (int32_t)floor((across - floor(across)) * TILES_ACROSS), (int32_t)floor(down * TILES_ACROSS) };
	tile.x = tile.x < 0 ? 0 : tile.x >= TILES_ACROSS ? TILES_ACROSS - 1 : tile.x;
	tile.y = tile.y < 0 ? 0 : tile.y >= TILES_ACROSS ? TILES_ACROSS - 1 : tile.y;
	return tile;
}

void roads_place(RoadsTile tile, double x, double y, double *lat, double *lon)
{
	*lon = ((double)tile.x + x / ROADS_EXTENT) / TILES_ACROSS * 2.0 * PI - PI;
	*lat = atan(sinh(PI * (1.0 - 2.0 * ((double)tile.y + y / ROADS_EXTENT) / TILES_ACROSS)));
}

uint32_t roads_tiles_about(double lat, double lon, double reach_m, RoadsTile tiles[ROADS_TILES])
{
	const RoadsTile own = roads_tile(lat, lon);
	tiles[0] = own;
	uint32_t count = 1;
	// How far the place is from each side of its tile: a tile is as many metres wide as high.
	double north = 0.0;
	double west = 0.0;
	double south = 0.0;
	double east = 0.0;
	roads_place(own, 0.0, 0.0, &north, &west);
	roads_place(own, ROADS_EXTENT, ROADS_EXTENT, &south, &east);
	const double side_m = AROUND_M * cos(lat) / TILES_ACROSS;
	const double across = fmin(fmax((lon - west) / (east - west), 0.0), 1.0);
	const double down = fmin(fmax((north - lat) / (north - south), 0.0), 1.0);
	double away[ROADS_TILES];
	for (int32_t dy = -1; dy <= 1; dy++) {
		for (int32_t dx = -1; dx <= 1; dx++) {
			if ((dx == 0 && dy == 0) || own.y + dy < 0 || own.y + dy >= TILES_ACROSS)
				continue;
			const double x_m = dx < 0 ? across * side_m : dx > 0 ? (1.0 - across) * side_m : 0.0;
			const double y_m = dy < 0 ? down * side_m : dy > 0 ? (1.0 - down) * side_m : 0.0;
			const double far_m = sqrt(x_m * x_m + y_m * y_m);
			if (far_m > reach_m)
				continue;
			// Among those kept, by how near; the furthest falls off a list that is full.
			uint32_t at = count;
			if (count == ROADS_TILES) {
				if (away[count - 1] <= far_m)
					continue;
				at = count - 1;
			} else {
				count++;
			}
			for (; at > 1 && away[at - 1] > far_m; at--) {
				tiles[at] = tiles[at - 1];
				away[at] = away[at - 1];
			}
			tiles[at] = (RoadsTile){ (own.x + dx + TILES_ACROSS) % TILES_ACROSS, own.y + dy };
			away[at] = far_m;
		}
	}
	return count;
}

void roads_path(RoadsTile tile, char path[ROADS_PATH_MAX])
{
	(void)snprintf(path, ROADS_PATH_MAX, "%d/%d/%d", ROADS_ZOOM, (int)tile.x, (int)tile.y);
}

// A run of a protocol buffer's bytes, and whether anything read of it ran past its end.
typedef struct {
	const uint8_t *at;
	const uint8_t *end;
	bool bad;
} Run;

static uint64_t varint(Run *run)
{
	uint64_t value = 0;
	for (uint32_t shift = 0; shift < 64; shift += 7) {
		if (run->at >= run->end) {
			run->bad = true;
			return 0;
		}
		const uint8_t byte = *run->at++;
		value |= (uint64_t)(byte & 0x7F) << shift;
		if (!(byte & 0x80))
			return value;
	}
	run->bad = true;
	return 0;
}

// The next field of a run: its number, and its value, or for a field of bytes, the bytes. False at the run's end
// or at anything that isn't a field.
static bool field(Run *run, uint32_t *number, uint64_t *value, Run *bytes)
{
	bytes->at = bytes->end = NULL;
	bytes->bad = false;
	*value = 0;
	if (run->bad || run->at >= run->end)
		return false;
	const uint64_t key = varint(run);
	*number = (uint32_t)(key >> 3);
	switch (key & 7) {
	case 0:
		*value = varint(run);
		break;
	case 1:
		run->bad = run->bad || run->end - run->at < 8;
		run->at += run->bad ? 0 : 8;
		break;
	case 2: {
		const uint64_t size = varint(run);
		if (run->bad || size > (uint64_t)(run->end - run->at)) {
			run->bad = true;
			return false;
		}
		bytes->at = run->at;
		bytes->end = run->at + size;
		run->at += size;
		break;
	}
	case 5:
		run->bad = run->bad || run->end - run->at < 4;
		run->at += run->bad ? 0 : 4;
		break;
	default:
		run->bad = true;
		break;
	}
	return !run->bad;
}

// What a tile is read with, and into.
typedef struct {
	RoadsLines *lines;
	uint8_t *seen;
	uint32_t cell;
	uint32_t cells;
	// A layer's units to the tile's own.
	double scale;
	// Which of a layer's names is the tag of panoramas, or none of them, and which of its values are true.
	uint64_t round_key;
	uint64_t round_values[ROUND_VALUES];
	uint32_t round_value_count;
	// Whether the lines now read are those of panoramas, or the others.
	bool rounds;
} Reading;

// Which of four ways a line goes, a way and its opposite being one.
static uint32_t direction(int32_t dx, int32_t dy)
{
	const int32_t across = dx < 0 ? -dx : dx;
	const int32_t down = dy < 0 ? -dy : dy;
	// Within 22.5 degrees of an axis, or between.
	if (across * 53 > down * 128)
		return 0;
	if (down * 53 > across * 128)
		return 1;
	return (dx < 0) == (dy < 0) ? 2 : 3;
}

static bool mark(Reading *reading, double x, double y, uint32_t way, bool set)
{
	if (x < 0.0 || y < 0.0 || x >= ROADS_EXTENT || y >= ROADS_EXTENT)
		return false;
	const uint32_t bit =
		(((uint32_t)y / reading->cell) * reading->cells + (uint32_t)x / reading->cell) * DIRECTIONS + way;
	const bool was = (reading->seen[bit / 8] >> (bit % 8)) & 1;
	if (set)
		reading->seen[bit / 8] |= (uint8_t)(1u << (bit % 8));
	return was;
}

// A line from a place to another, in the tile's units: cut into pieces, and each kept whose middle is in the tile
// and in a cell no piece of its direction has run over.
static void line(Reading *reading, double x0, double y0, double x1, double y1)
{
	RoadsLines *const lines = reading->lines;
	const double length = sqrt((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0));
	if (length < 0.5)
		return;
	const uint32_t way = direction((int32_t)lround(x1 - x0), (int32_t)lround(y1 - y0));
	const uint32_t count = (uint32_t)ceil(length / (2.0 * reading->cell));
	for (uint32_t i = 0; i < count; i++) {
		const double ax = x0 + (x1 - x0) * i / count;
		const double ay = y0 + (y1 - y0) * i / count;
		const double bx = x0 + (x1 - x0) * (i + 1) / count;
		const double by = y0 + (y1 - y0) * (i + 1) / count;
		const double middle_x = (ax + bx) / 2.0;
		const double middle_y = (ay + by) / 2.0;
		// A piece whose middle is past the tile's edge is the next tile's.
		if (middle_x < 0.0 || middle_y < 0.0 || middle_x >= ROADS_EXTENT || middle_y >= ROADS_EXTENT)
			continue;
		lines->pieces_read++;
		if (mark(reading, middle_x, middle_y, way, false))
			continue;
		if (lines->count == ROADS_PIECES_MAX) {
			lines->no_room++;
			continue;
		}
		// Every cell the piece runs over is taken, two looks a cell.
		const uint32_t looks = (uint32_t)(length / count / (reading->cell / 2.0)) + 1;
		for (uint32_t look = 0; look <= looks; look++)
			(void)mark(reading, ax + (bx - ax) * look / looks, ay + (by - ay) * look / looks, way, true);
		const double low = -32768.0;
		const double high = 32767.0;
		lines->pieces[lines->count++] = (RoadsPiece){
			{ (int16_t)lround(fmin(fmax(ax, low), high)), (int16_t)lround(fmin(fmax(ay, low), high)) },
			{ (int16_t)lround(fmin(fmax(bx, low), high)), (int16_t)lround(fmin(fmax(by, low), high)) },
			reading->rounds ? 1 : 0,
		};
	}
}

static int64_t zigzag(uint64_t value)
{
	return (int64_t)(value >> 1) ^ -(int64_t)(value & 1);
}

// A feature's geometry: commands, each with a count, and for each of the count a step east and a step south.
static bool geometry(Reading *reading, Run run)
{
	int64_t x = 0;
	int64_t y = 0;
	while (run.at < run.end && !run.bad) {
		const uint64_t command = varint(&run);
		const uint32_t kind = (uint32_t)(command & 7);
		const uint64_t count = command >> 3;
		if (kind == CLOSE)
			continue;
		if (kind != MOVE_TO && kind != LINE_TO)
			return false;
		for (uint64_t i = 0; i < count && !run.bad; i++) {
			const int64_t from_x = x;
			const int64_t from_y = y;
			x += zigzag(varint(&run));
			y += zigzag(varint(&run));
			if (kind == LINE_TO && !run.bad)
				line(reading, (double)from_x * reading->scale, (double)from_y * reading->scale,
					(double)x * reading->scale, (double)y * reading->scale);
		}
	}
	return !run.bad;
}

// Whether a feature's tags say its photographs are panoramas.
static bool tagged_round(const Reading *reading, Run tags)
{
	while (tags.at < tags.end && !tags.bad) {
		const uint64_t key = varint(&tags);
		const uint64_t value = varint(&tags);
		if (tags.bad || key != reading->round_key)
			continue;
		for (uint32_t i = 0; i < reading->round_value_count; i++)
			if (reading->round_values[i] == value)
				return true;
	}
	return false;
}

static bool feature(Reading *reading, Run run)
{
	uint32_t number = 0;
	uint64_t value = 0;
	Run bytes;
	uint64_t kind = 0;
	Run shape = { NULL, NULL, false };
	Run tags = { NULL, NULL, false };
	while (field(&run, &number, &value, &bytes)) {
		if (number == FEATURE_KIND)
			kind = value;
		if (number == FEATURE_TAGS)
			tags = bytes;
		if (number == FEATURE_GEOMETRY)
			shape = bytes;
	}
	if (run.bad)
		return false;
	if (kind != KIND_LINE || !shape.at)
		return true;
	// The panoramas' lines are read before the others', so that where both run a street it is theirs.
	const bool all_round = tags.at != NULL && tagged_round(reading, tags);
	if (all_round != reading->rounds)
		return true;
	return geometry(reading, shape);
}

static bool layer(Reading *reading, Run run)
{
	uint32_t number = 0;
	uint64_t value = 0;
	Run bytes;
	// The name, the units and which tag and values say a panorama first, wherever in the layer they are.
	bool named = false;
	uint64_t extent = ROADS_EXTENT;
	uint64_t keys = 0;
	uint64_t values = 0;
	reading->round_key = UINT64_MAX;
	reading->round_value_count = 0;
	for (Run look = run; field(&look, &number, &value, &bytes);) {
		if (number == LAYER_NAME)
			named = (size_t)(bytes.end - bytes.at) == sizeof LAYER - 1 && memcmp(bytes.at, LAYER, sizeof LAYER - 1) == 0;
		if (number == LAYER_KEYS) {
			if ((size_t)(bytes.end - bytes.at) == sizeof ROUND_KEY - 1 &&
				memcmp(bytes.at, ROUND_KEY, sizeof ROUND_KEY - 1) == 0)
				reading->round_key = keys;
			keys++;
		}
		if (number == LAYER_VALUES) {
			uint32_t inner_number = 0;
			uint64_t inner_value = 0;
			Run inner;
			for (Run one = bytes; field(&one, &inner_number, &inner_value, &inner);) {
				if (inner_number == VALUE_BOOL && inner_value != 0 && reading->round_value_count < ROUND_VALUES)
					reading->round_values[reading->round_value_count++] = values;
			}
			values++;
		}
		if (number == LAYER_EXTENT)
			extent = value;
	}
	if (!named)
		return true;
	if (extent == 0 || extent > 1u << 20)
		return false;
	reading->scale = (double)ROADS_EXTENT / (double)extent;
	for (uint32_t pass = 0; pass < 2; pass++) {
		reading->rounds = pass == 0;
		for (Run features = run; field(&features, &number, &value, &bytes);) {
			if (number == LAYER_FEATURES && !feature(reading, bytes))
				return false;
		}
	}
	while (field(&run, &number, &value, &bytes)) {
	}
	return !run.bad;
}

static bool read_by(const uint8_t *bytes, size_t size_bytes, uint32_t cell, RoadsLines *lines, uint8_t *seen)
{
	Reading reading = { .lines = lines, .seen = seen, .cell = cell, .cells = ROADS_EXTENT / cell + 1, .scale = 1.0,
		.round_key = UINT64_MAX };
	memset(seen, 0, ROADS_SEEN_BYTES);
	lines->count = 0;
	lines->pieces_read = 0;
	lines->no_room = 0;
	lines->cell = cell;
	Run run = { bytes, bytes + size_bytes, false };
	uint32_t number = 0;
	uint64_t value = 0;
	Run inner;
	while (field(&run, &number, &value, &inner)) {
		if (number == TILE_LAYERS && !layer(&reading, inner))
			return false;
	}
	return !run.bad;
}

bool roads_read(const uint8_t *bytes, size_t size_bytes, RoadsTile tile, RoadsLines *lines, RoadsScratch *scratch)
{
	lines->tile = tile;
	lines->count = 0;
	lines->round_count = 0;
	for (uint32_t i = 0; i < COARSER; i++) {
		if (!read_by(bytes, size_bytes, CELLS[i], lines, scratch->seen)) {
			lines->count = 0;
			memset(lines->square_first, 0, sizeof lines->square_first);
			return false;
		}
		if (lines->no_room == 0)
			break;
	}
	// In order of the square each piece's middle is in: a count of each square's, where each then starts, and
	// each piece to its place.
	memset(lines->square_first, 0, sizeof lines->square_first);
	for (uint32_t i = 0; i < lines->count; i++) {
		const RoadsPiece *const piece = &lines->pieces[i];
		const int32_t x = (piece->from[0] + piece->to[0]) / 2 / SQUARE_UNITS;
		const int32_t y = (piece->from[1] + piece->to[1]) / 2 / SQUARE_UNITS;
		const uint32_t column = x < 0 ? 0 : x >= ROADS_SQUARES ? ROADS_SQUARES - 1 : (uint32_t)x;
		const uint32_t row = y < 0 ? 0 : y >= ROADS_SQUARES ? ROADS_SQUARES - 1 : (uint32_t)y;
		scratch->square[i] = (uint16_t)(row * ROADS_SQUARES + column);
		lines->square_first[scratch->square[i] + 1]++;
	}
	for (uint32_t square = 0; square < ROADS_SQUARE_COUNT; square++)
		lines->square_first[square + 1] = (uint16_t)(lines->square_first[square + 1] + lines->square_first[square]);
	memcpy(scratch->pieces, lines->pieces, lines->count * sizeof lines->pieces[0]);
	// Where the next piece of each square goes.
	uint16_t *const next = scratch->next;
	memcpy(next, lines->square_first, ROADS_SQUARE_COUNT * sizeof next[0]);
	for (uint32_t i = 0; i < lines->count; i++)
		lines->pieces[next[scratch->square[i]]++] = scratch->pieces[i];
	lines->round_count = 0;
	for (uint32_t i = 0; i < lines->count; i++)
		lines->round_count += lines->pieces[i].round != 0;
	return true;
}

void roads_grid(RoadsTile tile, bool squashed, RoadsGrid *grid)
{
	for (uint32_t row = 0; row <= ROADS_GRID; row++) {
		for (uint32_t column = 0; column <= ROADS_GRID; column++) {
			const uint32_t corner = row * (ROADS_GRID + 1) + column;
			roads_place(tile, column * GRID_UNITS, row * GRID_UNITS, &grid->lat[corner], &grid->lon[corner]);
			const double lat = squashed ? earth_sphere_latitude(grid->lat[corner]) : grid->lat[corner];
			const double cos_lat = cos(lat);
			grid->towards[corner][0] = cos_lat * sin(grid->lon[corner]);
			grid->towards[corner][1] = sin(lat);
			grid->towards[corner][2] = cos_lat * cos(grid->lon[corner]);
		}
	}
	memcpy(grid->middle, grid->towards[ROADS_GRID_CORNERS / 2], sizeof grid->middle);
}

void roads_towards(const RoadsGrid *grid, int32_t x, int32_t y, double towards[3], double *lat, double *lon)
{
	// The cell the place is in, or the one at the edge it is past, and how far across and down that cell it is.
	const int32_t column = x < 0 ? 0 : x >= ROADS_EXTENT ? ROADS_GRID - 1 : x / GRID_UNITS;
	const int32_t row = y < 0 ? 0 : y >= ROADS_EXTENT ? ROADS_GRID - 1 : y / GRID_UNITS;
	const double across = (double)(x - column * GRID_UNITS) / GRID_UNITS;
	const double down = (double)(y - row * GRID_UNITS) / GRID_UNITS;
	const uint32_t corner = (uint32_t)row * (ROADS_GRID + 1) + (uint32_t)column;
	const uint32_t corners[4] = { corner, corner + 1, corner + ROADS_GRID + 1, corner + ROADS_GRID + 2 };
	const double shares[4] = { (1.0 - across) * (1.0 - down), across * (1.0 - down), (1.0 - across) * down,
		across * down };
	double length = 0.0;
	*lat = 0.0;
	*lon = 0.0;
	for (uint32_t axis = 0; axis < 3; axis++) {
		towards[axis] = 0.0;
		for (uint32_t i = 0; i < 4; i++)
			towards[axis] += grid->towards[corners[i]][axis] * shares[i];
		length += towards[axis] * towards[axis];
	}
	length = sqrt(length);
	for (uint32_t axis = 0; axis < 3; axis++)
		towards[axis] /= length;
	for (uint32_t i = 0; i < 4; i++) {
		*lat += grid->lat[corners[i]] * shares[i];
		*lon += grid->lon[corners[i]] * shares[i];
	}
}

float roads_square(const RoadsGrid *grid, uint32_t square, double towards[3])
{
	const int32_t x = (int32_t)(square % ROADS_SQUARES) * SQUARE_UNITS + SQUARE_UNITS / 2;
	const int32_t y = (int32_t)(square / ROADS_SQUARES) * SQUARE_UNITS + SQUARE_UNITS / 2;
	double lat = 0.0;
	double lon = 0.0;
	roads_towards(grid, x, y, towards, &lat, &lon);
	// A piece's middle is in the square, and its ends half a piece from that at the most.
	double corner[3];
	const int32_t past = SQUARE_UNITS / 2 + (int32_t)CELLS[COARSER - 1];
	roads_towards(grid, x + past, y + past, corner, &lat, &lon);
	double far = 0.0;
	for (uint32_t axis = 0; axis < 3; axis++)
		far += (corner[axis] - towards[axis]) * (corner[axis] - towards[axis]);
	return (float)sqrt(far);
}

void roads_ribbon(const RoadsGrid *grid, const double from[3], float from_height, const double to[3],
	float to_height, bool all_round, float vertices[ROADS_RIBBON_VERTICES][ROADS_VERTEX_FLOATS])
{
	// The corners of a ribbon: which side of the line, and which end.
	static const float CORNERS[ROADS_RIBBON_VERTICES] = { 1.0f, -1.0f, 2.0f, -2.0f };
	for (uint32_t i = 0; i < ROADS_RIBBON_VERTICES; i++) {
		for (uint32_t axis = 0; axis < 3; axis++) {
			vertices[i][axis] = (float)(from[axis] * (1.0 + (double)from_height) - grid->middle[axis]);
			vertices[i][3 + axis] = (float)(to[axis] * (1.0 + (double)to_height) - grid->middle[axis]);
		}
		// A panorama's corners are 3 and 4, as the others' are 1 and 2.
		vertices[i][6] = CORNERS[i] + (all_round ? (CORNERS[i] < 0.0f ? -2.0f : 2.0f) : 0.0f);
	}
}

void roads_ribbon_indices(uint16_t *indices, uint32_t count)
{
	static const uint16_t ONE[ROADS_RIBBON_INDICES] = { 0, 1, 2, 2, 1, 3 };
	for (uint32_t i = 0; i < count; i++) {
		for (uint32_t j = 0; j < ROADS_RIBBON_INDICES; j++)
			indices[i * ROADS_RIBBON_INDICES + j] = (uint16_t)(i * ROADS_RIBBON_VERTICES + ONE[j]);
	}
}

void roads_vertex_constants(const Camera *camera, const RoadsGrid *grid, float width, float height,
	float half_width, float nearer, float constants[ROADS_VERTEX_CONSTANTS])
{
	memcpy(constants, camera->ground_projection.m, sizeof camera->ground_projection.m);
	// The third row is the way the camera looks, times a number the near plane is in the fourth column times:
	// a depth is what the fourth column gives over the distance, less that number, so more of the fourth is
	// the depth of a place that much nearer.
	const float scale = sqrtf(constants[2] * constants[2] + constants[6] * constants[6] + constants[10] * constants[10]);
	const float near_plane = fabsf(constants[14]) / fmaxf(scale, 1e-12f);
	constants[14] *= 1.0f + nearer;
	float *const rest = constants + 16;
	rest[0] = (float)(grid->middle[0] - camera->eye_exact[0]);
	rest[1] = (float)(grid->middle[1] - camera->eye_exact[1]);
	rest[2] = (float)(grid->middle[2] - camera->eye_exact[2]);
	// A piece that goes behind the camera is cut off a little way in front of it, past where the nearer depth
	// would have the frame's near edge cut it.
	rest[3] = near_plane * (1.0f + nearer) * 1.02f;
	rest[4] = width * 0.5f;
	rest[5] = height * 0.5f;
	rest[6] = half_width / (width * 0.5f);
	rest[7] = half_width / (height * 0.5f);
}

void roads_pixel_constants(float shown, float half_width, float constants[ROADS_PIXEL_CONSTANTS])
{
	constants[0] = COLOR[0];
	constants[1] = COLOR[1];
	constants[2] = COLOR[2];
	constants[3] = shown;
	constants[4] = half_width;
	constants[5] = half_width * LIGHT_SHARE;
	constants[6] = EDGE_DARK;
	constants[7] = 0.0f;
	constants[8] = ROUND_COLOR[0];
	constants[9] = ROUND_COLOR[1];
	constants[10] = ROUND_COLOR[2];
	constants[11] = 0.0f;
}
