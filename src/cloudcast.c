#include "cloudcast.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "clouds.h"
#include "vecmath.h"

// Where UCAR's server keeps the model's runs as one run of times, the newest word on each, a degree apart.
static const char BASE[] = "https://thredds.ucar.edu/thredds/dodsC/grib/NCEP/GFS/Global_onedeg/Best";
static const char *const VARIABLES[CLOUDCAST_LAYERS] = {
	"Low_cloud_cover_low_cloud",
	"Medium_cloud_cover_middle_cloud",
	"High_cloud_cover_high_cloud",
};
static const char *const NAMES[CLOUDCAST_LAYERS] = { "low", "middle", "high" };
// How much of the map's whole a layer that covers all the sky comes to by itself, and how much of that sum is
// taken for a clear sky. Low cloud is warm, and the satellites' map, which is of how cold a cloud's top is,
// hardly has it: so low cloud alone is none, and only thickens what is over it. Middle cloud alone is a thin
// deck and high cloud alone a little more, as thin high cloud is no brighter in that map than cloud half as
// high; the three together are a front's or a storm's, and come to three quarters. By the sample of 24
// December 2026 that is cloud over half the sky and a deck over two fifths of it. The first numbers, a third
// for low cloud and nothing taken off, had a veil over 85% of the sky, three times the satellites' cloud, and
// the land under a grey sheet.
static const float SHARE[CLOUDCAST_LAYERS] = { 0.15f, 0.45f, 0.55f };
static const float CLEAR_UNDER = 0.15f;

enum {
	HEADER_MAX_BYTES = 4096,
	CELLS = CLOUDCAST_ROWS * CLOUDCAST_COLS,
	// A moment's map with a row and a column to spare.
	PADDED_COLS = CLOUDCAST_COLS + 1,
	PADDED_CELLS = (CLOUDCAST_ROWS + 1) * PADDED_COLS,
	CUBE_TEXELS = CLOUDCAST_FACES * CLOUDCAST_FACE_SIZE * CLOUDCAST_FACE_SIZE,
	UNITS_MAX = 64,
	SAID_MAX = 80,
	// What the file kept in the cache holds before its times: its mark, its layout, its steps, rows and columns.
	PACK_HEADER_BYTES = 20,
};

// The file kept in the cache starts with this mark and the number of its layout.
static const uint32_t PACK_MARK = 0x57474343u;
static const uint32_t PACK_VERSION = 1;
static const double STEP_HOURS = (double)FORECAST_STEP_SECONDS / 3600.0;

void cloudcast_about_url(char url[CLOUDCAST_URL_MAX])
{
	(void)snprintf(url, CLOUDCAST_URL_MAX, "%s.das", BASE);
}

void cloudcast_times_url(char url[CLOUDCAST_URL_MAX])
{
	(void)snprintf(url, CLOUDCAST_URL_MAX, "%s.dods?time", BASE);
}

void cloudcast_layer_url(uint32_t layer, uint32_t first, uint32_t steps, char url[CLOUDCAST_URL_MAX])
{
	(void)snprintf(url, CLOUDCAST_URL_MAX, "%s.dods?%s[%u:1:%u][0:1:%u][0:1:%u]", BASE, VARIABLES[layer],
		(unsigned)first, (unsigned)(first + steps - 1), (unsigned)(CLOUDCAST_ROWS - 1), (unsigned)(CLOUDCAST_COLS - 1));
}

const char *cloudcast_layer_name(uint32_t layer)
{
	return NAMES[layer];
}

// The answers' numbers are big-endian, as the console is and the build machine isn't: each is put together from its
// bytes, which is right on both.
static uint32_t read_u32(const uint8_t *bytes)
{
	return (uint32_t)bytes[0] << 24 | (uint32_t)bytes[1] << 16 | (uint32_t)bytes[2] << 8 | bytes[3];
}

static float read_float(const uint8_t *bytes)
{
	const uint32_t word = read_u32(bytes);
	float value;
	memcpy(&value, &word, sizeof value);
	return value;
}

