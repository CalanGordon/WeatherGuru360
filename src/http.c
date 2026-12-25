#include "http.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>

#include "app_log.h"
#include "assets.h"
#include "gzip.h"
#include "threads.h"
#include "xsdk/net.h"

// Google sends a tile set gzipped only to a client whose name says gzip, besides the header that asks for it.
static const char USER_AGENT[] = "WeatherGuru360/0.6 (Xbox 360 homebrew; libcurl; gzip)";

enum {
	CONNECT_TIMEOUT_MS = 15000,
	STALL_SECONDS = 20,
	// For a small file from a server that answers at once (http_fetch_quick): the console's runs showed
	// connections that never were made and transfers that stopped part of the way, for a minute on end, and each
	// one held its thread for 15 to 30 s before it was tried again.
	QUICK_CONNECT_TIMEOUT_MS = 8000,
	QUICK_STALL_SECONDS = 6,
	// XAM's sockets start with 16 KB buffers, which hold a download to about 0.6 MB/s; one socket takes up to 255 KB
	// (xsdk:docs/GUIDE.md, "Downloading").
	RECEIVE_BUFFER_BYTES = 255 * 1024,
	BODY_MAX_BYTES = 16 * 1024 * 1024,
	// A body's memory starts at this and doubles as it fills.
	BODY_FIRST_BYTES = 64 * 1024,
	HANDLES_MAX = 32,
	HOST_MAX = 48,
	URL_MAX = 96,
	LOOK_MAX = 384,
	// The watch: how long nothing may arrive, with two requests or more waiting, before the network is called
	// quiet; how often it then tries what still works, and how long each try may take; how long after the last
	// request a quiet is over without a byte; and how many lines of each kind a run may log.
	WATCH_THREAD = 3,
	WATCH_TICK_MS = 250,
	WATCH_STOP_WAIT_MS = 6000,
	QUIET_MS = 4000,
	LOOK_EVERY_S = 10,
	LOOK_TIMEOUT_MS = 4000,
	ROUTER_TIMEOUT_MS = 2000,
	IDLE_ENDS_QUIET_S = 5,
	LINK_EVERY_MS = 1000,
	FAILURES_LOGGED = 40,
	QUIETS_LOGGED = 12,
	// A request whose thread has had no turn of libcurl's for this long is held up, in a call that doesn't come
	// back or off its core; so many are logged, and how the requests have gone is, every so many seconds.
	HELD_UP_MS = 4000,
	HELD_UP_LOGGED = 12,
	TALLY_EVERY_S = 60,
	LOOKS_A_QUIET = 6,
	LINK_CHANGES_LOGGED = 20,
};

// More sockets and larger buffers than XAM's own, read as the network starts (xsdk/net.h).
const XsdkNetworkLimits xsdk_network_limits = {
	.stream_sockets = 32,
	.datagram_sockets = 8,
	.receive_kb = 63,
	.send_kb = 16,
};

// One request, for its callbacks: where its answer goes, when it began and last heard anything, when libcurl
// last had a turn at it, which of the handles it is on, and whether it is one to give up as soon as it stalls
// and was.
typedef struct {
	HttpAnswer *answer;
	double heard_at;
	double began_at;
	double ran_at;
	uint32_t handle;
	bool quick;
	bool stalled;
} Transfer;

// A bare connection: what curl made of it, and how long the name and the whole took.
typedef struct {
	CURLcode code;
	double name_s;
	double total_s;
} Knock;

static volatile bool stopping;
static volatile bool online;
static bool started;
static double started_at;

