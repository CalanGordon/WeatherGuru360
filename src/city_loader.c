#include "city_loader.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <time.h>

#include "app_log.h"
#include "files.h"
#include "http.h"
#include "terrain_loader.h"
#include "threads.h"

enum {
	// Two requests at once, on top of the ground's four, and each on a hardware thread of its own core.
	WORKERS = 2,
	FIRST_THREAD = 1,
	// Meshes made and not yet taken, a megabyte or two each.
	DONE_MAX = 3,
	FAILED_MAX = 32,
	RETRY_S = 20,
	OFFLINE_RETRY_S = 2,
	FETCH_TIMEOUT_S = 30,
	IDLE_MS = 20,
	// How long a tile's buildings wait for the land's heights under them, how often they look, and for how long
	// none waits after one waited in vain.
	LAND_WAIT_MS = 8000,
	LAND_POLL_MS = 50,
	LAND_GIVE_UP_S = 60,
	STOP_WAIT_MS = 3000,
	FILE_MAX_BYTES = 8 * 1024 * 1024,
	// A folder of the cache holds a square of this many tiles a side: 4,096 files at most.
	FOLDER_SIDE = 64,
	// The cache stops growing when the drive has less than this free, checked every so many tiles written.
	FREE_LEAST_MB = 1024,
	FREE_CHECK_EVERY = 32,
	FAILURES_LOGGED = 8,
	URL_MAX = CITY_BASE_MAX + 40,
};

// What the server describes its tiles with, and the files the cache keeps: the address the tiles were last under,
// which changes every week and goes on answering after, and a tile with nothing in it, which is one byte long, as a
// file of none isn't kept.
static const char DESCRIPTION_URL[] = "https://tiles.openfreemap.org/planet";
static const char CACHE_FOLDER[] = "game:/cache/osm";
static const char BASE_PATH[] = "game:/cache/osm/base.txt";
static const uint8_t NOTHING[1] = { 0 };

typedef enum {
	FROM_CACHE,
	FROM_NETWORK,
	FAILED,
	OFFLINE,
} Outcome;

// Everything below is under the lock, which is never destroyed (xsdk:docs/PITFALLS.md, "A mutex locked after it's
// freed").
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t wanted[CITY_NEAR_MAX];
static uint32_t wanted_count;
static time_t land_gave_up_until;
static uint32_t fetching[WORKERS];
static CityLoaded done[DONE_MAX];
static uint32_t done_count;
static struct {
	uint32_t key;
	time_t retry_at;
} failed[FAILED_MAX];
static uint32_t failed_next;
static CityLoaderCounts counts;
static uint32_t failures_logged;
static bool network_checked;
static bool cache_full;
static uint32_t cache_written;
static uint32_t workers_ended;
// The address the tiles are under, once known, and whether a thread is asking for it.
static char base[CITY_BASE_MAX];
static bool base_asked;
static time_t base_retry_at;

static pthread_t threads[WORKERS];
static uint32_t threads_started;

// The most wanted tile that no thread is fetching, that hasn't arrived, and that didn't just fail; CITY_NONE if
// there is none, or no room for another to arrive. Under the lock.
static uint32_t next_wanted(uint32_t worker)
{
	uint32_t busy = 0;
	for (uint32_t i = 0; i < WORKERS; i++)
		busy += fetching[i] != CITY_NONE;
	if (done_count + busy >= DONE_MAX)
		return CITY_NONE;
	const time_t now = time(NULL);
	for (uint32_t i = 0; i < wanted_count; i++) {
		const uint32_t key = wanted[i];
		bool free_to_fetch = true;
		for (uint32_t j = 0; j < WORKERS && free_to_fetch; j++)
			free_to_fetch = fetching[j] != key;
		for (uint32_t j = 0; j < done_count && free_to_fetch; j++)
			free_to_fetch = done[j].key != key;
		for (uint32_t j = 0; j < FAILED_MAX && free_to_fetch; j++)
			free_to_fetch = failed[j].key != key || now >= failed[j].retry_at;
		if (free_to_fetch) {
			fetching[worker] = key;
			return key;
		}
	}
	return CITY_NONE;
}

