#include "aircraft_loader.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "app_log.h"
#include "http.h"
#include "net.h"
#include "threads.h"

enum {
	AIRCRAFT_THREAD = 3,
	IDLE_MS = 100,
	STOP_WAIT_MS = 3000,
	// OpenSky gives anybody 400 credits a day, and the whole world costs 4: every three minutes is five hours of
	// the app a day. After a failure it is asked again in a minute, and after three in a row in ten.
	WORLD_EVERY_S = 180,
	WORLD_RETRY_S = 60,
	WORLD_RETRY_LONG_S = 600,
	WORLD_TIMEOUT_S = 60,
	// The place looked at: every eight seconds, 250 nautical miles about it, which is the most the servers give.
	NEAR_EVERY_S = 8,
	NEAR_RETRY_S = 20,
	NEAR_TIMEOUT_S = 20,
	NEAR_MILES = 250,
	// After this many failures in a row the other server is asked.
	NEAR_SWITCH_AFTER = 2,
	NEAR_SERVERS = 2,
	FAILURES_LOGGED = 8,
	URL_MAX = 160,
};

// The camera is near enough to ask about the place it looks at from under this height, in Earth radii: 2,500 km.
static const float NEAR_UNDER = 0.39f;
// The place asked about is rounded to this, degrees, a kilometre or so: no more of where is looked at goes to
// the server than it needs.
static const double NEAR_ROUND = 0.01;

static const char WORLD_URL[] = "https://opensky-network.org/api/states/all";

// Everything below is under the lock, which is never destroyed (xsdk:docs/PITFALLS.md, "A mutex locked after it's
// freed").
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static bool wanted;
static double wanted_lat;
static double wanted_lon;
static float wanted_height = 10.0f;
static bool wanted_squashed;
static AircraftShown shared;
static uint32_t shared_number;
static AircraftLoaderCounts counts;
static bool ended;

static pthread_t thread;
static bool started;

// The thread's own.
static AircraftTable table;
static Aircraft fresh[AIRCRAFT_MAX];
static Aircraft scratch[AIRCRAFT_MAX];
static AircraftShown made;
static uint32_t failures_logged;

double aircraft_loader_now(void)
{
	return (double)time(NULL) + net_clock_correction();
}

static double run_seconds(void)
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (double)now.tv_sec + (double)now.tv_nsec * 1e-9;
}

static void publish(bool squashed, double base)
{
	aircraft_show(&table, squashed, base, &made);
	pthread_mutex_lock(&lock);
	memcpy(shared.list, made.list, (size_t)made.count * sizeof made.list[0]);
	memcpy(shared.fix, made.fix, (size_t)made.count * sizeof made.fix[0]);
	shared.count = made.count;
	shared.base = made.base;
	shared.squashed = made.squashed;
	shared_number++;
	counts.held = table.count;
	counts.flying = made.count;
	pthread_mutex_unlock(&lock);
}

// Asks for the whole world's. True if an answer was read into the list.
static bool fetch_world(CURL *curl)
{
	HttpAnswer answer = { 0 };
	const bool fetched = http_fetch_packed(curl, WORLD_URL, WORLD_TIMEOUT_S, &answer);
	uint32_t count = 0;
	double read_seconds = 0.0;
	if (fetched) {
		const double before = run_seconds();
		count = aircraft_read_world((const char *)answer.bytes, answer.size_bytes, fresh, AIRCRAFT_MAX);
		if (count > 0)
			aircraft_merge(&table, fresh, count, aircraft_loader_now(), scratch);
		read_seconds = run_seconds() - before;
	}
	if (count == 0 && failures_logged++ < FAILURES_LOGGED)
		app_log("aircraft: the world's weren't had from OpenSky: status %ld, %u bytes, %s", answer.http_status,
			(unsigned)answer.size_bytes, fetched ? "an answer with no aircraft in it" : answer.error);
	pthread_mutex_lock(&lock);
	if (count > 0) {
		counts.world++;
		counts.world_last = count;
		counts.world_bytes = (uint32_t)answer.size_bytes;
		counts.world_seconds = (float)answer.seconds;
		counts.world_read_seconds = (float)read_seconds;
		counts.world_at = aircraft_loader_now();
	} else {
		counts.world_failed++;
	}
	const uint32_t answers = counts.world;
	pthread_mutex_unlock(&lock);
	if (count > 0 && answers == 1)
		app_log("aircraft: the world's first answer from OpenSky: %u aircraft, %u KB in %.1f s, read in %.2f s",
			(unsigned)count, (unsigned)(answer.size_bytes / 1024), answer.seconds, read_seconds);
	free(answer.bytes);
	return count > 0;
}

