#include "street_loader.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "app_log.h"
#include "earth.h"
#include "files.h"
#include "http.h"
#include "image.h"
#include "threads.h"

enum {
	// What has arrived and not yet been taken, 600 KB each.
	DONE_MAX = 3,
	FETCH_TIMEOUT_S = 20,
	IDLE_MS = 50,
	STOP_WAIT_MS = 3000,
	// A place's photographs that couldn't be asked for are asked for again after this long.
	RETRY_S = 8,
	FAILURES_LOGGED = 10,
	HEADER_MAX = STREET_TOKEN_MAX + 32,
	// The hardware thread it runs on (src/threads.h).
	THREAD = 3,
};

// A place's photographs are asked for within this of it, metres; again once the place wanted is this far from
// the one asked about.
static const double ASK_REACH_M = 40.0;
static const double ASK_AGAIN_M = 10.0;

static const char TOKEN_PATH[] = "game:/mapillary.token";

// Everything below is under the lock, which is never destroyed (xsdk:docs/PITFALLS.md, "A mutex locked after it's
// freed").
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static char token[STREET_TOKEN_MAX];
static struct {
	bool wanted;
	double lat;
	double lon;
	bool squashed;
	double radius_m;
	char held[STREET_SHOWN_MAX][STREET_ID_MAX];
	uint32_t held_count;
} want;
static StreetLoaded done[DONE_MAX];
static uint32_t done_count;
static StreetLoaderCounts totals;
static bool started;
static bool ended;
static pthread_t thread;

// The thread's own: the last answer's photographs, and which of them couldn't be made.
static StreetPhoto listed[STREET_ASKED_MAX];
static bool unmade[STREET_ASKED_MAX];
static uint32_t listed_count;
// The last answer's photographs again, under the lock, for the app, and how many answers there have been.
static StreetPhoto published[STREET_ASKED_MAX];
static uint32_t published_count;
static uint32_t published_number;

bool street_loader_token(char found[STREET_TOKEN_MAX])
{
	found[0] = 0;
	size_t size_bytes = 0;
	uint8_t *const bytes = files_read(TOKEN_PATH, STREET_TOKEN_MAX - 1, &size_bytes);
	if (!bytes)
		return false;
	// A token is letters, digits and the bars between its parts; the file may end with a line's end.
	size_t length = 0;
	bool sound = true;
	for (size_t i = 0; i < size_bytes; i++) {
		const char c = (char)bytes[i];
		const bool of_token = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '|' ||
			c == '.' || c == '-' || c == '_';
		if (of_token)
			found[length++] = c;
		else if (c != '\n' && c != '\r' && c != ' ')
			sound = false;
	}
	free(bytes);
	found[length] = 0;
	if (!sound || length < 16) {
		app_log("street: %s is no access token: %u characters, %s", TOKEN_PATH, (unsigned)length,
			sound ? "too few" : "some of them not a token's");
		found[0] = 0;
		return false;
	}
	return true;
}

static void trouble(const char *what, const HttpAnswer *answer)
{
	pthread_mutex_lock(&lock);
	totals.failed++;
	(void)snprintf(totals.trouble, sizeof totals.trouble, "%s: %.60s", what,
		answer && answer->error[0] ? answer->error : answer && answer->http_status ? "the server refused" : "no memory");
	const uint32_t failed = totals.failed;
	pthread_mutex_unlock(&lock);
	if (failed <= FAILURES_LOGGED)
		app_log("street: %s: HTTP %ld, %.80s%s", what, answer ? answer->http_status : 0L,
			answer && answer->error[0] ? answer->error : "-", failed == FAILURES_LOGGED ? " (no more of these are logged)" : "");
}

// Asks which photographs a place has. The answer's latitudes become the app's sphere's.
static bool ask(CURL *curl, double lat, double lon, bool squashed)
{
	char query[STREET_QUERY_MAX];
	street_query(query, lat, lon, ASK_REACH_M);
	char header[HEADER_MAX];
	pthread_mutex_lock(&lock);
	(void)snprintf(header, sizeof header, "Authorization: OAuth %s", token);
	totals.asked++;
	pthread_mutex_unlock(&lock);
	HttpAnswer answer;
	const bool fetched = http_fetch_as(curl, query, header, FETCH_TIMEOUT_S, &answer);
	memset(header, 0, sizeof header);
	if (!fetched) {
		trouble("a place's photographs couldn't be asked for", &answer);
		free(answer.bytes);
		return false;
	}
	listed_count = street_read((const char *)answer.bytes, answer.size_bytes, listed, STREET_ASKED_MAX);
	free(answer.bytes);
	memset(unmade, 0, sizeof unmade);
	for (uint32_t i = 0; squashed && i < listed_count; i++)
		listed[i].lat = earth_sphere_latitude(listed[i].lat);
	pthread_mutex_lock(&lock);
	memcpy(published, listed, listed_count * sizeof listed[0]);
	published_count = listed_count;
	published_number++;
	pthread_mutex_unlock(&lock);
	pthread_mutex_lock(&lock);
	totals.answered++;
	totals.listed = listed_count;
	const uint32_t answered = totals.answered;
	pthread_mutex_unlock(&lock);
	if (answered <= 5)
		app_log("street: a place has %u photographs that can be shown, answered in %.1f s", (unsigned)listed_count,
			answer.seconds);
	return true;
}