static double read_double(const uint8_t *bytes)
{
	const uint64_t word = (uint64_t)read_u32(bytes) << 32 | read_u32(bytes + 4);
	double value;
	memcpy(&value, &word, sizeof value);
	return value;
}

static void write_u32(uint8_t *bytes, uint32_t value)
{
	bytes[0] = (uint8_t)(value >> 24);
	bytes[1] = (uint8_t)(value >> 16);
	bytes[2] = (uint8_t)(value >> 8);
	bytes[3] = (uint8_t)value;
}

static void write_double(uint8_t *bytes, double value)
{
	uint64_t word;
	memcpy(&word, &value, sizeof word);
	write_u32(bytes, (uint32_t)(word >> 32));
	write_u32(bytes + 4, (uint32_t)word);
}

// Where `words` first is in the text's first `within` bytes, or SIZE_MAX.
static size_t find(const uint8_t *bytes, size_t size_bytes, size_t from, size_t within, const char *words)
{
	const size_t length = strlen(words);
	const size_t end = size_bytes < within ? size_bytes : within;
	for (size_t i = from; i + length <= end; i++) {
		if (memcmp(bytes + i, words, length) == 0)
			return i;
	}
	return SIZE_MAX;
}

// The days from 1970 January 1 to a date of the calendar.
static double days_to(int year, int month, int day)
{
	const int y = month <= 2 ? year - 1 : year;
	const int era = (y >= 0 ? y : y - 399) / 400;
	const int of_era = y - era * 400;
	const int of_year = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + day - 1;
	const int day_of_era = of_era * 365 + of_era / 4 - of_era / 100 + of_year;
	return (double)era * 146097.0 + (double)day_of_era - 719468.0;
}

bool cloudcast_reference(const char *text, size_t size_bytes, double *reference)
{
	const uint8_t *const bytes = (const uint8_t *)text;
	// The block of the axis named time, and no other whose name ends so: its name starts its line.
	size_t at = 0;
	size_t block = SIZE_MAX;
	while (block == SIZE_MAX) {
		const size_t found = find(bytes, size_bytes, at, size_bytes, "time {");
		if (found == SIZE_MAX)
			return false;
		size_t before = found;
		while (before > 0 && (bytes[before - 1] == ' ' || bytes[before - 1] == '\t'))
			before--;
		if (before == 0 || bytes[before - 1] == '\n')
			block = found;
		at = found + 1;
	}
	const size_t block_end = find(bytes, size_bytes, block, size_bytes, "}");
	const size_t units = find(bytes, size_bytes, block, block_end == SIZE_MAX ? size_bytes : block_end, "units \"");
	if (units == SIZE_MAX)
		return false;
	char said[UNITS_MAX];
	size_t length = 0;
	for (size_t i = units + 7; i < size_bytes && bytes[i] != '"' && length < sizeof said - 1; i++)
		said[length++] = (char)bytes[i];
	said[length] = 0;
	int year = 0;
	int month = 0;
	int day = 0;
	int hour = 0;
	int minute = 0;
	int second = 0;
	if ((said[0] != 'H' && said[0] != 'h') || strncmp(said + 1, "our since ", 10) != 0 ||
		sscanf(said + 11, "%d-%d-%dT%d:%d:%d", &year, &month, &day, &hour, &minute, &second) != 6)
		return false;
	if (year < 1970 || year > 2200 || month < 1 || month > 12 || day < 1 || day > 31 || hour < 0 || hour > 23 ||
		minute < 0 || minute > 59 || second < 0 || second > 60)
		return false;
	*reference = days_to(year, month, day) * 86400.0 + hour * 3600.0 + minute * 60.0 + second;
	return true;
}

// Where an answer's numbers start, after the text that names them, or 0 if it isn't a DAP2 answer.
static size_t numbers_start(const uint8_t *bytes, size_t size_bytes)
{
	static const char start[] = "Dataset {";
	static const char marker[] = "\nData:\n";
	if (size_bytes < sizeof start - 1 || memcmp(bytes, start, sizeof start - 1) != 0)
		return 0;
	const size_t at = find(bytes, size_bytes, 0, HEADER_MAX_BYTES, marker);
	return at == SIZE_MAX ? 0 : at + sizeof marker - 1;
}