// Asks one of the two servers for those about a place. True if an answer was read, with aircraft or none.
static bool fetch_near(CURL *curl, uint32_t server, double lat, double lon)
{
	const double lat_degrees = floor(lat * 180.0 / 3.14159265358979323846 / NEAR_ROUND + 0.5) * NEAR_ROUND;
	const double lon_degrees = floor(lon * 180.0 / 3.14159265358979323846 / NEAR_ROUND + 0.5) * NEAR_ROUND;
	char url[URL_MAX];
	(void)snprintf(url, sizeof url, server == 0 ? "https://api.adsb.lol/v2/point/%.2f/%.2f/%d" :
		"https://opendata.adsb.fi/api/v2/lat/%.2f/lon/%.2f/dist/%d", lat_degrees, lon_degrees, NEAR_MILES);
	HttpAnswer answer = { 0 };
	const bool fetched = http_fetch_quick_packed(curl, url, NEAR_TIMEOUT_S, &answer);
	// An answer of a place with nothing in the air has the list, empty: it is an answer all the same.
	const bool read = fetched && aircraft_near_answer((const char *)answer.bytes, answer.size_bytes);
	uint32_t count = 0;
	if (read) {
		count = aircraft_read_near((const char *)answer.bytes, answer.size_bytes, fresh, AIRCRAFT_MAX);
		aircraft_merge(&table, fresh, count, aircraft_loader_now(), scratch);
	} else if (failures_logged++ < FAILURES_LOGGED) {
		// The address has the place looked at in it, so only the server is named.
		app_log("aircraft: those about the place looked at weren't had from %s: status %ld, %u bytes, %s",
			server == 0 ? "adsb.lol" : "adsb.fi", answer.http_status, (unsigned)answer.size_bytes,
			fetched ? "an answer that isn't a list of aircraft" : answer.error);
	}
	pthread_mutex_lock(&lock);
	if (read) {
		counts.near++;
		counts.near_last = count;
	} else {
		counts.near_failed++;
	}
	const uint32_t answers = counts.near;
	pthread_mutex_unlock(&lock);
	if (read && answers == 1)
		app_log("aircraft: the first answer for the place looked at, from %s: %u aircraft, %u KB in %.1f s",
			server == 0 ? "adsb.lol" : "adsb.fi", (unsigned)count, (unsigned)(answer.size_bytes / 1024),
			answer.seconds);
	free(answer.bytes);
	return read;
}

static void *work(void *context)
{
	(void)context;
	threads_move(AIRCRAFT_THREAD, "the aircraft's thread");
	CURL *curl = NULL;
	// Every fix counts its seconds from the moment the thread first had the true time.
	double base = 0.0;
	double world_next = 0.0;
	double near_next = 0.0;
	uint32_t world_failures = 0;
	uint32_t near_failures = 0;
	uint32_t server = 0;
	bool shown_squashed = false;
	while (!http_stopping()) {
		pthread_mutex_lock(&lock);
		const bool on = wanted;
		const double lat = wanted_lat;
		const double lon = wanted_lon;
		const float height = wanted_height;
		const bool squashed = wanted_squashed;
		pthread_mutex_unlock(&lock);
		if (!on || !http_online() || !net_clock_settled()) {
			nanosleep(&(struct timespec){ .tv_nsec = IDLE_MS * 1000 * 1000 }, NULL);
			continue;
		}
		if (!curl && !(curl = http_open())) {
			(void)http_sleep(WORLD_RETRY_S);
			continue;
		}
		const double now = run_seconds();
		if (base == 0.0)
			base = aircraft_loader_now();
		if (now >= world_next) {
			const bool had = fetch_world(curl);
			world_failures = had ? 0 : world_failures + 1;
			const uint32_t wait_s = had ? WORLD_EVERY_S : world_failures < 3 ? WORLD_RETRY_S : WORLD_RETRY_LONG_S;
			world_next = run_seconds() + (double)wait_s;
			if (had)
				publish(shown_squashed = squashed, base);
		} else if (height < NEAR_UNDER && now >= near_next) {
			const bool had = fetch_near(curl, server, lat, lon);
			near_failures = had ? 0 : near_failures + 1;
			if (near_failures >= NEAR_SWITCH_AFTER) {
				server = (server + 1) % NEAR_SERVERS;
				near_failures = 0;
			}
			near_next = run_seconds() + (had ? NEAR_EVERY_S : NEAR_RETRY_S);
			if (had)
				publish(shown_squashed = squashed, base);
		} else if (squashed != shown_squashed) {
			publish(shown_squashed = squashed, base);
		} else {
			nanosleep(&(struct timespec){ .tv_nsec = IDLE_MS * 1000 * 1000 }, NULL);
		}
	}
	http_close(curl);
	pthread_mutex_lock(&lock);
	ended = true;
	pthread_mutex_unlock(&lock);
	return NULL;
}

void aircraft_loader_start(void)
{
	if (pthread_create(&thread, NULL, work, NULL) != 0) {
		app_log("aircraft: pthread_create failed for the aircraft's thread");
		return;
	}
	started = true;
}

bool aircraft_loader_stop(void)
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
		app_log("aircraft: the aircraft's thread was still busy after %d ms, and is left to the exit", STOP_WAIT_MS);
		return false;
	}
	pthread_join(thread, NULL);
	started = false;
	return true;
}

void aircraft_loader_look(bool want, double lat, double lon, float height, bool squashed)
{
	pthread_mutex_lock(&lock);
	wanted = want;
	wanted_lat = lat;
	wanted_lon = lon;
	wanted_height = height;
	wanted_squashed = squashed;
	pthread_mutex_unlock(&lock);
}

bool aircraft_loader_take(AircraftShown *shown, uint32_t *number)
{
	pthread_mutex_lock(&lock);
	const bool newer = shared_number != *number;
	if (newer) {
		memcpy(shown->list, shared.list, (size_t)shared.count * sizeof shared.list[0]);
		memcpy(shown->fix, shared.fix, (size_t)shared.count * sizeof shared.fix[0]);
		shown->count = shared.count;
		shown->base = shared.base;
		shown->squashed = shared.squashed;
		*number = shared_number;
	}
	pthread_mutex_unlock(&lock);
	return newer;
}

void aircraft_loader_counts(AircraftLoaderCounts *out)
{
	pthread_mutex_lock(&lock);
	*out = counts;
	pthread_mutex_unlock(&lock);
}