// What the watch keeps of every thread's requests, under watch_lock.
static pthread_mutex_t watch_lock = PTHREAD_MUTEX_INITIALIZER;
static struct {
	CURL *curl;
	bool small_buffer;
	// The name its requests go under, if not the app's usual one (http_name).
	const char *name;
	// Of the request it is on now, 0 for none: when it began, when libcurl last had a turn, and whether the
	// watch has said it is held up.
	double began_at;
	double ran_at;
	bool held_up;
} handles[HANDLES_MAX];
static uint32_t handles_opened;
static uint32_t waiting;
// When the second of the requests now waiting was sent, when any was last waiting, and when a byte last arrived.
static double waiting_since;
static double waited_at;
static double heard_at;
static HttpWatch seen;
// Whether the router answered the watch's first look: if it didn't, its silence later says nothing.
static bool router_known;
static uint32_t failures_logged;
static uint32_t held_ups;
static pthread_t watch_thread;
static bool watch_started;
static volatile bool watch_done;
static char watch_host[HOST_MAX];

// Mbed TLS's own word of what it was built with (mbedtls/version.h, whose header the app doesn't have): 0 for
// a feature that is in it.
int mbedtls_version_check_feature(const char *feature);

static bool locked;

static double seconds_now(void)
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (double)now.tv_sec + (double)now.tv_nsec * 1e-9;
}

bool http_start(void)
{
	const CURLcode code = curl_global_init(CURL_GLOBAL_DEFAULT);
	if (code != CURLE_OK) {
		app_log("http: curl_global_init failed: %d", (int)code);
		return false;
	}
	started = true;
	started_at = seconds_now();
	// Every thread that asks the network anything makes TLS connections, and libcurl has one random generator
	// for them all: without Mbed TLS's locks two handshakes at once break the heap (deps/CMakeLists.txt).
	locked = mbedtls_version_check_feature("MBEDTLS_THREADING_C") == 0 &&
		mbedtls_version_check_feature("MBEDTLS_THREADING_PTHREAD") == 0;
	app_log("http: %s; Mbed TLS was built %s its locks", curl_version(), locked ? "with" : "without");
	return true;
}

bool http_locked(void)
{
	return locked;
}

void http_finish(void)
{
	if (started)
		curl_global_cleanup();
	started = false;
}

void http_stop(void)
{
	stopping = true;
}

bool http_stopping(void)
{
	return stopping;
}

bool http_online(void)
{
	return online;
}

bool http_sleep(uint32_t seconds)
{
	for (uint32_t tenth = 0; tenth < seconds * 10 && !stopping; tenth++)
		nanosleep(&(struct timespec){ .tv_nsec = 100 * 1000 * 1000 }, NULL);
	return !stopping;
}

bool http_wait_for_address(uint32_t seconds)
{
	uint32_t link = 0;
	const int link_error = xsdk_net_link(&link);
	app_log("http: the link's bits are 0x%02X, xsdk_net_link %d", (unsigned)link, link_error);
	int error = 0;
	for (uint32_t second = 0; second < seconds; second++) {
		struct in_addr address;
		error = xsdk_net_address(&address);
		if (error == 0) {
			app_log("http: the console has an address after %u s", (unsigned)second);
			online = true;
			return true;
		}
		// XAM takes a while to get an address after the first socket.
		if (error != EAGAIN || !http_sleep(1))
			break;
	}
	app_log("http: the console has no address: %d", error);
	return false;
}

CURL *http_open(void)
{
	CURL *const curl = started ? curl_easy_init() : NULL;
	if (!curl)
		return NULL;
	pthread_mutex_lock(&watch_lock);
	// Every other handle's sockets are left with XAM's own receive buffer (http.h, HttpWatch).
	const bool small_buffer = handles_opened++ % 2 == 1;
	for (uint32_t i = 0; i < HANDLES_MAX; i++) {
		if (!handles[i].curl) {
			handles[i].curl = curl;
			handles[i].small_buffer = small_buffer;
			handles[i].name = NULL;
			break;
		}
	}
	pthread_mutex_unlock(&watch_lock);
	return curl;
}

void http_name(CURL *curl, const char *name)
{
	pthread_mutex_lock(&watch_lock);
	for (uint32_t i = 0; i < HANDLES_MAX; i++)
		if (handles[i].curl == curl)
			handles[i].name = name;
	pthread_mutex_unlock(&watch_lock);
}

