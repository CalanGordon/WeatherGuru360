#include "weather.h"

#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "app_log.h"
#include "http.h"
#include "net.h"
#include "threads.h"

// The cache's folders, from the top, and a field's file in the last: an answer as the server sent it, unpacked.
static const char *const cache_folders[] = { "game:/cache", "game:/cache/wx" };
static const char CACHE_FILE_FORMAT[] = "game:/cache/wx/%s.dods";

enum {
	// A field is 4.4 MB as it is and a quarter to nine tenths of that gzipped; the server sent one in 8 to 25 s.
	FETCH_TIMEOUT_S = 300,
	FILE_MAX_BYTES = 16 * 1024 * 1024,
	// The time is asked for as the network starts, and certificates and the forecast's hours both go by it.
	CLOCK_WAIT_S = 45,
	RETRY_S = 120,
	// How long into a new three hours before its steps are asked for.
	WINDOW_GRACE_S = 120,
	STOP_WAIT_MS = 3000,
	STATUS_MAX = 128,
	PATH_MAX_BYTES = 64,
	QUEUE_MAX = FORECAST_FIELDS * FORECAST_STEPS,
	// The hardware thread the forecast is fetched and painted on, off the drawing thread's core (threads.h).
	WEATHER_THREAD = 1,
};

// What a field of this Earth must show, for the check of each as it arrives: the equator at least this much warmer
// than either pole, the air's humidity within its bounds, and the rain over the whole Earth within these, in
// millimetres a day (it averages about 3).
static const float EQUATOR_WARMER_BY = 15.0f;
static const float HUMIDITY_SLACK = 0.5f;
static const float RAIN_A_DAY_LEAST = 0.5f;
static const float RAIN_A_DAY_MOST = 12.0f;
// A rate this far under none is the server's rounding, in kg a square metre a second.
static const float RAIN_SLACK = 1e-7f;

// What other threads read, under the lock: the fields, the maps waiting for the drawing thread, the counts and the
// line for the screen. Only the forecast's thread changes a field, so it reads them without the lock. The lock is
// never destroyed (xsdk:docs/PITFALLS.md, "A mutex locked after it's freed").
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static ForecastGrid grids[FORECAST_FIELDS];
static uint32_t generations[FORECAST_FIELDS];
static WeatherMap queue[QUEUE_MAX];
static uint32_t queue_count;
static WeatherCounts counts;
static char status_line[STATUS_MAX] = "Forecast: starting";

// The forecast thread's own: the start of the three hours each field held was asked for, and what has been checked.
static double window_of[FORECAST_FIELDS];
static bool field_checked[FORECAST_FIELDS];
static bool network_checked;

static pthread_t thread;
static bool thread_started;
static volatile bool thread_done;

static void set_status(const char *format, ...) __attribute__((format(printf, 1, 2)));
static void set_status(const char *format, ...)
{
	char text[STATUS_MAX];
	va_list arguments;
	va_start(arguments, format);
	(void)vsnprintf(text, sizeof text, format, arguments);
	va_end(arguments);
	pthread_mutex_lock(&lock);
	memcpy(status_line, text, sizeof status_line);
	pthread_mutex_unlock(&lock);
}

// The time, the console's clock put right by the network's.
static double true_now(void)
{
	return (double)time(NULL) + net_clock_correction();
}

static double seconds_now(void)
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (double)now.tv_sec + (double)now.tv_nsec / 1e9;
}

// A whole file, from malloc, or NULL.
static uint8_t *read_file(const char *path, size_t *size_bytes)
{
	FILE *const file = fopen(path, "rb");
	if (!file)
		return NULL;
	uint8_t *bytes = NULL;
	if (fseek(file, 0, SEEK_END) == 0) {
		const long size = ftell(file);
		if (size > 0 && size <= FILE_MAX_BYTES && fseek(file, 0, SEEK_SET) == 0) {
			bytes = malloc((size_t)size);
			if (bytes && fread(bytes, 1, (size_t)size, file) != (size_t)size) {
				free(bytes);
				bytes = NULL;
			}
			*size_bytes = (size_t)size;
		}
	}
	fclose(file);
	return bytes;
}