// Whether the drive still has room for the cache to grow.
static bool drive_has_room(void)
{
	struct statvfs drive;
	if (statvfs("game:/", &drive) != 0) {
		app_log("city: statvfs failed on game:/, so the cache's drive isn't watched");
		return true;
	}
	const uint64_t free_mb = (uint64_t)drive.f_bavail * drive.f_frsize / (1024 * 1024);
	if (free_mb < FREE_LEAST_MB)
		app_log("city: the drive has %u MB free, so the cache grows no further", (unsigned)free_mb);
	return free_mb >= FREE_LEAST_MB;
}

// Keeps a tile's file in the cache, while the drive has room. `folder_of` names the folder this thread last made.
static void keep_file(uint32_t key, const char *path, const uint8_t *bytes, size_t size_bytes, uint32_t *folder_of)
{
	pthread_mutex_lock(&lock);
	const bool check = cache_written++ % FREE_CHECK_EVERY == 0;
	bool full = cache_full;
	pthread_mutex_unlock(&lock);
	if (check) {
		full = !drive_has_room();
		pthread_mutex_lock(&lock);
		cache_full = full;
		pthread_mutex_unlock(&lock);
	}
	if (full)
		return;
	const uint32_t folder_key = city_key(city_key_x(key) / FOLDER_SIDE, city_key_y(key) / FOLDER_SIDE);
	if (*folder_of != folder_key) {
		char folder[FILES_PATH_MAX];
		(void)snprintf(folder, sizeof folder, "%s/%u_%u", CACHE_FOLDER, (unsigned)(city_key_x(key) / FOLDER_SIDE),
			(unsigned)(city_key_y(key) / FOLDER_SIDE));
		files_make_folders(folder);
		*folder_of = folder_key;
	}
	(void)files_keep(path, bytes, size_bytes);
}

// The address the tiles are under: the one the server gives now, or with no answer the one it gave last, which it
// goes on answering under. False while there is neither.
static bool find_base(CURL *curl, char found[CITY_BASE_MAX])
{
	pthread_mutex_lock(&lock);
	const bool known = base[0] != '\0';
	const bool ask = !known && !base_asked && time(NULL) >= base_retry_at;
	if (known)
		memcpy(found, base, CITY_BASE_MAX);
	base_asked = base_asked || ask;
	pthread_mutex_unlock(&lock);
	if (!ask)
		return known;

	HttpAnswer answer;
	const bool answered = http_fetch_packed(curl, DESCRIPTION_URL, FETCH_TIMEOUT_S, &answer);
	bool got = answered && city_tiles_base((const char *)answer.bytes, answer.size_bytes, found);
	if (got) {
		files_make_folders(CACHE_FOLDER);
		(void)files_keep(BASE_PATH, (const uint8_t *)found, strlen(found));
		app_log("city: OpenFreeMap's tiles are under %s", found);
	} else {
		size_t size_bytes = 0;
		uint8_t *const last = files_read(BASE_PATH, CITY_BASE_MAX - 1, &size_bytes);
		// The file holds the address alone, which the same check passes when it is put as the server puts it.
		char as_sent[CITY_BASE_MAX + 48];
		if (last) {
			(void)snprintf(as_sent, sizeof as_sent, "\"tiles\":[\"%.*s/{z}/{x}/{y}.pbf\"]", (int)size_bytes, last);
			got = city_tiles_base(as_sent, strlen(as_sent), found);
		}
		free(last);
		app_log("city: OpenFreeMap didn't say where its tiles are (%s), %s", answered ? "its answer names none" :
			answer.error, got ? "so they are asked for where they last were" : "and no address is kept from before");
	}
	free(answer.bytes);
	pthread_mutex_lock(&lock);
	base_asked = false;
	if (got)
		memcpy(base, found, CITY_BASE_MAX);
	else
		base_retry_at = time(NULL) + RETRY_S;
	pthread_mutex_unlock(&lock);
	return got;
}

