#include "tile_loader.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>

#include "app_log.h"
#include "http.h"
#include "threads.h"

enum {
	// Four requests at once is as many as is fair to ask of a free service, and as many hardware threads as the
	// drawing thread leaves (threads.h).
	WORKERS = THREADS_OTHER,
	// Tiles arrived and not yet taken, each a third of a megabyte.
	DONE_MAX = 12,
	FAILED_MAX = 64,
	// A tile that failed isn't asked for again for this long; one the server doesn't have, for far longer.
	RETRY_S = 20,
	MISSING_RETRY_S = 15 * 60,
	OFFLINE_RETRY_S = 2,
	FETCH_TIMEOUT_S = 30,
	IDLE_MS = 15,
	STOP_WAIT_MS = 3000,
	FILE_MAX_BYTES = 4 * 1024 * 1024,
	// The cache stops growing when the drive has less than this free, checked every so many tiles written.
	FREE_LEAST_MB = 1024,
	FREE_CHECK_EVERY = 128,
	FAILURES_LOGGED = 12,
	PATH_MAX_BYTES = TILE_NAME_MAX + 8,
};

typedef enum {
	FROM_CACHE,
	FROM_NETWORK,
	FAILED,
	MISSING,
	OFFLINE,
} Outcome;

// Everything below is under the lock, which is never destroyed (xsdk:docs/PITFALLS.md, "A mutex locked after it's
// freed").
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static TileKey wanted[TILE_WANTED_MAX];
static uint32_t wanted_count;
static TileKey fetching[WORKERS];
static TileLoaded done[DONE_MAX];
static uint32_t done_count;
static struct {
	TileKey key;
	time_t retry_at;
} failed[FAILED_MAX];
static uint32_t failed_next;
static TileLoaderCounts counts;
static uint32_t failures_logged;
static bool network_checked;
static bool cache_full;
static uint32_t cache_written;
static uint32_t workers_ended;

static pthread_t threads[WORKERS];
static uint32_t threads_started;

