#include "cams_loader.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "app_log.h"
#include "assets.h"
#include "hls.h"
#include "http.h"
#include "image.h"
#include "threads.h"
#include "video.h"

enum {
	LISTS_THREAD = 2,
	FEED_THREAD = 1,
	VIDEO_THREAD = 3,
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
	// California has twelve lists and Washington two; the others one each.
	LISTS_ALL = CAMS_SOURCES - 2 + 12 + 2,
	PLAYLIST_TIMEOUT_S = 12,
	SEGMENT_TIMEOUT_S = 30,
	// Segments fetched and not yet shown: so many pieces at the most, and so many bytes of them.
	QUEUE_MAX = 4,
	QUEUE_BYTES_MAX = 8 << 20,
	// A stream is joined so many segments before its newest.
	JOIN_BACK = 2,
	// A stream is given up after so many requests in a row that came to nothing, or so many pieces in a row
	// that weren't video; a request that failed is made again after so long.
	STREAM_FAILURES = 4,
	STREAM_BAD_PIECES = 3,
	STREAM_RETRY_S = 2,
	// The largest picture decoded, 1080p, for which the decoder takes 10 MB or so.
	VIDEO_WIDTH_MAX = 1920,
	VIDEO_HEIGHT_MAX = 1088,
	// In its corner a picture is shown no wider than this, so a larger one is made into colours at half its size.
	VIDEO_CORNER_WIDTH = 640,
	// A video wider than this has only its key frames decoded, their blocks' edges left unsmoothed (video_quick):
	// New South Wales's waterway cameras are 1920 by 1080, four to eight pictures a second, and by the 16 ms
	// the console took over a picture of 480 by 270, 32 times GitHub's machine, one of theirs is a third of a
	// second's work at the least. A key frame comes every second or two.
	VIDEO_QUICK_OVER = 1280,
};

// The name a camera's pictures and streams are asked for under. New South Wales's picture server answers a
// client whose name has "curl" in it, or isn't of the shape "Mozilla/5.0 (compatible; ...)", with a page that
// says the picture is unavailable, status 200: every one of its cameras had no picture so. This is the app's
// own name in that shape, and names no browser.
static const char PICTURES_NAME[] = "Mozilla/5.0 (compatible; WeatherGuru360/0.6; Xbox 360 homebrew)";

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

// A piece of the stream of the camera watched, fetched and waiting for the decoder.
typedef struct {
	uint8_t *bytes;
	size_t size_bytes;
	// A fragmented MP4's init file, which goes before its segments.
	bool init;
	// Which watching of a camera it is of, and the camera.
	uint32_t watch;
	int32_t index;
} Piece;
static Piece queue[QUEUE_MAX];
static uint32_t queue_count;
static size_t queue_bytes;
// Counts up with every camera watched: what is queued or being decoded of an earlier one is dropped.
static uint32_t watch_number;
static double watch_at;
// The decoder has given up the stream of the camera watched.
static bool video_refused;
// When a picture of a stream was last shown, in the run's seconds, and whether the picture fills the frame.
static double video_shown_at;
static bool video_large;
static CamsVideoCheck video_checked;
static bool video_ended;

// A stream whose last picture is this old has stopped: the camera's still is asked for again.
static const double VIDEO_STALE_S = 8.0;
// A picture this late is left out, unless none has been shown for VIDEO_LEAST_S; a stream this far behind has
// only its key frames decoded from then on, as the console can't keep up with it; a picture due this far
// ahead is of a stream whose clock has jumped; and a wait for a segment longer than VIDEO_DRY_S is a pause.
static const double VIDEO_LATE_S = 0.12;
static const double VIDEO_LEAST_S = 0.3;
static const double VIDEO_BEHIND_S = 3.0;
static const double VIDEO_AHEAD_S = 2.5;
static const double VIDEO_DRY_S = 0.25;

static pthread_t lists_thread;
static pthread_t feed_thread;
static bool lists_started;
static bool feed_started;
static pthread_t video_thread;
static bool video_started;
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

