#include "terrain_loader.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "app_log.h"
#include "assets.h"
#include "files.h"
#include "http.h"
#include "image.h"
#include "threads.h"

enum {
	// Two requests at once: a tile of heights serves many patches of ground, so few are asked for.
	WORKERS = 2,
	// The hardware threads the two run on, each sharing a core with a tile thread (threads.h).
	FIRST_THREAD = 1,
	FAILED_MAX = 32,
	// A tile that failed isn't asked for again for this long.
	RETRY_S = 20,
	OFFLINE_RETRY_S = 2,
	FETCH_TIMEOUT_S = 30,
	IDLE_MS = 15,
	STOP_WAIT_MS = 3000,
	FILE_MAX_BYTES = 2 * 1024 * 1024,
	FAILURES_LOGGED = 8,
};

typedef enum {
	FROM_CACHE,
	FROM_NETWORK,
	FAILED,
	OFFLINE,
} Outcome;

// Everything below is under the lock, which is never destroyed (xsdk:docs/PITFALLS.md, "A mutex locked after it's
// freed").
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static Terrain terrain;
static bool terrain_made;
// The tiles asked for besides, TERRAIN_NONE where there is none, and where the next goes.
enum { NEEDED_MAX = 8 };
static TerrainKey needed[NEEDED_MAX];
static uint32_t needed_next;
static TerrainKey wanted[TERRAIN_WANTED_MAX];
static uint32_t wanted_count;
static TerrainKey fetching[WORKERS];
static struct {
	TerrainKey key;
	time_t retry_at;
} failed[FAILED_MAX];
static uint32_t failed_next;
static TerrainLoaderCounts counts;
static uint32_t failures_logged;
static bool network_checked;
static uint32_t workers_ended;

static pthread_t threads[WORKERS];
static uint32_t threads_started;

// Whether a tile is to be fetched now: it isn't held, no thread is fetching it and it didn't just fail. Under
// the lock.
static bool to_fetch(TerrainKey key, time_t now)
{
	bool free_to_fetch = key != TERRAIN_NONE && !terrain_holds(&terrain, key);
	for (uint32_t j = 0; j < WORKERS && free_to_fetch; j++)
		free_to_fetch = fetching[j] != key;
	for (uint32_t j = 0; j < FAILED_MAX && free_to_fetch; j++)
		free_to_fetch = failed[j].key != key || now >= failed[j].retry_at;
	return free_to_fetch;
}

// The first tile to fetch of those asked for besides, then the most wanted of the view's, or TERRAIN_NONE.
// Under the lock.
static TerrainKey next_wanted(uint32_t worker)
{
	const time_t now = time(NULL);
	for (uint32_t i = 0; i < NEEDED_MAX + wanted_count; i++) {
		const TerrainKey key = i < NEEDED_MAX ? needed[i] : wanted[i - NEEDED_MAX];
		if (to_fetch(key, now)) {
			fetching[worker] = key;
			return key;
		}
	}
	return TERRAIN_NONE;
}

// A tile's heights from its file's bytes, or NULL if they aren't a tile's.
static int16_t *decode(const uint8_t *bytes, size_t size_bytes, const char *name)
{
	Image picture;
	if (!image_decode(&picture, bytes, size_bytes, name))
		return NULL;
	int16_t *const heights = terrain_decode(picture.argb, picture.width, picture.height);
	image_free(&picture);
	return heights;
}

