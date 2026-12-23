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
// Fetches url whole into answer, giving up after timeout_seconds. False, with answer's error filled in, unless the
// server answered 200.
bool http_fetch(CURL *curl, const char *url, uint32_t timeout_seconds, HttpAnswer *answer);
// The same, telling the server the answer may come gzipped, which a large answer of numbers is the quicker for,
// and unpacking it if it does: answer->bytes is then the unpacked body.
bool http_fetch_packed(CURL *curl, const char *url, uint32_t timeout_seconds, HttpAnswer *answer);

// The same as http_fetch, with a header line of the caller's, as "Authorization: Bearer ...". The line is never
// logged.
bool http_fetch_as(CURL *curl, const char *url, const char *header, uint32_t timeout_seconds, HttpAnswer *answer);

#endif
