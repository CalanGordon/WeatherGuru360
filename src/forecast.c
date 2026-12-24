#include "forecast.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	// The answer's text before its numbers is a few hundred bytes.
	HEADER_MAX_BYTES = 4096,
	AXIS_MAX = 4096,
	SAID_MAX = 80,
};

// The server's dataset: NOAA's GFS on a half-degree grid, every three hours, a new run a day. Times are asked for by
// value, in seconds since 1970, and every second value each way gives a grid a degree apart, the north first and
// longitude from 0 east (ERDDAP's griddap; checked against the server 2026-12-22).
static const char URL_FORMAT[] =
	"https://pae-paha.pacioos.hawaii.edu/erddap/griddap/ncep_global.dods"
	"?%s[(%.0f):1:(%.0f)][(90):2:(-90)][(0):2:(359.5)]";

// The server marks a value it doesn't have with -9.99e8; nothing the fields hold is near a million either way.
static const float VALUE_MOST = 1e6f;
// A hundredth of an answer's values may be missing before it is taken as broken.
static const uint32_t MISSING_ONE_IN = 100;

static const float KELVIN_AT_ZERO = 273.15f;
// The temperatures the scale runs between, in degrees Celsius.
static const float COLDEST = -60.0f;
static const float HOTTEST = 55.0f;
// A kilogram of water on a square metre is a millimetre deep.
static const float SECONDS_AN_HOUR = 3600.0f;
// The scale's heaviest rain, in millimetres an hour. A map's byte holds the square root of the part of this, so most
// of its values go to the light rain most rain is.
static const float RAIN_MOST = 32.0f;

// A colour at a shown value, and how much of the ground it covers there; between two the colours blend.
typedef struct {
	float shown;
	uint32_t rgb;
	float cover;
} Stop;

// Lilac and violet for the coldest, through blue, green at a mild day, yellow and orange to dark red for the hottest.
static const Stop temperature_stops[] = {
	{ -60.0f, 0xF1E4FF, 0.78f }, { -45.0f, 0xB673DB, 0.78f }, { -30.0f, 0x5637B4, 0.78f }, { -20.0f, 0x2458D6, 0.78f },
	{ -10.0f, 0x2E9AEA, 0.78f }, { 0.0f, 0x52D8E2, 0.78f },   { 8.0f, 0x3FC77C, 0.78f },   { 15.0f, 0xB4DB3F, 0.78f },
	{ 22.0f, 0xFFE03A, 0.78f },  { 28.0f, 0xFF9A2B, 0.78f },  { 35.0f, 0xEE432B, 0.78f },  { 42.0f, 0xAE132B, 0.78f },
	{ 55.0f, 0x4B0B1F, 0.78f },
};
// Desert brown for dry air, through pale, to deep blue for air that holds all the water it can.
static const Stop humidity_stops[] = {
	{ 0.0f, 0x9A4F2A, 0.78f },  { 20.0f, 0xD79B56, 0.78f }, { 40.0f, 0xF1E2B4, 0.78f },
	{ 60.0f, 0x9DD7B2, 0.78f }, { 80.0f, 0x3CA5C6, 0.78f }, { 100.0f, 0x1C3C9C, 0.78f },
};
// As a weather radar shows it: nothing where it is dry, then blue, green, yellow, orange, red and magenta.
static const Stop rain_stops[] = {
	{ 0.0f, 0x9BD3F5, 0.0f },   { 0.1f, 0x9BD3F5, 0.0f },   { 0.3f, 0x9BD3F5, 0.55f },
	{ 1.0f, 0x3F8DEA, 0.80f },  { 2.5f, 0x2FBF5A, 0.86f },  { 5.0f, 0xF5E03A, 0.90f },
	{ 10.0f, 0xF58A1F, 0.93f }, { 20.0f, 0xE5262B, 0.95f }, { 32.0f, 0xC62DD2, 0.95f },
};

typedef struct {
	const char *name;
	const char *unit;
	const char *variable;
	const Stop *stops;
	uint32_t stop_count;
	float ticks[FORECAST_TICKS_MAX];
	uint32_t tick_count;
} Field;

#define STOPS(array) array, sizeof array / sizeof array[0]
static const Field fields[FORECAST_FIELDS] = {
	[FORECAST_TEMPERATURE] = { "Temperature", "\xC2\xB0" "C", "tmp2m", STOPS(temperature_stops),
		{ -40.0f, -20.0f, 0.0f, 20.0f, 40.0f }, 5 },
	[FORECAST_HUMIDITY] = { "Humidity", "%", "rh2m", STOPS(humidity_stops), { 0.0f, 25.0f, 50.0f, 75.0f, 100.0f }, 5 },
	[FORECAST_RAIN] = { "Rain", "mm/h", "pratesfc", STOPS(rain_stops), { 0.3f, 1.0f, 2.5f, 5.0f, 10.0f, 20.0f }, 6 },
};