// Keeps a field's answer in the cache: written under another name, then renamed over the last one, so a file cut
// short is never read as a field.
static void keep_file(ForecastField field, const uint8_t *bytes, size_t size_bytes)
{
	// A folder already there fails, which is as good.
	for (uint32_t i = 0; i < sizeof cache_folders / sizeof cache_folders[0]; i++)
		(void)mkdir(cache_folders[i], 0777);
	char path[PATH_MAX_BYTES];
	// The path and ".part".
	char part[PATH_MAX_BYTES + 8];
	(void)snprintf(path, sizeof path, CACHE_FILE_FORMAT, forecast_variable(field));
	(void)snprintf(part, sizeof part, "%s.part", path);
	FILE *const file = fopen(part, "wb");
	bool kept = file != NULL;
	if (file) {
		kept = fwrite(bytes, 1, size_bytes, file) == size_bytes;
		kept = fclose(file) == 0 && kept;
		kept = kept && rename(part, path) == 0;
		if (!kept)
			(void)remove(part);
	}
	if (!kept)
		app_log("forecast: %s wasn't kept in the cache", path);
}

// A row's average at a step.
static float row_mean(const ForecastGrid *grid, uint32_t step, uint32_t row)
{
	const float *const values = grid->values + ((size_t)step * grid->rows + row) * grid->cols;
	double sum = 0.0;
	for (uint32_t col = 0; col < grid->cols; col++)
		sum += values[col];
	return (float)(sum / grid->cols);
}

// The first time a field arrives: whether its first step is of this Earth, which bytes read the wrong way round or
// rows read from the wrong end are not.
static void check_field(ForecastField field, const ForecastGrid *grid)
{
	if (field_checked[field])
		return;
	field_checked[field] = true;
	const size_t count = (size_t)grid->rows * grid->cols;
	float least = grid->values[0];
	float most = grid->values[0];
	double sum = 0.0;
	for (size_t i = 0; i < count; i++) {
		least = fminf(least, grid->values[i]);
		most = fmaxf(most, grid->values[i]);
		sum += grid->values[i];
	}
	const float mean = (float)(sum / (double)count);
	if (field == FORECAST_TEMPERATURE) {
		const uint32_t middle = (uint32_t)lround(-grid->lat_first / grid->lat_step);
		const float equator = row_mean(grid, 0, middle < grid->rows ? middle : grid->rows / 2);
		const float first = row_mean(grid, 0, 0);
		const float last = row_mean(grid, 0, grid->rows - 1);
		app_log("forecast: the air is %.1f C along the equator, %.1f and %.1f at the grid's two ends",
			(double)forecast_shown(field, equator), (double)forecast_shown(field, first),
			(double)forecast_shown(field, last));
		app_check("forecast: the temperature is warmer along the equator than at either pole",
			equator > first + EQUATOR_WARMER_BY && equator > last + EQUATOR_WARMER_BY);
	} else if (field == FORECAST_HUMIDITY) {
		app_log("forecast: the humidity runs from %.1f to %.1f %%, %.1f on average", (double)least, (double)most,
			(double)mean);
		app_check("forecast: the humidity is between 0 and 100 percent everywhere",
			least >= -HUMIDITY_SLACK && most <= 100.0f + HUMIDITY_SLACK && most > least);
	} else {
		const float a_day = forecast_shown(field, mean) * 24.0f;
		app_log("forecast: the rain is at most %.1f mm/h, and %.2f mm a day over the whole grid",
			(double)forecast_shown(field, most), (double)a_day);
		app_check("forecast: the rain is never less than none, and a few millimetres a day over the whole Earth",
			least >= -RAIN_SLACK && a_day >= RAIN_A_DAY_LEAST && a_day <= RAIN_A_DAY_MOST);
	}
}

static void free_map(WeatherMap *map)
{
	for (uint32_t level = 0; level < FORECAST_MAP_LEVELS; level++)
		gray_free(&map->levels[level]);
}

// One step of a field as a map, with its smaller copies; false without memory.
static bool paint_map(WeatherMap *map, const ForecastGrid *grid)
{
	Gray *const levels = map->levels;
	levels[0] = (Gray){
		.width = FORECAST_MAP_WIDTH,
		.height = FORECAST_MAP_HEIGHT,
		.pixels = malloc((size_t)FORECAST_MAP_WIDTH * FORECAST_MAP_HEIGHT),
	};
	if (!levels[0].pixels)
		return false;
	forecast_paint(grid, map->step, map->field, levels[0].pixels);
	for (uint32_t level = 1; level < FORECAST_MAP_LEVELS; level++) {
		if (!gray_halve(&levels[level], &levels[level - 1])) {
			free_map(map);
			return false;
		}
	}
	return true;
}