// The land under a tile, for its buildings to stand on: the ground's own heights at the corners of its finest
// cells, into `heights`. Buildings made on coarser heights than the ground is drawn with stand in the hillsides
// or over them, so the tiles the heights come from are asked for and waited for, a while. Returns the coarsest
// zoom the heights came from.
static uint32_t land_under(uint32_t key, CityGround *ground, float heights[CITY_GROUND_SIDE * CITY_GROUND_SIDE])
{
	const double pi = 3.14159265358979323846;
	const double cell = tile_span(TILE_Z_MAX) / TILE_SEGMENTS;
	int64_t first_row = 0;
	int64_t first_column = 0;
	uint32_t rows = 0;
	uint32_t columns = 0;
	city_ground_cells(city_key_x(key), city_key_y(key), cell, &first_row, &first_column, &rows, &columns);
	TerrainKey tiles[4];
	const uint32_t tile_count = terrain_ground_tiles(first_row, first_column, rows, columns, tiles, 4);
	pthread_mutex_lock(&lock);
	const bool waits = time(NULL) >= land_gave_up_until;
	pthread_mutex_unlock(&lock);
	uint32_t coarsest = 0;
	for (uint32_t ms = 0;; ms += LAND_POLL_MS) {
		terrain_loader_need(tiles, tile_count);
		coarsest = terrain_loader_ground(first_row, first_column, rows, columns, heights);
		if (coarsest >= TERRAIN_ZOOM_MAX || !waits || ms >= LAND_WAIT_MS || http_stopping())
			break;
		nanosleep(&(struct timespec){ .tv_nsec = LAND_POLL_MS * 1000 * 1000 }, NULL);
	}
	if (coarsest < TERRAIN_ZOOM_MAX && waits) {
		pthread_mutex_lock(&lock);
		land_gave_up_until = time(NULL) + LAND_GIVE_UP_S;
		pthread_mutex_unlock(&lock);
	}
	*ground = (CityGround){
		.heights = heights,
		.rows = rows,
		.columns = columns,
		.north = pi / 2.0 - (double)first_row * cell,
		.west = -pi + (double)first_column * cell,
		.cell = cell,
	};
	return coarsest;
}

// A tile's mesh from the tile's bytes as they unpacked, or from the one byte kept for a tile with nothing in it,
// standing on the land.
static bool make(const uint8_t *bytes, size_t size_bytes, uint32_t key, CityLoaded *loaded, char why[CITY_WHY_MAX])
{
	const bool nothing = size_bytes == sizeof NOTHING && bytes[0] == NOTHING[0];
	float heights[CITY_GROUND_SIDE * CITY_GROUND_SIDE];
	CityGround ground = { .heights = NULL };
	const uint32_t land_zoom = nothing ? TERRAIN_ZOOM_MAX : land_under(key, &ground, heights);
	struct timespec start;
	struct timespec end;
	clock_gettime(CLOCK_MONOTONIC, &start);
	const bool made =
		city_mesh_make(&loaded->mesh, bytes, nothing ? 0 : size_bytes, city_key_x(key), city_key_y(key),
			nothing ? NULL : &ground, why);
	clock_gettime(CLOCK_MONOTONIC, &end);
	const float seconds = (float)(end.tv_sec - start.tv_sec) + (float)(end.tv_nsec - start.tv_nsec) / 1e9f;
	pthread_mutex_lock(&lock);
	counts.slowest_s = seconds > counts.slowest_s ? seconds : counts.slowest_s;
	counts.on_coarse_land += made && land_zoom < TERRAIN_ZOOM_MAX;
	pthread_mutex_unlock(&lock);
	return made;
}