// Publishes a picture of the camera watched, unless the app has turned to another meanwhile. A still isn't laid
// over a stream that is showing.
static void feed_picture(int32_t index, const Image *image, bool video, bool sparse)
{
	pthread_mutex_lock(&lock);
	const double now = run_seconds();
	const bool moving = feed.video && feed.width > 0 && feed.index == index && now - video_shown_at < VIDEO_STALE_S;
	if (wanted == index && picture && image->width <= CAMS_PICTURE_WIDTH && image->height <= CAMS_PICTURE_HEIGHT &&
		(video || !moving)) {
		for (uint32_t row = 0; row < image->height; row++)
			memcpy(picture + (size_t)row * CAMS_PICTURE_WIDTH, image->argb + (size_t)row * image->width,
				(size_t)image->width * sizeof *picture);
		feed.index = index;
		feed.width = image->width;
		feed.height = image->height;
		feed.waiting = false;
		feed.failed = false;
		feed.video = video;
		feed.sparse = video && sparse;
		feed.serial++;
		feed_at = now;
		if (video) {
			video_shown_at = now;
			counts.frames++;
		} else {
			counts.pictures++;
		}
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
	// Several views side by side, as a buoy's are: the first is kept, each row's start moved up to the last's end.
	const uint32_t view = had ? cams_view_width(image.width, image.height) : 0;
	if (had && view > 0 && view < image.width) {
		for (uint32_t row = 1; row < image.height; row++)
			memmove(image.argb + (size_t)row * view, image.argb + (size_t)row * image.width,
				(size_t)view * sizeof image.argb[0]);
		image.width = view;
	}
	for (uint32_t halvings = had ? cams_halvings(image.width, image.height) : 0; had && halvings > 0; halvings--) {
		Image half = { 0 };
		had = image_halve(&half, &image);
		image_free(&image);
		image = half;
	}
	if (had)
		feed_picture(index, &image, false, false);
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

// A camera's stream as the pictures' thread follows it (src/hls.h): where its list of segments is, and how far
// along it the thread has fetched.
typedef struct {
	// The address of the list of segments, once it is found: a camera names the list of the stream's variants,
	// or a page that has that list's address in it.
	char address[HLS_URL_MAX];
	// The init file that has gone to the decoder, of a stream of fragmented MP4.
	char init[HLS_URL_MAX];
	// The number of the next segment wanted, once the stream is joined.
	uint64_t next;
	bool joined;
	uint32_t failures;
	// Given up: the camera has its still, if it has one.
	bool over;
	double again_at;
} Stream;

// An address into a buffer of a stream's: false if it doesn't fit.
static bool address_copy(char to[HLS_URL_MAX], const char *from)
{
	const size_t length = strlen(from);
	if (length >= HLS_URL_MAX)
		return false;
	memcpy(to, from, length + 1);
	return true;
}

// A request of the stream's came to nothing: it is tried again in a moment, and given up after a few in a row,
// or at once for what another try wouldn't mend. No address is logged: a segment's may hold a key of its own.
static void stream_failed(Stream *stream, const Cam *cam, const char *why, bool for_good)
{
	stream->failures++;
	stream->again_at = run_seconds() + STREAM_RETRY_S;
	if (!for_good && stream->failures < STREAM_FAILURES)
		return;
	stream->over = true;
	pthread_mutex_lock(&lock);
	counts.streams_failed++;
	pthread_mutex_unlock(&lock);
	if (failures_logged++ < FAILURES_LOGGED)
		app_log("cams: the video from %s is given up, and the camera's still shown if it has one: %s",
			cams_source((CamsSource)cam->source)->name, why);
}

// Hands a piece of a stream to the decoder's thread, which frees it. False, and the piece freed here, if the
// camera is no longer the one watched.
static bool queue_push(uint8_t *bytes, size_t size_bytes, bool init, uint32_t watch, int32_t index)
{
	pthread_mutex_lock(&lock);
	const bool taken = watch == watch_number && queue_count < QUEUE_MAX;
	if (taken) {
		queue[queue_count++] = (Piece){ .bytes = bytes, .size_bytes = size_bytes, .init = init, .watch = watch,
			.index = index };
		queue_bytes += size_bytes;
		counts.segments += !init;
	}
	pthread_mutex_unlock(&lock);
	if (!taken)
		free(bytes);
	return taken;
}

// A handle whose requests go under the pictures' name.
static CURL *open_named(void)
{
	CURL *const curl = http_open();
	if (curl)
		http_name(curl, PICTURES_NAME);
	return curl;
}

// One step along a camera's stream: finds its list of segments, or asks that list what is new and fetches the
// first segment not yet had, with the init file before it if it has one. A stream is joined a few segments
// before its newest, so that the next one is there by the time one has been shown.
static void stream_step(CURL *curl, int32_t index, uint32_t watch, Stream *stream)
{
	// One thread's, and 9 KB: not for its stack.
	static HlsPlaylist playlist;
	const Cam *const cam = &table.list[index];
	if (stream->over || run_seconds() < stream->again_at)
		return;
	pthread_mutex_lock(&lock);
	const bool room = queue_count + 2 <= QUEUE_MAX && queue_bytes < QUEUE_BYTES_MAX;
	const bool refused = video_refused;
	pthread_mutex_unlock(&lock);
	if (refused) {
		stream_failed(stream, cam, "its pictures can't be decoded here", true);
		return;
	}
	if (!room)
		return;
	HttpAnswer answer = { 0 };
	if (stream->address[0] == 0) {
		const char *const named = cams_video(&table, cam);
		bool found = false;
		if (cam->page) {
			char in_page[CAMS_URL_MAX];
			found = http_fetch_quick(curl, named, PLAYLIST_TIMEOUT_S, &answer) &&
				cams_page_stream((const char *)answer.bytes, answer.size_bytes, in_page, sizeof in_page) &&
				address_copy(stream->address, in_page);
		} else {
			found = address_copy(stream->address, named);
		}
		free(answer.bytes);
		if (!found) {
			stream->address[0] = 0;
			stream_failed(stream, cam, "its page names no stream", false);
		}
		return;
	}
	const bool read = http_fetch_quick(curl, stream->address, PLAYLIST_TIMEOUT_S, &answer) && answer.size_bytes > 0 &&
		hls_playlist_read((const char *)answer.bytes, answer.size_bytes, stream->address, &playlist);
	free(answer.bytes);
	if (!read) {
		stream_failed(stream, cam, "its list of segments wasn't had", false);
		return;
	}
	if (playlist.master) {
		if (playlist.variant[0] == 0 || !address_copy(stream->address, playlist.variant))
			stream_failed(stream, cam, "its list names no variant", true);
		return;
	}
	if (playlist.encrypted) {
		stream_failed(stream, cam, "it is encrypted", true);
		return;
	}
	if (playlist.segment_count == 0) {
		stream_failed(stream, cam, "its list has no segments", false);
		return;
	}
	if (!stream->joined) {
		const uint32_t back = playlist.segment_count > JOIN_BACK ? JOIN_BACK : playlist.segment_count - 1;
		stream->next = playlist.segments[playlist.segment_count - 1 - back].number;
		stream->joined = true;
	}
	// The first segment not yet had: the one wanted, or, if the stream has gone on past it, the oldest listed.
	const HlsSegment *segment = NULL;
	for (uint32_t i = 0; i < playlist.segment_count && !segment; i++) {
		if (playlist.segments[i].number >= stream->next)
			segment = &playlist.segments[i];
	}
	if (!segment) {
		if (playlist.ended) {
			stream_failed(stream, cam, "it has ended", true);
			return;
		}
		// None is new yet: the list is asked again in half a segment's time.
		const double wait = playlist.target_seconds * 0.5;
		stream->again_at = run_seconds() + (wait < 0.5 ? 0.5 : wait > 4.0 ? 4.0 : wait);
		return;
	}
	if (playlist.init[0] != 0 && strcmp(playlist.init, stream->init) != 0) {
		HttpAnswer init = { 0 };
		if (!http_fetch_quick(curl, playlist.init, SEGMENT_TIMEOUT_S, &init) || init.size_bytes == 0) {
			free(init.bytes);
			stream_failed(stream, cam, "its init file wasn't had", false);
			return;
		}
		if (!queue_push(init.bytes, init.size_bytes, true, watch, index))
			return;
		(void)address_copy(stream->init, playlist.init);
	}
	HttpAnswer piece = { 0 };
	if (!http_fetch_quick(curl, segment->url, SEGMENT_TIMEOUT_S, &piece) || piece.size_bytes == 0) {
		free(piece.bytes);
		stream_failed(stream, cam, "a segment wasn't had", false);
		return;
	}
	stream->failures = 0;
	stream->next = segment->number + 1;
	(void)queue_push(piece.bytes, piece.size_bytes, false, watch, index);
}

static void *feed_work(void *context)
{
	(void)context;
	threads_move(FEED_THREAD, "the cameras' pictures' thread");
	// One thread's, and 1 KB.
	static Stream stream;
	CURL *curl = NULL;
	int32_t watching = -1;
	uint32_t watch = 0;
	double next = 0.0;
	uint32_t failures = 0;
	while (!http_stopping()) {
		uint8_t *stale[QUEUE_MAX] = { 0 };
		uint32_t stale_count = 0;
		pthread_mutex_lock(&lock);
		const int32_t now_wanted = wanted;
		if (now_wanted != watching) {
			// Another camera, or none: what was held is of the last one, and so is what waits for the decoder.
			feed.index = now_wanted;
			feed.width = 0;
			feed.height = 0;
			feed.waiting = now_wanted >= 0;
			feed.failed = false;
			feed.video = false;
			feed.serial++;
			counts.watched += now_wanted >= 0;
			watch = ++watch_number;
			watch_at = run_seconds();
			video_refused = false;
			for (; stale_count < queue_count; stale_count++)
				stale[stale_count] = queue[stale_count].bytes;
			queue_count = 0;
			queue_bytes = 0;
		}
		const bool moving = feed.video && feed.width > 0 && run_seconds() - video_shown_at < VIDEO_STALE_S;
		pthread_mutex_unlock(&lock);
		for (uint32_t i = 0; i < stale_count; i++)
			free(stale[i]);
		if (now_wanted != watching) {
			watching = now_wanted;
			next = 0.0;
			failures = 0;
			memset(&stream, 0, sizeof stream);
		}
		if (watching < 0 || !http_online() || (!curl && !(curl = open_named()))) {
			idle();
			continue;
		}
		const Cam *const cam = &table.list[watching];
		const bool streams = cam->video != 0 && !stream.over;
		// The still, while no stream of the camera's is showing: it is there in a moment, and a stream takes a
		// few seconds to start, if it starts.
		if (!moving && run_seconds() >= next) {
			const bool had = fetch_still(curl, watching);
			failures = had ? 0 : failures + 1;
			if (!had && !streams && (failures >= 2 || cam->still == 0))
				feed_set(watching, false, true);
			const uint32_t wait_s = had ? cams_source((CamsSource)cam->source)->every_s :
				failures < 2 && cam->still != 0 ? PICTURE_RETRY_S : PICTURE_FAILED_RETRY_S;
			next = run_seconds() + (double)wait_s;
		}
		if (streams) {
			stream_step(curl, watching, watch, &stream);
			// A stream given up leaves the camera to its still, asked for at once.
			if (stream.over && !moving)
				next = 0.0;
		}
		idle();
	}
	http_close(curl);
	pthread_mutex_lock(&lock);
	feed_ended = true;
	pthread_mutex_unlock(&lock);
	return NULL;
}

// A stream as the decoder's thread plays it: FFmpeg's decoder (src/video.h), what takes the segments apart, and
// the stream's clock laid over the run's, by which each picture is shown when it is due.
typedef struct {
	Video *video;
	HlsDemux *demux;
	uint32_t watch;
	int32_t index;
	// Whether pictures are shown, each at its time: the check at the start does neither.
	bool showing;
	// A key frame has gone in: nothing before the first can be decoded.
	bool started;
	// The stream's clock is laid over the run's anew at the next picture.
	bool rebase;
	// The run's seconds at which the stream's second `stream` is shown.
	double wall;
	double stream;
	double shown_at;
	// The console can't keep up with the stream: only its key frames are decoded.
	bool keys_only;
	bool quick;
	uint32_t units;
	uint32_t pictures;
	uint32_t shown;
	uint32_t late;
	// Pieces in a row that weren't video.
	uint32_t bad;
	int width;
	int height;
	double decode_s;
	double decode_slowest_s;
	double colours_s;
	uint64_t sum;
	// CAMS_PICTURE_WIDTH by CAMS_PICTURE_HEIGHT words, the thread's own: a picture is made into colours here
	// and copied to the one the app takes, so the lock is held for the copy alone.
	uint32_t *argb;
} Player;

static bool player_current(const Player *player)
{
	pthread_mutex_lock(&lock);
	const bool current = player->watch == watch_number && wanted == player->index && !video_refused;
	pthread_mutex_unlock(&lock);
	return current && !http_stopping();
}

// The stream of the camera watched can't be shown: the pictures' thread then leaves it.
static void player_refuse(const Player *player, const char *why)
{
	pthread_mutex_lock(&lock);
	const bool first = player->watch == watch_number && !video_refused;
	if (first)
		video_refused = true;
	pthread_mutex_unlock(&lock);
	if (first)
		app_log("cams: a camera's video can't be shown: %s", why);
}

static void player_close(Player *player)
{
	if (player->video && player->showing && player->pictures > 0)
		app_log("cams: a video of %dx%d was left: %u units, %u pictures decoded in %.1f ms each, %.1f at the most; "
			"%u shown, %.1f ms each to make into colours; %u left out as late%s; FFmpeg has complained %u times",
			player->width, player->height, (unsigned)player->units, (unsigned)player->pictures,
			player->decode_s * 1000.0 / (double)player->pictures, player->decode_slowest_s * 1000.0,
			(unsigned)player->shown, player->shown ? player->colours_s * 1000.0 / (double)player->shown : 0.0,
			(unsigned)player->late, player->keys_only ? "; only its key frames, as the console couldn't keep up" : "",
			(unsigned)video_complaints());
	video_close(player->video);
	if (player->demux)
		hls_demux_close(player->demux);
	uint32_t *const argb = player->argb;
	*player = (Player){ .argb = argb };
}

// An access unit of the stream: decoded, and the picture that comes out, which may be an earlier unit's, shown
// when it is due.
static bool player_unit(void *context, const HlsUnit *unit)
{
	Player *const player = context;
	if (player->showing && !player_current(player))
		return false;
	if (!player->started && !unit->key)
		return true;
	player->started = true;
	player->units++;
	VideoPicture got = { 0 };
	double before = run_seconds();
	const int had = video_decode(player->video, unit->bytes, unit->count, unit->seconds, &got);
	const double took = run_seconds() - before;
	player->decode_s += took;
	player->decode_slowest_s = took > player->decode_slowest_s ? took : player->decode_slowest_s;
	if (had != 1)
		return true;
	if (got.width > VIDEO_WIDTH_MAX || got.height > VIDEO_HEIGHT_MAX) {
		player_refuse(player, "its pictures are larger than 1920 by 1088");
		return false;
	}
	player->pictures++;
	player->width = got.width;
	player->height = got.height;
	if (!player->quick && player->showing && got.width > VIDEO_QUICK_OVER) {
		player->quick = true;
		player->keys_only = true;
		video_quick(player->video, true);
		video_skip(player->video, 2);
		app_log("cams: a video of %dx%d is more than the console decodes in time: only its key frames from here, "
			"their blocks' edges left unsmoothed", got.width, got.height);
	}
	// As large as fits the picture the app takes, and in its corner no larger than it is shown there.
	pthread_mutex_lock(&lock);
	const bool large = video_large;
	const double asked_at = watch_at;
	pthread_mutex_unlock(&lock);
	int step = 1;
	while (step < 4 && (got.width / step > CAMS_PICTURE_WIDTH || got.height / step > CAMS_PICTURE_HEIGHT ||
		(player->showing && !large && got.width / step > VIDEO_CORNER_WIDTH)))
		step *= 2;
	const Image image = { .width = (uint32_t)(got.width / step), .height = (uint32_t)(got.height / step),
		.argb = player->argb };
	if (image.width == 0 || image.height == 0 || image.width > CAMS_PICTURE_WIDTH ||
		image.height > CAMS_PICTURE_HEIGHT) {
		player_refuse(player, "its pictures are of no size that can be shown");
		return false;
	}
	if (!player->showing) {
		// The check: every picture summed, and made into colours for the time that takes.
		player->sum = video_sum(player->sum, &got);
		before = run_seconds();
		video_to_argb(&got, step, player->argb, (int)image.width, (int)image.height);
		player->colours_s += run_seconds() - before;
		return true;
	}
	double now = run_seconds();
	double due = player->wall + (got.seconds - player->stream);
	const bool behind = !player->rebase && due < now - VIDEO_BEHIND_S;
	if (player->rebase || behind || due > now + VIDEO_AHEAD_S) {
		if (behind && !player->keys_only) {
			player->keys_only = true;
			video_skip(player->video, 2);
			app_log("cams: a video of %dx%d is %.1f s behind after %u pictures of %.1f ms each, so only its key "
				"frames are decoded from here", got.width, got.height, now - due, (unsigned)player->pictures,
				player->decode_s * 1000.0 / (double)player->pictures);
		}
		player->wall = now;
		player->stream = got.seconds;
		player->rebase = false;
		due = now;
	}
	// A picture that is late is left out, so that the next is less so; but not every one.
	if (now - due > VIDEO_LATE_S && now - player->shown_at < VIDEO_LEAST_S) {
		player->late++;
		return true;
	}
	while (now < due) {
		if (!player_current(player))
			return false;
		const double wait = due - now < 0.02 ? due - now : 0.02;
		nanosleep(&(struct timespec){ .tv_nsec = (long)(wait * 1e9) }, NULL);
		now = run_seconds();
	}
	before = run_seconds();
	video_to_argb(&got, step, player->argb, (int)image.width, (int)image.height);
	player->colours_s += run_seconds() - before;
	if (player->shown == 0)
		app_log("cams: video from %s: pictures of %dx%d, shown as %ux%u, the first %.1f s after the camera was "
			"asked for, decoded in %.1f ms", cams_source((CamsSource)table.list[player->index].source)->name,
			got.width, got.height, (unsigned)image.width, (unsigned)image.height, run_seconds() - asked_at,
			took * 1000.0);
	feed_picture(player->index, &image, true, player->keys_only);
	player->shown++;
	player->shown_at = run_seconds();
	return true;
}

// The check the decoder's thread makes of itself before any stream: the two seconds of a camera's stream that
// are built in (tests/video/, src/assets.h), taken apart and decoded as any stream is, and the sum of the
// pictures held to the one the build's own machine got of the same file (tests/video_test.c).
static void video_check_self(Player *player)
{
	CamsVideoCheck check = { .done = true };
	player->video = video_open();
	player->demux = hls_demux_open();
	player->showing = false;
	const double before = run_seconds();
	if (player->video && player->demux &&
		hls_demux_init(player->demux, asset_video_init.bytes, asset_video_init.size_bytes)) {
		const int units = hls_demux_segment(player->demux, asset_video_segment.bytes,
			asset_video_segment.size_bytes, player_unit, player);
		check.units = units > 0 ? (uint32_t)units : 0;
	}
	check.seconds = (float)(run_seconds() - before);
	check.opened = player->video != NULL;
	check.pictures = player->pictures;
	check.width = (uint32_t)player->width;
	check.height = (uint32_t)player->height;
	check.same = player->pictures > 0 && player->sum == VIDEO_SAMPLE_SUM;
	if (player->pictures > 0) {
		check.ms = (float)(player->decode_s * 1000.0 / (double)player->pictures);
		check.ms_slowest = (float)(player->decode_slowest_s * 1000.0);
		check.ms_colours = (float)(player->colours_s * 1000.0 / (double)player->pictures);
	}
	player_close(player);
	pthread_mutex_lock(&lock);
	video_checked = check;
	pthread_mutex_unlock(&lock);
}

static void *video_work(void *context)
{
	(void)context;
	threads_move(VIDEO_THREAD, "the cameras' video's thread");
	Player player = { 0 };
	player.argb = malloc((size_t)CAMS_PICTURE_WIDTH * CAMS_PICTURE_HEIGHT * sizeof *player.argb);
	if (player.argb) {
		video_check_self(&player);
	} else {
		app_log("cams: no memory for a picture of a camera's video, so there is none");
		pthread_mutex_lock(&lock);
		video_checked.done = true;
		pthread_mutex_unlock(&lock);
	}
	double dry_since = 0.0;
	while (player.argb && !http_stopping()) {
		Piece piece = { 0 };
		pthread_mutex_lock(&lock);
		const uint32_t watch = watch_number;
		const bool have = queue_count > 0;
		if (have) {
			piece = queue[0];
			queue_count--;
			memmove(queue, queue + 1, queue_count * sizeof queue[0]);
			queue_bytes -= piece.size_bytes;
		}
		pthread_mutex_unlock(&lock);
		// Another camera: its stream has a decoder of its own, and the last one's memory goes back.
		if (player.video && player.watch != watch)
			player_close(&player);
		if (!have) {
			if (player.video && dry_since == 0.0)
				dry_since = run_seconds();
			idle();
			continue;
		}
		if (piece.watch != watch) {
			free(piece.bytes);
			continue;
		}
		if (!player.video) {
			player.video = video_open();
			player.demux = hls_demux_open();
			player.watch = watch;
			player.index = piece.index;
			player.showing = true;
			player.rebase = true;
			if (!player.video || !player.demux)
				player_refuse(&player, "no decoder opens, or there is no memory for one");
		}
		if (!player.video || !player.demux) {
			free(piece.bytes);
			continue;
		}
		// A wait for a segment is a pause in the stream, not pictures that are late.
		if (dry_since != 0.0 && run_seconds() - dry_since > VIDEO_DRY_S)
			player.rebase = true;
		dry_since = 0.0;
		const bool sound = piece.init ? hls_demux_init(player.demux, piece.bytes, piece.size_bytes) :
			hls_demux_segment(player.demux, piece.bytes, piece.size_bytes, player_unit, &player) >= 0;
		free(piece.bytes);
		player.bad = sound ? 0 : player.bad + 1;
		if (player.bad >= STREAM_BAD_PIECES)
			player_refuse(&player, "its segments hold no H.264 video that can be read");
	}
	player_close(&player);
	free(player.argb);
	pthread_mutex_lock(&lock);
	video_ended = true;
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
	if (pthread_create(&video_thread, NULL, video_work, NULL) != 0) {
		app_log("cams: pthread_create failed for the video's thread, so the cameras show stills alone");
		return;
	}
	video_started = true;
}

bool cams_loader_stop(void)
{
	static const char *const NAMES[3] = { "lists'", "pictures'", "video's" };
	bool all = true;
	for (uint32_t which = 0; which < 3; which++) {
		if (!(which == 0 ? lists_started : which == 1 ? feed_started : video_started))
			continue;
		bool done = false;
		for (int waited = 0; waited < STOP_WAIT_MS && !done; waited += IDLE_MS) {
			pthread_mutex_lock(&lock);
			done = which == 0 ? lists_ended : which == 1 ? feed_ended : video_ended;
			pthread_mutex_unlock(&lock);
			if (!done)
				idle();
		}
		if (!done) {
			app_log("cams: the cameras' %s thread was still busy after %d ms, and is left to the exit", NAMES[which],
				STOP_WAIT_MS);
			all = false;
			continue;
		}
		pthread_join(which == 0 ? lists_thread : which == 1 ? feed_thread : video_thread, NULL);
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

void cams_loader_large(bool large)
{
	pthread_mutex_lock(&lock);
	video_large = large;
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

void cams_loader_video_check(CamsVideoCheck *out)
{
	pthread_mutex_lock(&lock);
	*out = video_checked;
	pthread_mutex_unlock(&lock);
}