// Takes a field that has arrived in place of the one held, and paints its steps for the drawing thread. The grid's
// values are the field's from here on.
static void adopt(ForecastField field, const ForecastGrid *grid, double window)
{
	check_field(field, grid);
	pthread_mutex_lock(&lock);
	forecast_free(&grids[field]);
	grids[field] = *grid;
	const uint32_t generation = ++generations[field];
	// The maps of the steps this replaces that are still waiting are not wanted now.
	uint32_t kept = 0;
	for (uint32_t i = 0; i < queue_count; i++) {
		if (queue[i].field == field)
			free_map(&queue[i]);
		else
			queue[kept++] = queue[i];
	}
	queue_count = kept;
	pthread_mutex_unlock(&lock);
	window_of[field] = window;

	const double start = seconds_now();
	uint32_t painted = 0;
	for (uint32_t step = 0; step < grid->steps && !http_stopping(); step++) {
		WeatherMap map = {
			.field = field,
			.step = step,
			.steps = grid->steps,
			.time = grid->times[step],
			.generation = generation,
		};
		if (!paint_map(&map, &grids[field])) {
			app_log("forecast: no memory for a map of the %s", forecast_variable(field));
			break;
		}
		pthread_mutex_lock(&lock);
		// The queue has room for every step of every field, and this field's were just taken out of it.
		queue[queue_count++] = map;
		pthread_mutex_unlock(&lock);
		painted++;
	}
	app_log("forecast: %s is %u steps of %u by %u from %.0f, painted as %u maps in %.2f s", forecast_variable(field),
		(unsigned)grid->steps, (unsigned)grid->cols, (unsigned)grid->rows, grid->times[0], (unsigned)painted,
		seconds_now() - start);
}

// A field from the cache, if its file is there and its steps still hold the three hours to come.
static void load_cached(ForecastField field)
{
	char path[PATH_MAX_BYTES];
	(void)snprintf(path, sizeof path, CACHE_FILE_FORMAT, forecast_variable(field));
	size_t size_bytes = 0;
	uint8_t *const bytes = read_file(path, &size_bytes);
	if (!bytes)
		return;
	ForecastGrid grid;
	char why[FORECAST_WHY_MAX];
	const bool parsed = forecast_parse(&grid, bytes, size_bytes, why);
	free(bytes);
	if (!parsed) {
		app_log("forecast: %s in the cache isn't a field: %s", path, why);
		return;
	}
	const double now = true_now();
	if (grid.times[0] > now || grid.times[grid.steps - 1] < now + FORECAST_STEP_SECONDS) {
		app_log("forecast: %s in the cache is for other hours, from %.0f", path, grid.times[0]);
		forecast_free(&grid);
		return;
	}
	pthread_mutex_lock(&lock);
	counts.from_cache++;
	pthread_mutex_unlock(&lock);
	adopt(field, &grid, grid.times[0]);
}

// Fetches a field's steps from `window` to 48 hours on, keeps the answer in the cache and takes the field.
static bool fetch_field(CURL *curl, ForecastField field, double window)
{
	char url[FORECAST_URL_MAX];
	forecast_url(field, window, url);
	HttpAnswer answer;
	const bool answered = http_fetch_packed(curl, url, FETCH_TIMEOUT_S, &answer);
	// What the server says when it refuses is in the same form as an answer, and the parser reads its words.
	ForecastGrid grid = { 0 };
	char why[FORECAST_WHY_MAX] = "";
	bool parsed = answer.size_bytes > 0 && forecast_parse(&grid, answer.bytes, answer.size_bytes, why);
	if (parsed && !answered) {
		forecast_free(&grid);
		parsed = false;
	}
	if (parsed)
		app_log("forecast: %s arrived in %.1f s, %u bytes (%u as sent)", forecast_variable(field), answer.seconds,
			(unsigned)answer.size_bytes, (unsigned)(answer.packed_bytes ? answer.packed_bytes : answer.size_bytes));
	else
		app_log("forecast: the request for %s failed after %.1f s: %s; %s", forecast_variable(field), answer.seconds,
			answer.error, why);
	if (!network_checked) {
		network_checked = true;
		app_check("forecast: PacIOOS answers over HTTPS with a field of the whole Earth, 48 hours of it",
			parsed && grid.steps == FORECAST_STEPS && grid.around);
	}
	pthread_mutex_lock(&lock);
	counts.from_network += parsed;
	counts.failed += !parsed;
	counts.network_bytes += answer.packed_bytes ? answer.packed_bytes : answer.size_bytes;
	counts.network_seconds += answer.seconds;
	pthread_mutex_unlock(&lock);
	if (parsed) {
		keep_file(field, answer.bytes, answer.size_bytes);
		adopt(field, &grid, window);
	} else {
		set_status("Forecast: no %s from PacIOOS yet (%.60s)", forecast_name(field), answered ? why : answer.error);
	}
	free(answer.bytes);
	return parsed;
}