static Outcome load(CURL **curl, uint32_t key, uint32_t *folder_of, CityLoaded *loaded, size_t *network_bytes)
{
	const unsigned x = (unsigned)city_key_x(key);
	const unsigned y = (unsigned)city_key_y(key);
	char path[FILES_PATH_MAX];
	(void)snprintf(path, sizeof path, "%s/%u_%u/%u_%u.pbf", CACHE_FOLDER, x / FOLDER_SIDE, y / FOLDER_SIDE, x, y);
	char why[CITY_WHY_MAX] = "";
	size_t size_bytes = 0;
	uint8_t *bytes = files_read(path, FILE_MAX_BYTES, &size_bytes);
	if (bytes) {
		const bool made = make(bytes, size_bytes, key, loaded, why);
		free(bytes);
		if (made)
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
	char under[CITY_BASE_MAX];
	if (!find_base(*curl, under))
		return FAILED;
	char url[URL_MAX];
	(void)snprintf(url, sizeof url, "%s/%u/%u/%u.pbf", under, (unsigned)CITY_ZOOM, x, y);
	HttpAnswer answer;
	const bool answered = http_fetch_packed(*curl, url, FETCH_TIMEOUT_S, &answer);
	// The server answers for a tile it has nothing in with no bytes at all.
	const bool made = answered && make(answer.bytes, answer.size_bytes, key, loaded, why);

	pthread_mutex_lock(&lock);
	const bool first = !network_checked && (made ? loaded->mesh.buildings > 0 : true);
	network_checked = network_checked || first;
	const bool log_failure = !made && failures_logged < FAILURES_LOGGED;
	failures_logged += log_failure;
	pthread_mutex_unlock(&lock);
	if (first) {
		app_log("city: the first tile with buildings in it, %u/%u, took %.2f s and brought %u bytes, %u as sent: %u "
			"buildings, %u vertices, the tallest %.0f m", x, y, answer.seconds, (unsigned)answer.size_bytes,
			(unsigned)answer.packed_bytes, made ? (unsigned)loaded->mesh.buildings : 0,
			made ? (unsigned)loaded->mesh.vertex_count : 0, made ? (double)loaded->mesh.tallest_m : 0.0);
		app_check("city: a tile of buildings arrives from OpenFreeMap over HTTPS and makes a mesh", made);
	}
	if (log_failure)
		app_log("city: tile %u/%u failed after %.1f s: %s", x, y, answer.seconds, answered ? why : answer.error);
	if (made) {
		if (answer.size_bytes > 0)
			keep_file(key, path, answer.bytes, answer.size_bytes, folder_of);
		else
			keep_file(key, path, NOTHING, sizeof NOTHING, folder_of);
		*network_bytes = answer.packed_bytes > 0 ? answer.packed_bytes : answer.size_bytes;
	}
	free(answer.bytes);
	return made ? FROM_NETWORK : FAILED;
}

bool city_loader_tile(void **curl, uint32_t key, bool fetch, uint32_t *folder_of, uint8_t **bytes,
	size_t *size_bytes)
{
	const unsigned x = (unsigned)city_key_x(key);
	const unsigned y = (unsigned)city_key_y(key);
	char path[FILES_PATH_MAX];
	(void)snprintf(path, sizeof path, "%s/%u_%u/%u_%u.pbf", CACHE_FOLDER, x / FOLDER_SIDE, y / FOLDER_SIDE, x, y);
	*size_bytes = 0;
	*bytes = files_read(path, FILE_MAX_BYTES, size_bytes);
	if (*bytes) {
		// The one byte kept for a tile with nothing in it is no tile's.
		if (*size_bytes == sizeof NOTHING && (*bytes)[0] == NOTHING[0])
			*size_bytes = 0;
		return true;
	}
	if (!fetch || !http_online())
		return false;
	if (!*curl)
		*curl = http_open();
	char under[CITY_BASE_MAX];
	if (!*curl || !find_base(*curl, under))
		return false;
	char url[URL_MAX];
	(void)snprintf(url, sizeof url, "%s/%u/%u/%u.pbf", under, (unsigned)CITY_ZOOM, x, y);
	HttpAnswer answer;
	if (!http_fetch_packed(*curl, url, FETCH_TIMEOUT_S, &answer)) {
		free(answer.bytes);
		return false;
	}
	if (answer.size_bytes > 0)
		keep_file(key, path, answer.bytes, answer.size_bytes, folder_of);
	else
		keep_file(key, path, NOTHING, sizeof NOTHING, folder_of);
	*bytes = answer.bytes;
	*size_bytes = answer.size_bytes;
	return true;
}

static void *work(void *context)
{
	const uint32_t worker = (uint32_t)(uintptr_t)context;
	threads_move(FIRST_THREAD + 2 * worker, "a buildings thread");
	CURL *curl = NULL;
	uint32_t folder_of = CITY_NONE;
	while (!http_stopping()) {
		pthread_mutex_lock(&lock);
		const uint32_t key = next_wanted(worker);
		pthread_mutex_unlock(&lock);
		if (key == CITY_NONE) {
			nanosleep(&(struct timespec){ .tv_nsec = IDLE_MS * 1000 * 1000 }, NULL);
			continue;
		}
		CityLoaded loaded = { .key = key };
		size_t network_bytes = 0;
		const Outcome outcome = load(&curl, key, &folder_of, &loaded, &network_bytes);

		pthread_mutex_lock(&lock);
		fetching[worker] = CITY_NONE;
		if (outcome == FROM_CACHE || outcome == FROM_NETWORK) {
			// next_wanted left room for it.
			done[done_count++] = loaded;
			counts.from_cache += outcome == FROM_CACHE;
			counts.from_network += outcome == FROM_NETWORK;
			counts.empty += loaded.mesh.vertex_count == 0;
			counts.left_out += loaded.mesh.left_out;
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

void city_loader_start(void)
{
	pthread_mutex_lock(&lock);
	for (uint32_t i = 0; i < WORKERS; i++)
		fetching[i] = CITY_NONE;
	for (uint32_t i = 0; i < FAILED_MAX; i++)
		failed[i].key = CITY_NONE;
	pthread_mutex_unlock(&lock);
	for (uint32_t i = 0; i < WORKERS; i++) {
		if (pthread_create(&threads[threads_started], NULL, work, (void *)(uintptr_t)i) != 0) {
			app_log("city: pthread_create failed for thread %u", (unsigned)i);
			continue;
		}
		threads_started++;
	}
}

bool city_loader_stop(void)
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
		app_log("city: a buildings thread was still busy after %d ms, and is left to the exit", STOP_WAIT_MS);
		return false;
	}
	for (uint32_t i = 0; i < threads_started; i++)
		pthread_join(threads[i], NULL);
	threads_started = 0;
	for (uint32_t i = 0; i < done_count; i++)
		city_mesh_free(&done[i].mesh);
	done_count = 0;
	return true;
}

void city_loader_want(const uint32_t *keys, uint32_t count)
{
	pthread_mutex_lock(&lock);
	wanted_count = count < CITY_NEAR_MAX ? count : CITY_NEAR_MAX;
	memcpy(wanted, keys, wanted_count * sizeof wanted[0]);
	pthread_mutex_unlock(&lock);
}

bool city_loader_take(CityLoaded *loaded)
{
	pthread_mutex_lock(&lock);
	const bool any = done_count > 0;
	if (any) {
		// The first to arrive is the first taken.
		*loaded = done[0];
		done_count--;
		memmove(&done[0], &done[1], done_count * sizeof done[0]);
	}
	pthread_mutex_unlock(&lock);
	return any;
}

void city_loader_counts(CityLoaderCounts *out)
{
	pthread_mutex_lock(&lock);
	*out = counts;
	out->busy = 0;
	for (uint32_t i = 0; i < WORKERS; i++)
		out->busy += fetching[i] != CITY_NONE;
	pthread_mutex_unlock(&lock);
}