void http_close(CURL *curl)
{
	if (!curl)
		return;
	pthread_mutex_lock(&watch_lock);
	for (uint32_t i = 0; i < HANDLES_MAX; i++)
		if (handles[i].curl == curl)
			handles[i].curl = NULL;
	pthread_mutex_unlock(&watch_lock);
	curl_easy_cleanup(curl);
}

static void heard(Transfer *transfer)
{
	transfer->heard_at = seconds_now();
	pthread_mutex_lock(&watch_lock);
	heard_at = transfer->heard_at;
	pthread_mutex_unlock(&watch_lock);
}

static size_t on_body(char *data, size_t size, size_t count, void *context)
{
	Transfer *const transfer = context;
	HttpAnswer *const answer = transfer->answer;
	const size_t more = size * count;
	heard(transfer);
	if (answer->size_bytes + more > BODY_MAX_BYTES)
		return 0;
	if (answer->size_bytes + more > answer->room_bytes) {
		size_t room = answer->room_bytes ? answer->room_bytes * 2 : BODY_FIRST_BYTES;
		while (room < answer->size_bytes + more)
			room *= 2;
		uint8_t *const bytes = realloc(answer->bytes, room);
		if (!bytes)
			return 0;
		answer->bytes = bytes;
		answer->room_bytes = room;
	}
	memcpy(answer->bytes + answer->size_bytes, data, more);
	answer->size_bytes += more;
	return more;
}

// A header line's value, if the line is the header named: after the colon and the spaces, up to the line's end.
static bool header_value(const char *line, size_t length, const char *name, char value[HTTP_HEADER_MAX])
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
	const size_t value_length = end - start < HTTP_HEADER_MAX - 1 ? end - start : HTTP_HEADER_MAX - 1;
	memcpy(value, line + start, value_length);
	value[value_length] = 0;
	return true;
}

static size_t on_header(char *data, size_t size, size_t count, void *context)
{
	Transfer *const transfer = context;
	HttpAnswer *const answer = transfer->answer;
	const size_t length = size * count;
	char value[HTTP_HEADER_MAX];
	heard(transfer);
	if (header_value(data, length, "Date", value)) {
		answer->date = curl_getdate(value, NULL);
		answer->date_heard_at = time(NULL);
	} else if (header_value(data, length, "Warning", value)) {
		memcpy(answer->warning, value, sizeof answer->warning);
	}
	return length;
}

// A transfer ends as soon as the app is stopping, and one to give up quickly as soon as nothing has arrived for
// some seconds: libcurl's own count of a stall is of the speed over five seconds, which gave a transfer up 14 s
// or more after its last byte, and while one hung every other waited with it.
static int on_progress(void *context, curl_off_t download_total, curl_off_t download_now, curl_off_t upload_total,
	curl_off_t upload_now)
{
	(void)download_total;
	(void)download_now;
	(void)upload_total;
	(void)upload_now;
	Transfer *const transfer = context;
	// The watch's own connections have no request to keep.
	if (!transfer)
		return stopping;
	const double now = seconds_now();
	if (now - transfer->ran_at >= 0.25) {
		const double ran_at = transfer->ran_at;
		transfer->ran_at = now;
		bool was_held_up = false;
		pthread_mutex_lock(&watch_lock);
		if (transfer->handle < HANDLES_MAX) {
			was_held_up = handles[transfer->handle].held_up;
			handles[transfer->handle].held_up = false;
			handles[transfer->handle].ran_at = now;
		}
		pthread_mutex_unlock(&watch_lock);
		if (was_held_up)
			app_log("http: %.1f s in, a request %.1f s old has libcurl's turn again, %.1f s after its last",
				now - started_at, now - transfer->began_at, now - ran_at);
	}
	const double last = transfer->heard_at > transfer->began_at ? transfer->heard_at : transfer->began_at;
	if (transfer->quick && now - last > (double)QUICK_STALL_SECONDS) {
		transfer->stalled = true;
		return 1;
	}
	return stopping;
}