// An array's count at `at`, which the answer holds twice, or 0 if it doesn't.
static uint32_t count_at(const uint8_t *bytes, size_t size_bytes, size_t at)
{
	if (at + 8 > size_bytes)
		return 0;
	const uint32_t count = read_u32(bytes + at);
	return count == read_u32(bytes + at + 4) ? count : 0;
}

uint32_t cloudcast_times(const uint8_t *bytes, size_t size_bytes, double *hours, uint32_t most)
{
	const size_t at = numbers_start(bytes, size_bytes);
	// The times are doubles, which the text says.
	if (at == 0 || find(bytes, size_bytes, 0, at, "Float64 time[") == SIZE_MAX)
		return 0;
	const uint32_t count = count_at(bytes, size_bytes, at);
	if (count == 0 || count > most || at + 8 + (size_t)count * 8 > size_bytes)
		return 0;
	for (uint32_t i = 0; i < count; i++)
		hours[i] = read_double(bytes + at + 8 + (size_t)i * 8);
	return count;
}

bool cloudcast_first(
	const double *hours, uint32_t count, double reference, double start, uint32_t steps, uint32_t *first)
{
	const double wanted = (start - reference) / 3600.0;
	for (uint32_t i = 0; i + steps <= count; i++) {
		if (fabs(hours[i] - wanted) > 0.01)
			continue;
		for (uint32_t step = 1; step < steps; step++) {
			if (fabs(hours[i + step] - (hours[i] + STEP_HOURS * step)) > 0.01)
				return false;
		}
		*first = i;
		return true;
	}
	return false;
}

bool cloudcast_layer_parse(CloudcastLayer *layer, double reference, const uint8_t *bytes, size_t size_bytes,
	char why[CLOUDCAST_WHY_MAX])
{
	static const char error_start[] = "Error {";
	memset(layer, 0, sizeof *layer);
	why[0] = 0;
	if (size_bytes >= sizeof error_start - 1 && memcmp(bytes, error_start, sizeof error_start - 1) == 0) {
		char said[SAID_MAX];
		size_t length = 0;
		for (size_t i = sizeof error_start - 1; i < size_bytes && length < sizeof said - 1; i++)
			said[length++] = bytes[i] >= ' ' && bytes[i] < 0x7F ? (char)bytes[i] : ' ';
		said[length] = 0;
		(void)snprintf(why, CLOUDCAST_WHY_MAX, "the server said:%s", said);
		return false;
	}
	size_t at = numbers_start(bytes, size_bytes);
	if (at == 0) {
		(void)snprintf(why, CLOUDCAST_WHY_MAX, "its %u bytes aren't a DAP2 answer", (unsigned)size_bytes);
		return false;
	}
	// The values: their count, twice, then each as a float; then the times, the latitudes and the longitudes.
	const uint32_t count = count_at(bytes, size_bytes, at);
	const uint32_t steps = count / CELLS;
	if (count == 0 || count % CELLS != 0 || steps > CLOUDCAST_STEPS || at + 8 + (size_t)count * 4 > size_bytes) {
		(void)snprintf(why, CLOUDCAST_WHY_MAX, "it says %u values, and holds %u bytes", (unsigned)count,
			(unsigned)size_bytes);
		return false;
	}
	const size_t values_at = at + 8;
	at = values_at + (size_t)count * 4;
	if (count_at(bytes, size_bytes, at) != steps || at + 8 + (size_t)steps * 8 > size_bytes) {
		(void)snprintf(why, CLOUDCAST_WHY_MAX, "its times aren't its %u steps'", (unsigned)steps);
		return false;
	}
	for (uint32_t step = 0; step < steps; step++)
		layer->times[step] = reference + read_double(bytes + at + 8 + (size_t)step * 8) * 3600.0;
	at += 8 + (size_t)steps * 8;
	// From the north pole down, and from the Greenwich meridian east, a degree apart: the app counts on that.
	const size_t lat_at = at + 8;
	const size_t lon_at = lat_at + (size_t)CLOUDCAST_ROWS * 4 + 8;
	if (count_at(bytes, size_bytes, at) != CLOUDCAST_ROWS || count_at(bytes, size_bytes, lon_at - 8) != CLOUDCAST_COLS ||
		lon_at + (size_t)CLOUDCAST_COLS * 4 > size_bytes) {
		(void)snprintf(why, CLOUDCAST_WHY_MAX, "its latitudes or longitudes aren't a degree apart");
		return false;
	}
	const float north = read_float(bytes + lat_at);
	const float south = read_float(bytes + lat_at + (size_t)(CLOUDCAST_ROWS - 1) * 4);
	const float west = read_float(bytes + lon_at);
	const float east = read_float(bytes + lon_at + (size_t)(CLOUDCAST_COLS - 1) * 4);
	if (!(fabsf(north - 90.0f) < 0.01f && fabsf(south + 90.0f) < 0.01f && fabsf(west) < 0.01f &&
			fabsf(east - (float)(CLOUDCAST_COLS - 1)) < 0.01f)) {
		(void)snprintf(why, CLOUDCAST_WHY_MAX, "it runs from %.1f to %.1f north and %.1f to %.1f east", (double)north,
			(double)south, (double)west, (double)east);
		return false;
	}
	layer->percent = malloc(count);
	if (!layer->percent) {
		(void)snprintf(why, CLOUDCAST_WHY_MAX, "no memory for its %u values", (unsigned)count);
		return false;
	}
	for (uint32_t i = 0; i < count; i++) {
		const float value = read_float(bytes + values_at + (size_t)i * 4);
		// Written so a value that is no number, which is how the server marks one it lacks, comes to none.
		layer->percent[i] = value > 0.0f ? (uint8_t)(fminf(value, 100.0f) + 0.5f) : 0;
	}
	layer->steps = steps;
	return true;
}

