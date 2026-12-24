#include "minimap.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum {
	TILES_ACROSS = 1 << MINIMAP_ZOOM,
	// A vector tile's fields (the Mapbox Vector Tile specification, 2.1): a tile's layers; a layer's name, its
	// features, the names its features are tagged with, the values, and how many units its side has; a
	// feature's tags, a name's number and a value's by turns, its kind and its geometry; a value that is text.
	TILE_LAYERS = 3,
	LAYER_NAME = 1,
	LAYER_FEATURES = 2,
	LAYER_KEYS = 3,
	LAYER_VALUES = 4,
	LAYER_EXTENT = 5,
	FEATURE_TAGS = 2,
	FEATURE_KIND = 3,
	FEATURE_GEOMETRY = 4,
	VALUE_TEXT = 1,
	VALUE_INT = 4,
	VALUE_SINT = 6,
	VALUE_BOOL = 7,
	KIND_POINT = 1,
	KIND_LINE = 2,
	// The commands of a geometry: go to a place, draw a line to one, close a ring.
	MOVE_TO = 1,
	LINE_TO = 2,
	CLOSE = 7,
	// A piece of road is this many units long or more, a metre or two, but for a line's last.
	PIECE_LEAST = 5,
	// What a feature may be tagged with that is read.
	TAG_CLASS = 0,
	TAG_SUBCLASS,
	TAG_BRUNNEL,
	TAG_NAME,
	TAG_NAME_LATIN,
	TAG_REF,
	TAG_ONEWAY,
	TAGS,
	NO_ROAD = 0xFF,
	NO_LABEL = 0xFF,
};

static const char *const TAG_NAMES[TAGS] = { "class", "subclass", "brunnel", "name", "name:latin", "ref",
	"oneway" };
// A value that is a number over 0 or under it is read as one of these texts: a road's "oneway" is 1 for a
// road driven only the way it is drawn, and -1 for one driven only the other way.
static const uint8_t NUMBER_OVER[] = "+";
static const uint8_t NUMBER_UNDER[] = "-";
static const double PI = 3.14159265358979323846;
static const double AROUND_M = 40075016.686;
// How wide each kind of road is drawn, metres, and how light.
static const float WIDTH_M[MINIMAP_KINDS] = { 3.0f, 5.5f, 8.5f, 11.0f };
static const float TONE[MINIMAP_KINDS] = { 0.0f, 0.3f, 0.7f, 1.0f };
// A name is written this share of the map's half side from its middle, if its road has a piece there, and
// not within this many pixels of the middle, where the car is, nor of another name or the map's edge.
static const float LABEL_AWAY = 0.5f;
static const float LABEL_CLEAR_PX = 16.0f;
static const float LABEL_GAP_PX = 3.0f;

// Across and down the map of the whole Earth, 0 to 1, as the web's tiles have a place.
static void across_down(double lat, double lon, double *across, double *down)
{
	const double most = 85.0511 * PI / 180.0;
	const double within = fmin(fmax(lat, -most), most);
	const double turns = (lon + PI) / (2.0 * PI);
	*across = turns - floor(turns);
	*down = fmin(fmax((1.0 - log(tan(within) + 1.0 / cos(within)) / PI) / 2.0, 0.0), 1.0);
}

void minimap_tile_at(double lat, double lon, uint32_t *x, uint32_t *y)
{
	double across;
	double down;
	across_down(lat, lon, &across, &down);
	const uint32_t tile_x = (uint32_t)(across * TILES_ACROSS);
	const uint32_t tile_y = (uint32_t)(down * TILES_ACROSS);
	*x = tile_x >= TILES_ACROSS ? TILES_ACROSS - 1 : tile_x;
	*y = tile_y >= TILES_ACROSS ? TILES_ACROSS - 1 : tile_y;
}

// A unit of a tile in metres, at a latitude.
static double unit_m(double lat)
{
	return cos(lat) * AROUND_M / TILES_ACROSS / MINIMAP_EXTENT;
}

