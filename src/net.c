#include "net.h"

#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "app_log.h"
#include "http.h"
#include "threads.h"

// The time, over plain HTTP, so it can be had before any certificate is checked: certificates are checked against
// the console's clock, and this says whether that clock is right. Open-Meteo answers on port 80 without redirecting.
static const char TIME_URL[] =
	"http://api.open-meteo.com/v1/forecast?latitude=0&longitude=0&current=temperature_2m";
// NOAA nowCOAST's mosaic of every geostationary weather satellite's longwave infrared picture, hourly, as one map
// of the whole Earth; without a time it gives the newest and names it in a Warning header.
static const char CLOUDS_URL[] =
	"https://nowcoast.noaa.gov/geoserver/satellite/wms?service=WMS&version=1.3.0&request=GetMap"
	"&layers=global_longwave_imagery_mosaic&styles=&crs=EPSG:4326&bbox=-90,-180,90,180"
	"&width=4096&height=2048&format=image/jpeg";

enum {
	TIME_TIMEOUT_S = 30,
	CLOUDS_TIMEOUT_S = 120,
	ADDRESS_WAIT_S = 30,
	// The mosaic is hourly, and the server lets a copy stand four minutes.
	REFRESH_S = 10 * 60,
	RETRY_S = 60,
	STOP_WAIT_MS = 3000,
	// The console's clock is taken as right within this.
	CLOCK_SLACK_S = 60,
	// Where no satellite sees, the mosaic is white: past about 72 degrees of latitude, and at times a sector short of
	// that. Cloud tops that cold aren't found so far from the equator, so white there is dropped, with the pixels
	// about it that the JPEG smeared.
	UNSEEN_FROM_LAT = 55,
	UNSEEN_WHITE = 247,
	UNSEEN_REACH = 4,
	STATUS_MAX = 128,
	// The hardware thread the clouds are fetched and decoded on, off the drawing thread's core (threads.h).
	NET_THREAD = 3,
};

// What the drawing thread reads, under the lock. The lock is never destroyed (xsdk:docs/PITFALLS.md, "A mutex locked
// after it's freed").
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static CloudsCube waiting_clouds;
static bool clouds_waiting;
static double clock_correction;
static char status_line[STATUS_MAX] = "Network: starting";

static pthread_t thread;
static bool thread_started;
static volatile bool thread_done;
static volatile bool clock_settled;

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

// Asks the time over plain HTTP, and keeps how far the console's clock is from it.
static bool ask_time(CURL *curl)
{
	HttpAnswer answer;
	const bool answered = http_fetch(curl, TIME_URL, TIME_TIMEOUT_S, &answer);
	if (!answered)
		app_log("net: the time's request failed after %.1f s: %s", answer.seconds, answer.error);
	else
		app_log("net: plain HTTP answered 200 with %u bytes in %.1f s", (unsigned)answer.size_bytes, answer.seconds);
	app_check("net: a plain HTTP request to Open-Meteo is answered", answered);
	const bool dated = answered && answer.date != -1;
	if (dated) {
		const double ahead = difftime(answer.date, answer.date_heard_at);
		app_log("net: the network's clock is %+.0f s from the console's", ahead);
		pthread_mutex_lock(&lock);
		clock_correction = fabs(ahead) > CLOCK_SLACK_S ? ahead : 0.0;
		pthread_mutex_unlock(&lock);
		// Certificates are checked against the console's clock, so a clock far out fails every HTTPS request.
		app_check("net: the console's clock is within a minute of the network's", fabs(ahead) <= CLOCK_SLACK_S);
	}
	free(answer.bytes);
	return dated;
}

