// The forecast on a thread of its own, so no frame waits for it: the air's temperature and humidity and the rain for
// the next 48 hours, from NOAA's GFS model through PacIOOS. Each field is kept in the cache beside the .xex, shown
// from there at once the next time, and fetched again as the hours pass.

#ifndef APP_WEATHER_H
#define APP_WEATHER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cloudcast.h"
#include "forecast.h"
#include "image.h"

// One step of a field, painted as a map for the globe, with its smaller copies for a texture's levels.
typedef struct {
	ForecastField field;
	// Which of the field's steps, of how many, and its moment in seconds since 1970.
	uint32_t step;
	uint32_t steps;
	double time;
	// A number that changes each time newer steps take a field's place: the maps of one number belong together.
	uint32_t generation;
	Gray levels[FORECAST_MAP_LEVELS];
} WeatherMap;

typedef struct {
	// Fields read from the cache and from the network since the start, and requests that failed.
	uint32_t from_cache;
	uint32_t from_network;
	uint32_t failed;
	uint64_t network_bytes;
	double network_seconds;
	// The times the forecast model's clouds came from the network, and didn't.
	uint32_t clouds_from_network;
	uint32_t clouds_failed;
} WeatherCounts;

// Starts the thread. Once, after http_start and net_start.
void weather_start(void);
// After http_stop: waits a few seconds for the thread to end. False if it is still busy, and so left to the title's
// exit: libcurl must then be left as it is too.
bool weather_stop(void);
// A map that has been painted, if one is waiting; weather_free gives its pictures back. Drawing thread.
bool weather_take(WeatherMap *map);
void weather_free(WeatherMap *map);
// The forecast model's clouds for the same hours (cloudcast.h), from UCAR's server or the cache, if newer
// ones have arrived since the last call: the caller frees them with cloudcast_free. Drawing thread.
bool weather_take_clouds(Cloudcast *cast);
// A field's value at a moment and a place, radians, in the unit it is shown in. False until the field has arrived.
bool weather_at(ForecastField field, double time, float lat, float lon, float *shown);
// A line for the screen on how the forecast stands.
void weather_status(char *text, size_t size_bytes);
void weather_counts(WeatherCounts *counts);

#endif