// Fetches a photograph's mesh and picture and makes them ready. False, with nothing kept, if either fails.
static bool make(CURL *curl, const StreetPhoto *photo, bool squashed, double radius_m, StreetLoaded *loaded)
{
	memset(loaded, 0, sizeof *loaded);
	loaded->photo = *photo;
	loaded->squashed = squashed;
	HttpAnswer answer;
	if (!http_fetch_quick(curl, photo->mesh_url, FETCH_TIMEOUT_S, &answer)) {
		trouble("a photograph's mesh couldn't be fetched", &answer);
		free(answer.bytes);
		return false;
	}
	const bool meshed = street_mesh_make(&loaded->mesh, photo, answer.bytes, answer.size_bytes, 0.0f, radius_m);
	free(answer.bytes);
	if (!meshed) {
		trouble("a photograph's mesh was no mesh", NULL);
		return false;
	}
	if (!http_fetch_quick(curl, photo->picture_url, FETCH_TIMEOUT_S, &answer)) {
		trouble("a photograph couldn't be fetched", &answer);
		free(answer.bytes);
		street_mesh_free(&loaded->mesh);
		return false;
	}
	Image picture = { 0 };
	const bool decoded = image_decode(&picture, answer.bytes, answer.size_bytes, "a street photograph");
	free(answer.bytes);
	const bool fits = decoded && image_fit_blocks(&picture, STREET_PICTURE_SIDE);
	uint16_t *const own = fits ? malloc((size_t)picture.width * picture.height / 4 * sizeof *own) : NULL;
	// The whole texture's blocks, the picture's in their top left.
	enum { ACROSS = STREET_PICTURE_SIDE / 4 };
	loaded->blocks = own ? calloc((size_t)ACROSS * ACROSS * 4, sizeof *loaded->blocks) : NULL;
	if (loaded->blocks) {
		image_to_dxt1(&picture, own);
		const uint32_t across = picture.width / 4;
		for (uint32_t row = 0; row < picture.height / 4; row++)
			memcpy(loaded->blocks + (size_t)row * ACROSS * 4, own + (size_t)row * across * 4,
				(size_t)across * 4 * sizeof *own);
		loaded->width = picture.width;
		loaded->height = picture.height;
	}
	free(own);
	if (decoded)
		image_free(&picture);
	if (!loaded->blocks) {
		trouble("a photograph was no picture", NULL);
		street_mesh_free(&loaded->mesh);
		return false;
	}
	return true;
}

static void idle(void)
{
	nanosleep(&(struct timespec){ .tv_nsec = IDLE_MS * 1000 * 1000 }, NULL);
}

