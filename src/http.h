// Requests over HTTP and HTTPS with libcurl, for the app's threads: each thread keeps a handle of its own, whose
// connections stay open between its requests. Over HTTPS a server's certificate is checked against the roots built
// into the .xex, and against the console's clock.

#ifndef APP_HTTP_H
#define APP_HTTP_H

#include <curl/curl.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

enum { HTTP_HEADER_MAX = 160 };

typedef struct {
	// The answer's body, from malloc: the caller frees it, whatever http_fetch returned.
	uint8_t *bytes;
	size_t size_bytes;
	// How many bytes `bytes` has room for, and the body's size as it arrived, if it came gzipped.
	size_t room_bytes;
	size_t packed_bytes;
	// The answer's Date header as a time, or -1, the console's clock when it was heard, and its Warning header.
	time_t date;
	time_t date_heard_at;
	char warning[HTTP_HEADER_MAX];
	char error[CURL_ERROR_SIZE];
	long http_status;
	double seconds;
} HttpAnswer;

// Starts libcurl. Once, from main, before any thread asks for anything. False, with the reason logged, if it can't.
bool http_start(void);
// Whether the TLS library was built with its locks, which it needs as many threads make connections at once.
bool http_locked(void);
// Ends libcurl, once every thread that used it has ended.
void http_finish(void);
// Has every transfer and every wait end now, for the app's exit.
void http_stop(void);
bool http_stopping(void);
// Waits up to `seconds` for the console to have an address; from then on http_online is true on every thread.
bool http_wait_for_address(uint32_t seconds);
bool http_online(void);
// Sleeps up to `seconds`, a tenth at a time; false once the app is stopping.
bool http_sleep(uint32_t seconds);
// A handle for one thread's requests, or NULL.
CURL *http_open(void);
void http_close(CURL *curl);
// Has a handle's requests go under another name than the app's usual one (their User-Agent), for a server
// that answers only to names of a shape it knows. `name` is kept, not copied: a string that stays.
void http_name(CURL *curl, const char *name);
// Fetches url whole into answer, giving up after timeout_seconds. False, with answer's error filled in, unless the
// server answered 200.
bool http_fetch(CURL *curl, const char *url, uint32_t timeout_seconds, HttpAnswer *answer);
// The same, telling the server the answer may come gzipped, which a large answer of numbers is the quicker for,
// and unpacking it if it does: answer->bytes is then the unpacked body.
bool http_fetch_packed(CURL *curl, const char *url, uint32_t timeout_seconds, HttpAnswer *answer);

// The same as http_fetch, for a small file from a server that answers at once: a connection that isn't made in
// 8 s, or a transfer that hears nothing for 6, is given up, so the caller can ask again on a new connection.
bool http_fetch_quick(CURL *curl, const char *url, uint32_t timeout_seconds, HttpAnswer *answer);
// Both: given up as quickly, and unpacked if the server sent it gzipped.
bool http_fetch_quick_packed(CURL *curl, const char *url, uint32_t timeout_seconds, HttpAnswer *answer);

// The same as http_fetch, with a header line of the caller's, as "Authorization: Bearer ...". The line is never
// logged.
bool http_fetch_as(CURL *curl, const char *url, const char *header, uint32_t timeout_seconds, HttpAnswer *answer);
// The same, telling the server the answer may come gzipped, and unpacking it if it does.
bool http_fetch_as_packed(CURL *curl, const char *url, const char *header, uint32_t timeout_seconds,
	HttpAnswer *answer);

// What the watch has seen of the network as a whole.
typedef struct {
	// How many requests wait for an answer now, and for how long nothing at all has arrived though two or more
	// of them wait: 0 while the network is well.
	uint32_t waiting;
	float quiet_seconds;
	// Over the run: how often it went quiet so, the longest of it and the sum.
	uint32_t quiets;
	float longest_seconds;
	float total_seconds;
	// Looks the watch took while it was quiet, and how many of them found no way to the host, and none to the
	// router though it had answered the first look.
	uint32_t looks;
	uint32_t far_lost;
	uint32_t near_lost;
	// Requests made, and those of them that ended in silence (a timeout): [0] on sockets with the large receive
	// buffer, [1] on sockets left with XAM's own. Every other handle has the one and the rest the other, so a
	// run says whether the buffer has a part in a silence.
	uint32_t requests[2];
	uint32_t silent[2];
} HttpWatch;

// Starts a thread that watches every thread's requests. When nothing arrives for some seconds though requests
// wait, it logs so, and tries what still works: finding `host`, a bare connection to it, and the router, taken
// to be the first address of the console's network. So the log says where a silence was: on the console's own
// link, past the router, or only in the connections that were open. It logs the link's bits when they change,
// and no address ever. After http_start.
void http_watch_start(const char *host);
// After http_stop: waits a few seconds for the thread to end. False if it is still busy.
bool http_watch_stop(void);
void http_watch(HttpWatch *watch);

#endif