// The most wanted tile that no thread is fetching, that hasn't arrived, and that didn't just fail; TILE_NONE if there
// is none, or no room for another to arrive. Under the lock.
static TileKey next_wanted(uint32_t worker)
{
	uint32_t busy = 0;
	for (uint32_t i = 0; i < WORKERS; i++)
		busy += fetching[i] != TILE_NONE;
	if (done_count + busy >= DONE_MAX)
		return TILE_NONE;
	const time_t now = time(NULL);
	for (uint32_t i = 0; i < wanted_count; i++) {
		const TileKey key = wanted[i];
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
	return TILE_NONE;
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

// Whether the drive still has room for the cache to grow.
static bool drive_has_room(void)
{
	struct statvfs drive;
	if (statvfs("game:/", &drive) != 0) {
		app_log("tiles: statvfs failed on game:/, so the cache's drive isn't watched");
		return true;
	}
	const uint64_t free_mb = (uint64_t)drive.f_bavail * drive.f_frsize / (1024 * 1024);
	if (free_mb < FREE_LEAST_MB)
		app_log("tiles: the drive has %u MB free, so the cache grows no further", (unsigned)free_mb);
	return free_mb >= FREE_LEAST_MB;
}

// Keeps a tile's file in the cache: written under another name, then renamed, so a file cut short is never read as a
// tile. `folder_of` names the folder this thread last made.
static void keep_file(TileKey key, const char *path, const uint8_t *bytes, size_t size_bytes, TileKey *folder_of)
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
	const TileKey folder_key =
		tile_key(tile_z(key), tile_row(key) / TILE_FOLDER_SIDE, tile_col(key) / TILE_FOLDER_SIDE);
	if (*folder_of != folder_key) {
		// Each folder of the path below the drive, from the top: one already there fails, which is as good.
		char folder[TILE_NAME_MAX];
		tile_cache_folder(key, folder);
		char *at = strchr(folder, '/');
		for (at = at ? strchr(at + 1, '/') : NULL; at; at = strchr(at + 1, '/')) {
			*at = 0;
			(void)mkdir(folder, 0777);
			*at = '/';
		}
		(void)mkdir(folder, 0777);
		*folder_of = folder_key;
	}
	char part[PATH_MAX_BYTES];
	(void)snprintf(part, sizeof part, "%s.part", path);
	FILE *const file = fopen(part, "wb");
	if (!file)
		return;
	const bool written = fwrite(bytes, 1, size_bytes, file) == size_bytes;
	if (fclose(file) != 0 || !written || rename(part, path) != 0)
		(void)remove(part);
}

// A tile's picture from its file's bytes, with its smaller copies; false if they aren't a tile's.
static bool decode(const uint8_t *bytes, size_t size_bytes, const char *name, TileLoaded *loaded)
{
	if (!image_decode(&loaded->levels[0], bytes, size_bytes, name))
		return false;
	bool ok = loaded->levels[0].width == TILE_PIXELS && loaded->levels[0].height == TILE_PIXELS;
	uint32_t made = 1;
	for (; made < TILE_LEVELS && ok; made++)
		ok = image_halve(&loaded->levels[made], &loaded->levels[made - 1]);
	if (!ok) {
		for (uint32_t i = 0; i < made; i++)
			image_free(&loaded->levels[i]);
	}
	return ok;
}

static Outcome load(CURL **curl, TileKey key, TileKey *folder_of, TileLoaded *loaded, size_t *network_bytes)
{
	char name[48];
	(void)snprintf(name, sizeof name, "tile %u/%u/%u", (unsigned)tile_z(key), (unsigned)tile_row(key),
		(unsigned)tile_col(key));
	char path[TILE_NAME_MAX];
	tile_cache_path(key, path);
	size_t size_bytes = 0;
	uint8_t *bytes = read_file(path, &size_bytes);
	if (bytes) {
		const bool decoded = decode(bytes, size_bytes, name, loaded);
		free(bytes);
		if (decoded)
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
	char url[TILE_NAME_MAX];
	tile_url(key, url);
	HttpAnswer answer;
	const bool answered = http_fetch(*curl, url, FETCH_TIMEOUT_S, &answer);
	const bool decoded = answered && decode(answer.bytes, answer.size_bytes, name, loaded);

	pthread_mutex_lock(&lock);
	const bool first = !network_checked;
	network_checked = true;
	const bool log_failure = !decoded && failures_logged < FAILURES_LOGGED;
	failures_logged += log_failure;
	pthread_mutex_unlock(&lock);
	if (first) {
		app_log("tiles: the first request, for %s, took %.2f s and brought %u bytes", name, answer.seconds,
			(unsigned)answer.size_bytes);
		app_check("tiles: a tile from EOX arrives over HTTPS and decodes to 256 pixels square", decoded);
	}
	if (log_failure)
		app_log("tiles: %s failed after %.1f s: %s", name, answer.seconds,
			answered ? "it isn't a picture 256 pixels square" : answer.error);
	if (decoded) {
		keep_file(key, path, answer.bytes, answer.size_bytes, folder_of);
		*network_bytes = answer.size_bytes;
	}
	const long status = answer.http_status;
	free(answer.bytes);
	return decoded ? FROM_NETWORK : (!answered && status == 404) ? MISSING : FAILED;
}

static void *work(void *context)
{
	const uint32_t worker = (uint32_t)(uintptr_t)context;
	threads_move(worker, "a tile thread");
	CURL *curl = NULL;
	TileKey folder_of = TILE_NONE;
	while (!http_stopping()) {
		pthread_mutex_lock(&lock);
		const TileKey key = next_wanted(worker);
		pthread_mutex_unlock(&lock);
		if (key == TILE_NONE) {
			nanosleep(&(struct timespec){ .tv_nsec = IDLE_MS * 1000 * 1000 }, NULL);
			continue;
		}
		TileLoaded loaded = { .key = key };
		size_t network_bytes = 0;
		const Outcome outcome = load(&curl, key, &folder_of, &loaded, &network_bytes);

		pthread_mutex_lock(&lock);
		fetching[worker] = TILE_NONE;
		if (outcome == FROM_CACHE || outcome == FROM_NETWORK) {
			// next_wanted left room for it.
			done[done_count++] = loaded;
			counts.from_cache += outcome == FROM_CACHE;
			counts.from_network += outcome == FROM_NETWORK;
			counts.network_bytes += network_bytes;
		} else {
			const time_t retry_in =
				outcome == MISSING ? MISSING_RETRY_S : outcome == OFFLINE ? OFFLINE_RETRY_S : RETRY_S;
			failed[failed_next].key = key;
			failed[failed_next].retry_at = time(NULL) + retry_in;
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

void tile_loader_start(void)
{
	pthread_mutex_lock(&lock);
	for (uint32_t i = 0; i < WORKERS; i++)
		fetching[i] = TILE_NONE;
	for (uint32_t i = 0; i < FAILED_MAX; i++)
		failed[i].key = TILE_NONE;
	pthread_mutex_unlock(&lock);
	for (uint32_t i = 0; i < WORKERS; i++) {
		if (pthread_create(&threads[threads_started], NULL, work, (void *)(uintptr_t)i) != 0) {
			app_log("tiles: pthread_create failed for thread %u", (unsigned)i);
			continue;
		}
		threads_started++;
	}
}

bool tile_loader_stop(void)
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
		app_log("tiles: a tile thread was still busy after %d ms, and is left to the exit", STOP_WAIT_MS);
		return false;
	}
	for (uint32_t i = 0; i < threads_started; i++)
		pthread_join(threads[i], NULL);
	threads_started = 0;
	for (uint32_t i = 0; i < done_count; i++)
		tile_loader_free(&done[i]);
	done_count = 0;
	return true;
}

void tile_loader_want(const TileKey *keys, uint32_t count)
{
	pthread_mutex_lock(&lock);
	wanted_count = count < TILE_WANTED_MAX ? count : TILE_WANTED_MAX;
	memcpy(wanted, keys, wanted_count * sizeof wanted[0]);
	pthread_mutex_unlock(&lock);
}

bool tile_loader_take(TileLoaded *loaded)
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

void tile_loader_free(TileLoaded *loaded)
{
	for (uint32_t i = 0; i < TILE_LEVELS; i++)
		image_free(&loaded->levels[i]);
}

void tile_loader_counts(TileLoaderCounts *out)
{
	pthread_mutex_lock(&lock);
	*out = counts;
	out->busy = 0;
	for (uint32_t i = 0; i < WORKERS; i++)
		out->busy += fetching[i] != TILE_NONE;
	pthread_mutex_unlock(&lock);
}
