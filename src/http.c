#include "http.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>

#include "app_log.h"
#include "assets.h"
#include "gzip.h"
#include "xsdk/net.h"

static const char USER_AGENT[] = "WeatherGuru360/0.3 (Xbox 360 homebrew; libcurl)";

enum {
	CONNECT_TIMEOUT_MS = 15000,
	STALL_SECONDS = 20,
	// XAM's sockets start with 16 KB buffers, which hold a download to about 0.6 MB/s; one socket takes up to 255 KB
	// (xsdk:docs/GUIDE.md, "Downloading").
	RECEIVE_BUFFER_BYTES = 255 * 1024,
	BODY_MAX_BYTES = 16 * 1024 * 1024,
	// A body's memory starts at this and doubles as it fills.
	BODY_FIRST_BYTES = 64 * 1024,
};

// More sockets and larger buffers than XAM's own, read as the network starts (xsdk/net.h).
const XsdkNetworkLimits xsdk_network_limits = {
	.stream_sockets = 32,
	.datagram_sockets = 8,
	.receive_kb = 63,
	.send_kb = 16,
};

static volatile bool stopping;
static volatile bool online;
static bool started;

bool http_start(void)
{
	const CURLcode code = curl_global_init(CURL_GLOBAL_DEFAULT);
	if (code != CURLE_OK) {
		app_log("http: curl_global_init failed: %d", (int)code);
		return false;
	}
	started = true;
	app_log("http: %s", curl_version());
	return true;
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
	return started ? curl_easy_init() : NULL;
}

void http_close(CURL *curl)
{
	if (curl)
		curl_easy_cleanup(curl);
}

static size_t on_body(char *data, size_t size, size_t count, void *context)
{
	HttpAnswer *const answer = context;
	const size_t more = size * count;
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
	HttpAnswer *const answer = context;
	const size_t length = size * count;
	char value[HTTP_HEADER_MAX];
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
		app_log("http: SO_RCVBUF %d failed: %d", size, errno);
	return CURL_SOCKOPT_OK;
}

// Fetches url whole into answer, with `headers` added to the request's own, or NULL.
static bool fetch(
	CURL *curl, const char *url, uint32_t timeout_seconds, HttpAnswer *answer, struct curl_slist *headers)
{
	memset(answer, 0, sizeof *answer);
	answer->date = -1;
	// A reset keeps the handle's open connections.
	curl_easy_reset(curl);
	const struct curl_blob roots = {
		.data = (void *)(uintptr_t)asset_ca_roots.bytes,
		.len = asset_ca_roots.size_bytes,
		.flags = CURL_BLOB_NOCOPY,
	};
	curl_easy_setopt(curl, CURLOPT_URL, url);
	curl_easy_setopt(curl, CURLOPT_USERAGENT, USER_AGENT);
	curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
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
	curl_easy_setopt(curl, CURLOPT_TIMEOUT, (long)timeout_seconds);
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

bool http_fetch(CURL *curl, const char *url, uint32_t timeout_seconds, HttpAnswer *answer)
{
	return fetch(curl, url, timeout_seconds, answer, NULL);
}

bool http_fetch_packed(CURL *curl, const char *url, uint32_t timeout_seconds, HttpAnswer *answer)
{
	// libcurl is built without zlib, so the header is this app's own and so is the unpacking.
	struct curl_slist *const headers = curl_slist_append(NULL, "Accept-Encoding: gzip");
	const bool fetched = fetch(curl, url, timeout_seconds, answer, headers);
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

bool http_fetch_as(CURL *curl, const char *url, const char *header, uint32_t timeout_seconds, HttpAnswer *answer)
{
	struct curl_slist *const headers = curl_slist_append(NULL, header);
	const bool fetched = fetch(curl, url, timeout_seconds, answer, headers);
	curl_slist_free_all(headers);
	return fetched;
}