const char *forecast_name(ForecastField field)
{
	return fields[field].name;
}

const char *forecast_unit(ForecastField field)
{
	return fields[field].unit;
}

const char *forecast_variable(ForecastField field)
{
	return fields[field].variable;
}

double forecast_window_start(double now)
{
	return floor(now / FORECAST_STEP_SECONDS) * FORECAST_STEP_SECONDS;
}

void forecast_url(ForecastField field, double start, char url[FORECAST_URL_MAX])
{
	(void)snprintf(url, FORECAST_URL_MAX, URL_FORMAT, fields[field].variable, start - FORECAST_PAST_SECONDS,
		start + FORECAST_SPAN_SECONDS + FORECAST_STEP_SECONDS);
}

// The answer's numbers are big-endian, as the console is and the build machine isn't: each is put together from its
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

typedef struct {
	uint32_t count;
	double first;
	double step;
	// Whether each value is its place's number of steps from the first, and none is missing.
	bool even;
} Axis;

// One of the grid's axes at `at`: its count, twice, then that many doubles, the first `keep_max` of which go in
// `keep`. Returns where the next thing starts, or 0 if the axis is miscounted or cut short.
static size_t read_axis(const uint8_t *bytes, size_t size_bytes, size_t at, Axis *axis, double *keep, uint32_t keep_max)
{
	if (at + 8 > size_bytes)
		return 0;
	const uint32_t count = read_u32(bytes + at);
	if (count < 2 || count > AXIS_MAX || count != read_u32(bytes + at + 4) || at + 8 + (size_t)count * 8 > size_bytes)
		return 0;
	at += 8;
	axis->count = count;
	axis->first = read_double(bytes + at);
	axis->step = (read_double(bytes + at + (size_t)(count - 1) * 8) - axis->first) / (count - 1);
	axis->even = axis->step != 0.0;
	for (uint32_t i = 0; i < count; i++) {
		const double value = read_double(bytes + at + (size_t)i * 8);
		// Written so a value that is no number fails it too.
		if (!(fabs(value - (axis->first + axis->step * i)) <= fabs(axis->step) * 0.01))
			axis->even = false;
		if (i < keep_max)
			keep[i] = value;
	}
	return at + (size_t)count * 8;
}

// What the server said in place of an answer, on one line: its words follow "message=".
static void server_said(const uint8_t *bytes, size_t size_bytes, char why[FORECAST_WHY_MAX])
{
	static const char before[] = "message=";
	size_t from = 0;
	for (size_t i = 0; i + sizeof before - 1 <= size_bytes && i < HEADER_MAX_BYTES; i++) {
		if (memcmp(bytes + i, before, sizeof before - 1) == 0) {
			from = i + sizeof before - 1;
			break;
		}
	}
	char said[SAID_MAX];
	size_t length = 0;
	for (size_t i = from; i < size_bytes && length < sizeof said - 1; i++)
		said[length++] = bytes[i] >= ' ' && bytes[i] < 0x7F ? (char)bytes[i] : ' ';
	said[length] = 0;
	(void)snprintf(why, FORECAST_WHY_MAX, "the server said: %s", said);
}