// Fetches the newest clouds map and leaves it for the drawing thread. `shown` is the Warning header of the one last
// left, so the same hour isn't decoded twice.
static bool fetch_clouds(CURL *curl, char shown[HTTP_HEADER_MAX], bool first)
{
	HttpAnswer answer;
	const bool answered = http_fetch(curl, CLOUDS_URL, CLOUDS_TIMEOUT_S, &answer);
	if (!answered)
		app_log("net: the clouds' request failed after %.1f s: %s", answer.seconds, answer.error);
	else
		app_log("net: HTTPS answered 200 with %u bytes in %.1f s; Warning: %s", (unsigned)answer.size_bytes,
			answer.seconds, answer.warning);
	if (first)
		app_check("net: an HTTPS request to NOAA is answered, its certificate checked against the built-in roots",
			answered);
	if (!answered) {
		set_status("Clouds: no answer from NOAA (%.60s)", answer.error);
		free(answer.bytes);
		return false;
	}
	if (answer.warning[0] && strcmp(answer.warning, shown) == 0) {
		free(answer.bytes);
		return true;
	}
	struct timespec start;
	clock_gettime(CLOCK_MONOTONIC, &start);
	Gray clouds;
	const bool decoded = gray_decode(&clouds, answer.bytes, answer.size_bytes, "the clouds map");
	free(answer.bytes);
	if (first)
		app_check("net: the clouds map decodes to a picture twice as wide as high",
			decoded && clouds.width == clouds.height * 2);
	if (!decoded || clouds.width != clouds.height * 2) {
		set_status("Clouds: NOAA's answer wasn't a map");
		if (decoded)
			gray_free(&clouds);
		return false;
	}
	const uint32_t rows = clouds.height * (90 - UNSEEN_FROM_LAT) / 180;
	(void)gray_drop_near_white(&clouds, 0, rows, UNSEEN_WHITE, UNSEEN_REACH);
	(void)gray_drop_near_white(&clouds, clouds.height - rows, rows, UNSEEN_WHITE, UNSEEN_REACH);
	struct timespec end;
	clock_gettime(CLOCK_MONOTONIC, &end);
	const double cleaned = (double)(end.tv_sec - start.tv_sec) + (double)(end.tv_nsec - start.tv_nsec) / 1e9;
	// Onto a cube, which the shaders look up by direction.
	CloudsCube cube;
	const bool wrapped = clouds_cube_make(&cube, &clouds);
	clock_gettime(CLOCK_MONOTONIC, &start);
	app_log("net: the clouds map is %ux%u, decoded and cleaned in %.2f s, and wrapped onto a cube in %.2f s",
		(unsigned)clouds.width, (unsigned)clouds.height, cleaned,
		(double)(start.tv_sec - end.tv_sec) + (double)(start.tv_nsec - end.tv_nsec) / 1e9);
	gray_free(&clouds);
	if (!wrapped) {
		set_status("Clouds: no memory for NOAA's map");
		return false;
	}

	// The header reads "99 Default value used: time=2026-12-22T11:00:00.000Z ISO8601 (...)".
	const char *const time_at = strstr(answer.warning, "time=");
	if (time_at && strlen(time_at) >= 21)
		set_status("Clouds: NOAA satellites, %.2s:%.2s UTC", time_at + 16, time_at + 19);
	else
		set_status("Clouds: NOAA satellites, the newest");
	memcpy(shown, answer.warning, HTTP_HEADER_MAX);
	pthread_mutex_lock(&lock);
	if (clouds_waiting)
		clouds_cube_free(&waiting_clouds);
	waiting_clouds = cube;
	clouds_waiting = true;
	pthread_mutex_unlock(&lock);
	return true;
}

static void *run(void *context)
{
	(void)context;
	threads_move(NET_THREAD, "the network thread");
	set_status("Network: waiting for an address");
	if (!http_wait_for_address(ADDRESS_WAIT_S)) {
		set_status("Network: the console has no address");
		clock_settled = true;
		thread_done = true;
		return NULL;
	}
	CURL *const curl = http_open();
	if (!curl) {
		app_log("net: no libcurl handle");
		set_status("Network: libcurl didn't start");
		clock_settled = true;
		thread_done = true;
		return NULL;
	}
	set_status("Network: asking the time");
	(void)ask_time(curl);
	clock_settled = true;
	char shown[HTTP_HEADER_MAX] = "";
	for (bool first = true; !http_stopping(); first = false) {
		if (first)
			set_status("Clouds: fetching from NOAA");
		const bool fetched = fetch_clouds(curl, shown, first);
		if (!http_sleep(fetched ? REFRESH_S : RETRY_S))
			break;
	}
	http_close(curl);
	thread_done = true;
	return NULL;
}

void net_start(void)
{
	if (pthread_create(&thread, NULL, run, NULL) != 0) {
		app_log("net: pthread_create failed");
		set_status("Network: no thread");
		clock_settled = true;
		thread_done = true;
		return;
	}
	thread_started = true;
}

bool net_stop(void)
{
	if (!thread_started)
		return true;
	for (uint32_t ms = 0; ms < STOP_WAIT_MS && !thread_done; ms += 10)
		nanosleep(&(struct timespec){ .tv_nsec = 10 * 1000 * 1000 }, NULL);
	const bool ended = thread_done;
	if (ended)
		pthread_join(thread, NULL);
	else
		app_log("net: the network thread was still busy after %d ms, and is left to the exit", STOP_WAIT_MS);
	thread_started = false;
	return ended;
}

bool net_take_clouds(CloudsCube *clouds)
{
	pthread_mutex_lock(&lock);
	const bool waiting = clouds_waiting;
	if (waiting) {
		*clouds = waiting_clouds;
		clouds_waiting = false;
	}
	pthread_mutex_unlock(&lock);
	return waiting;
}

double net_clock_correction(void)
{
	pthread_mutex_lock(&lock);
	const double correction = clock_correction;
	pthread_mutex_unlock(&lock);
	return correction;
}

bool net_clock_settled(void)
{
	return clock_settled;
}

void net_status(char *text, size_t size_bytes)
{
	pthread_mutex_lock(&lock);
	(void)snprintf(text, size_bytes, "%s", status_line);
	pthread_mutex_unlock(&lock);
}
