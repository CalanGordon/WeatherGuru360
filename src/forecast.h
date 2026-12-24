// The forecast as the app holds it: a field of the whole Earth, the air's temperature or humidity or the rain, at
// each of a run of times, as NOAA's GFS model gives it and PacIOOS's ERDDAP server sends it. From a field come the
// maps the globe is painted with, the colours they are painted in, and the value at a place and a moment. No xsdk
// call in it, so tests/host_test.c checks it on the build machine.

#ifndef APP_FORECAST_H
#define APP_FORECAST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
	FORECAST_FIELDS = 3,
	// The model's steps are three hours apart. The clock shows from 12 hours before now to 48 hours after it,
	// and now is somewhere in the three hours the app asks from, so it asks for a step more than those hours
	// hold: from 12 hours before the step now is in, which the server still has, to 51 hours after it.
	FORECAST_STEP_SECONDS = 3 * 3600,
	FORECAST_PAST_SECONDS = 12 * 3600,
	FORECAST_SPAN_SECONDS = 48 * 3600,
	FORECAST_STEPS = (FORECAST_PAST_SECONDS + FORECAST_SPAN_SECONDS) / FORECAST_STEP_SECONDS + 2,
	// A step's map on the globe: the whole Earth, longitude 180 west at its left edge and the north pole at its top,
	// a byte a pixel, and with its smaller copies a texture's levels down to one pixel.
	FORECAST_MAP_WIDTH = 512,
	FORECAST_MAP_HEIGHT = 256,
	FORECAST_MAP_LEVELS = 10,
	// A field's colours, from a map's byte 0 to its byte 255.
	FORECAST_RAMP_SIZE = 256,
	FORECAST_TICKS_MAX = 6,
	FORECAST_URL_MAX = 192,
	FORECAST_WHY_MAX = 128,
};

typedef enum {
	FORECAST_TEMPERATURE,
	FORECAST_HUMIDITY,
	FORECAST_RAIN,
} ForecastField;

typedef struct {
	uint32_t steps;
	uint32_t rows;
	uint32_t cols;
	// Each step's moment, in seconds since 1970, each later than the one before.
	double times[FORECAST_STEPS];
	// In degrees: the first row's latitude and the step to the next, the first column's longitude east and the step
	// to the next. The server sends the north first, so its rows step south.
	double lat_first;
	double lat_step;
	double lon_first;
	double lon_step;
	// Whether the columns go all the way round, so the last is next to the first.
	bool around;
	// steps * rows * cols values as the server sent them, a step after another, each a row after another: from malloc.
	float *values;
} ForecastGrid;

// A field's name on screen, the unit its values are shown in, and the server's name for it, which is also its
// file's in the cache.
const char *forecast_name(ForecastField field);
const char *forecast_unit(ForecastField field);
const char *forecast_variable(ForecastField field);

// The start of the three hours `now` is in, seconds since 1970 both: the first step asked for.
double forecast_window_start(double now);
// The request for a field's steps from 12 hours before `start` to 51 hours after it, a degree apart each way.
void forecast_url(ForecastField field, double start, char url[FORECAST_URL_MAX]);

// Reads a DAP2 answer (.dods) holding one grid: the values, then its times, latitudes and longitudes. False, with
// the reason in `why`, if the bytes aren't one, are cut short, or its axes aren't evenly stepped.
bool forecast_parse(ForecastGrid *grid, const uint8_t *bytes, size_t size_bytes, char why[FORECAST_WHY_MAX]);
void forecast_free(ForecastGrid *grid);

// The step at or before `time` and how far `time` is from it toward the next, 0 to 1. A time before the first step
// gives the first, and one after the last gives the one before the last with 1; false then, as the time is outside
// the steps.
bool forecast_step_at(const double *times, uint32_t steps, double time, uint32_t *step, float *part);
// A field's value at a moment and a place, radians, as the server sent it (kelvin, percent, kg of water a square
// metre a second), from the four values about the place at the two steps about the moment.
float forecast_at(const ForecastGrid *grid, double time, float lat, float lon);

// A value as the server sent it in the unit it is shown in: degrees Celsius, percent, millimetres an hour.
float forecast_shown(ForecastField field, float value);
// Where a shown value lies on the field's scale, 0 to 1, which a map's byte holds as 0 to 255, and the value there.
float forecast_part(ForecastField field, float shown);
float forecast_from_part(ForecastField field, float part);

// Paints one step as a map of FORECAST_MAP_WIDTH by FORECAST_MAP_HEIGHT bytes, each its place's value on the scale.
void forecast_paint(const ForecastGrid *grid, uint32_t step, ForecastField field, uint8_t *pixels);
// The colour for each of a map's byte values, 0xAARRGGBB: alpha is how much of the ground it covers.
void forecast_ramp(ForecastField field, uint32_t argb[FORECAST_RAMP_SIZE]);
// The shown values a legend marks along the scale; returns how many.
uint32_t forecast_ticks(ForecastField field, float shown[FORECAST_TICKS_MAX]);

#endif