void cloudcast_layer_free(CloudcastLayer *layer)
{
	free(layer->percent);
	memset(layer, 0, sizeof *layer);
}

uint8_t cloudcast_value(float low, float middle, float high)
{
	const float covers[CLOUDCAST_LAYERS] = { low, middle, high };
	float clear = 1.0f;
	for (uint32_t layer = 0; layer < CLOUDCAST_LAYERS; layer++)
		clear *= 1.0f - SHARE[layer] * fminf(fmaxf(covers[layer], 0.0f), 1.0f);
	const float cover = fmaxf(1.0f - clear - CLEAR_UNDER, 0.0f) / (1.0f - CLEAR_UNDER);
	return (uint8_t)((CLOUDS_CLEAR + (CLOUDS_FULL - CLOUDS_CLEAR) * cover) * 255.0f + 0.5f);
}

bool cloudcast_make(Cloudcast *cast, const CloudcastLayer layers[CLOUDCAST_LAYERS], char why[CLOUDCAST_WHY_MAX])
{
	memset(cast, 0, sizeof *cast);
	why[0] = 0;
	const uint32_t steps = layers[0].steps;
	bool alike = steps > 0;
	for (uint32_t layer = 0; layer < CLOUDCAST_LAYERS && alike; layer++) {
		alike = layers[layer].steps == steps && layers[layer].percent != NULL;
		for (uint32_t step = 0; step < steps && alike; step++)
			alike = fabs(layers[layer].times[step] - layers[0].times[step]) < 1.0;
	}
	if (!alike) {
		(void)snprintf(why, CLOUDCAST_WHY_MAX, "the three layers aren't of the same steps");
		return false;
	}
	const size_t count = (size_t)steps * CELLS;
	cast->values = malloc(count);
	if (!cast->values) {
		(void)snprintf(why, CLOUDCAST_WHY_MAX, "no memory for the %u maps", (unsigned)steps);
		return false;
	}
	for (size_t i = 0; i < count; i++)
		cast->values[i] = cloudcast_value((float)layers[0].percent[i] / 100.0f, (float)layers[1].percent[i] / 100.0f,
			(float)layers[2].percent[i] / 100.0f);
	cast->steps = steps;
	memcpy(cast->times, layers[0].times, sizeof cast->times);
	return true;
}