// `context` is the receive buffer the socket is to have, or 0 for XAM's own.
static int on_socket(void *context, curl_socket_t socket, curlsocktype purpose)
{
	(void)purpose;
	const int size = (int)(uintptr_t)context;
	if (size > 0 && setsockopt(socket, SOL_SOCKET, SO_RCVBUF, &size, sizeof size) != 0)
		app_log("http: SO_RCVBUF %d failed: %d", size, errno);
	return CURL_SOCKOPT_OK;
}

// The server's name out of an address, which is all of an address the log may hold: a path or a query can carry a
// key or a session.
static void host_of(const char *url, char host[HOST_MAX])
{
	const char *start = strstr(url, "://");
	start = start ? start + 3 : url;
	size_t length = 0;
	while (start[length] && start[length] != '/' && start[length] != ':' && start[length] != '?' &&
		length < HOST_MAX - 1)
		length++;
	memcpy(host, start, length);
	host[length] = 0;
}

// Logs how far a request that failed had got: which of its steps were done and when, and how long before its end
// it last heard anything. A silence shows as steps never done, or as bytes that stopped.
static void log_failure(CURL *curl, const char *url, const Transfer *transfer, CURLcode code, double start,
	double end, bool small_buffer, uint32_t others)
{
	char host[HOST_MAX];
	host_of(url, host);
	long connections = 0;
	double name_s = 0.0;
	double connect_s = 0.0;
	double secure_s = 0.0;
	double first_s = 0.0;
	curl_easy_getinfo(curl, CURLINFO_NUM_CONNECTS, &connections);
	curl_easy_getinfo(curl, CURLINFO_NAMELOOKUP_TIME, &name_s);
	curl_easy_getinfo(curl, CURLINFO_CONNECT_TIME, &connect_s);
	curl_easy_getinfo(curl, CURLINFO_APPCONNECT_TIME, &secure_s);
	curl_easy_getinfo(curl, CURLINFO_STARTTRANSFER_TIME, &first_s);
	char steps[160];
	if (connections == 0) {
		(void)snprintf(steps, sizeof steps, "on a connection it had open");
	} else {
		// curl gives each step's time from the request's start, and 0 for a step never done.
		char times[3][24];
		const double done[3] = { name_s, connect_s, secure_s };
		for (uint32_t i = 0; i < 3; i++) {
			if (done[i] > 0.0)
				(void)snprintf(times[i], sizeof times[i], "by %.2f s", done[i]);
			else
				(void)snprintf(times[i], sizeof times[i], "never");
		}
		(void)snprintf(steps, sizeof steps, "on a new connection: its name found %s, connected %s, TLS done %s",
			times[0], times[1], times[2]);
	}
	char came[128];
	if (transfer->heard_at > 0.0)
		(void)snprintf(came, sizeof came, "the first byte by %.2f s, %u bytes of the body, the last word %.1f s "
			"before the end", first_s, (unsigned)transfer->answer->size_bytes, end - transfer->heard_at);
	else
		(void)snprintf(came, sizeof came, "no answer at all");
	app_log("http: a request to %s ended after %.1f s, %.0f s in, as curl's %d, %s; %s; a %s buffer; %u others "
		"waiting", host, end - start, end - started_at, (int)code, steps, came,
		small_buffer ? "63 KB" : "255 KB", (unsigned)others);
}