static Outcome load(CURL **curl, TerrainKey key, TerrainKey *folder_of, int16_t **heights, size_t *network_bytes)
{
	char name[48];
	(void)snprintf(name, sizeof name, "heights %u/%u/%u", (unsigned)terrain_zoom(key), (unsigned)terrain_x(key),
		(unsigned)terrain_y(key));
	char path[TERRAIN_NAME_MAX];
	terrain_cache_path(key, path);
	size_t size_bytes = 0;
	uint8_t *bytes = files_read(path, FILE_MAX_BYTES, &size_bytes);
	if (bytes) {
		*heights = decode(bytes, size_bytes, name);
		free(bytes);
		if (*heights)
			return FROM_CACHE;
		// A file that isn't a tile is fetched again.
		(void)remove(path);
	}
	if (!http_online())
		return OFFLINE;
	if (!*curl)
		*curl = http_open();
	if (!*curl)
		return FAILED;
	char url[TERRAIN_NAME_MAX];
	terrain_url(key, url);
	HttpAnswer answer;
	const bool answered = http_fetch_quick(*curl, url, FETCH_TIMEOUT_S, &answer);
	*heights = answered ? decode(answer.bytes, answer.size_bytes, name) : NULL;
	const bool decoded = *heights != NULL;

	pthread_mutex_lock(&lock);
	const bool first = !network_checked;
	network_checked = true;
	const bool log_failure = !decoded && failures_logged < FAILURES_LOGGED;
	failures_logged += log_failure;
	pthread_mutex_unlock(&lock);
	if (first) {
		app_log("terrain: the first request, for %s, took %.2f s and brought %u bytes", name, answer.seconds,
			(unsigned)answer.size_bytes);
		app_check("terrain: a tile of the land's heights arrives over HTTPS and decodes to 256 pixels square", decoded);
	}
	if (log_failure)
		app_log("terrain: %s failed after %.1f s: %s", name, answer.seconds,
			answered ? "it isn't a picture 256 pixels square" : answer.error);
	if (decoded) {
		const TerrainKey folder_key = terrain_key(
			terrain_zoom(key), terrain_x(key) / TERRAIN_FOLDER_SIDE, terrain_y(key) / TERRAIN_FOLDER_SIDE);
		if (*folder_of != folder_key) {
			char folder[TERRAIN_NAME_MAX];
			terrain_cache_folder(key, folder);
			files_make_folders(folder);
			*folder_of = folder_key;
		}
		(void)files_keep(path, answer.bytes, answer.size_bytes);
		*network_bytes = answer.size_bytes;
	}
	free(answer.bytes);
	return decoded ? FROM_NETWORK : FAILED;
}

static void *work(void *context)
{
	const uint32_t worker = (uint32_t)(uintptr_t)context;
	threads_move(FIRST_THREAD + 2 * worker, "a terrain thread");
	CURL *curl = NULL;
	TerrainKey folder_of = TERRAIN_NONE;
	while (!http_stopping()) {
		pthread_mutex_lock(&lock);
		const TerrainKey key = next_wanted(worker);
		pthread_mutex_unlock(&lock);
		if (key == TERRAIN_NONE) {
			nanosleep(&(struct timespec){ .tv_nsec = IDLE_MS * 1000 * 1000 }, NULL);
			continue;
		}
		int16_t *heights = NULL;
		size_t network_bytes = 0;
		const Outcome outcome = load(&curl, key, &folder_of, &heights, &network_bytes);

		pthread_mutex_lock(&lock);
		fetching[worker] = TERRAIN_NONE;
		if (outcome == FROM_CACHE || outcome == FROM_NETWORK) {
			(void)terrain_put(&terrain, key, heights);
			for (uint32_t i = 0; i < NEEDED_MAX; i++)
				if (needed[i] == key)
					needed[i] = TERRAIN_NONE;
			counts.from_cache += outcome == FROM_CACHE;
			counts.from_network += outcome == FROM_NETWORK;
			counts.network_bytes += network_bytes;
		} else {
			failed[failed_next].key = key;
			failed[failed_next].retry_at = time(NULL) + (outcome == OFFLINE ? OFFLINE_RETRY_S : RETRY_S);
			failed_next = (failed_next + 1) % FAILED_MAX;
			counts.failed += outcome != OFFLINE;
		}
		pthread_mutex_unlock(&lock);
	}
	http_close(curl);
	pthread_mutex_lock(&lock);
	workers_ended++;
	pthread_mutex_unlock(&lock);
	return NULL;
}

void terrain_loader_start(void)
{
	// The whole Earth's heights, built in: the Himalaya's plateau stands kilometres high in them and the middle of
	// the Pacific is sea, or they aren't what they are taken for.
	int16_t *const world = decode(asset_land.bytes, asset_land.size_bytes, "the built-in heights");
	pthread_mutex_lock(&lock);
	terrain_init(&terrain);
	terrain_made = true;
	for (uint32_t i = 0; i < WORKERS; i++)
		fetching[i] = TERRAIN_NONE;
	for (uint32_t i = 0; i < NEEDED_MAX; i++)
		needed[i] = TERRAIN_NONE;
	for (uint32_t i = 0; i < FAILED_MAX; i++)
		failed[i].key = TERRAIN_NONE;
	const bool held = world && terrain_put(&terrain, terrain_key(0, 0, 0), world);
	const float degrees = 3.14159265f / 180.0f;
	const float plateau = terrain_height(&terrain, 33.0 * degrees, 88.0 * degrees, 0, NULL);
	const float ocean = terrain_height(&terrain, 0.0, -140.0 * degrees, 0, NULL);
	pthread_mutex_unlock(&lock);
	app_log("terrain: the built-in heights have Tibet %.0f m high and the Pacific %.0f m", (double)plateau,
		(double)ocean);
	app_check("terrain: the whole Earth's heights are built in: Tibet stands over 4,000 m and the Pacific is sea",
		held && plateau > 4000.0f && plateau < 6500.0f && ocean == 0.0f);
	for (uint32_t i = 0; i < WORKERS; i++) {
		if (pthread_create(&threads[threads_started], NULL, work, (void *)(uintptr_t)i) != 0) {
			app_log("terrain: pthread_create failed for thread %u", (unsigned)i);
			continue;
		}
		threads_started++;
	}
}

