#include "cams_loader.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "app_log.h"
#include "http.h"
#include "image.h"
#include "threads.h"

enum {
	LISTS_THREAD = 2,
	FEED_THREAD = 1,
	IDLE_MS = 50,
	STOP_WAIT_MS = 3000,
	LIST_TIMEOUT_S = 90,
	// A list that failed is asked for again after this long, three times at the most.
	LIST_RETRY_S = 240,
	LIST_TRIES = 3,
	PICTURE_TIMEOUT_S = 25,
	// A picture that wasn't had is asked for again after this long; after two in a row the camera has none now.
	PICTURE_RETRY_S = 8,
	PICTURE_FAILED_RETRY_S = 45,
	FAILURES_LOGGED = 12,
	LISTS_ALL = CAMS_SOURCES - 1 + 12,
};

// Everything below is under the lock, which is never destroyed (xsdk:docs/PITFALLS.md, "A mutex locked after it's
// freed"), but for the table's cameras under `published`, which never change again.
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static Cams table;
static bool table_made;
static uint32_t published;
static int32_t wanted = -1;
static CamsFeed feed = { .index = -1 };
static double feed_at;
// CAMS_PICTURE_WIDTH words a row.
static uint32_t *picture;
static CamsLoaderCounts counts = { .lists_all = LISTS_ALL };
static bool lists_ended;
static bool feed_ended;

static pthread_t lists_thread;
static pthread_t feed_thread;
static bool lists_started;
static bool feed_started;
static uint32_t failures_logged;

static double run_seconds(void)
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (double)now.tv_sec + (double)now.tv_nsec * 1e-9;
}

static void idle(void)
{
	nanosleep(&(struct timespec){ .tv_nsec = IDLE_MS * 1000 * 1000 }, NULL);
}

// Fetches and reads one list. True if it gave any cameras.
static bool fetch_list(CURL *curl, CamsSource source, uint32_t list, bool last_try)
{
	char address[CAMS_URL_MAX];
	if (!cams_list_address(source, list, address, sizeof address))
		return false;
	HttpAnswer answer = { 0 };
	const bool fetched = http_fetch_packed(curl, address, LIST_TIMEOUT_S, &answer);
	const double before = run_seconds();
	const uint32_t first = table.count;
	// Past `published` the table is this thread's alone.
	const uint32_t added = fetched ? cams_read(&table, source, (const char *)answer.bytes, answer.size_bytes) : 0;
	const double read_seconds = run_seconds() - before;
	uint32_t with_video = 0;
	for (uint32_t i = first; i < table.count; i++)
		with_video += table.list[i].video != 0;
	pthread_mutex_lock(&lock);
	published = table.count;
	counts.cameras = table.count;
	counts.with_video += with_video;
	if (added > 0)
		counts.lists++;
	else if (last_try)
		counts.lists_failed++;
	pthread_mutex_unlock(&lock);
	const CamsSourceInfo *const info = cams_source(source);
	if (added > 0)
		app_log("cams: %s%s%.0u: %u cameras, %u with video, %u KB in %.1f s, read in %.2f s; %u held", info->name,
			info->lists > 1 ? ", list " : "", info->lists > 1 ? (unsigned)(list + 1) : 0u, (unsigned)added,
			(unsigned)with_video, (unsigned)(answer.size_bytes / 1024), answer.seconds, read_seconds,
			(unsigned)table.count);
	else
		app_log("cams: %s%s%.0u wasn't had: status %ld, %u bytes, %s", info->name, info->lists > 1 ? ", list " : "",
			info->lists > 1 ? (unsigned)(list + 1) : 0u, answer.http_status, (unsigned)answer.size_bytes,
			fetched ? "an answer with no cameras in it" : answer.error);
	free(answer.bytes);
	return added > 0;
}

