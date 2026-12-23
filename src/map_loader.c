#include "map_loader.h"

#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "app_log.h"
#include "city.h"
#include "city_loader.h"
#include "http.h"
#include "threads.h"

enum {
	MAP_THREAD = 2,
	IDLE_MS = 60,
	RETRY_S = 15,
	LOOK_AGAIN_S = 2,
	STOP_WAIT_MS = 3000,
	FAILURES_LOGGED = 6,
};

// A window reaches this far from its middle, metres: the map's half side, the corners of a map that is turned,
// and as far again as the car goes before another window is made, which is MOVE_M.
static const double REACH_M = 240.0;
static const double MOVE_M = 45.0;
static const double EARTH_M = 6371008.8;

// Everything below is under the lock, which is never destroyed (xsdk:docs/PITFALLS.md, "A mutex locked after it's
// freed").
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static bool wanted;
static double wanted_lat;
static double wanted_lon;
static MinimapWindow shared;
static uint32_t shared_number;
static MapLoaderCounts counts;
static bool ended;

static pthread_t thread;
static bool started;
static bool fetching;

// The thread's own: the tiles held, by key, and when one that failed is tried again.
static MinimapTile tiles[MINIMAP_TILES_MAX];
static uint32_t tile_keys[MINIMAP_TILES_MAX];
static bool tile_held[MINIMAP_TILES_MAX];
static uint32_t failed_key = CITY_NONE;
static time_t failed_retry_at;
static uint32_t failures_logged;
// Without fetching: when the cache is next looked in for a tile it lacked.
static time_t look_again_at;
static MinimapWindow made;

// Reads a tile into a place that is free. False if it isn't to be had yet.
static bool read_tile(void **curl, uint32_t *folder_of, uint32_t key, uint32_t place)
{
	if ((key == failed_key && time(NULL) < failed_retry_at) || (!fetching && time(NULL) < look_again_at))
		return false;
	uint8_t *bytes = NULL;
	size_t size_bytes = 0;
	if (!city_loader_tile(curl, key, fetching, folder_of, &bytes, &size_bytes)) {
		// With the buildings' loader fetching, a tile not kept yet is only one to wait for, and to look for
		// again in a little while.
		if (!fetching)
			look_again_at = time(NULL) + LOOK_AGAIN_S;
		else {
			failed_key = key;
			failed_retry_at = time(NULL) + RETRY_S;
		}
		return false;
	}
	const bool read = minimap_tile_read(&tiles[place], bytes, size_bytes, city_key_x(key), city_key_y(key));
	free(bytes);
	pthread_mutex_lock(&lock);
	counts.read += read;
	counts.failed += !read;
	pthread_mutex_unlock(&lock);
	if (!read) {
		failed_key = key;
		failed_retry_at = time(NULL) + RETRY_S;
		if (failures_logged++ < FAILURES_LOGGED)
			app_log("map: tile %u/%u isn't a tile of roads, or there was no memory for it",
				(unsigned)city_key_x(key), (unsigned)city_key_y(key));
		return false;
	}
	tile_keys[place] = key;
	tile_held[place] = true;
	return true;
}