void cloudcast_free(Cloudcast *cast)
{
	free(cast->values);
	memset(cast, 0, sizeof *cast);
}

bool cloudcast_holds(const Cloudcast *cast, double moment)
{
	return cast->values && cast->steps > 0 && moment >= cast->times[0] && moment <= cast->times[cast->steps - 1];
}

float cloudcast_at(const Cloudcast *cast, double moment, float lat, float lon)
{
	if (!cast->values || cast->steps == 0)
		return 0.0f;
	uint32_t step = 0;
	float part = 0.0f;
	(void)forecast_step_at(cast->times, cast->steps, moment, &step, &part);
	const float down = fminf(fmaxf((APP_PI / 2.0f - lat) / APP_PI * (float)(CLOUDCAST_ROWS - 1), 0.0f),
		(float)(CLOUDCAST_ROWS - 1));
	float across = fmodf(lon / (2.0f * APP_PI) * (float)CLOUDCAST_COLS, (float)CLOUDCAST_COLS);
	if (across < 0.0f)
		across += (float)CLOUDCAST_COLS;
	const uint32_t row = (uint32_t)down < CLOUDCAST_ROWS - 1 ? (uint32_t)down : CLOUDCAST_ROWS - 2;
	const uint32_t col = (uint32_t)across % CLOUDCAST_COLS;
	const uint32_t next = (col + 1) % CLOUDCAST_COLS;
	const float south = down - (float)row;
	const float east = across - floorf(across);
	float value[2] = { 0.0f, 0.0f };
	for (uint32_t i = 0; i < 2; i++) {
		const uint32_t of = step + i < cast->steps ? step + i : step;
		const uint8_t *const upper = cast->values + ((size_t)of * CLOUDCAST_ROWS + row) * CLOUDCAST_COLS;
		const uint8_t *const lower = upper + CLOUDCAST_COLS;
		const float above = (float)upper[col] + ((float)upper[next] - (float)upper[col]) * east;
		const float below = (float)lower[col] + ((float)lower[next] - (float)lower[col]) * east;
		value[i] = above + (below - above) * south;
	}
	return (value[0] + (value[1] - value[0]) * part) / 255.0f;
}

size_t cloudcast_pack(const Cloudcast *cast, uint8_t **bytes)
{
	const size_t values_bytes = (size_t)cast->steps * CELLS;
	const size_t size_bytes = PACK_HEADER_BYTES + (size_t)cast->steps * 8 + values_bytes;
	uint8_t *const packed = malloc(size_bytes);
	*bytes = packed;
	if (!packed)
		return 0;
	write_u32(packed, PACK_MARK);
	write_u32(packed + 4, PACK_VERSION);
	write_u32(packed + 8, cast->steps);
	write_u32(packed + 12, CLOUDCAST_ROWS);
	write_u32(packed + 16, CLOUDCAST_COLS);
	for (uint32_t step = 0; step < cast->steps; step++)
		write_double(packed + PACK_HEADER_BYTES + (size_t)step * 8, cast->times[step]);
	memcpy(packed + PACK_HEADER_BYTES + (size_t)cast->steps * 8, cast->values, values_bytes);
	return size_bytes;
}

bool cloudcast_unpack(Cloudcast *cast, const uint8_t *bytes, size_t size_bytes)
{
	memset(cast, 0, sizeof *cast);
	if (size_bytes < PACK_HEADER_BYTES || read_u32(bytes) != PACK_MARK || read_u32(bytes + 4) != PACK_VERSION ||
		read_u32(bytes + 12) != CLOUDCAST_ROWS || read_u32(bytes + 16) != CLOUDCAST_COLS)
		return false;
	const uint32_t steps = read_u32(bytes + 8);
	const size_t values_bytes = (size_t)steps * CELLS;
	if (steps == 0 || steps > CLOUDCAST_STEPS || size_bytes != PACK_HEADER_BYTES + (size_t)steps * 8 + values_bytes)
		return false;
	for (uint32_t step = 0; step < steps; step++) {
		cast->times[step] = read_double(bytes + PACK_HEADER_BYTES + (size_t)step * 8);
		// Written so a time that is no number fails it too.
		if (step > 0 && !(cast->times[step] > cast->times[step - 1]))
			return false;
	}
	cast->values = malloc(values_bytes);
	if (!cast->values)
		return false;
	memcpy(cast->values, bytes + PACK_HEADER_BYTES + (size_t)steps * 8, values_bytes);
	cast->steps = steps;
	return true;
}