static void *work(void *context)
{
	(void)context;
	threads_move(THREAD, "the street's thread");
	CURL *curl = NULL;
	StreetLoaded *const loaded = malloc(sizeof *loaded);
	bool asked = false;
	double asked_at[3] = { 0.0, 0.0, 0.0 };
	bool asked_squashed = false;
	time_t retry_at = 0;
	while (loaded && !http_stopping()) {
		pthread_mutex_lock(&lock);
		const bool wanted = want.wanted && done_count < DONE_MAX;
		const double lat = want.lat;
		const double lon = want.lon;
		const bool squashed = want.squashed;
		const double radius_m = want.radius_m;
		pthread_mutex_unlock(&lock);
		if (!wanted || !http_online()) {
			idle();
			continue;
		}
		if (!curl)
			curl = http_open();
		if (!curl) {
			(void)http_sleep(1);
			continue;
		}
		const double sphere_lat = squashed ? earth_sphere_latitude(lat) : lat;
		const double towards[3] = { cos(sphere_lat) * sin(lon), sin(sphere_lat), cos(sphere_lat) * cos(lon) };
		const double moved[3] = { towards[0] - asked_at[0], towards[1] - asked_at[1], towards[2] - asked_at[2] };
		const double moved_m = sqrt(moved[0] * moved[0] + moved[1] * moved[1] + moved[2] * moved[2]) * radius_m;
		if (!asked || squashed != asked_squashed || moved_m > ASK_AGAIN_M) {
			if (time(NULL) < retry_at) {
				idle();
				continue;
			}
			if (!ask(curl, lat, lon, squashed)) {
				retry_at = time(NULL) + RETRY_S;
				continue;
			}
			asked = true;
			asked_squashed = squashed;
			memcpy(asked_at, towards, sizeof asked_at);
		}
		// The first photograph asked for that the last answer lists and that isn't on its way to the app or
		// beyond making.
		uint32_t next = listed_count;
		pthread_mutex_lock(&lock);
		for (uint32_t i = 0; i < want.held_count && next == listed_count; i++) {
			const char *const id = want.held[i];
			bool have = false;
			for (uint32_t k = 0; k < done_count && !have; k++)
				have = strcmp(done[k].photo.id, id) == 0;
			for (uint32_t k = 0; k < listed_count && !have; k++) {
				if (strcmp(listed[k].id, id) != 0)
					continue;
				have = true;
				if (!unmade[k])
					next = k;
			}
		}
		pthread_mutex_unlock(&lock);
		if (next == listed_count) {
			idle();
			continue;
		}
		if (!make(curl, &listed[next], asked_squashed, radius_m, loaded)) {
			unmade[next] = true;
			continue;
		}
		pthread_mutex_lock(&lock);
		done[done_count++] = *loaded;
		totals.made++;
		pthread_mutex_unlock(&lock);
	}
	free(loaded);
	if (curl)
		http_close(curl);
	pthread_mutex_lock(&lock);
	ended = true;
	pthread_mutex_unlock(&lock);
	return NULL;
}

void street_loader_start(const char *with_token)
{
	pthread_mutex_lock(&lock);
	(void)snprintf(token, sizeof token, "%s", with_token);
	pthread_mutex_unlock(&lock);
	if (pthread_create(&thread, NULL, work, NULL) != 0) {
		app_log("street: pthread_create failed for the street's thread");
		return;
	}
	started = true;
}

void street_loader_want(bool wanted, double lat, double lon, bool squashed, double radius_m,
	const char held[][STREET_ID_MAX], uint32_t held_count)
{
	pthread_mutex_lock(&lock);
	want.wanted = wanted;
	want.lat = lat;
	want.lon = lon;
	want.squashed = squashed;
	want.radius_m = radius_m;
	want.held_count = held_count < STREET_SHOWN_MAX ? held_count : STREET_SHOWN_MAX;
	for (uint32_t i = 0; i < want.held_count; i++)
		memcpy(want.held[i], held[i], STREET_ID_MAX);
	pthread_mutex_unlock(&lock);
}

bool street_loader_take(StreetLoaded *loaded)
{
	pthread_mutex_lock(&lock);
	const bool any = done_count > 0;
	if (any) {
		*loaded = done[0];
		done_count--;
		memmove(&done[0], &done[1], done_count * sizeof done[0]);
	}
	pthread_mutex_unlock(&lock);
	return any;
}

uint32_t street_loader_list(StreetPhoto *photos, uint32_t *number)
{
	pthread_mutex_lock(&lock);
	const uint32_t count = published_count;
	if (*number != published_number)
		memcpy(photos, published, count * sizeof published[0]);
	*number = published_number;
	pthread_mutex_unlock(&lock);
	return count;
}

void street_loaded_free(StreetLoaded *loaded)
{
	street_mesh_free(&loaded->mesh);
	free(loaded->blocks);
	loaded->blocks = NULL;
}

void street_loader_counts(StreetLoaderCounts *counts)
{
	pthread_mutex_lock(&lock);
	*counts = totals;
	pthread_mutex_unlock(&lock);
}

bool street_loader_stop(void)
{
	if (!started)
		return true;
	bool over = false;
	for (uint32_t ms = 0; ms <= STOP_WAIT_MS && !over; ms += 10) {
		pthread_mutex_lock(&lock);
		over = ended;
		pthread_mutex_unlock(&lock);
		if (!over)
			nanosleep(&(struct timespec){ .tv_nsec = 10 * 1000 * 1000 }, NULL);
	}
	if (!over) {
		app_log("street: the street's thread was still busy after %d ms, and is left to the exit", STOP_WAIT_MS);
		return false;
	}
	pthread_join(thread, NULL);
	started = false;
	for (uint32_t i = 0; i < done_count; i++)
		street_loaded_free(&done[i]);
	done_count = 0;
	// The token is not left in memory past its use.
	memset(token, 0, sizeof token);
	return true;
}