static void *work(void *context)
{
	(void)context;
	threads_move(MAP_THREAD, "the little map's thread");
	void *curl = NULL;
	uint32_t folder_of = CITY_NONE;
	bool have_window = false;
	bool said = false;
	while (!http_stopping()) {
		pthread_mutex_lock(&lock);
		const bool on = wanted;
		const double lat = wanted_lat;
		const double lon = wanted_lon;
		pthread_mutex_unlock(&lock);
		if (!on) {
			nanosleep(&(struct timespec){ .tv_nsec = IDLE_MS * 1000 * 1000 }, NULL);
			continue;
		}
		// The tiles the window lies over: those held that it doesn't are given up, and one it lacks is read.
		uint32_t x[MINIMAP_TILES_MAX];
		uint32_t y[MINIMAP_TILES_MAX];
		const uint32_t needed = minimap_tiles_about(lat, lon, REACH_M + MOVE_M, x, y);
		bool changed = false;
		for (uint32_t i = 0; i < MINIMAP_TILES_MAX; i++) {
			bool still = false;
			for (uint32_t k = 0; k < needed && tile_held[i]; k++)
				still = still || tile_keys[i] == city_key(x[k], y[k]);
			if (tile_held[i] && !still) {
				minimap_tile_free(&tiles[i]);
				tile_held[i] = false;
				changed = true;
			}
		}
		for (uint32_t k = 0; k < needed; k++) {
			const uint32_t key = city_key(x[k], y[k]);
			bool held = false;
			uint32_t free_place = MINIMAP_TILES_MAX;
			for (uint32_t i = 0; i < MINIMAP_TILES_MAX; i++) {
				held = held || (tile_held[i] && tile_keys[i] == key);
				free_place = !tile_held[i] && free_place == MINIMAP_TILES_MAX ? i : free_place;
			}
			if (!held && free_place < MINIMAP_TILES_MAX && read_tile(&curl, &folder_of, key, free_place)) {
				changed = true;
				break;
			}
		}
		// A new window when the tiles are others, or the car has gone on from the last one's middle.
		const double north_m = (lat - made.lat) * EARTH_M;
		const double east_m = remainder(lon - made.lon, 2.0 * 3.14159265358979323846) * cos(lat) * EARTH_M;
		const bool moved = !have_window || north_m * north_m + east_m * east_m > MOVE_M * MOVE_M;
		if (!changed && !moved) {
			nanosleep(&(struct timespec){ .tv_nsec = IDLE_MS * 1000 * 1000 }, NULL);
			continue;
		}
		const MinimapTile *held[MINIMAP_TILES_MAX];
		uint32_t held_count = 0;
		for (uint32_t i = 0; i < MINIMAP_TILES_MAX; i++)
			if (tile_held[i])
				held[held_count++] = &tiles[i];
		minimap_window(&made, held, held_count, lat, lon, REACH_M);
		have_window = true;
		pthread_mutex_lock(&lock);
		memcpy(&shared, &made, sizeof shared);
		shared_number++;
		counts.windows++;
		counts.pieces = made.road_count;
		counts.names = made.name_count;
		counts.left_out = made.left_out;
		pthread_mutex_unlock(&lock);
		if (!said && made.road_count > 0) {
			said = true;
			app_log("map: the first window of roads about the car: %u pieces of %u tiles, %u of them of named roads, "
				"%u names, and the place has a name: %s", (unsigned)made.road_count, (unsigned)held_count,
				(unsigned)made.named_count, (unsigned)made.name_count, made.place[0] ? "yes" : "no");
		}
	}
	http_close(curl);
	pthread_mutex_lock(&lock);
	ended = true;
	pthread_mutex_unlock(&lock);
	return NULL;
}

void map_loader_start(bool fetches)
{
	fetching = fetches;
	if (pthread_create(&thread, NULL, work, NULL) != 0) {
		app_log("map: pthread_create failed for the little map's thread");
		return;
	}
	started = true;
}

bool map_loader_stop(void)
{
	if (!started)
		return true;
	bool done = false;
	for (uint32_t ms = 0; ms <= STOP_WAIT_MS && !done; ms += 10) {
		pthread_mutex_lock(&lock);
		done = ended;
		pthread_mutex_unlock(&lock);
		if (!done)
			nanosleep(&(struct timespec){ .tv_nsec = 10 * 1000 * 1000 }, NULL);
	}
	if (!done) {
		app_log("map: the little map's thread was still busy after %d ms, and is left to the exit", STOP_WAIT_MS);
		return false;
	}
	pthread_join(thread, NULL);
	started = false;
	for (uint32_t i = 0; i < MINIMAP_TILES_MAX; i++)
		if (tile_held[i])
			minimap_tile_free(&tiles[i]);
	return true;
}

void map_loader_want(bool want, double lat, double lon)
{
	pthread_mutex_lock(&lock);
	wanted = want;
	wanted_lat = lat;
	wanted_lon = lon;
	pthread_mutex_unlock(&lock);
}

bool map_loader_window(MinimapWindow *window, uint32_t *number)
{
	pthread_mutex_lock(&lock);
	const bool newer = shared_number != *number;
	if (newer) {
		memcpy(window, &shared, sizeof *window);
		*number = shared_number;
	}
	pthread_mutex_unlock(&lock);
	return newer;
}

void map_loader_counts(MapLoaderCounts *out)
{
	pthread_mutex_lock(&lock);
	*out = counts;
	pthread_mutex_unlock(&lock);
}