// Where along a face, -1 to 1, a texel of the finest level is the map's value at: its middle, but for a
// face's outermost, which are of its very edge.
static float texel_along(uint32_t index)
{
	if (index == 0)
		return -1.0f;
	if (index == CLOUDCAST_FACE_SIZE - 1)
		return 1.0f;
	return (2.0f * (float)index + 1.0f) / (float)CLOUDCAST_FACE_SIZE - 1.0f;
}

void cloudcast_texel_toward(uint32_t face, uint32_t i, uint32_t j, float toward[3])
{
	const Vec3 direction = clouds_face_direction(face, texel_along(i), texel_along(j));
	const float length = sqrtf(vec3_dot(direction, direction));
	toward[0] = direction.x / length;
	toward[1] = direction.y / length;
	toward[2] = direction.z / length;
}

bool cloudcast_wrap_make(CloudcastWrap *wrap)
{
	memset(wrap, 0, sizeof *wrap);
	wrap->cell = malloc((size_t)CUBE_TEXELS * sizeof wrap->cell[0]);
	wrap->east = malloc(CUBE_TEXELS);
	wrap->south = malloc(CUBE_TEXELS);
	wrap->moment = malloc(PADDED_CELLS);
	if (!wrap->cell || !wrap->east || !wrap->south || !wrap->moment) {
		cloudcast_wrap_free(wrap);
		return false;
	}
	const uint32_t side = CLOUDCAST_FACE_SIZE;
	size_t texel = 0;
	for (uint32_t face = 0; face < CLOUDCAST_FACES; face++) {
		for (uint32_t j = 0; j < side; j++) {
			for (uint32_t i = 0; i < side; i++, texel++) {
				float toward[3];
				cloudcast_texel_toward(face, i, j, toward);
				const float lat = asinf(fminf(fmaxf(toward[1], -1.0f), 1.0f));
				const float lon = atan2f(toward[0], toward[2]);
				// The row and the column of the map the texel is at, in whole places and parts of one.
				const float down = fminf(fmaxf((APP_PI / 2.0f - lat) / APP_PI * (float)(CLOUDCAST_ROWS - 1), 0.0f),
					(float)(CLOUDCAST_ROWS - 1));
				float across = lon / (2.0f * APP_PI) * (float)CLOUDCAST_COLS;
				if (across < 0.0f)
					across += (float)CLOUDCAST_COLS;
				across = fminf(across, (float)CLOUDCAST_COLS - 0.001f);
				const uint32_t row = (uint32_t)down;
				const uint32_t col = (uint32_t)across;
				wrap->cell[texel] = row * PADDED_COLS + col;
				wrap->east[texel] = (uint8_t)((across - (float)col) * 255.0f + 0.5f);
				wrap->south[texel] = (uint8_t)((down - (float)row) * 255.0f + 0.5f);
			}
		}
	}
	return true;
}

void cloudcast_wrap_free(CloudcastWrap *wrap)
{
	free(wrap->cell);
	free(wrap->east);
	free(wrap->south);
	free(wrap->moment);
	memset(wrap, 0, sizeof *wrap);
}

bool cloudcast_cube_make(CloudcastCube *cube)
{
	memset(cube, 0, sizeof *cube);
	bool got = true;
	for (uint32_t level = 0; level < CLOUDCAST_FACE_LEVELS && got; level++) {
		const size_t side = CLOUDCAST_FACE_SIZE >> level;
		cube->levels[level] = calloc(CLOUDCAST_FACES * side * side, 1);
		got = cube->levels[level] != NULL;
	}
	if (!got)
		cloudcast_cube_free(cube);
	return got;
}