// Fetches url whole into answer, with `headers` added to the request's own, or NULL.
static bool fetch(CURL *curl, const char *url, uint32_t timeout_seconds, bool quick, HttpAnswer *answer,
	struct curl_slist *headers)
{
	memset(answer, 0, sizeof *answer);
	answer->date = -1;
	Transfer transfer = { .answer = answer, .handle = HANDLES_MAX, .quick = quick };
	// A reset keeps the handle's open connections.
	curl_easy_reset(curl);
	const struct curl_blob roots = {
		.data = (void *)(uintptr_t)asset_ca_roots.bytes,
		.len = asset_ca_roots.size_bytes,
		.flags = CURL_BLOB_NOCOPY,
	};
	const double start = seconds_now();
	transfer.began_at = start;
	transfer.ran_at = start;
	bool small_buffer = false;
	const char *name = USER_AGENT;
	pthread_mutex_lock(&watch_lock);
	for (uint32_t i = 0; i < HANDLES_MAX; i++) {
		if (handles[i].curl != curl)
			continue;
		small_buffer = handles[i].small_buffer;
		if (handles[i].name)
			name = handles[i].name;
		handles[i].began_at = start;
		handles[i].ran_at = start;
		handles[i].held_up = false;
		transfer.handle = i;
	}
	if (++waiting == 2)
		waiting_since = start;
	waited_at = start;
	pthread_mutex_unlock(&watch_lock);
	curl_easy_setopt(curl, CURLOPT_URL, url);
	curl_easy_setopt(curl, CURLOPT_USERAGENT, name);
	curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
	curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, on_body);
	curl_easy_setopt(curl, CURLOPT_WRITEDATA, &transfer);
	curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, on_header);
	curl_easy_setopt(curl, CURLOPT_HEADERDATA, &transfer);
	curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
	curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, on_progress);
	curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &transfer);
	curl_easy_setopt(curl, CURLOPT_SOCKOPTFUNCTION, on_socket);
	curl_easy_setopt(curl, CURLOPT_SOCKOPTDATA, (void *)(uintptr_t)(small_buffer ? 0 : RECEIVE_BUFFER_BYTES));
	curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, answer->error);
	curl_easy_setopt(curl, CURLOPT_CAINFO_BLOB, &roots);
	curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, (long)(quick ? QUICK_CONNECT_TIMEOUT_MS : CONNECT_TIMEOUT_MS));
	curl_easy_setopt(curl, CURLOPT_TIMEOUT, (long)timeout_seconds);
	curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
	curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, (long)(quick ? QUICK_STALL_SECONDS : STALL_SECONDS));
	const CURLcode code = curl_easy_perform(curl);
	const double end = seconds_now();
	curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &answer->http_status);
	curl_easy_getinfo(curl, CURLINFO_TOTAL_TIME, &answer->seconds);
	if (transfer.stalled)
		(void)snprintf(answer->error, sizeof answer->error, "nothing arrived for %d s", (int)QUICK_STALL_SECONDS);
	if (code != CURLE_OK && !answer->error[0])
		(void)snprintf(answer->error, sizeof answer->error, "%s", curl_easy_strerror(code));
	if (code == CURLE_OK && answer->http_status != 200)
		(void)snprintf(answer->error, sizeof answer->error, "the server answered %ld", answer->http_status);

	pthread_mutex_lock(&watch_lock);
	waiting--;
	waited_at = end;
	const uint32_t others = waiting;
	seen.requests[small_buffer]++;
	seen.silent[small_buffer] += code == CURLE_OPERATION_TIMEDOUT || transfer.stalled;
	if (transfer.handle < HANDLES_MAX)
		handles[transfer.handle].began_at = 0.0;
	const bool log_it = code != CURLE_OK && !stopping && failures_logged < FAILURES_LOGGED;
	failures_logged += log_it;
	pthread_mutex_unlock(&watch_lock);
	if (log_it)
		log_failure(curl, url, &transfer, code, start, end, small_buffer, others);
	return code == CURLE_OK && answer->http_status == 200;
}

bool http_fetch(CURL *curl, const char *url, uint32_t timeout_seconds, HttpAnswer *answer)
{
	return fetch(curl, url, timeout_seconds, false, answer, NULL);
}

bool http_fetch_quick(CURL *curl, const char *url, uint32_t timeout_seconds, HttpAnswer *answer)
{
	return fetch(curl, url, timeout_seconds, true, answer, NULL);
}