bool terrain_loader_stop(void)
{
	bool ended = false;
	for (uint32_t ms = 0; ms <= STOP_WAIT_MS && !ended; ms += 10) {
		pthread_mutex_lock(&lock);
		ended = workers_ended == threads_started;
		pthread_mutex_unlock(&lock);
		if (!ended)
			nanosleep(&(struct timespec){ .tv_nsec = 10 * 1000 * 1000 }, NULL);
	}
	if (!ended) {
		app_log("terrain: a terrain thread was still busy after %d ms, and is left to the exit", STOP_WAIT_MS);
		return false;
	}
	for (uint32_t i = 0; i < threads_started; i++)
		pthread_join(threads[i], NULL);
	threads_started = 0;
	return true;
}

void terrain_loader_want(const TerrainKey *keys, uint32_t count)
{
	pthread_mutex_lock(&lock);
	wanted_count = count < TERRAIN_WANTED_MAX ? count : TERRAIN_WANTED_MAX;
	memcpy(wanted, keys, wanted_count * sizeof wanted[0]);
	if (terrain_made)
		terrain_touch(&terrain, wanted, wanted_count);
	pthread_mutex_unlock(&lock);
}

void terrain_loader_counts(TerrainLoaderCounts *out)
{
	pthread_mutex_lock(&lock);
	*out = counts;
	out->busy = 0;
	for (uint32_t i = 0; i < WORKERS; i++)
		out->busy += fetching[i] != TERRAIN_NONE;
	out->held = terrain.held;
	pthread_mutex_unlock(&lock);
}

float terrain_loader_height(double lat, double lon)
{
	pthread_mutex_lock(&lock);
	const float height = terrain_made ? terrain_height(&terrain, lat, lon, TERRAIN_ZOOM_MAX, NULL) : 0.0f;
	pthread_mutex_unlock(&lock);
	return height;
}

void terrain_loader_relief(TileKey patch, uint32_t *words, TerrainPatch *made)
{
	pthread_mutex_lock(&lock);
	if (terrain_made) {
		terrain_relief(&terrain, patch, words, made);
	} else {
		memset(words, 0, TERRAIN_RELIEF_BYTES);
		*made = (TerrainPatch){ 0 };
	}
	pthread_mutex_unlock(&lock);
}

uint32_t terrain_loader_coarsest(TileKey patch)
{
	pthread_mutex_lock(&lock);
	const uint32_t coarsest = terrain_made ? terrain_coarsest(&terrain, patch) : 0;
	pthread_mutex_unlock(&lock);
	return coarsest;
}

uint32_t terrain_loader_generation(void)
{
	pthread_mutex_lock(&lock);
	const uint32_t generation = terrain.generation;
	pthread_mutex_unlock(&lock);
	return generation;
}

uint32_t terrain_loader_ground(
	int64_t first_row, int64_t first_column, uint32_t rows, uint32_t columns, float *heights)
{
	pthread_mutex_lock(&lock);
	uint32_t coarsest = 0;
	if (terrain_made)
		coarsest = terrain_ground(&terrain, first_row, first_column, rows, columns, heights);
	else
		memset(heights, 0, (size_t)rows * columns * sizeof heights[0]);
	pthread_mutex_unlock(&lock);
	return coarsest;
}

void terrain_loader_need(const TerrainKey *keys, uint32_t count)
{
	pthread_mutex_lock(&lock);
	for (uint32_t i = 0; i < count && terrain_made; i++) {
		bool asked = terrain_holds(&terrain, keys[i]);
		for (uint32_t j = 0; j < NEEDED_MAX && !asked; j++)
			asked = needed[j] == keys[i];
		if (!asked) {
			needed[needed_next] = keys[i];
			needed_next = (needed_next + 1) % NEEDED_MAX;
		}
	}
	// A tile held is one the view may need tomorrow: it isn't the next to go.
	if (terrain_made)
		terrain_touch(&terrain, keys, count);
	pthread_mutex_unlock(&lock);
}