static void *lists_work(void *context)
{
	(void)context;
	threads_move(LISTS_THREAD, "the cameras' lists' thread");
	// Which lists are still to be had, and how often each was tried.
	static uint8_t tries[CAMS_SOURCES][12];
	static bool had[CAMS_SOURCES][12];
	CURL *curl = NULL;
	bool more = true;
	while (more && !http_stopping()) {
		if (!http_online() || (!curl && !(curl = http_open()))) {
			(void)http_sleep(2);
			continue;
		}
		more = false;
		for (uint32_t source = 0; source < CAMS_SOURCES && !http_stopping(); source++) {
			for (uint32_t list = 0; list < cams_source((CamsSource)source)->lists && !http_stopping(); list++) {
				if (had[source][list] || tries[source][list] >= LIST_TRIES)
					continue;
				tries[source][list]++;
				had[source][list] =
					fetch_list(curl, (CamsSource)source, list, tries[source][list] >= LIST_TRIES);
				more = more || (!had[source][list] && tries[source][list] < LIST_TRIES);
			}
		}
		if (more)
			(void)http_sleep(LIST_RETRY_S);
	}
	if (!http_stopping())
		app_log("cams: the lists are read: %u cameras, %u with video, of %u lists %u weren't had",
			(unsigned)table.count, (unsigned)counts.with_video, (unsigned)LISTS_ALL,
			(unsigned)counts.lists_failed);
	http_close(curl);
	pthread_mutex_lock(&lock);
	lists_ended = true;
	pthread_mutex_unlock(&lock);
	return NULL;
}

// The camera watched has a new state: no picture of it yet, or none to be had.
static void feed_set(int32_t index, bool waiting, bool failed)
{
	pthread_mutex_lock(&lock);
	feed.index = index;
	feed.waiting = waiting;
	feed.failed = failed;
	if (waiting && feed.width == 0)
		feed.video = false;
	pthread_mutex_unlock(&lock);
}

// Publishes a picture of the camera watched, unless the app has turned to another meanwhile.
static void feed_picture(int32_t index, const Image *image, bool video)
{
	pthread_mutex_lock(&lock);
	if (wanted == index && picture && image->width <= CAMS_PICTURE_WIDTH && image->height <= CAMS_PICTURE_HEIGHT) {
		for (uint32_t row = 0; row < image->height; row++)
			memcpy(picture + (size_t)row * CAMS_PICTURE_WIDTH, image->argb + (size_t)row * image->width,
				(size_t)image->width * sizeof *picture);
		feed.index = index;
		feed.width = image->width;
		feed.height = image->height;
		feed.waiting = false;
		feed.failed = false;
		feed.video = video;
		feed.serial++;
		feed_at = run_seconds();
		counts.pictures++;
	}
	pthread_mutex_unlock(&lock);
}

// Fetches a camera's still picture and publishes it. True if it was had.
static bool fetch_still(CURL *curl, int32_t index)
{
	const Cam *const cam = &table.list[index];
	const CamsSourceInfo *const info = cams_source((CamsSource)cam->source);
	if (cam->still == 0)
		return false;
	HttpAnswer answer = { 0 };
	const bool fetched = http_fetch_quick(curl, cams_still(&table, cam), PICTURE_TIMEOUT_S, &answer);
	// A server with no picture of a camera may answer 200 with a page that says so.
	const bool is_picture = fetched && cams_is_picture(answer.bytes, answer.size_bytes);
	Image image = { 0 };
	bool had = is_picture && image_decode(&image, answer.bytes, answer.size_bytes, "a camera's picture");
	for (uint32_t halvings = had ? cams_halvings(image.width, image.height) : 0; had && halvings > 0; halvings--) {
		Image half = { 0 };
		had = image_halve(&half, &image);
		image_free(&image);
		image = half;
	}
	if (had)
		feed_picture(index, &image, false);
	else if (failures_logged++ < FAILURES_LOGGED)
		app_log("cams: a picture wasn't had from %s: status %ld, %u bytes, %s", info->name, answer.http_status,
			(unsigned)answer.size_bytes, !fetched ? answer.error : is_picture ? "a picture that can't be read" :
			"an answer that is no picture");
	if (!had) {
		pthread_mutex_lock(&lock);
		counts.pictures_failed++;
		pthread_mutex_unlock(&lock);
	}
	image_free(&image);
	free(answer.bytes);
	return had;
}