static bool fetch_packed(CURL *curl, const char *url, uint32_t timeout_seconds, bool quick, HttpAnswer *answer,
	const char *header)
{
	// libcurl is built without zlib, so the header is this app's own and so is the unpacking.
	struct curl_slist *headers = curl_slist_append(NULL, "Accept-Encoding: gzip");
	struct curl_slist *const both = header && headers ? curl_slist_append(headers, header) : NULL;
	headers = both ? both : headers;
	const bool fetched = fetch(curl, url, timeout_seconds, quick, answer, headers);
	curl_slist_free_all(headers);
	if (!fetched || !gzip_is(answer->bytes, answer->size_bytes))
		return fetched;
	uint8_t *bytes = NULL;
	size_t size_bytes = 0;
	if (!gzip_unpack(answer->bytes, answer->size_bytes, &bytes, &size_bytes)) {
		(void)snprintf(answer->error, sizeof answer->error, "the answer's %u gzipped bytes didn't unpack",
			(unsigned)answer->size_bytes);
		return false;
	}
	free(answer->bytes);
	answer->packed_bytes = answer->size_bytes;
	answer->bytes = bytes;
	answer->size_bytes = size_bytes;
	answer->room_bytes = size_bytes;
	return true;
}

bool http_fetch_packed(CURL *curl, const char *url, uint32_t timeout_seconds, HttpAnswer *answer)
{
	return fetch_packed(curl, url, timeout_seconds, false, answer, NULL);
}

bool http_fetch_quick_packed(CURL *curl, const char *url, uint32_t timeout_seconds, HttpAnswer *answer)
{
	return fetch_packed(curl, url, timeout_seconds, true, answer, NULL);
}

bool http_fetch_as_packed(CURL *curl, const char *url, const char *header, uint32_t timeout_seconds,
	HttpAnswer *answer)
{
	return fetch_packed(curl, url, timeout_seconds, false, answer, header);
}

bool http_fetch_as(CURL *curl, const char *url, const char *header, uint32_t timeout_seconds, HttpAnswer *answer)
{
	struct curl_slist *const headers = curl_slist_append(NULL, header);
	const bool fetched = fetch(curl, url, timeout_seconds, false, answer, headers);
	curl_slist_free_all(headers);
	return fetched;
}

// Makes a connection to an address's server and port and nothing more: no TLS and no request.
static Knock knock(const char *url, long timeout_ms)
{
	Knock result = { .code = CURLE_FAILED_INIT };
	CURL *const curl = curl_easy_init();
	if (!curl)
		return result;
	curl_easy_setopt(curl, CURLOPT_URL, url);
	curl_easy_setopt(curl, CURLOPT_CONNECT_ONLY, 1L);
	curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
	curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, on_progress);
	curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, timeout_ms);
	curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, timeout_ms);
	result.code = curl_easy_perform(curl);
	curl_easy_getinfo(curl, CURLINFO_NAMELOOKUP_TIME, &result.name_s);
	curl_easy_getinfo(curl, CURLINFO_TOTAL_TIME, &result.total_s);
	curl_easy_cleanup(curl);
	return result;
}

// Tries what works, and says so in `text`: the host's name, a bare connection to it, and the router. A router
// that refuses the connection has answered as well as one that takes it.
static void look(const char *host_url, const char *router_url, char text[LOOK_MAX], bool *far_reached,
	bool *near_reached)
{
	char far[200];
	const Knock host = knock(host_url, LOOK_TIMEOUT_MS);
	*far_reached = host.code == CURLE_OK;
	if (host.code == CURLE_OK)
		(void)snprintf(far, sizeof far, "%.40s's name is found in %.2f s and a bare connection to it made in %.2f s",
			watch_host, host.name_s, host.total_s - host.name_s);
	else if (host.name_s > 0.0)
		(void)snprintf(far, sizeof far, "%.40s's name is found in %.2f s but no connection to it is made in %.1f s "
			"(curl's %d)", watch_host, host.name_s, host.total_s - host.name_s, (int)host.code);
	else
		(void)snprintf(far, sizeof far, "%.40s's name isn't found in %.1f s (curl's %d)", watch_host, host.total_s,
			(int)host.code);
	char near[140];
	*near_reached = false;
	if (!router_url[0]) {
		(void)snprintf(near, sizeof near, "the router isn't asked");
	} else {
		const Knock router = knock(router_url, ROUTER_TIMEOUT_MS);
		const bool refused = router.code == CURLE_COULDNT_CONNECT &&
			router.total_s < (double)ROUTER_TIMEOUT_MS * 0.0009;
		*near_reached = router.code == CURLE_OK || refused;
		if (*near_reached)
			(void)snprintf(near, sizeof near, "the router answers in %.3f s", router.total_s);
		else
			(void)snprintf(near, sizeof near, "the router, if it is the network's first address, gives no answer "
				"in %.1f s (curl's %d)", router.total_s, (int)router.code);
	}
	(void)snprintf(text, LOOK_MAX, "%s; %s", far, near);
}

