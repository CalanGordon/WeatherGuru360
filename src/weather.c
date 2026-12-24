#include "weather.h"

#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "app_log.h"
#include "cloudcast.h"
#include "files.h"
#include "http.h"
#include "net.h"
#include "threads.h"

// The cache's folders, from the top, and a field's file in the last: an answer as the server sent it, unpacked.
static const char CACHE_FOLDER[] = "game:/cache/wx";
static const char CACHE_FILE_FORMAT[] = "game:/cache/wx/%s.dods";
// The file kept of the forecast model's clouds (cloudcast.h): a map a step, as the app makes them.
static const char CLOUDS_FILE[] = "game:/cache/wx/clouds.gfs";

enum {
	// A field is 4.4 MB as it is and a quarter to nine tenths of that gzipped; the server sent one in 8 to 25 s.
	FETCH_TIMEOUT_S = 300,
	FILE_MAX_BYTES = 16 * 1024 * 1024,
	// A layer of the model's clouds is 5.7 MB as it is and 1.4 gzipped, and UCAR's server sent one in 5 to 15 s;
	// its text about the data and its times are a few kilobytes.
	CLOUDS_TIMEOUT_S = 180,
	CLOUDS_SMALL_TIMEOUT_S = 60,
	// A place has cloud if its value is this much over a clear sky's, of 255; and the model has some over
	// this share of the Earth's places at the least and the most, in hundredths: it is seven tenths or so.
	CLOUDY_OVER = 8,
	CLOUDY_LEAST = 30,
	CLOUDY_MOST = 98,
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
// The model's clouds that wait for the drawing thread, under the lock too.
static Cloudcast clouds_waiting;

// The forecast thread's own: the start of the three hours each field held was asked for, and what has been checked.
static double window_of[FORECAST_FIELDS];
static bool field_checked[FORECAST_FIELDS];
static bool network_checked;
// And the three hours the model's clouds held were asked for.
static double clouds_window;
static bool clouds_checked;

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

// Keeps a field's answer in the cache, over the last one.
static void keep_file(ForecastField field, const uint8_t *bytes, size_t size_bytes)
{
	char path[PATH_MAX_BYTES];
	(void)snprintf(path, sizeof path, CACHE_FILE_FORMAT, forecast_variable(field));
	files_make_folders(CACHE_FOLDER);
	if (!files_keep(path, bytes, size_bytes))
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
	uint8_t *const bytes = files_read(path, FILE_MAX_BYTES, &size_bytes);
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
	// Its first step is 12 hours before the three hours it was asked for.
	adopt(field, &grid, grid.times[0] + FORECAST_PAST_SECONDS);
}

// Fetches a field's steps from 12 hours before `window` to 51 hours after it, keeps the answer in the cache and
// takes the field.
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
		app_check("forecast: PacIOOS answers over HTTPS with a field of the whole Earth, 12 hours back and 51 on",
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

// Hands the model's clouds to the drawing thread, in place of any that still wait for it.
static void adopt_clouds(Cloudcast *cast, double window)
{
	pthread_mutex_lock(&lock);
	cloudcast_free(&clouds_waiting);
	clouds_waiting = *cast;
	pthread_mutex_unlock(&lock);
	memset(cast, 0, sizeof *cast);
	clouds_window = window;
}

// The model's clouds from the cache, if the file is there and its steps still hold the three hours to come.
static void load_cached_clouds(void)
{
	size_t size_bytes = 0;
	uint8_t *const bytes = files_read(CLOUDS_FILE, FILE_MAX_BYTES, &size_bytes);
	if (!bytes)
		return;
	Cloudcast cast;
	const bool unpacked = cloudcast_unpack(&cast, bytes, size_bytes);
	free(bytes);
	if (!unpacked) {
		app_log("forecast: %s in the cache isn't the model's clouds", CLOUDS_FILE);
		return;
	}
	const double now = true_now();
	if (cast.times[0] > now || cast.times[cast.steps - 1] < now + FORECAST_STEP_SECONDS) {
		app_log("forecast: %s in the cache is for other hours, from %.0f", CLOUDS_FILE, cast.times[0]);
		cloudcast_free(&cast);
		return;
	}
	app_log("forecast: the model's clouds are read from the cache, %u steps from %.0f", (unsigned)cast.steps,
		cast.times[0]);
	// Their first step is 12 hours before the three hours they were asked for.
	adopt_clouds(&cast, cast.times[0] + FORECAST_PAST_SECONDS);
}

// How much of the Earth's places have any cloud at a step of the model's, in hundredths.
static uint32_t cloudy_share(const Cloudcast *cast, uint32_t step)
{
	const uint8_t clear = cloudcast_value(0.0f, 0.0f, 0.0f);
	const uint8_t *const values = cast->values + (size_t)step * CLOUDCAST_ROWS * CLOUDCAST_COLS;
	uint32_t cloudy = 0;
	for (uint32_t i = 0; i < CLOUDCAST_ROWS * CLOUDCAST_COLS; i++)
		cloudy += values[i] > clear + CLOUDY_OVER;
	return cloudy * 100 / (CLOUDCAST_ROWS * CLOUDCAST_COLS);
}

// Fetches the model's clouds for the forecast's hours from UCAR's server: what its times count from and the times
// themselves, to name the first step by its number, then the three layers, a request after another; makes a map a
// step of them, keeps those in the cache and hands them to the drawing thread. False, with why in the log, if any
// of it fails.
static bool fetch_clouds(CURL *curl, double window)
{
	static double hours[CLOUDCAST_TIMES_MAX];
	const double begun = seconds_now();
	char url[CLOUDCAST_URL_MAX];
	char why[CLOUDCAST_WHY_MAX] = "";
	char error[CURL_ERROR_SIZE] = "";
	const char *at = "what its times count from";
	HttpAnswer answer;
	double reference = 0.0;
	uint32_t first = 0;
	uint64_t arrived_bytes = 0;

	set_status("Forecast: fetching the model's clouds from UCAR");
	cloudcast_about_url(url);
	bool got = http_fetch_packed(curl, url, CLOUDS_SMALL_TIMEOUT_S, &answer);
	if (!got)
		(void)snprintf(error, sizeof error, "%s", answer.error);
	else if (!cloudcast_reference((const char *)answer.bytes, answer.size_bytes, &reference))
		(void)snprintf(why, sizeof why, "its %u bytes don't say", (unsigned)answer.size_bytes);
	got = got && !why[0];
	arrived_bytes += answer.packed_bytes ? answer.packed_bytes : answer.size_bytes;
	free(answer.bytes);
	if (got) {
		at = "its times";
		cloudcast_times_url(url);
		got = http_fetch_packed(curl, url, CLOUDS_SMALL_TIMEOUT_S, &answer);
		const uint32_t count = got ? cloudcast_times(answer.bytes, answer.size_bytes, hours, CLOUDCAST_TIMES_MAX) : 0;
		if (!got)
			(void)snprintf(error, sizeof error, "%s", answer.error);
		else if (!cloudcast_first(hours, count, reference, window - FORECAST_PAST_SECONDS, CLOUDCAST_STEPS, &first))
			(void)snprintf(why, sizeof why, "of its %u, none is 12 hours before these three, with %u after it",
				(unsigned)count, (unsigned)CLOUDCAST_STEPS - 1);
		got = got && !why[0];
		arrived_bytes += answer.packed_bytes ? answer.packed_bytes : answer.size_bytes;
		free(answer.bytes);
	}
	CloudcastLayer layers[CLOUDCAST_LAYERS];
	memset(layers, 0, sizeof layers);
	for (uint32_t layer = 0; layer < CLOUDCAST_LAYERS && got && !http_stopping(); layer++) {
		at = cloudcast_layer_name(layer);
		set_status("Forecast: fetching the model's clouds from UCAR: %s (%u of %u)", at, (unsigned)layer + 1,
			(unsigned)CLOUDCAST_LAYERS);
		cloudcast_layer_url(layer, first, CLOUDCAST_STEPS, url);
		got = http_fetch_packed(curl, url, CLOUDS_TIMEOUT_S, &answer);
		if (!got)
			(void)snprintf(error, sizeof error, "%s", answer.error);
		// What the server says when it refuses is in the same form as an answer, and the parser reads its words.
		if (answer.size_bytes > 0 &&
			!cloudcast_layer_parse(&layers[layer], reference, answer.bytes, answer.size_bytes, why))
			got = false;
		arrived_bytes += answer.packed_bytes ? answer.packed_bytes : answer.size_bytes;
		free(answer.bytes);
	}
	Cloudcast cast;
	memset(&cast, 0, sizeof cast);
	got = got && !http_stopping() && cloudcast_make(&cast, layers, why);
	for (uint32_t layer = 0; layer < CLOUDCAST_LAYERS; layer++)
		cloudcast_layer_free(&layers[layer]);
	const double seconds = seconds_now() - begun;
	if (http_stopping()) {
		cloudcast_free(&cast);
		return false;
	}
	const uint32_t cloudy = got ? cloudy_share(&cast, 0) : 0;
	if (!clouds_checked) {
		clouds_checked = true;
		// Bytes read the wrong way round, or another variable, cover none of the Earth or all of it.
		app_check("forecast: UCAR's server answers with the forecast model's clouds, 12 hours back and 51 on",
			got && cast.steps == CLOUDCAST_STEPS && cloudy >= CLOUDY_LEAST && cloudy <= CLOUDY_MOST);
	}
	pthread_mutex_lock(&lock);
	counts.clouds_from_network += got;
	counts.clouds_failed += !got;
	pthread_mutex_unlock(&lock);
	if (!got) {
		app_log("forecast: the model's clouds didn't come from UCAR, at %s, after %.1f s: %s%s%s", at, seconds, error,
			error[0] && why[0] ? "; " : "", why);
		return false;
	}
	app_log("forecast: the model's clouds arrived in %.1f s, %u bytes as sent: %u steps from %.0f, cloud over %u%% "
		"of the Earth's places at the first", seconds, (unsigned)arrived_bytes, (unsigned)cast.steps, cast.times[0],
		(unsigned)cloudy);
	uint8_t *packed = NULL;
	const size_t packed_bytes = cloudcast_pack(&cast, &packed);
	files_make_folders(CACHE_FOLDER);
	if (packed_bytes == 0 || !files_keep(CLOUDS_FILE, packed, packed_bytes))
		app_log("forecast: %s wasn't kept in the cache", CLOUDS_FILE);
	free(packed);
	adopt_clouds(&cast, window);
	return true;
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
	if (!http_stopping())
		load_cached_clouds();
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
			set_status("Forecast: fetching 63 hours from PacIOOS: %s (%u of %u)", forecast_name((ForecastField)field),
				(unsigned)field + 1, (unsigned)FORECAST_FIELDS);
			all = fetch_field(curl, (ForecastField)field, window) && all;
		}
		// The model's clouds after the fields, which are what the forecast is.
		bool clouds = clouds_window == window;
		if (all && !clouds && !http_stopping() && http_online())
			clouds = fetch_clouds(curl, window);
		uint32_t sleep_s = RETRY_S;
		if (all) {
			const time_t last = (time_t)(window + FORECAST_SPAN_SECONDS + FORECAST_STEP_SECONDS);
			struct tm tm;
			gmtime_r(&last, &tm);
			char until[32];
			(void)strftime(until, sizeof until, "%a %H:%M", &tm);
			if (clouds)
				set_status("Forecast: NOAA/NCEP GFS, data provided by PacIOOS (www.pacioos.org), to %s UTC", until);
			else
				set_status("Forecast: NOAA/NCEP GFS by PacIOOS, to %s UTC; the model's clouds haven't come from UCAR",
					until);
			// Until the next three hours have started.
			const double next = window + FORECAST_STEP_SECONDS + WINDOW_GRACE_S - true_now();
			// Or sooner, for the clouds again.
			if (clouds)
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

bool weather_take_clouds(Cloudcast *cast)
{
	pthread_mutex_lock(&lock);
	const bool waiting = clouds_waiting.values != NULL;
	if (waiting) {
		*cast = clouds_waiting;
		memset(&clouds_waiting, 0, sizeof clouds_waiting);
	}
	pthread_mutex_unlock(&lock);
	return waiting;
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