static void *feed_work(void *context)
{
	(void)context;
	threads_move(FEED_THREAD, "the cameras' pictures' thread");
	CURL *curl = NULL;
	int32_t watching = -1;
	double next = 0.0;
	uint32_t failures = 0;
	while (!http_stopping()) {
		pthread_mutex_lock(&lock);
		const int32_t now_wanted = wanted;
		if (now_wanted != watching) {
			// Another camera, or none: what was held is of the last one.
			feed.index = now_wanted;
			feed.width = 0;
			feed.height = 0;
			feed.waiting = now_wanted >= 0;
			feed.failed = false;
			feed.video = false;
			feed.serial++;
			counts.watched += now_wanted >= 0;
		}
		pthread_mutex_unlock(&lock);
		if (now_wanted != watching) {
			watching = now_wanted;
			next = 0.0;
			failures = 0;
		}
		if (watching < 0 || !http_online() || (!curl && !(curl = http_open()))) {
			idle();
			continue;
		}
		if (run_seconds() < next) {
			idle();
			continue;
		}
		const Cam *const cam = &table.list[watching];
		const bool had = fetch_still(curl, watching);
		failures = had ? 0 : failures + 1;
		if (!had && (failures >= 2 || cam->still == 0))
			feed_set(watching, false, true);
		const uint32_t wait_s = had ? cams_source((CamsSource)cam->source)->every_s : failures < 2 && cam->still != 0 ?
			PICTURE_RETRY_S : PICTURE_FAILED_RETRY_S;
		next = run_seconds() + (double)wait_s;
	}
	http_close(curl);
	pthread_mutex_lock(&lock);
	feed_ended = true;
	pthread_mutex_unlock(&lock);
	return NULL;
}

void cams_loader_start(void)
{
	if (lists_started || feed_started)
		return;
	table_made = cams_create(&table, CAMS_MAX, CAMS_TEXT_BYTES);
	picture = malloc((size_t)CAMS_PICTURE_WIDTH * CAMS_PICTURE_HEIGHT * sizeof *picture);
	if (!table_made || !picture) {
		app_log("cams: no memory for the cameras' table and a picture, so there are none");
		return;
	}
	if (pthread_create(&lists_thread, NULL, lists_work, NULL) != 0) {
		app_log("cams: pthread_create failed for the lists' thread");
		return;
	}
	lists_started = true;
	if (pthread_create(&feed_thread, NULL, feed_work, NULL) != 0) {
		app_log("cams: pthread_create failed for the pictures' thread");
		return;
	}
	feed_started = true;
}

bool cams_loader_stop(void)
{
	bool all = true;
	for (uint32_t which = 0; which < 2; which++) {
		if (!(which == 0 ? lists_started : feed_started))
			continue;
		bool done = false;
		for (int waited = 0; waited < STOP_WAIT_MS && !done; waited += IDLE_MS) {
			pthread_mutex_lock(&lock);
			done = which == 0 ? lists_ended : feed_ended;
			pthread_mutex_unlock(&lock);
			if (!done)
				idle();
		}
		if (!done) {
			app_log("cams: the cameras' %s thread was still busy after %d ms, and is left to the exit",
				which == 0 ? "lists'" : "pictures'", STOP_WAIT_MS);
			all = false;
			continue;
		}
		pthread_join(which == 0 ? lists_thread : feed_thread, NULL);
	}
	return all;
}

const Cams *cams_loader_table(void)
{
	return table_made ? &table : NULL;
}

uint32_t cams_loader_count(void)
{
	pthread_mutex_lock(&lock);
	const uint32_t count = published;
	pthread_mutex_unlock(&lock);
	return count;
}

void cams_loader_watch(int32_t index)
{
	pthread_mutex_lock(&lock);
	wanted = index >= 0 && (uint32_t)index < published ? index : -1;
	pthread_mutex_unlock(&lock);
}

void cams_loader_feed(CamsFeed *out)
{
	pthread_mutex_lock(&lock);
	*out = feed;
	out->age = feed.width > 0 ? (float)(run_seconds() - feed_at) : 0.0f;
	pthread_mutex_unlock(&lock);
}

bool cams_loader_take(uint32_t *serial, CamsTake take, void *context)
{
	bool taken = false;
	pthread_mutex_lock(&lock);
	if (feed.serial != *serial) {
		*serial = feed.serial;
		taken = true;
		take(context, picture, CAMS_PICTURE_WIDTH, feed.width, feed.height);
	}
	pthread_mutex_unlock(&lock);
	return taken;
}

void cams_loader_counts(CamsLoaderCounts *out)
{
	pthread_mutex_lock(&lock);
	*out = counts;
	pthread_mutex_unlock(&lock);
}