static void *run(void *context)
{
	(void)context;
	threads_move(WEATHER_THREAD, "the forecast thread");
	// The time first: the hours asked for and the hours a kept field is good for both go by it.
	for (uint32_t second = 0; second < CLOCK_WAIT_S && !net_clock_settled(); second++) {
		if (!http_sleep(1))
			break;
	}
	for (uint32_t field = 0; field < FORECAST_FIELDS && !http_stopping(); field++)
		load_cached((ForecastField)field);
	CURL *const curl = http_open();
	if (!curl) {
		app_log("forecast: no libcurl handle");
		set_status("Forecast: libcurl didn't start");
	}
	while (curl && !http_stopping()) {
		const double window = forecast_window_start(true_now());
		bool all = true;
		// One request after another: the server asks for no more than one at a time.
		for (uint32_t field = 0; field < FORECAST_FIELDS && !http_stopping(); field++) {
			if (window_of[field] == window)
				continue;
			if (!http_online()) {
				set_status("Forecast: no network");
				all = false;
				break;
			}
			set_status("Forecast: fetching 48 hours from PacIOOS: %s (%u of %u)", forecast_name((ForecastField)field),
				(unsigned)field + 1, (unsigned)FORECAST_FIELDS);
			all = fetch_field(curl, (ForecastField)field, window) && all;
		}
		uint32_t sleep_s = RETRY_S;
		if (all) {
			const time_t last = (time_t)(window + FORECAST_SPAN_SECONDS);
			struct tm tm;
			gmtime_r(&last, &tm);
			char until[32];
			(void)strftime(until, sizeof until, "%a %H:%M", &tm);
			set_status("Forecast: NOAA/NCEP GFS, data provided by PacIOOS (www.pacioos.org), to %s UTC", until);
			// Until the next three hours have started.
			const double next = window + FORECAST_STEP_SECONDS + WINDOW_GRACE_S - true_now();
			sleep_s = next > 1.0 ? (uint32_t)next : 1;
		}
		if (!http_sleep(sleep_s))
			break;
	}
	http_close(curl);
	thread_done = true;
	return NULL;
}

void weather_start(void)
{
	if (pthread_create(&thread, NULL, run, NULL) != 0) {
		app_log("forecast: pthread_create failed");
		set_status("Forecast: no thread");
		thread_done = true;
		return;
	}
	thread_started = true;
}

bool weather_stop(void)
{
	if (!thread_started)
		return true;
	for (uint32_t ms = 0; ms < STOP_WAIT_MS && !thread_done; ms += 10)
		nanosleep(&(struct timespec){ .tv_nsec = 10 * 1000 * 1000 }, NULL);
	const bool ended = thread_done;
	if (ended)
		pthread_join(thread, NULL);
	else
		app_log("forecast: its thread was still busy after %d ms, and is left to the exit", STOP_WAIT_MS);
	thread_started = false;
	return ended;
}

bool weather_take(WeatherMap *map)
{
	pthread_mutex_lock(&lock);
	const bool waiting = queue_count > 0;
	if (waiting) {
		*map = queue[0];
		queue_count--;
		memmove(&queue[0], &queue[1], queue_count * sizeof queue[0]);
	}
	pthread_mutex_unlock(&lock);
	return waiting;
}

void weather_free(WeatherMap *map)
{
	free_map(map);
}

bool weather_at(ForecastField field, double time, float lat, float lon, float *shown)
{
	pthread_mutex_lock(&lock);
	const bool held = grids[field].values != NULL;
	if (held)
		*shown = forecast_shown(field, forecast_at(&grids[field], time, lat, lon));
	pthread_mutex_unlock(&lock);
	return held;
}

void weather_status(char *text, size_t size_bytes)
{
	pthread_mutex_lock(&lock);
	(void)snprintf(text, size_bytes, "%s", status_line);
	pthread_mutex_unlock(&lock);
}

void weather_counts(WeatherCounts *out)
{
	pthread_mutex_lock(&lock);
	*out = counts;
	pthread_mutex_unlock(&lock);
}