bool forecast_parse(ForecastGrid *grid, const uint8_t *bytes, size_t size_bytes, char why[FORECAST_WHY_MAX])
{
	static const char error_start[] = "Error {";
	static const char start[] = "Dataset {";
	static const char marker[] = "\nData:\n";
	memset(grid, 0, sizeof *grid);
	why[0] = 0;
	if (size_bytes >= sizeof error_start - 1 && memcmp(bytes, error_start, sizeof error_start - 1) == 0) {
		server_said(bytes, size_bytes, why);
		return false;
	}
	if (size_bytes < sizeof start - 1 || memcmp(bytes, start, sizeof start - 1) != 0) {
		(void)snprintf(why, FORECAST_WHY_MAX, "its %u bytes don't start as a DAP2 answer does", (unsigned)size_bytes);
		return false;
	}
	// The text that names the grid ends where the numbers start.
	size_t at = 0;
	for (size_t i = 0; i + sizeof marker - 1 <= size_bytes && i < HEADER_MAX_BYTES; i++) {
		if (memcmp(bytes + i, marker, sizeof marker - 1) == 0) {
			at = i + sizeof marker - 1;
			break;
		}
	}
	if (at == 0 || at + 8 > size_bytes) {
		(void)snprintf(why, FORECAST_WHY_MAX, "its text doesn't lead to any numbers");
		return false;
	}
	// The values: their count, twice, then each as a float.
	const uint32_t count = read_u32(bytes + at);
	const size_t values_at = at + 8;
	if (count == 0 || count != read_u32(bytes + at + 4) || values_at + (size_t)count * 4 > size_bytes) {
		(void)snprintf(why, FORECAST_WHY_MAX, "it says %u values, and holds %u bytes", (unsigned)count,
			(unsigned)size_bytes);
		return false;
	}
	Axis times = { 0 };
	Axis lat = { 0 };
	Axis lon = { 0 };
	at = read_axis(bytes, size_bytes, values_at + (size_t)count * 4, &times, grid->times, FORECAST_STEPS);
	if (at)
		at = read_axis(bytes, size_bytes, at, &lat, NULL, 0);
	if (at)
		at = read_axis(bytes, size_bytes, at, &lon, NULL, 0);
	if (!at) {
		(void)snprintf(why, FORECAST_WHY_MAX, "its times, latitudes or longitudes are cut short");
		return false;
	}
	if (times.count > FORECAST_STEPS || (uint64_t)times.count * lat.count * lon.count != count) {
		(void)snprintf(why, FORECAST_WHY_MAX, "it holds %u values for %u times, %u latitudes and %u longitudes",
			(unsigned)count, (unsigned)times.count, (unsigned)lat.count, (unsigned)lon.count);
		return false;
	}
	if (!times.even || !lat.even || !lon.even || !(times.step > 0.0) || !(lon.step > 0.0)) {
		(void)snprintf(why, FORECAST_WHY_MAX, "its times, latitudes or longitudes aren't evenly stepped");
		return false;
	}
	grid->values = malloc((size_t)count * sizeof grid->values[0]);
	if (!grid->values) {
		(void)snprintf(why, FORECAST_WHY_MAX, "no memory for its %u values", (unsigned)count);
		return false;
	}
	// A value the server doesn't have takes the one before it.
	uint32_t missing = 0;
	float last = 0.0f;
	for (uint32_t i = 0; i < count; i++) {
		const float value = read_float(bytes + values_at + (size_t)i * 4);
		const bool there = value > -VALUE_MOST && value < VALUE_MOST;
		missing += !there;
		last = there ? value : last;
		grid->values[i] = last;
	}
	if (missing > count / MISSING_ONE_IN) {
		(void)snprintf(why, FORECAST_WHY_MAX, "%u of its %u values are missing", (unsigned)missing, (unsigned)count);
		forecast_free(grid);
		return false;
	}
	grid->steps = times.count;
	grid->rows = lat.count;
	grid->cols = lon.count;
	grid->lat_first = lat.first;
	grid->lat_step = lat.step;
	grid->lon_first = lon.first;
	grid->lon_step = lon.step;
	grid->around = fabs(lon.count * lon.step - 360.0) < lon.step * 0.5;
	return true;
}

void forecast_free(ForecastGrid *grid)
{
	free(grid->values);
	memset(grid, 0, sizeof *grid);
}

bool forecast_step_at(const double *times, uint32_t steps, double time, uint32_t *step, float *part)
{
	*step = 0;
	*part = 0.0f;
	if (steps < 2)
		return steps == 1 && time == times[0];
	if (time <= times[0])
		return time == times[0];
	if (time >= times[steps - 1]) {
		*step = steps - 2;
		*part = 1.0f;
		return time == times[steps - 1];
	}
	uint32_t at = 0;
	while (at + 2 < steps && time >= times[at + 1])
		at++;
	*step = at;
	*part = (float)((time - times[at]) / (times[at + 1] - times[at]));
	return true;
}

// Two of an axis's places next to each other, and how far from the first toward the second, 0 to 1.
typedef struct {
	uint32_t a;
	uint32_t b;
	float part;
} Between;

// For a place `at` steps along an axis of `count` values: past either end it is the end's.
static Between between_ends(double at, uint32_t count)
{
	at = fmin(fmax(at, 0.0), (double)(count - 1));
	const uint32_t a = (uint32_t)at < count - 1 ? (uint32_t)at : count - 2;
	return (Between){ a, a + 1, (float)(at - a) };
}

static Between between_rows(const ForecastGrid *grid, double lat_degrees)
{
	return between_ends((lat_degrees - grid->lat_first) / grid->lat_step, grid->rows);
}

static Between between_cols(const ForecastGrid *grid, double lon_degrees)
{
	double at = (lon_degrees - grid->lon_first) / grid->lon_step;
	if (!grid->around)
		return between_ends(at, grid->cols);
	// Round the Earth: the column after the last is the first.
	at -= floor(at / grid->cols) * grid->cols;
	if (!(at < grid->cols))
		at = 0.0;
	const uint32_t a = (uint32_t)at;
	return (Between){ a, (a + 1) % grid->cols, (float)(at - a) };
}