static void *watch(void *context)
{
	(void)context;
	threads_move(WATCH_THREAD, "the network's watch");
	const struct timespec tick = { .tv_nsec = WATCH_TICK_MS * 1000 * 1000 };
	while (!stopping && !online)
		nanosleep(&tick, NULL);
	char host_url[URL_MAX];
	char router_url[URL_MAX] = "";
	char text[LOOK_MAX];
	(void)snprintf(host_url, sizeof host_url, "http://%.40s:443/", watch_host);
	struct in_addr address;
	if (!stopping && xsdk_net_address(&address) == 0) {
		// The address is in the network's byte order, which is the console's own. It is never logged.
		const uint8_t *const part = (const uint8_t *)&address.s_addr;
		if (part[3] != 1)
			(void)snprintf(router_url, sizeof router_url, "http://%u.%u.%u.1:53/", (unsigned)part[0],
				(unsigned)part[1], (unsigned)part[2]);
	}
	uint32_t link = 0;
	(void)xsdk_net_link(&link);
	bool far_reached = false;
	bool near_reached = false;
	if (!stopping) {
		look(host_url, router_url, text, &far_reached, &near_reached);
		router_known = near_reached;
		app_log("http: the watch's first look, %.0f s in, the link's bits 0x%02X: %s", seconds_now() - started_at,
			(unsigned)link, text);
	}
	bool quiet = false;
	double quiet_from = 0.0;
	double looked_at = 0.0;
	double link_at = seconds_now();
	uint32_t link_changes = 0;
	uint32_t looks_this_quiet = 0;
	double tally_at = seconds_now();
	while (!stopping) {
		nanosleep(&tick, NULL);
		const double now = seconds_now();
		if ((now - link_at) * 1000.0 >= (double)LINK_EVERY_MS) {
			link_at = now;
			uint32_t bits = link;
			if (xsdk_net_link(&bits) == 0 && bits != link && link_changes < LINK_CHANGES_LOGGED) {
				app_log("http: %.1f s in, the link's bits go from 0x%02X to 0x%02X", now - started_at,
					(unsigned)link, (unsigned)bits);
				link_changes++;
			}
			link = bits;
		}
		pthread_mutex_lock(&watch_lock);
		const uint32_t waits = waiting;
		const double silent_from = heard_at > waiting_since ? heard_at : waiting_since;
		const double last_heard = heard_at;
		const double last_waited = waits > 0 ? now : waited_at;
		bool begins = false;
		bool ends = false;
		double length = 0.0;
		if (!quiet && waits >= 2 && (now - silent_from) * 1000.0 >= (double)QUIET_MS) {
			quiet = true;
			quiet_from = silent_from;
			begins = true;
			seen.quiets++;
		} else if (quiet && (last_heard > quiet_from || now - last_waited >= (double)IDLE_ENDS_QUIET_S)) {
			quiet = false;
			ends = true;
			length = (last_heard > quiet_from ? last_heard : last_waited) - quiet_from;
			seen.total_seconds += (float)length;
			seen.longest_seconds = (float)length > seen.longest_seconds ? (float)length : seen.longest_seconds;
		}
		// A request whose thread libcurl hasn't had a turn on: said once for each.
		double held_up_age = 0.0;
		double held_up_for = 0.0;
		for (uint32_t i = 0; i < HANDLES_MAX; i++) {
			if (!handles[i].curl || handles[i].began_at <= 0.0 || handles[i].held_up ||
				(now - handles[i].ran_at) * 1000.0 < (double)HELD_UP_MS)
				continue;
			handles[i].held_up = true;
			held_ups++;
			held_up_age = now - handles[i].began_at;
			held_up_for = now - handles[i].ran_at;
		}
		const bool say_held_up = held_up_for > 0.0 && held_ups <= HELD_UP_LOGGED;
		const bool tally = now - tally_at >= (double)TALLY_EVERY_S;
		const HttpWatch so_far = seen;
		seen.waiting = waits;
		seen.quiet_seconds = quiet ? (float)(now - quiet_from) : 0.0f;
		const uint32_t quiets = seen.quiets;
		pthread_mutex_unlock(&watch_lock);
		if (say_held_up)
			app_log("http: %.1f s in, a request %.1f s old has had no turn of libcurl's for %.1f s: its thread is "
				"kept in one call, or off its core", now - started_at, held_up_age, held_up_for);
		if (tally) {
			tally_at = now;
			app_log("http: %.0f s in, of %u requests %u ended in silence: %u of %u on sockets with a 255 KB buffer "
				"and %u of %u on those with XAM's 63 KB; it went quiet %u times, %.0f s in all", now - started_at,
				(unsigned)(so_far.requests[0] + so_far.requests[1]), (unsigned)(so_far.silent[0] + so_far.silent[1]),
				(unsigned)so_far.silent[0], (unsigned)so_far.requests[0], (unsigned)so_far.silent[1],
				(unsigned)so_far.requests[1], (unsigned)so_far.quiets, (double)so_far.total_seconds);
		}
		if (ends && quiets <= QUIETS_LOGGED)
			app_log("http: %.1f s in, %s, after %.1f s of nothing", now - started_at,
				last_heard > quiet_from ? "bytes arrive again" : "the requests have ended", length);
		looks_this_quiet = begins ? 0 : looks_this_quiet;
		if (quiet && quiets <= QUIETS_LOGGED && looks_this_quiet < LOOKS_A_QUIET &&
			(begins || now - looked_at >= (double)LOOK_EVERY_S)) {
			looks_this_quiet++;
			looked_at = now;
			look(host_url, router_url, text, &far_reached, &near_reached);
			pthread_mutex_lock(&watch_lock);
			seen.looks++;
			seen.far_lost += !far_reached;
			seen.near_lost += router_known && !near_reached;
			pthread_mutex_unlock(&watch_lock);
			app_log("http: %.1f s in, nothing has arrived for %.1f s though %u requests wait, the link's bits "
				"0x%02X: %s", now - started_at, now - quiet_from, (unsigned)waits, (unsigned)link, text);
		}
	}
	pthread_mutex_lock(&watch_lock);
	if (quiet) {
		const float length = (float)(seconds_now() - quiet_from);
		seen.total_seconds += length;
		seen.longest_seconds = length > seen.longest_seconds ? length : seen.longest_seconds;
	}
	pthread_mutex_unlock(&watch_lock);
	watch_done = true;
	return NULL;
}

void http_watch_start(const char *host)
{
	(void)snprintf(watch_host, sizeof watch_host, "%s", host);
	if (!started || pthread_create(&watch_thread, NULL, watch, NULL) != 0) {
		app_log("http: no thread for the network's watch");
		return;
	}
	watch_started = true;
}

bool http_watch_stop(void)
{
	if (!watch_started)
		return true;
	for (uint32_t ms = 0; ms < WATCH_STOP_WAIT_MS && !watch_done; ms += 10)
		nanosleep(&(struct timespec){ .tv_nsec = 10 * 1000 * 1000 }, NULL);
	const bool ended = watch_done;
	if (ended)
		pthread_join(watch_thread, NULL);
	else
		app_log("http: the network's watch was still busy after %d ms, and is left to the exit", WATCH_STOP_WAIT_MS);
	watch_started = false;
	return ended;
}

void http_watch(HttpWatch *watch_seen)
{
	pthread_mutex_lock(&watch_lock);
	*watch_seen = seen;
	pthread_mutex_unlock(&watch_lock);
}
