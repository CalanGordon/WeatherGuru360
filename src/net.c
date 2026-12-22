#include "net.h"

#include <curl/curl.h>
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>

#include "app_log.h"
#include "assets.h"
#include "xsdk/net.h"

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
static const char USER_AGENT[] = "WeatherGuru360/0.1 (Xbox 360 homebrew; libcurl)";

enum {
	CONNECT_TIMEOUT_MS = 15000,
	TRANSFER_TIMEOUT_S = 120,
	STALL_SECONDS = 20,
	// XAM's sockets start with 16 KB buffers, which hold a download to about 0.6 MB/s; one socket takes up to 255 KB
	// (xsdk:docs/GUIDE.md, "Downloading").
	RECEIVE_BUFFER_BYTES = 255 * 1024,
	BODY_MAX_BYTES = 16 * 1024 * 1024,
	// XAM takes a while to get an address after the first socket.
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
	HEADER_MAX = 160,
	STATUS_MAX = 128,
};

// More sockets and larger buffers than XAM's own, read as the network starts (xsdk/net.h).
const XsdkNetworkLimits xsdk_network_limits = {
	.stream_sockets = 32,
	.datagram_sockets = 8,
	.receive_kb = 63,
	.send_kb = 16,
};

typedef struct {
	uint8_t *bytes;
	size_t size_bytes;
	// The answer's Date header as a time, or -1, and its Warning header.
	time_t date;
	time_t date_heard_at;
	char warning[HEADER_MAX];
	char error[CURL_ERROR_SIZE];
	long http_status;
	double seconds;
} Answer;

// What the drawing thread reads, under the lock. The lock is never destroyed (xsdk:docs/PITFALLS.md, "A mutex locked
// after it's freed").
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static Gray waiting_clouds;
static bool clouds_waiting;
static double clock_correction;
static char status_line[STATUS_MAX] = "Network: starting";

static pthread_t thread;
static bool thread_started;
static volatile bool stopping;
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

// Sleeps up to seconds, a tenth at a time; false once the app is stopping.
static bool wait_seconds(uint32_t seconds)
{
	for (uint32_t tenth = 0; tenth < seconds * 10 && !stopping; tenth++)
		nanosleep(&(struct timespec){ .tv_nsec = 100 * 1000 * 1000 }, NULL);
	return !stopping;
}

static size_t on_body(char *data, size_t size, size_t count, void *context)
{
	Answer *const answer = context;
	const size_t more = size * count;
	if (answer->size_bytes + more > BODY_MAX_BYTES)
		return 0;
	uint8_t *const bytes = realloc(answer->bytes, answer->size_bytes + more);
	if (!bytes)
		return 0;
	memcpy(bytes + answer->size_bytes, data, more);
	answer->bytes = bytes;
	answer->size_bytes += more;
	return more;
}

// A header line's value, if the line is the header named: after the colon and the spaces, up to the line's end.
static bool header_value(const char *line, size_t length, const char *name, char value[HEADER_MAX])
{
	const size_t name_length = strlen(name);
	if (length <= name_length || strncasecmp(line, name, name_length) != 0 || line[name_length] != ':')
		return false;
	size_t start = name_length + 1;
	while (start < length && line[start] == ' ')
		start++;
	size_t end = length;
	while (end > start && (line[end - 1] == '\r' || line[end - 1] == '\n' || line[end - 1] == ' '))
		end--;
	const size_t value_length = end - start < HEADER_MAX - 1 ? end - start : HEADER_MAX - 1;
	memcpy(value, line + start, value_length);
	value[value_length] = 0;
	return true;
}

static size_t on_header(char *data, size_t size, size_t count, void *context)
{
	Answer *const answer = context;
	const size_t length = size * count;
	char value[HEADER_MAX];
	if (header_value(data, length, "Date", value)) {
		answer->date = curl_getdate(value, NULL);
		answer->date_heard_at = time(NULL);
	} else if (header_value(data, length, "Warning", value)) {
		memcpy(answer->warning, value, sizeof answer->warning);
	}
	return length;
}

// A transfer ends as soon as the app is stopping.
static int on_progress(void *context, curl_off_t download_total, curl_off_t download_now, curl_off_t upload_total,
	curl_off_t upload_now)
{
	(void)context;
	(void)download_total;
	(void)download_now;
	(void)upload_total;
	(void)upload_now;
	return stopping;
}

static int on_socket(void *context, curl_socket_t socket, curlsocktype purpose)
{
	(void)context;
	(void)purpose;
	const int size = RECEIVE_BUFFER_BYTES;
	if (setsockopt(socket, SOL_SOCKET, SO_RCVBUF, &size, sizeof size) != 0)
		app_log("net: SO_RCVBUF %d failed: %d", size, errno);
	return CURL_SOCKOPT_OK;
}