static float value_between(const ForecastGrid *grid, uint32_t step, Between rows, Between cols)
{
	const float *const values = grid->values + (size_t)step * grid->rows * grid->cols;
	const float *const upper = values + (size_t)rows.a * grid->cols;
	const float *const lower = values + (size_t)rows.b * grid->cols;
	const float above = upper[cols.a] + (upper[cols.b] - upper[cols.a]) * cols.part;
	const float below = lower[cols.a] + (lower[cols.b] - lower[cols.a]) * cols.part;
	return above + (below - above) * rows.part;
}

float forecast_at(const ForecastGrid *grid, double time, float lat, float lon)
{
	const double degrees = 180.0 / 3.14159265358979323846;
	uint32_t step = 0;
	float part = 0.0f;
	(void)forecast_step_at(grid->times, grid->steps, time, &step, &part);
	const Between rows = between_rows(grid, (double)lat * degrees);
	const Between cols = between_cols(grid, (double)lon * degrees);
	const float before = value_between(grid, step, rows, cols);
	if (step + 1 >= grid->steps)
		return before;
	return before + (value_between(grid, step + 1, rows, cols) - before) * part;
}

float forecast_shown(ForecastField field, float value)
{
	switch (field) {
	case FORECAST_TEMPERATURE:
		return value - KELVIN_AT_ZERO;
	case FORECAST_RAIN:
		return value * SECONDS_AN_HOUR;
	default:
		return value;
	}
}

float forecast_part(ForecastField field, float shown)
{
	float part = shown / 100.0f;
	if (field == FORECAST_TEMPERATURE)
		part = (shown - COLDEST) / (HOTTEST - COLDEST);
	else if (field == FORECAST_RAIN)
		part = sqrtf(fmaxf(shown, 0.0f) / RAIN_MOST);
	return fminf(fmaxf(part, 0.0f), 1.0f);
}

float forecast_from_part(ForecastField field, float part)
{
	if (field == FORECAST_TEMPERATURE)
		return COLDEST + part * (HOTTEST - COLDEST);
	if (field == FORECAST_RAIN)
		return part * part * RAIN_MOST;
	return part * 100.0f;
}

void forecast_paint(const ForecastGrid *grid, uint32_t step, ForecastField field, uint8_t *pixels)
{
	// Each pixel's middle: the map's columns start at 180 west and its rows at the north pole.
	Between cols[FORECAST_MAP_WIDTH];
	for (uint32_t x = 0; x < FORECAST_MAP_WIDTH; x++)
		cols[x] = between_cols(grid, -180.0 + ((double)x + 0.5) * 360.0 / FORECAST_MAP_WIDTH);
	for (uint32_t y = 0; y < FORECAST_MAP_HEIGHT; y++) {
		const Between rows = between_rows(grid, 90.0 - ((double)y + 0.5) * 180.0 / FORECAST_MAP_HEIGHT);
		uint8_t *const row = pixels + (size_t)y * FORECAST_MAP_WIDTH;
		for (uint32_t x = 0; x < FORECAST_MAP_WIDTH; x++) {
			const float shown = forecast_shown(field, value_between(grid, step, rows, cols[x]));
			row[x] = (uint8_t)(forecast_part(field, shown) * 255.0f + 0.5f);
		}
	}
}

// One of a colour's three bytes, `shift` bits up, blended between two colours.
static uint32_t blend_byte(uint32_t from, uint32_t to, uint32_t shift, float part)
{
	const float a = (float)(from >> shift & 0xFF);
	const float b = (float)(to >> shift & 0xFF);
	return (uint32_t)(a + (b - a) * part + 0.5f) << shift;
}

void forecast_ramp(ForecastField field, uint32_t argb[FORECAST_RAMP_SIZE])
{
	const Stop *const stops = fields[field].stops;
	const uint32_t count = fields[field].stop_count;
	for (uint32_t i = 0; i < FORECAST_RAMP_SIZE; i++) {
		const float shown = forecast_from_part(field, (float)i / (FORECAST_RAMP_SIZE - 1));
		// The stops the value lies between; outside them all it takes the end's colour.
		uint32_t at = 0;
		while (at + 2 < count && shown >= stops[at + 1].shown)
			at++;
		const Stop *const from = &stops[at];
		const Stop *const to = &stops[at + 1];
		const float part = fminf(fmaxf((shown - from->shown) / (to->shown - from->shown), 0.0f), 1.0f);
		const uint32_t cover = (uint32_t)((from->cover + (to->cover - from->cover) * part) * 255.0f + 0.5f);
		argb[i] = cover << 24 | blend_byte(from->rgb, to->rgb, 16, part) | blend_byte(from->rgb, to->rgb, 8, part) |
			blend_byte(from->rgb, to->rgb, 0, part);
	}
}

uint32_t forecast_ticks(ForecastField field, float shown[FORECAST_TICKS_MAX])
{
	memcpy(shown, fields[field].ticks, sizeof fields[field].ticks);
	return fields[field].tick_count;
}