uint32_t minimap_tiles_about(double lat, double lon, double reach_m, uint32_t x[MINIMAP_TILES_MAX],
	uint32_t y[MINIMAP_TILES_MAX])
{
	double across;
	double down;
	across_down(lat, lon, &across, &down);
	minimap_tile_at(lat, lon, &x[0], &y[0]);
	// How far into its tile the place is, and whether the square reaches over the nearer edge each way.
	const double reach = reach_m / (unit_m(lat) * MINIMAP_EXTENT);
	const double in_x = across * TILES_ACROSS - (double)x[0];
	const double in_y = down * TILES_ACROSS - (double)y[0];
	const int32_t step_x = in_x < reach ? -1 : in_x > 1.0 - reach ? 1 : 0;
	const int32_t step_y = in_y < reach ? -1 : in_y > 1.0 - reach ? 1 : 0;
	const uint32_t next_x = (uint32_t)((int32_t)x[0] + step_x + TILES_ACROSS) % TILES_ACROSS;
	const int32_t next_y = (int32_t)y[0] + step_y;
	const bool down_too = step_y != 0 && next_y >= 0 && next_y < TILES_ACROSS;
	uint32_t count = 1;
	if (step_x != 0) {
		x[count] = next_x;
		y[count++] = y[0];
	}
	if (down_too) {
		x[count] = x[0];
		y[count++] = (uint32_t)next_y;
	}
	if (step_x != 0 && down_too) {
		x[count] = next_x;
		y[count++] = (uint32_t)next_y;
	}
	return count;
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

static bool same_text(Run text, const char *wanted)
{
	const size_t size = strlen(wanted);
	return (size_t)(text.end - text.at) == size && memcmp(text.at, wanted, size) == 0;
}

static int64_t zigzag(uint64_t value)
{
	return (int64_t)(value >> 1) ^ -(int64_t)(value & 1);
}

// The next letter of a text as UTF-8 has it, or 0 at its end or at bytes that are no letter.
static uint32_t next_letter(const uint8_t **at, const uint8_t *end)
{
	if (*at >= end)
		return 0;
	const uint8_t first = *(*at)++;
	if (first < 0x80)
		return first;
	const uint32_t more = first >= 0xF0 ? 3 : first >= 0xE0 ? 2 : first >= 0xC0 ? 1 : 0;
	if (more == 0 || (uint32_t)(end - *at) < more)
		return 0;
	uint32_t letter = first & (0x3Fu >> more);
	for (uint32_t i = 0; i < more; i++) {
		const uint8_t byte = *(*at)++;
		if ((byte & 0xC0) != 0x80)
			return 0;
		letter = letter << 6 | (byte & 0x3F);
	}
	return letter;
}

bool minimap_name(const uint8_t *text, size_t size_bytes, char name[MINIMAP_NAME_MAX])
{
	const uint8_t *at = text;
	const uint8_t *const end = text + size_bytes;
	uint32_t length = 0;
	while (at < end) {
		const uint8_t *const from = at;
		uint32_t letter = next_letter(&at, end);
		// The quotes and dashes of careful writing, which the font lacks, as a keyboard has them.
		if (letter == 0x2018 || letter == 0x2019 || letter == 0x2032)
			letter = '\'';
		else if (letter == 0x201C || letter == 0x201D)
			letter = '"';
		else if (letter >= 0x2010 && letter <= 0x2015)
			letter = '-';
		const bool plain = letter >= 0x20 && letter < 0x7F;
		const bool written = plain || (letter >= 0xA0 && letter < 0x250) || (letter >= 0x370 && letter < 0x500);
		if (!written)
			return false;
		const uint32_t bytes = plain ? 1 : (uint32_t)(at - from);
		if (length + bytes >= MINIMAP_NAME_MAX)
			break;
		if (plain)
			name[length] = (char)letter;
		else
			memcpy(name + length, from, bytes);
		length += bytes;
	}
	name[length] = '\0';
	return length > 0;
}

// What a layer is read with: its values' texts, by their numbers, which of its tags' names are the ones read,
// and its units to the tile's own.
typedef struct {
	Run *values;
	uint32_t value_count;
	uint64_t tags[TAGS];
	double scale;
} Layer;

// A layer's names and values. False without memory or if it is garbled.
static bool layer_words(Run run, Layer *layer)
{
	Run counted = run;
	uint32_t number;
	uint64_t value;
	Run bytes;
	uint32_t values = 0;
	while (field(&counted, &number, &value, &bytes))
		values += number == LAYER_VALUES;
	if (counted.bad)
		return false;
	layer->values = malloc((values ? values : 1) * sizeof layer->values[0]);
	if (!layer->values)
		return false;
	layer->value_count = 0;
	layer->scale = 1.0;
	for (uint32_t i = 0; i < TAGS; i++)
		layer->tags[i] = UINT64_MAX;
	uint64_t key = 0;
	while (field(&run, &number, &value, &bytes)) {
		if (number == LAYER_KEYS) {
			for (uint32_t i = 0; i < TAGS; i++)
				if (same_text(bytes, TAG_NAMES[i]))
					layer->tags[i] = key;
			key++;
		} else if (number == LAYER_VALUES) {
			// A value's text, if it is one: its first field of that kind.
			Run text = { NULL, NULL, false };
			Run inside = bytes;
			uint32_t inner;
			uint64_t inner_value;
			Run inner_bytes;
			while (field(&inside, &inner, &inner_value, &inner_bytes))
				if (inner == VALUE_TEXT && !text.at) {
					text = inner_bytes;
				} else if (inner >= VALUE_INT && inner <= VALUE_BOOL && !text.at) {
					// A signed one is folded as a geometry's steps are; a plain one under 0 is its 64 bits.
					const int64_t number_value = inner == VALUE_SINT ? zigzag(inner_value) : (int64_t)inner_value;
					if (number_value > 0)
						text = (Run){ NUMBER_OVER, NUMBER_OVER + 1, false };
					else if (number_value < 0)
						text = (Run){ NUMBER_UNDER, NUMBER_UNDER + 1, false };
				}
			layer->values[layer->value_count++] = text;
		} else if (number == LAYER_EXTENT && value > 0) {
			layer->scale = (double)MINIMAP_EXTENT / (double)value;
		}
	}
	return !run.bad;
}

// The texts a feature is tagged with, of those read; a tag it lacks has none.
static bool feature_tags(const Layer *layer, Run tags, Run texts[TAGS])
{
	for (uint32_t i = 0; i < TAGS; i++)
		texts[i] = (Run){ NULL, NULL, false };
	while (tags.at < tags.end && !tags.bad) {
		const uint64_t key = varint(&tags);
		const uint64_t value = varint(&tags);
		if (tags.bad || value >= layer->value_count)
			continue;
		for (uint32_t i = 0; i < TAGS; i++)
			if (layer->tags[i] == key)
				texts[i] = layer->values[value];
	}
	return !tags.bad;
}

// The kind of road a feature is, or NO_ROAD: what isn't driven on, a railway, a ferry or a path, is none, and
// neither is a road in a tunnel, which would be drawn across the houses over it.
static uint32_t road_kind(const Run texts[TAGS])
{
	const Run class = texts[TAG_CLASS];
	if (!class.at || (texts[TAG_BRUNNEL].at && same_text(texts[TAG_BRUNNEL], "tunnel")))
		return NO_ROAD;
	if (same_text(class, "motorway") || same_text(class, "trunk"))
		return MINIMAP_HIGHWAY;
	if (same_text(class, "primary") || same_text(class, "secondary"))
		return MINIMAP_MAIN;
	if (same_text(class, "tertiary") || same_text(class, "minor") || same_text(class, "busway"))
		return MINIMAP_STREET;
	if (same_text(class, "service") || same_text(class, "track") || same_text(class, "raceway"))
		return MINIMAP_LANE;
	// A street for walking is a street all the same; a footpath beside a road isn't.
	if (same_text(class, "path") && texts[TAG_SUBCLASS].at && same_text(texts[TAG_SUBCLASS], "pedestrian"))
		return MINIMAP_LANE;
	return NO_ROAD;
}

// A feature's name as the font writes it: the Latin one if there is one, else its own, else its number.
static bool feature_name(const Run texts[TAGS], char name[MINIMAP_NAME_MAX])
{
	static const uint32_t order[3] = { TAG_NAME_LATIN, TAG_NAME, TAG_REF };
	for (uint32_t i = 0; i < 3; i++) {
		const Run text = texts[order[i]];
		if (text.at && minimap_name(text.at, (size_t)(text.end - text.at), name))
			return true;
	}
	return false;
}

// Which of a tile's names a name is, added if it is new; MINIMAP_NO_NAME with no room for another.
static uint16_t name_number(MinimapTile *tile, const char name[MINIMAP_NAME_MAX])
{
	for (uint32_t i = 0; i < tile->name_count; i++)
		if (strcmp(tile->names[i], name) == 0)
			return (uint16_t)i;
	if (tile->name_count == MINIMAP_NAMES_MAX)
		return MINIMAP_NO_NAME;
	memcpy(tile->names[tile->name_count], name, MINIMAP_NAME_MAX);
	return (uint16_t)tile->name_count++;
}

// A line's pieces, into `pieces`: those in the tile itself, as its edges' are its neighbours' too, and each
// long enough to tell on the map.
static bool line_pieces(Run run, double scale, uint32_t kind, uint32_t oneway, uint16_t name, MinimapPiece *pieces,
	uint32_t *count, uint32_t room, uint32_t *left_out)
{
	int64_t x = 0;
	int64_t y = 0;
	double from_x = 0.0;
	double from_y = 0.0;
	while (run.at < run.end && !run.bad) {
		const uint64_t command = varint(&run);
		const uint32_t what = (uint32_t)(command & 7);
		const uint64_t steps = command >> 3;
		if (what == CLOSE)
			continue;
		if (what != MOVE_TO && what != LINE_TO)
			return false;
		for (uint64_t i = 0; i < steps && !run.bad; i++) {
			x += zigzag(varint(&run));
			y += zigzag(varint(&run));
			const double to_x = (double)x * scale;
			const double to_y = (double)y * scale;
			if (what == MOVE_TO) {
				from_x = to_x;
				from_y = to_y;
				continue;
			}
			const bool last = i + 1 == steps;
			const double long_squared = (to_x - from_x) * (to_x - from_x) + (to_y - from_y) * (to_y - from_y);
			if (run.bad || (!last && long_squared < (double)(PIECE_LEAST * PIECE_LEAST)))
				continue;
			const double mid_x = (from_x + to_x) / 2.0;
			const double mid_y = (from_y + to_y) / 2.0;
			const bool inside = mid_x >= 0.0 && mid_x < MINIMAP_EXTENT && mid_y >= 0.0 && mid_y < MINIMAP_EXTENT &&
				fabs(from_x) < 30000.0 && fabs(from_y) < 30000.0 && fabs(to_x) < 30000.0 && fabs(to_y) < 30000.0;
			if (inside && long_squared > 0.0) {
				if (*count < room)
					pieces[(*count)++] = (MinimapPiece){ { (int16_t)lround(from_x), (int16_t)lround(from_y) },
						{ (int16_t)lround(to_x), (int16_t)lround(to_y) }, name, (uint8_t)kind, (uint8_t)oneway };
				else
					(*left_out)++;
			}
			from_x = to_x;
			from_y = to_y;
		}
	}
	return !run.bad;
}

// A point's place, the first of a geometry.
static bool point_place(Run run, double scale, int16_t at[2])
{
	const uint64_t command = varint(&run);
	if (run.bad || (command & 7) != MOVE_TO || command >> 3 == 0)
		return false;
	const double x = (double)zigzag(varint(&run)) * scale;
	const double y = (double)zigzag(varint(&run)) * scale;
	if (run.bad || fabs(x) > 30000.0 || fabs(y) > 30000.0)
		return false;
	at[0] = (int16_t)lround(x);
	at[1] = (int16_t)lround(y);
	return true;
}

enum { LAYER_OTHER, LAYER_ROADS, LAYER_ROAD_NAMES, LAYER_PLACES };

static bool read_feature(MinimapTile *tile, const Layer *layer, uint32_t which, Run run)
{
	uint32_t number;
	uint64_t value;
	Run bytes;
	Run tags = { NULL, NULL, false };
	Run geometry = { NULL, NULL, false };
	uint64_t kind = 0;
	while (field(&run, &number, &value, &bytes)) {
		if (number == FEATURE_TAGS)
			tags = bytes;
		else if (number == FEATURE_GEOMETRY)
			geometry = bytes;
		else if (number == FEATURE_KIND)
			kind = value;
	}
	if (run.bad)
		return false;
	Run texts[TAGS];
	if (!geometry.at || !feature_tags(layer, tags, texts))
		return geometry.at == NULL;
	char name[MINIMAP_NAME_MAX];
	if (which == LAYER_PLACES) {
		// What a street's own neighbourhood would be called: not a country, a state or a house by itself.
		const Run class = texts[TAG_CLASS];
		const bool local = class.at && (same_text(class, "suburb") || same_text(class, "quarter") ||
			same_text(class, "neighbourhood") || same_text(class, "village") || same_text(class, "town") ||
			same_text(class, "city") || same_text(class, "hamlet"));
		if (kind != KIND_POINT || !local || tile->place_count == MINIMAP_PLACES_MAX || !feature_name(texts, name))
			return true;
		MinimapPlace *const place = &tile->places[tile->place_count];
		if (!point_place(geometry, layer->scale, place->at))
			return true;
		memcpy(place->name, name, MINIMAP_NAME_MAX);
		tile->place_count++;
		return true;
	}
	const uint32_t road = road_kind(texts);
	if (kind != KIND_LINE || road == NO_ROAD)
		return true;
	// Which way it is driven, if only one: 1 the way its line is drawn, 2 the other.
	const Run way = texts[TAG_ONEWAY];
	// And 3 for a street for walking, which nothing is driven along.
	const uint32_t oneway = same_text(texts[TAG_CLASS], "path") ? 3u : !way.at ? 0u : same_text(way, "+") ? 1u :
		same_text(way, "-") ? 2u : 0u;
	if (which == LAYER_ROADS)
		return line_pieces(geometry, layer->scale, road, oneway, MINIMAP_NO_NAME, tile->roads, &tile->road_count,
			MINIMAP_ROADS_MAX, &tile->left_out);
	if (!feature_name(texts, name))
		return true;
	const uint16_t named = name_number(tile, name);
	if (named == MINIMAP_NO_NAME)
		return true;
	return line_pieces(geometry, layer->scale, road, oneway, named, tile->named, &tile->named_count,
		MINIMAP_NAMED_MAX, &tile->left_out);
}

static bool read_layer(MinimapTile *tile, Run run)
{
	uint32_t number;
	uint64_t value;
	Run bytes;
	uint32_t which = LAYER_OTHER;
	Run named = run;
	while (field(&named, &number, &value, &bytes)) {
		if (number != LAYER_NAME)
			continue;
		which = same_text(bytes, "transportation") ? LAYER_ROADS : same_text(bytes, "transportation_name") ?
			LAYER_ROAD_NAMES : same_text(bytes, "place") ? LAYER_PLACES : LAYER_OTHER;
	}
	if (named.bad)
		return false;
	if (which == LAYER_OTHER)
		return true;
	Layer layer = { .values = NULL };
	bool whole = layer_words(run, &layer);
	while (whole && field(&run, &number, &value, &bytes))
		if (number == LAYER_FEATURES)
			whole = read_feature(tile, &layer, which, bytes);
	free(layer.values);
	return whole && !run.bad;
}

void minimap_tile_free(MinimapTile *tile)
{
	free(tile->roads);
	free(tile->named);
	free(tile->names);
	free(tile->places);
	*tile = (MinimapTile){ 0 };
}

bool minimap_tile_read(MinimapTile *tile, const uint8_t *bytes, size_t size_bytes, uint32_t x, uint32_t y)
{
	*tile = (MinimapTile){ .x = x, .y = y };
	tile->roads = malloc(MINIMAP_ROADS_MAX * sizeof tile->roads[0]);
	tile->named = malloc(MINIMAP_NAMED_MAX * sizeof tile->named[0]);
	tile->names = malloc(MINIMAP_NAMES_MAX * sizeof tile->names[0]);
	tile->places = malloc(MINIMAP_PLACES_MAX * sizeof tile->places[0]);
	bool whole = tile->roads && tile->named && tile->names && tile->places;
	Run run = { bytes, bytes + size_bytes, false };
	uint32_t number;
	uint64_t value;
	Run layer;
	while (whole && field(&run, &number, &value, &layer))
		if (number == TILE_LAYERS)
			whole = read_layer(tile, layer);
	if (!whole || run.bad) {
		minimap_tile_free(tile);
		return false;
	}
	// No more memory than there is to keep; a smaller block that can't be had leaves the larger.
	MinimapPiece *const roads = realloc(tile->roads, (tile->road_count ? tile->road_count : 1) * sizeof roads[0]);
	MinimapPiece *const named = realloc(tile->named, (tile->named_count ? tile->named_count : 1) * sizeof named[0]);
	char (*const names)[MINIMAP_NAME_MAX] =
		realloc(tile->names, (tile->name_count ? tile->name_count : 1) * sizeof names[0]);
	tile->roads = roads ? roads : tile->roads;
	tile->named = named ? named : tile->named;
	tile->names = names ? names : tile->names;
	return true;
}

// A window's measure of the tiles: where its middle is in units from the map of the Earth's north-west
// corner, and a unit in metres there.
typedef struct {
	double x;
	double y;
	double unit;
} Middle;

static Middle middle_of(double lat, double lon)
{
	double across;
	double down;
	across_down(lat, lon, &across, &down);
	return (Middle){ across * TILES_ACROSS * MINIMAP_EXTENT, down * TILES_ACROSS * MINIMAP_EXTENT, unit_m(lat) };
}

// A tile's units east of the window's middle the short way round the Earth, and south of it.
static void from_middle(const Middle *middle, const MinimapTile *tile, const int16_t at[2], float *east, float *north)
{
	const double around = (double)TILES_ACROSS * MINIMAP_EXTENT;
	double x = (double)tile->x * MINIMAP_EXTENT + (double)at[0] - middle->x;
	x -= around * floor(x / around + 0.5);
	const double y = (double)tile->y * MINIMAP_EXTENT + (double)at[1] - middle->y;
	*east = (float)(x * middle->unit);
	*north = (float)(-y * middle->unit);
}

// Which of a window's names a tile's name is, added if it is new; NO_LABEL with no room for another.
static uint8_t window_name(MinimapWindow *window, const char *name, uint32_t kind)
{
	for (uint32_t i = 0; i < window->name_count; i++) {
		if (strcmp(window->names[i], name) == 0) {
			window->name_kinds[i] = kind > window->name_kinds[i] ? (uint8_t)kind : window->name_kinds[i];
			return (uint8_t)i;
		}
	}
	if (window->name_count == MINIMAP_SHOWN_NAMES_MAX)
		return NO_LABEL;
	memcpy(window->names[window->name_count], name, MINIMAP_NAME_MAX);
	window->name_kinds[window->name_count] = (uint8_t)kind;
	return (uint8_t)window->name_count++;
}

void minimap_window(MinimapWindow *window, const MinimapTile *const *tiles, uint32_t tile_count, double lat,
	double lon, double reach_m)
{
	window->known = tile_count > 0;
	window->lat = lat;
	window->lon = lon;
	window->road_count = 0;
	window->named_count = 0;
	window->name_count = 0;
	window->place[0] = '\0';
	window->left_out = 0;
	const Middle middle = middle_of(lat, lon);
	const float reach = (float)reach_m;
	// The greatest roads first, so that it is lanes that are left out of a window with no room; and then the
	// other way round, for the greatest to be drawn last and over the others.
	for (uint32_t kind = MINIMAP_KINDS; kind-- > 0;) {
		for (uint32_t t = 0; t < tile_count; t++) {
			const MinimapTile *const tile = tiles[t];
			for (uint32_t i = 0; i < tile->road_count; i++) {
				const MinimapPiece *const piece = &tile->roads[i];
				if (piece->kind != kind)
					continue;
				MinimapShown shown = { .kind = (uint8_t)kind, .name = NO_LABEL, .oneway = piece->oneway };
				from_middle(&middle, tile, piece->from, &shown.from[0], &shown.from[1]);
				from_middle(&middle, tile, piece->to, &shown.to[0], &shown.to[1]);
				if (fminf(shown.from[0], shown.to[0]) > reach || fmaxf(shown.from[0], shown.to[0]) < -reach ||
					fminf(shown.from[1], shown.to[1]) > reach || fmaxf(shown.from[1], shown.to[1]) < -reach)
					continue;
				if (window->road_count < MINIMAP_SHOWN_MAX)
					window->roads[window->road_count++] = shown;
				else
					window->left_out++;
			}
		}
	}
	for (uint32_t i = 0; i < window->road_count / 2; i++) {
		const MinimapShown kept = window->roads[i];
		window->roads[i] = window->roads[window->road_count - 1 - i];
		window->roads[window->road_count - 1 - i] = kept;
	}
	float nearest = 1e30f;
	for (uint32_t t = 0; t < tile_count; t++) {
		const MinimapTile *const tile = tiles[t];
		for (uint32_t i = 0; i < tile->named_count; i++) {
			const MinimapPiece *const piece = &tile->named[i];
			MinimapShown shown = { .kind = piece->kind };
			from_middle(&middle, tile, piece->from, &shown.from[0], &shown.from[1]);
			from_middle(&middle, tile, piece->to, &shown.to[0], &shown.to[1]);
			if (fminf(shown.from[0], shown.to[0]) > reach || fmaxf(shown.from[0], shown.to[0]) < -reach ||
				fminf(shown.from[1], shown.to[1]) > reach || fmaxf(shown.from[1], shown.to[1]) < -reach ||
				window->named_count == MINIMAP_SHOWN_NAMED_MAX)
				continue;
			shown.name = window_name(window, tile->names[piece->name], piece->kind);
			if (shown.name != NO_LABEL)
				window->named[window->named_count++] = shown;
		}
		for (uint32_t i = 0; i < tile->place_count; i++) {
			float east;
			float north;
			from_middle(&middle, tile, tile->places[i].at, &east, &north);
			const float away = east * east + north * north;
			if (away < nearest) {
				nearest = away;
				memcpy(window->place, tile->places[i].name, MINIMAP_NAME_MAX);
			}
		}
	}
}

void minimap_place(const MinimapWindow *window, double lat, double lon, float *east, float *north)
{
	const Middle middle = middle_of(window->lat, window->lon);
	const Middle place = middle_of(lat, lon);
	const double around = (double)TILES_ACROSS * MINIMAP_EXTENT;
	double x = place.x - middle.x;
	x -= around * floor(x / around + 0.5);
	*east = (float)(x * middle.unit);
	*north = (float)(-(place.y - middle.y) * middle.unit);
}

void minimap_unplace(const MinimapWindow *window, float east, float north, double *lat, double *lon)
{
	const Middle middle = middle_of(window->lat, window->lon);
	const double around = (double)TILES_ACROSS * MINIMAP_EXTENT;
	const double across = (middle.x + (double)east / middle.unit) / around;
	const double down = (middle.y - (double)north / middle.unit) / around;
	*lon = (across - floor(across)) * 2.0 * PI - PI;
	*lat = atan(sinh(PI * (1.0 - 2.0 * down)));
}

// How far a place is from a piece, squared.
static float away_squared(const MinimapShown *piece, float east, float north)
{
	const float along_e = piece->to[0] - piece->from[0];
	const float along_n = piece->to[1] - piece->from[1];
	const float length_squared = along_e * along_e + along_n * along_n;
	const float share = length_squared > 0.0f ? fminf(fmaxf(((east - piece->from[0]) * along_e +
		(north - piece->from[1]) * along_n) / length_squared, 0.0f), 1.0f) : 0.0f;
	const float off_e = east - (piece->from[0] + along_e * share);
	const float off_n = north - (piece->from[1] + along_n * share);
	return off_e * off_e + off_n * off_n;
}

uint32_t minimap_street(const MinimapWindow *window, float east, float north, float reach_m)
{
	uint32_t found = NO_LABEL;
	float least = reach_m * reach_m;
	for (uint32_t i = 0; i < window->named_count; i++) {
		const float away = away_squared(&window->named[i], east, north);
		if (away <= least) {
			least = away;
			found = window->named[i].name;
		}
	}
	return found;
}

// Half of what is taken for a road where Google's meshes are drawn with the roads known, by its kind: a
// lane, a street, a main road, a motorway's one side. From kerb to kerb with the cars parked along it, and
// generous: a main road in a city's middle is six lanes, and what stands in a road's way and is low goes
// down onto it whether it is a car or not. A map of roads has their middles, not their widths.
static const float ROADWAY_HALF_M[MINIMAP_KINDS] = { 3.0f, 6.0f, 10.5f, 12.0f };
// And half of what is surely road, for what is laid on one: the leaves.
static const float ROAD_HALF_M[MINIMAP_KINDS] = { 3.0f, 5.0f, 7.0f, 8.5f };
enum { ROADWAY_FOUND_MAX = 40 };
// Two pieces are one if an end of each is within this far of the other's, metres, and they turn by less
// than the angle whose cosine this is, 6 degrees.
static const float ROADWAY_JOINED_M = 0.6f;
static const float ROADWAY_STRAIGHT = 0.9945f;

float minimap_road_half_m(uint32_t kind)
{
	return ROAD_HALF_M[kind < MINIMAP_KINDS ? kind : MINIMAP_KINDS - 1];
}

float minimap_roadway_half_m(uint32_t kind)
{
	return ROADWAY_HALF_M[kind < MINIMAP_KINDS ? kind : MINIMAP_KINDS - 1];
}

// A piece found: its ends from the place, half its road's width and its length.
typedef struct {
	float from[2];
	float to[2];
	float half;
	float length;
} RoadwayFound;

static float found_length(const RoadwayFound *found)
{
	return hypotf(found->to[0] - found->from[0], found->to[1] - found->from[1]);
}

// Makes two pieces one, in `a`, if they go on straight from one another. `b` is then of no length.
static bool roadway_join(RoadwayFound *a, RoadwayFound *b)
{
	if (a->length <= 0.0f || b->length <= 0.0f)
		return false;
	for (uint32_t ends = 0; ends < 4; ends++) {
		// The end of `a` and the end of `b` that meet, and their far ends.
		const float *const a_near = ends & 1 ? a->to : a->from;
		const float *const a_far = ends & 1 ? a->from : a->to;
		const float *const b_near = ends & 2 ? b->to : b->from;
		const float *const b_far = ends & 2 ? b->from : b->to;
		if (hypotf(a_near[0] - b_near[0], a_near[1] - b_near[1]) > ROADWAY_JOINED_M)
			continue;
		const float along[2] = { a_near[0] - a_far[0], a_near[1] - a_far[1] };
		const float on[2] = { b_far[0] - b_near[0], b_far[1] - b_near[1] };
		if (along[0] * on[0] + along[1] * on[1] < ROADWAY_STRAIGHT * a->length * b->length)
			continue;
		const RoadwayFound joined = { { a_far[0], a_far[1] }, { b_far[0], b_far[1] },
			a->half > b->half ? a->half : b->half, 0.0f };
		*a = joined;
		a->length = found_length(a);
		b->length = 0.0f;
		return true;
	}
	return false;
}

uint32_t minimap_roadway(const MinimapWindow *window, float east, float north, float reach_m,
	MinimapRoadway *roadway)
{
	memset(roadway, 0, sizeof *roadway);
	if (!window->known)
		return 0;
	RoadwayFound found[ROADWAY_FOUND_MAX];
	uint32_t count = 0;
	for (uint32_t i = 0; i < window->road_count; i++) {
		const MinimapShown *const piece = &window->roads[i];
		const float half = minimap_roadway_half_m(piece->kind);
		// The piece cut to the circle, wider by the road: where along it, 0 to 1, it is within.
		const float from[2] = { piece->from[0] - east, piece->from[1] - north };
		const float step[2] = { piece->to[0] - piece->from[0], piece->to[1] - piece->from[1] };
		const float within = reach_m + half + MINIMAP_ROADWAY_SOFT_M;
		const float a = step[0] * step[0] + step[1] * step[1];
		const float b = from[0] * step[0] + from[1] * step[1];
		const float c = from[0] * from[0] + from[1] * from[1] - within * within;
		if (a < 1e-4f)
			continue;
		const float under = b * b - a * c;
		if (under <= 0.0f)
			continue;
		const float root = sqrtf(under);
		const float first = fmaxf((-b - root) / a, 0.0f);
		const float last = fminf((-b + root) / a, 1.0f);
		if (last - first <= 0.0f)
			continue;
		RoadwayFound cut = { { from[0] + step[0] * first, from[1] + step[1] * first },
			{ from[0] + step[0] * last, from[1] + step[1] * last }, half, 0.0f };
		cut.length = found_length(&cut);
		if (cut.length < 0.5f)
			continue;
		// With no room left the shortest found so far gives way to a longer one.
		uint32_t at = count;
		if (count == ROADWAY_FOUND_MAX) {
			at = 0;
			for (uint32_t k = 1; k < count; k++)
				at = found[k].length < found[at].length ? k : at;
			if (found[at].length >= cut.length)
				continue;
		} else {
			count++;
		}
		found[at] = cut;
	}
	// Those that go on straight from one another are one piece, until none does.
	for (bool joined = true; joined;) {
		joined = false;
		for (uint32_t i = 0; i < count; i++) {
			for (uint32_t k = i + 1; k < count; k++)
				joined = roadway_join(&found[i], &found[k]) || joined;
		}
	}
	// The longest first.
	for (uint32_t kept = 0; kept < MINIMAP_ROADWAY_PIECES; kept++) {
		uint32_t longest = 0;
		for (uint32_t i = 1; i < count; i++)
			longest = found[i].length > found[longest].length ? i : longest;
		if (count == 0 || found[longest].length <= 0.0f)
			break;
		const RoadwayFound *const piece = &found[longest];
		float *const to = roadway->pieces[kept];
		to[0] = piece->from[0];
		to[1] = piece->from[1];
		to[2] = piece->to[0] - piece->from[0];
		to[3] = piece->to[1] - piece->from[1];
		to[4] = 1.0f / (piece->length * piece->length);
		to[5] = piece->half + MINIMAP_ROADWAY_SOFT_M;
		roadway->count++;
		found[longest].length = 0.0f;
	}
	return roadway->count;
}

float minimap_roadway_share(const MinimapRoadway *roadway, float east, float north)
{
	float share = 0.0f;
	for (uint32_t i = 0; i < roadway->count; i++) {
		const float *const piece = roadway->pieces[i];
		const float from[2] = { east - piece[0], north - piece[1] };
		const float along = fminf(fmaxf((from[0] * piece[2] + from[1] * piece[3]) * piece[4], 0.0f), 1.0f);
		const float off[2] = { from[0] - piece[2] * along, from[1] - piece[3] * along };
		share = fmaxf(share, (piece[5] - hypotf(off[0], off[1])) / MINIMAP_ROADWAY_SOFT_M);
	}
	return fminf(share, 1.0f);
}

void minimap_near(const MinimapWindow *window, float east, float north, float reach_m, MinimapNear *near)
{
	near->count = 0;
	// From the last, as the window has its greatest roads last: with more than fit it is lanes that are left out.
	for (uint32_t i = window->known ? window->road_count : 0; i > 0 && near->count < MINIMAP_NEAR_MAX; i--) {
		const MinimapShown *const piece = &window->roads[i - 1];
		const float within = reach_m + minimap_road_half_m(piece->kind);
		if (fminf(piece->from[0], piece->to[0]) - east > within || fmaxf(piece->from[0], piece->to[0]) - east < -within ||
			fminf(piece->from[1], piece->to[1]) - north > within ||
			fmaxf(piece->from[1], piece->to[1]) - north < -within)
			continue;
		if (sqrtf(away_squared(piece, east, north)) <= within)
			near->pieces[near->count++] = (uint16_t)(i - 1);
	}
}

float minimap_road_away(const MinimapWindow *window, const MinimapNear *near, float east, float north,
	float reach_m, float *half_m, float nearest[2])
{
	float least = reach_m;
	*half_m = 0.0f;
	nearest[0] = east;
	nearest[1] = north;
	for (uint32_t i = 0; window->known && i < near->count; i++) {
		if (near->pieces[i] >= window->road_count)
			continue;
		const MinimapShown *const piece = &window->roads[near->pieces[i]];
		// Most pieces are nowhere near: those are passed over before any root is taken.
		const float half = minimap_road_half_m(piece->kind);
		const float within = least + half;
		if (fminf(piece->from[0], piece->to[0]) - east > within || fmaxf(piece->from[0], piece->to[0]) - east < -within ||
			fminf(piece->from[1], piece->to[1]) - north > within ||
			fmaxf(piece->from[1], piece->to[1]) - north < -within)
			continue;
		const float along_e = piece->to[0] - piece->from[0];
		const float along_n = piece->to[1] - piece->from[1];
		const float length_squared = along_e * along_e + along_n * along_n;
		const float share = length_squared > 0.0f ? fminf(fmaxf(((east - piece->from[0]) * along_e +
			(north - piece->from[1]) * along_n) / length_squared, 0.0f), 1.0f) : 0.0f;
		const float on[2] = { piece->from[0] + along_e * share, piece->from[1] + along_n * share };
		const float away = hypotf(east - on[0], north - on[1]) - half;
		if (away < least) {
			least = away;
			*half_m = half;
			nearest[0] = on[0];
			nearest[1] = on[1];
		}
	}
	return least;
}

void minimap_on_map(const MinimapView *view, float east, float north, float *right_px, float *down_px)
{
	const float e = east - view->east;
	const float n = north - view->north;
	const float cos_heading = cosf(view->heading);
	const float sin_heading = sinf(view->heading);
	const float scale = view->half_px / view->half_m;
	*right_px = (e * cos_heading - n * sin_heading) * scale;
	*down_px = -(e * sin_heading + n * cos_heading) * scale;
}

// How many letters a name has.
static uint32_t letters(const char *name)
{
	uint32_t count = 0;
	for (const char *at = name; *at; at++)
		count += ((uint8_t)*at & 0xC0) != 0x80;
	return count;
}

bool minimap_label_box(const MinimapWindow *window, const MinimapView *view, const MinimapLabel *label,
	float box[4])
{
	if (label->name >= window->name_count)
		return false;
	float right;
	float down;
	minimap_on_map(view, label->east, label->north, &right, &down);
	box[2] = (float)letters(window->names[label->name]) * view->letter_px[0];
	box[3] = view->letter_px[1];
	box[0] = right - box[2] / 2.0f;
	box[1] = down - box[3] / 2.0f;
	const float edge = view->half_px - LABEL_GAP_PX;
	return box[0] >= -edge && box[0] + box[2] <= edge && box[1] >= -edge && box[1] + box[3] <= edge;
}

// Whether a label's rectangle is clear of the map's middle and of the rectangles taken.
static bool box_clear(const float box[4], const float taken[][4], uint32_t taken_count)
{
	if (box[0] < LABEL_CLEAR_PX && box[0] + box[2] > -LABEL_CLEAR_PX && box[1] < LABEL_CLEAR_PX &&
		box[1] + box[3] > -LABEL_CLEAR_PX)
		return false;
	for (uint32_t i = 0; i < taken_count; i++)
		if (box[0] < taken[i][0] + taken[i][2] + LABEL_GAP_PX && box[0] + box[2] + LABEL_GAP_PX > taken[i][0] &&
			box[1] < taken[i][1] + taken[i][3] + LABEL_GAP_PX && box[1] + box[3] + LABEL_GAP_PX > taken[i][1])
			return false;
	return true;
}

uint32_t minimap_labels(const MinimapWindow *window, const MinimapView *view, uint32_t skip,
	const MinimapLabel *before, uint32_t before_count, MinimapLabel labels[MINIMAP_LABELS_MAX])
{
	float taken[MINIMAP_LABELS_MAX][4] = { { 0.0f } };
	bool written[MINIMAP_SHOWN_NAMES_MAX] = { false };
	uint32_t count = 0;
	for (uint32_t i = 0; i < before_count && count < MINIMAP_LABELS_MAX; i++) {
		float box[4];
		if (before[i].name == skip || before[i].name >= window->name_count || written[before[i].name] ||
			!minimap_label_box(window, view, &before[i], box) || !box_clear(box, taken, count))
			continue;
		memcpy(taken[count], box, sizeof box);
		written[before[i].name] = true;
		labels[count++] = before[i];
	}
	// For each name not yet written, the piece of its road nearest the ring the names are written on, where
	// the name fits; then the names of the greatest roads first, and of those the best placed.
	MinimapLabel best[MINIMAP_SHOWN_NAMES_MAX] = { { 0 } };
	float off[MINIMAP_SHOWN_NAMES_MAX];
	for (uint32_t i = 0; i < window->name_count; i++)
		off[i] = 1e30f;
	for (uint32_t i = 0; i < window->named_count; i++) {
		const MinimapShown *const piece = &window->named[i];
		if (piece->name >= window->name_count || piece->name == skip || written[piece->name])
			continue;
		const MinimapLabel label = { piece->name, (piece->from[0] + piece->to[0]) / 2.0f,
			(piece->from[1] + piece->to[1]) / 2.0f };
		float box[4];
		if (!minimap_label_box(window, view, &label, box) || !box_clear(box, taken, 0))
			continue;
		const float right = box[0] + box[2] / 2.0f;
		const float down = box[1] + box[3] / 2.0f;
		const float ring = fabsf(sqrtf(right * right + down * down) - view->half_px * LABEL_AWAY);
		if (ring < off[piece->name]) {
			off[piece->name] = ring;
			best[piece->name] = label;
		}
	}
	while (count < MINIMAP_LABELS_MAX) {
		uint32_t next = NO_LABEL;
		for (uint32_t i = 0; i < window->name_count; i++) {
			if (off[i] >= 1e30f)
				continue;
			if (next == NO_LABEL || window->name_kinds[i] > window->name_kinds[next] ||
				(window->name_kinds[i] == window->name_kinds[next] && off[i] < off[next]))
				next = i;
		}
		if (next == NO_LABEL)
			break;
		off[next] = 1e30f;
		float box[4];
		if (!minimap_label_box(window, view, &best[next], box) || !box_clear(box, taken, count))
			continue;
		memcpy(taken[count], box, sizeof box);
		labels[count++] = best[next];
	}
	return count;
}

float minimap_width_m(uint32_t kind)
{
	return WIDTH_M[kind < MINIMAP_KINDS ? kind : MINIMAP_KINDS - 1];
}

uint32_t minimap_ribbons(const MinimapWindow *window, float *vertices)
{
	for (uint32_t i = 0; i < window->road_count; i++) {
		const MinimapShown *const piece = &window->roads[i];
		const float half = minimap_width_m(piece->kind) / 2.0f;
		float along[2] = { piece->to[0] - piece->from[0], piece->to[1] - piece->from[1] };
		const float length = sqrtf(along[0] * along[0] + along[1] * along[1]);
		along[0] = length > 0.0f ? along[0] / length * half : half;
		along[1] = length > 0.0f ? along[1] / length * half : 0.0f;
		// Each end a half width past the piece's own, so that a bend has no notch in it.
		for (uint32_t corner = 0; corner < 4; corner++) {
			const float *const end = corner < 2 ? piece->from : piece->to;
			const float ahead = corner < 2 ? -1.0f : 1.0f;
			const float side = corner % 2 ? 1.0f : -1.0f;
			float *const vertex = vertices + ((size_t)i * 4 + corner) * MINIMAP_VERTEX_FLOATS;
			vertex[0] = end[0];
			vertex[1] = end[1];
			vertex[2] = along[0] * ahead - along[1] * side;
			vertex[3] = along[1] * ahead + along[0] * side;
			vertex[4] = TONE[piece->kind < MINIMAP_KINDS ? piece->kind : 0];
		}
	}
	return window->road_count;
}

void minimap_ribbon_indices(uint16_t *indices, uint32_t pieces)
{
	static const uint16_t corners[6] = { 0, 1, 2, 2, 1, 3 };
	for (uint32_t i = 0; i < pieces; i++)
		for (uint32_t k = 0; k < 6; k++)
			indices[i * 6 + k] = (uint16_t)(i * 4 + corners[k]);
}