// Fetches url whole into answer, whose bytes the caller frees; over HTTPS the server's certificate is checked against
// the roots built into the .xex. False, with answer's error filled in, unless the server answered 200.
static bool fetch(CURL *curl, const char *url, Answer *answer)
{
	memset(answer, 0, sizeof *answer);
	answer->date = -1;
	curl_easy_reset(curl);
	const struct curl_blob roots = {
		.data = (void *)(uintptr_t)asset_ca_roots.bytes,
		.len = asset_ca_roots.size_bytes,
		.flags = CURL_BLOB_NOCOPY,
	};
	curl_easy_setopt(curl, CURLOPT_URL, url);
	curl_easy_setopt(curl, CURLOPT_USERAGENT, USER_AGENT);
	curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, on_body);
	curl_easy_setopt(curl, CURLOPT_WRITEDATA, answer);
	curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, on_header);
	curl_easy_setopt(curl, CURLOPT_HEADERDATA, answer);
	curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
	curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, on_progress);
	curl_easy_setopt(curl, CURLOPT_SOCKOPTFUNCTION, on_socket);
	curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, answer->error);
	curl_easy_setopt(curl, CURLOPT_CAINFO_BLOB, &roots);
	curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, (long)CONNECT_TIMEOUT_MS);
	curl_easy_setopt(curl, CURLOPT_TIMEOUT, (long)TRANSFER_TIMEOUT_S);
	curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
	curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, (long)STALL_SECONDS);
	const CURLcode code = curl_easy_perform(curl);
	curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &answer->http_status);
	curl_easy_getinfo(curl, CURLINFO_TOTAL_TIME, &answer->seconds);
	if (code != CURLE_OK && !answer->error[0])
		(void)snprintf(answer->error, sizeof answer->error, "%s", curl_easy_strerror(code));
	if (code == CURLE_OK && answer->http_status != 200)
		(void)snprintf(answer->error, sizeof answer->error, "the server answered %ld", answer->http_status);
	return code == CURLE_OK && answer->http_status == 200;
}

// Waits for the console to have an address. False if it has none in time, or the app is stopping.
static bool wait_for_address(void)
{
	uint32_t link = 0;
	const int link_error = xsdk_net_link(&link);
	app_log("net: the link's bits are 0x%02X, xsdk_net_link %d", (unsigned)link, link_error);
	int error = 0;
	for (uint32_t second = 0; second < ADDRESS_WAIT_S; second++) {
		struct in_addr address;
		error = xsdk_net_address(&address);
		if (error == 0) {
			app_log("net: the console has an address after %u s", (unsigned)second);
			return true;
		}
		if (error != EAGAIN || !wait_seconds(1))
			break;
	}
	app_log("net: the console has no address: %d", error);
	return false;
}

// Asks the time over plain HTTP, and keeps how far the console's clock is from it.
static bool ask_time(CURL *curl)
{
	Answer answer;
	const bool answered = fetch(curl, TIME_URL, &answer);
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
static bool fetch_clouds(CURL *curl, char shown[HEADER_MAX], bool first)
{
	Answer answer;
	const bool answered = fetch(curl, CLOUDS_URL, &answer);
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
	app_log("net: the clouds map is %ux%u, decoded and cleaned in %.2f s", (unsigned)clouds.width,
		(unsigned)clouds.height, (double)(end.tv_sec - start.tv_sec) + (double)(end.tv_nsec - start.tv_nsec) / 1e9);

	// The header reads "99 Default value used: time=2026-12-22T11:00:00.000Z ISO8601 (...)".
	const char *const time_at = strstr(answer.warning, "time=");
	if (time_at && strlen(time_at) >= 21)
		set_status("Clouds: NOAA satellite infrared of %.2s:%.2s UTC, %.10s", time_at + 16, time_at + 19, time_at + 5);
	else
		set_status("Clouds: NOAA satellite infrared, the newest");
	memcpy(shown, answer.warning, HEADER_MAX);
	pthread_mutex_lock(&lock);
	if (clouds_waiting)
		gray_free(&waiting_clouds);
	waiting_clouds = clouds;
	clouds_waiting = true;
	pthread_mutex_unlock(&lock);
	return true;
}

static void *run(void *context)
{
	(void)context;
	set_status("Network: waiting for an address");
	if (!wait_for_address()) {
		set_status("Network: the console has no address");
		thread_done = true;
		return NULL;
	}
	const CURLcode started = curl_global_init(CURL_GLOBAL_DEFAULT);
	CURL *const curl = started == CURLE_OK ? curl_easy_init() : NULL;
	if (!curl) {
		app_log("net: libcurl didn't start: %d", (int)started);
		set_status("Network: libcurl didn't start");
		thread_done = true;
		return NULL;
	}
	app_log("net: %s", curl_version());
	set_status("Network: asking the time");
	(void)ask_time(curl);
	char shown[HEADER_MAX] = "";
	for (bool first = true; !stopping; first = false) {
		if (first)
			set_status("Clouds: fetching from NOAA");
		const bool fetched = fetch_clouds(curl, shown, first);
		if (!wait_seconds(fetched ? REFRESH_S : RETRY_S))
			break;
	}
	curl_easy_cleanup(curl);
	curl_global_cleanup();
	thread_done = true;
	return NULL;
}

void net_start(void)
{
	if (pthread_create(&thread, NULL, run, NULL) != 0) {
		app_log("net: pthread_create failed");
		set_status("Network: no thread");
		thread_done = true;
		return;
	}
	thread_started = true;
}

void net_stop(void)
{
	stopping = true;
	if (!thread_started)
		return;
	for (uint32_t ms = 0; ms < STOP_WAIT_MS && !thread_done; ms += 10)
		nanosleep(&(struct timespec){ .tv_nsec = 10 * 1000 * 1000 }, NULL);
	if (thread_done)
		pthread_join(thread, NULL);
	else
		app_log("net: the network thread was still busy after %d ms, and is left to the exit", STOP_WAIT_MS);
	thread_started = false;
}

bool net_take_clouds(Gray *clouds)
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

void net_status(char *text, size_t size_bytes)
{
	pthread_mutex_lock(&lock);
	(void)snprintf(text, size_bytes, "%s", status_line);
	pthread_mutex_unlock(&lock);
}