void cloudcast_cube_free(CloudcastCube *cube)
{
	for (uint32_t level = 0; level < CLOUDCAST_FACE_LEVELS; level++)
		free(cube->levels[level]);
	memset(cube, 0, sizeof *cube);
}

bool cloudcast_cube_fill(const Cloudcast *cast, CloudcastWrap *wrap, double moment, CloudcastCube *cube)
{
	uint32_t step = 0;
	float part = 0.0f;
	if (!cast->values || !forecast_step_at(cast->times, cast->steps, moment, &step, &part))
		return false;
	// The moment's map: each place between its two steps, by 256ths; then the column and the row to spare, which
	// are the first column again, round the Earth, and the south pole's row again.
	const uint8_t *const before = cast->values + (size_t)step * CELLS;
	const uint8_t *const after = step + 1 < cast->steps ? before + CELLS : before;
	const uint32_t later = (uint32_t)(part * 256.0f + 0.5f);
	const uint32_t sooner = 256 - later;
	for (uint32_t row = 0; row < CLOUDCAST_ROWS; row++) {
		const uint8_t *const from = before + (size_t)row * CLOUDCAST_COLS;
		const uint8_t *const to = after + (size_t)row * CLOUDCAST_COLS;
		uint8_t *const at = wrap->moment + (size_t)row * PADDED_COLS;
		for (uint32_t col = 0; col < CLOUDCAST_COLS; col++)
			at[col] = (uint8_t)((from[col] * sooner + to[col] * later + 128) >> 8);
		at[CLOUDCAST_COLS] = at[0];
	}
	memcpy(wrap->moment + (size_t)CLOUDCAST_ROWS * PADDED_COLS,
		wrap->moment + (size_t)(CLOUDCAST_ROWS - 1) * PADDED_COLS, PADDED_COLS);

	// Each texel between the four places about it, by 256ths each way.
	uint8_t *const finest = cube->levels[0];
	for (uint32_t texel = 0; texel < CUBE_TEXELS; texel++) {
		const uint8_t *const at = wrap->moment + wrap->cell[texel];
		const uint32_t east = wrap->east[texel];
		const uint32_t south = wrap->south[texel];
		const uint32_t above = at[0] * (256 - east) + at[1] * east;
		const uint32_t below = at[PADDED_COLS] * (256 - east) + at[PADDED_COLS + 1] * east;
		finest[texel] = (uint8_t)((above * (256 - south) + below * south + 32768) >> 16);
	}
	// Each smaller level's texel is the average of the four it covers, a face at a time.
	for (uint32_t level = 1; level < CLOUDCAST_FACE_LEVELS; level++) {
		const uint32_t fine = CLOUDCAST_FACE_SIZE >> (level - 1);
		const uint32_t coarse = fine / 2;
		for (uint32_t face = 0; face < CLOUDCAST_FACES; face++) {
			const uint8_t *const from = cube->levels[level - 1] + (size_t)face * fine * fine;
			uint8_t *const to = cube->levels[level] + (size_t)face * coarse * coarse;
			for (uint32_t j = 0; j < coarse; j++) {
				const uint8_t *const upper = from + (size_t)(2 * j) * fine;
				const uint8_t *const lower = upper + fine;
				for (uint32_t i = 0; i < coarse; i++)
					to[(size_t)j * coarse + i] =
						(uint8_t)((upper[2 * i] + upper[2 * i + 1] + lower[2 * i] + lower[2 * i + 1] + 2) / 4);
			}
		}
	}
	return true;
}

float cloudcast_cube_at(const CloudcastCube *cube, float x, float y, float z)
{
	float s = 0.0f;
	float t = 0.0f;
	const uint32_t face = clouds_face_of((Vec3){ x, y, z }, &s, &t);
	const uint32_t side = CLOUDCAST_FACE_SIZE;
	const uint32_t i = (uint32_t)fminf(fmaxf((s + 1.0f) / 2.0f * (float)side, 0.0f), (float)(side - 1));
	const uint32_t j = (uint32_t)fminf(fmaxf((t + 1.0f) / 2.0f * (float)side, 0.0f), (float)(side - 1));
	return (float)cube->levels[0][((size_t)face * side + j) * side + i] / 255.0f;
}
