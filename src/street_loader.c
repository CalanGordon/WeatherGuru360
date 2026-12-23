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
#include "roads.h"
#include "threads.h"

enum {
	// What has arrived and not yet been taken, 600 KB each.
	DONE_MAX = 4,
	FETCH_TIMEOUT_S = 20,
	LIST_TIMEOUT_S = 45,
	IDLE_MS = 30,
	STOP_WAIT_MS = 3000,
	// A cell of the list that couldn't be asked for is asked for again after this long, and one whose
	// photographs there was no room for after that long.
	RETRY_S = 8,
	RETRY_FULL_S = 120,
	FAILURES_LOGGED = 10,
	ANSWERS_LOGGED = 6,
	HEADER_MAX = STREET_TOKEN_MAX + 32,
	// The threads that make photographs ready, which run on the first hardware threads off the drawing thread's
	// core (src/threads.h), and the one the list's thread runs on.
	MAKERS = 3,
	LISTERS = 2,
	LIST_THREAD = 3,
	// The thread that keeps the lines of where photographs are, the hardware thread it runs on, how long it
	// waits for a tile, which a city's middle makes 550 KB of, how long it sleeps with nothing to ask for,
	// and how long before a tile that couldn't be had is asked for again.
	LINERS = 1,
	LINES_THREAD = 1,
	LINES_TIMEOUT_S = 45,
	LINES_IDLE_MS = 250,
	LINES_RETRY_S = 20,
	LINES_URL_MAX = 96 + ROADS_PATH_MAX + STREET_TOKEN_MAX,
	THREADS = MAKERS + LISTERS + LINERS,
	// The list's cells are looked for this many each way about a place, and so many are remembered.
	CELLS_EACH_WAY = 4,
	CELLS_MAX = 128,
	// Photographs whose files' addresses are known, and those that couldn't be made, which aren't tried again.
	KNOWN_MAX = 64,
	BAD_MAX = 64,
};

// The list holds the photographs of the cells within this of the place wanted, metres, and forgets those of
// cells further than that when it needs the room.
static const double LIST_REACH_M = 300.0;
static const double KEEP_REACH_M = 550.0;
// The cells are asked for in the order of their way from a place this far ahead of the car, metres, and a
// share of their way from the car itself.
static const double AHEAD_M = 120.0;
static const double BESIDE_SHARE = 0.3;
static const double SPHERE_M = 6378137.0;
// The lines are held for the tiles that come within this of the place wanted, metres, and are asked for
// here, a tile's place after it.
static const double LINES_REACH_M = 1200.0;
static const char LINES_URL[] = "https://tiles.mapillary.com/maps/vtp/mly1_public/2/";

static const char TOKEN_PATH[] = "game:/mapillary.token";

typedef struct {
	int32_t row;
	int32_t column;
	bool answered;
	time_t retry_at;
} Cell;

// Everything below is under the lock, which is never destroyed (xsdk:docs/PITFALLS.md, "A mutex locked after it's
// freed").
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static char token[STREET_TOKEN_MAX];
static struct {
	bool wanted;
	double lat;
	double lon;
	double heading;
	bool squashed;
	double radius_m;
	StreetPhoto photos[STREET_SHOWN_MAX];
	uint32_t count;
} want;
static StreetLoaded done[DONE_MAX];
static uint32_t done_count;
static StreetLoaderCounts totals;
// The list: the photographs of the cells answered, each with its cell, their latitudes the app's sphere's.
static StreetPhoto store[STREET_KNOWN_MAX];
static int32_t store_row[STREET_KNOWN_MAX];
static int32_t store_column[STREET_KNOWN_MAX];
static uint32_t store_count;
static uint32_t store_number;
static bool store_squashed;
static Cell cells[CELLS_MAX];
static uint32_t cell_count;
// The cell each of the list's threads is asking for.
static struct {
	bool asking;
	int32_t row;
	int32_t column;
} lister[LISTERS];
// Where photographs' files are, the last asked for over the first; the photographs each maker is asking that
// of, and the one it is making; and those that couldn't be made.
static StreetAddresses known[KNOWN_MAX];
static uint32_t known_next;
static char asking[MAKERS][STREET_ADDRESSES_ASKED_MAX][STREET_ID_MAX];
static uint32_t asking_count[MAKERS];
static char making[MAKERS][STREET_ID_MAX];
static char bad[BAD_MAX][STREET_ID_MAX];
static uint32_t bad_count;
static uint32_t started_count;
static uint32_t ended_count;
static pthread_t threads[THREADS];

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

static void idle(void)
{
	nanosleep(&(struct timespec){ .tv_nsec = IDLE_MS * 1000 * 1000 }, NULL);
}

// The header the server knows the user by. The caller wipes it after its use.
static void header_of(char header[HEADER_MAX])
{
	pthread_mutex_lock(&lock);
	(void)snprintf(header, HEADER_MAX, "Authorization: OAuth %s", token);
	pthread_mutex_unlock(&lock);
}

// A photograph's name, which is short, into its place.
static void copy_id(char to[STREET_ID_MAX], const char *from)
{
	size_t length = strlen(from);
	length = length < STREET_ID_MAX ? length : STREET_ID_MAX - 1;
	memcpy(to, from, length);
	to[length] = 0;
}

// These four with the lock held.
static bool is_bad(const char *id)
{
	const uint32_t count = bad_count < BAD_MAX ? bad_count : BAD_MAX;
	for (uint32_t i = 0; i < count; i++)
		if (strcmp(bad[i], id) == 0)
			return true;
	return false;
}

static void mark_bad(const char *id)
{
	if (!is_bad(id))
		copy_id(bad[bad_count++ % BAD_MAX], id);
}

static const StreetAddresses *addresses_of(const char *id)
{
	for (uint32_t i = 0; i < KNOWN_MAX; i++)
		if (known[i].id[0] && strcmp(known[i].id, id) == 0)
			return &known[i];
	return NULL;
}

// Whether a photograph is on its way already: waiting for the app, being made, or having its files' addresses
// asked for.
static bool busy_with(const char *id)
{
	for (uint32_t i = 0; i < done_count; i++)
		if (strcmp(done[i].photo.id, id) == 0)
			return true;
	for (uint32_t worker = 0; worker < MAKERS; worker++) {
		if (strcmp(making[worker], id) == 0)
			return true;
		for (uint32_t i = 0; i < asking_count[worker]; i++)
			if (strcmp(asking[worker][i], id) == 0)
				return true;
	}
	return false;
}

static Cell *cell_of(int32_t row, int32_t column)
{
	for (uint32_t i = 0; i < cell_count; i++)
		if (cells[i].row == row && cells[i].column == column)
			return &cells[i];
	return NULL;
}

// Forgets the cells further than `reach_m` from a place, and their photographs. With the lock held.
static void forget_far(double lat, double lon, double reach_m)
{
	uint32_t kept = 0;
	int32_t row = 0;
	int32_t column = 0;
	bool far = false;
	for (uint32_t i = 0; i < store_count; i++) {
		// A cell's photographs lie together in the list, so most ask what the one before asked.
		if (i == 0 || store_row[i] != row || store_column[i] != column) {
			row = store_row[i];
			column = store_column[i];
			far = street_cell_away(row, column, lat, lon) > reach_m;
		}
		if (far)
			continue;
		if (kept != i) {
			store[kept] = store[i];
			store_row[kept] = row;
			store_column[kept] = column;
		}
		kept++;
	}
	store_count = kept;
	uint32_t cells_kept = 0;
	for (uint32_t i = 0; i < cell_count; i++)
		if (street_cell_away(cells[i].row, cells[i].column, lat, lon) <= reach_m)
			cells[cells_kept++] = cells[i];
	cell_count = cells_kept;
}

// Asks which photographs a cell of the list has, and adds them to it. Their latitudes become the app's sphere's.
static void ask_cell(CURL *curl, int32_t row, int32_t column, double lat, double lon, bool squashed,
	StreetPhoto *answered)
{
	char query[STREET_QUERY_MAX];
	street_cell_query(query, row, column);
	char header[HEADER_MAX];
	header_of(header);
	pthread_mutex_lock(&lock);
	totals.asked++;
	pthread_mutex_unlock(&lock);
	HttpAnswer answer;
	const bool fetched = http_fetch_as_packed(curl, query, header, LIST_TIMEOUT_S, &answer);
	memset(header, 0, sizeof header);
	uint32_t count = 0;
	if (fetched) {
		count = street_read((const char *)answer.bytes, answer.size_bytes, answered, STREET_CELL_ASKED_MAX);
		for (uint32_t i = 0; squashed && i < count; i++)
			answered[i].lat = earth_sphere_latitude(answered[i].lat);
	} else {
		trouble("a place's photographs couldn't be asked for", &answer);
	}
	free(answer.bytes);

	pthread_mutex_lock(&lock);
	// The app's sphere changed while the server thought: the answer is of the old one.
	if (store_squashed != squashed) {
		pthread_mutex_unlock(&lock);
		return;
	}
	// Room is made by forgetting what is furthest off, and nothing nearer than the cell that has arrived.
	const double away = street_cell_away(row, column, lat, lon);
	for (double reach = KEEP_REACH_M; reach > away && reach > 0.0 &&
		(store_count + count > STREET_KNOWN_MAX || cell_count >= CELLS_MAX); reach -= 50.0)
		forget_far(lat, lon, reach);
	Cell *cell = cell_of(row, column);
	if (!cell && cell_count < CELLS_MAX) {
		cell = &cells[cell_count++];
		cell->row = row;
		cell->column = column;
	}
	const bool fits = fetched && cell && store_count + count <= STREET_KNOWN_MAX;
	if (cell) {
		cell->answered = fits;
		cell->retry_at = time(NULL) + (fetched ? RETRY_FULL_S : RETRY_S);
	}
	if (fits) {
		for (uint32_t i = 0; i < count; i++) {
			store[store_count] = answered[i];
			store_row[store_count] = row;
			store_column[store_count] = column;
			store_count++;
		}
		store_number++;
		totals.answered++;
		totals.listed = store_count;
	}
	const uint32_t answers = totals.answered;
	const uint32_t listed = store_count;
	pthread_mutex_unlock(&lock);
	if (fits && answers <= ANSWERS_LOGGED)
		app_log("street: a cell of the list has %u photographs, answered in %.1f s; %u are known now",
			(unsigned)count, answer.seconds, (unsigned)listed);
	else if (fetched && !fits)
		app_log("street: no room in the list for a cell's %u photographs, with %u known", (unsigned)count,
			(unsigned)listed);
}

// One of the list's threads: they keep the list to the cells about the place wanted, those the car is going
// toward asked for first.
static void *list_work(void *context)
{
	const uint32_t worker = (uint32_t)(uintptr_t)context - MAKERS;
	threads_move(LIST_THREAD - worker, "a thread of the street's list");
	CURL *curl = NULL;
	StreetPhoto *const answered = malloc(STREET_CELL_ASKED_MAX * sizeof *answered);
	while (answered && !http_stopping()) {
		pthread_mutex_lock(&lock);
		const bool wanted = want.wanted;
		const double lat = want.lat;
		const double lon = want.lon;
		const bool squashed = want.squashed;
		// A place ahead of the car, by which the cells are ranked.
		const double ahead_lat = lat + cos(want.heading) * AHEAD_M / SPHERE_M;
		const double ahead_lon = lon + sin(want.heading) * AHEAD_M / (SPHERE_M * fmax(cos(lat), 0.01));
		// On another sphere every latitude kept is wrong.
		if (wanted && squashed != store_squashed) {
			store_count = 0;
			cell_count = 0;
			store_number++;
			store_squashed = squashed;
			totals.listed = 0;
		}
		bool any = false;
		int32_t row = 0;
		int32_t column = 0;
		double nearest = 0.0;
		const time_t now = time(NULL);
		for (int32_t rows_off = -CELLS_EACH_WAY; wanted && rows_off <= CELLS_EACH_WAY; rows_off++) {
			for (int32_t columns_off = -CELLS_EACH_WAY; columns_off <= CELLS_EACH_WAY; columns_off++) {
				int32_t r;
				int32_t c;
				street_cell_near(lat, lon, rows_off, columns_off, &r, &c);
				const double away = street_cell_away(r, c, lat, lon);
				if (away > LIST_REACH_M)
					continue;
				// The car's own cell before any other.
				const double rank = away <= 0.0 ? -1.0 :
					street_cell_away(r, c, ahead_lat, ahead_lon) + away * BESIDE_SHARE;
				if (any && rank >= nearest)
					continue;
				const Cell *const cell = cell_of(r, c);
				if (cell && (cell->answered || cell->retry_at > now))
					continue;
				bool taken = false;
				for (uint32_t other = 0; other < LISTERS; other++)
					taken = taken || (other != worker && lister[other].asking && lister[other].row == r &&
						lister[other].column == c);
				if (taken)
					continue;
				any = true;
				nearest = rank;
				row = r;
				column = c;
			}
		}
		const bool asks = any && http_online();
		lister[worker].asking = asks;
		lister[worker].row = row;
		lister[worker].column = column;
		pthread_mutex_unlock(&lock);
		if (!asks) {
			idle();
			idle();
			continue;
		}
		if (!curl) {
			// The second's first connection is made a moment after the first's.
			nanosleep(&(struct timespec){ .tv_nsec = (long)worker * 400 * 1000 * 1000 }, NULL);
			curl = http_open();
		}
		if (!curl) {
			pthread_mutex_lock(&lock);
			lister[worker].asking = false;
			pthread_mutex_unlock(&lock);
			(void)http_sleep(1);
			continue;
		}
		ask_cell(curl, row, column, lat, lon, squashed, answered);
		pthread_mutex_lock(&lock);
		lister[worker].asking = false;
		pthread_mutex_unlock(&lock);
	}
	free(answered);
	if (curl)
		http_close(curl);
	pthread_mutex_lock(&lock);
	ended_count++;
	pthread_mutex_unlock(&lock);
	return NULL;
}

// Asks where the files of some photographs are, and remembers them. False unless those of `id` are among them;
// a photograph the server names no picture or no mesh for can't be shown, and isn't asked for again.
static bool ask_addresses(CURL *curl, const char ids[][STREET_ID_MAX], uint32_t count, const char *id,
	StreetAddresses *found, StreetAddresses *addresses)
{
	char query[STREET_QUERY_MAX];
	street_addresses_query(query, ids, count);
	char header[HEADER_MAX];
	header_of(header);
	HttpAnswer answer;
	const bool fetched = http_fetch_as(curl, query, header, FETCH_TIMEOUT_S, &answer);
	memset(header, 0, sizeof header);
	if (!fetched) {
		trouble("where photographs' files are couldn't be asked", &answer);
		free(answer.bytes);
		return false;
	}
	const uint32_t found_count =
		street_read_addresses((const char *)answer.bytes, answer.size_bytes, found, STREET_ADDRESSES_ASKED_MAX);
	// The answer is addresses: none of it is left about.
	memset(answer.bytes, 0, answer.size_bytes);
	free(answer.bytes);
	bool have = false;
	pthread_mutex_lock(&lock);
	totals.addressed++;
	for (uint32_t i = 0; i < found_count; i++) {
		known[known_next++ % KNOWN_MAX] = found[i];
		if (strcmp(found[i].id, id) == 0) {
			*addresses = found[i];
			have = true;
		}
	}
	for (uint32_t i = 0; i < count; i++) {
		bool named = false;
		for (uint32_t k = 0; k < found_count && !named; k++)
			named = strcmp(ids[i], found[k].id) == 0;
		if (!named) {
			mark_bad(ids[i]);
			totals.without++;
		}
	}
	pthread_mutex_unlock(&lock);
	memset(found, 0, STREET_ADDRESSES_ASKED_MAX * sizeof *found);
	return have;
}

// Fetches a photograph's mesh and picture and makes them ready. False, with nothing kept, if either fails.
static bool make(CURL *curl, const StreetPhoto *photo, const StreetAddresses *addresses, bool squashed,
	double radius_m, StreetLoaded *loaded)
{
	memset(loaded, 0, sizeof *loaded);
	loaded->photo = *photo;
	loaded->squashed = squashed;
	HttpAnswer answer;
	if (!http_fetch_quick(curl, addresses->mesh_url, FETCH_TIMEOUT_S, &answer)) {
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
	// A panorama from the wider picture, where the server has one.
	const bool sharp = photo->spherical && addresses->sharp_url[0] != 0;
	if (!http_fetch_quick(curl, sharp ? addresses->sharp_url : addresses->picture_url, FETCH_TIMEOUT_S, &answer)) {
		trouble("a photograph couldn't be fetched", &answer);
		free(answer.bytes);
		street_mesh_free(&loaded->mesh);
		return false;
	}
	Image picture = { 0 };
	const bool decoded = image_decode(&picture, answer.bytes, answer.size_bytes, "a street photograph");
	free(answer.bytes);
	// As wide as the texture for a panorama, and no taller than it; half as wide for the rest, which is as
	// they come.
	const bool fits = decoded && image_fit_blocks(&picture, sharp ? STREET_PICTURE_ACROSS : STREET_PICTURE_SIDE) &&
		(picture.height <= STREET_PICTURE_SIDE || image_fit_blocks(&picture, STREET_PICTURE_SIDE));
	uint16_t *const own = fits ? malloc((size_t)picture.width * picture.height / 4 * sizeof *own) : NULL;
	// The whole texture's blocks, the picture's in their top left.
	enum { ACROSS = STREET_PICTURE_ACROSS / 4, DOWN = STREET_PICTURE_SIDE / 4 };
	loaded->blocks = own ? calloc((size_t)ACROSS * DOWN * 4, sizeof *loaded->blocks) : NULL;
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

// A maker's thread: it takes the first photograph wanted that nobody has in hand, asks where its files are if
// that isn't known, with those of the next few wanted, and makes it ready.
static void *make_work(void *context)
{
	const uint32_t worker = (uint32_t)(uintptr_t)context;
	threads_move(worker, "a street thread");
	CURL *curl = NULL;
	StreetLoaded *const loaded = malloc(sizeof *loaded);
	StreetAddresses *const found = malloc(STREET_ADDRESSES_ASKED_MAX * sizeof *found);
	StreetAddresses *const addresses = malloc(sizeof *addresses);
	bool first = true;
	while (loaded && found && addresses && !http_stopping()) {
		StreetPhoto photo;
		static const StreetPhoto none;
		photo = none;
		char ids[STREET_ADDRESSES_ASKED_MAX][STREET_ID_MAX];
		uint32_t id_count = 0;
		bool picked = false;
		bool have = false;
		pthread_mutex_lock(&lock);
		const bool squashed = want.squashed;
		const double radius_m = want.radius_m;
		for (uint32_t i = 0; want.wanted && done_count < DONE_MAX && i < want.count && !picked; i++) {
			const char *const id = want.photos[i].id;
			if (busy_with(id) || is_bad(id))
				continue;
			picked = true;
			photo = want.photos[i];
			const StreetAddresses *const at = addresses_of(id);
			if (at) {
				*addresses = *at;
				have = true;
				break;
			}
			for (uint32_t k = i; k < want.count && id_count < STREET_ADDRESSES_ASKED_MAX; k++) {
				const char *const other = want.photos[k].id;
				if (k > i && (addresses_of(other) || busy_with(other) || is_bad(other)))
					continue;
				copy_id(ids[id_count++], other);
			}
			memcpy(asking[worker], ids, sizeof ids);
			asking_count[worker] = id_count;
		}
		if (picked)
			copy_id(making[worker], photo.id);
		pthread_mutex_unlock(&lock);
		if (picked && !curl && http_online())
			curl = http_open();
		if (!picked || !curl) {
			pthread_mutex_lock(&lock);
			making[worker][0] = 0;
			asking_count[worker] = 0;
			pthread_mutex_unlock(&lock);
			idle();
			continue;
		}
		// The makers' first connections are made one after another, not all at once.
		if (first)
			nanosleep(&(struct timespec){ .tv_nsec = (long)worker * 300 * 1000 * 1000 }, NULL);
		first = false;
		bool made = have || ask_addresses(curl, ids, id_count, photo.id, found, addresses);
		pthread_mutex_lock(&lock);
		asking_count[worker] = 0;
		pthread_mutex_unlock(&lock);
		made = made && make(curl, &photo, addresses, squashed, radius_m, loaded);
		memset(addresses, 0, sizeof *addresses);
		// What is made waits here for room among what the app hasn't taken yet.
		bool given = false;
		while (made && !given && !http_stopping()) {
			pthread_mutex_lock(&lock);
			if (done_count < DONE_MAX) {
				done[done_count++] = *loaded;
				totals.made++;
				given = true;
			}
			pthread_mutex_unlock(&lock);
			if (!given)
				idle();
		}
		if (made && !given)
			street_loaded_free(loaded);
		pthread_mutex_lock(&lock);
		making[worker][0] = 0;
		if (!made)
			mark_bad(photo.id);
		pthread_mutex_unlock(&lock);
	}
	free(loaded);
	free(found);
	free(addresses);
	if (curl)
		http_close(curl);
	pthread_mutex_lock(&lock);
	ended_count++;
	pthread_mutex_unlock(&lock);
	return NULL;
}

// The lines of where photographs are (src/roads.h): the tiles held, each place of them with a number that
// changes when the tile in it does, and the place they are wanted about.
static RoadsLines lines_held[ROADS_TILES];
static bool lines_have[ROADS_TILES];
static uint32_t lines_number[ROADS_TILES];
static struct {
	bool wanted;
	double lat;
	double lon;
} lines_want;

static bool same_tile(RoadsTile one, RoadsTile other)
{
	return one.x == other.x && one.y == other.y;
}

// The lines' thread: it keeps the tiles of lines about the place wanted, a tile a request. A tile's address has
// the token in it, as the server takes it no other way, so it is made where it is used, wiped after, and no part
// of it is ever logged.
static void *lines_work(void *context)
{
	(void)context;
	threads_move(LINES_THREAD, "the thread of the street's lines");
	CURL *curl = NULL;
	static RoadsLines incoming;
	static RoadsScratch scratch;
	// A tile that couldn't be had, and when it is asked for again.
	RoadsTile failed = { -1, -1 };
	time_t failed_until = 0;
	uint32_t logged = 0;
	while (!http_stopping()) {
		pthread_mutex_lock(&lock);
		const bool wanted = lines_want.wanted;
		const double lat = lines_want.lat;
		const double lon = lines_want.lon;
		pthread_mutex_unlock(&lock);
		RoadsTile tiles[ROADS_TILES];
		const uint32_t count = wanted && http_online() ? roads_tiles_about(lat, lon, LINES_REACH_M, tiles) : 0;
		// The first tile wanted that isn't held, and a place for it: an empty one, or one whose tile isn't wanted.
		const time_t now = time(NULL);
		int32_t ask = -1;
		int32_t place = -1;
		pthread_mutex_lock(&lock);
		for (uint32_t i = 0; i < count && ask < 0; i++) {
			bool held = same_tile(tiles[i], failed) && now < failed_until;
			for (uint32_t s = 0; s < ROADS_TILES; s++)
				held = held || (lines_have[s] && same_tile(lines_held[s].tile, tiles[i]));
			if (!held)
				ask = (int32_t)i;
		}
		for (int32_t s = 0; s < ROADS_TILES && ask >= 0 && place < 0; s++) {
			if (!lines_have[s])
				place = s;
		}
		for (int32_t s = 0; s < ROADS_TILES && ask >= 0 && place < 0; s++) {
			bool is_wanted = false;
			for (uint32_t i = 0; i < count; i++)
				is_wanted = is_wanted || same_tile(lines_held[s].tile, tiles[i]);
			if (!is_wanted)
				place = s;
		}
		pthread_mutex_unlock(&lock);
		if (ask >= 0 && place >= 0 && !curl)
			curl = http_open();
		if (ask < 0 || place < 0 || !curl) {
			nanosleep(&(struct timespec){ .tv_nsec = LINES_IDLE_MS * 1000 * 1000 }, NULL);
			continue;
		}
		const RoadsTile tile = tiles[ask];
		char path[ROADS_PATH_MAX];
		roads_path(tile, path);
		char url[LINES_URL_MAX];
		pthread_mutex_lock(&lock);
		(void)snprintf(url, sizeof url, "%s%s?access_token=%s", LINES_URL, path, token);
		totals.lines_asked++;
		pthread_mutex_unlock(&lock);
		HttpAnswer answer;
		bool fetched = http_fetch_packed(curl, url, LINES_TIMEOUT_S, &answer);
		memset(url, 0, sizeof url);
		// Where nobody has photographed anything the server has no tile, which is a tile of no lines.
		const bool none = !fetched && (answer.http_status == 204 || answer.http_status == 404);
		const bool read = (fetched || none) &&
			roads_read(none ? NULL : answer.bytes, none ? 0 : answer.size_bytes, tile, &incoming, &scratch);
		if (read) {
			pthread_mutex_lock(&lock);
			lines_held[place] = incoming;
			lines_have[place] = true;
			lines_number[place]++;
			totals.lines_answered++;
			totals.lines_pieces = 0;
			totals.lines_round = 0;
			for (uint32_t s = 0; s < ROADS_TILES; s++)
				totals.lines_pieces += lines_have[s] ? lines_held[s].count : 0;
			for (uint32_t s = 0; s < ROADS_TILES; s++)
				totals.lines_round += lines_have[s] ? lines_held[s].round_count : 0;
			pthread_mutex_unlock(&lock);
			if (logged++ < ANSWERS_LOGGED)
				app_log("street: a tile of the lines of where photographs are has %u pieces, %u of them of panoramas, "
					"of %u, left out by cells "
					"of %u units, %u with no room; %u KB packed, %u unpacked, in %.1f s", (unsigned)incoming.count,
					(unsigned)incoming.round_count,
					(unsigned)incoming.pieces_read, (unsigned)incoming.cell, (unsigned)incoming.no_room,
					(unsigned)(answer.packed_bytes / 1024), (unsigned)(none ? 0 : answer.size_bytes / 1024),
					answer.seconds);
		} else {
			failed = tile;
			failed_until = time(NULL) + LINES_RETRY_S;
			trouble(fetched ? "a tile of the lines couldn't be read" : "a tile of the lines couldn't be had", &answer);
		}
		free(answer.bytes);
	}
	if (curl)
		http_close(curl);
	pthread_mutex_lock(&lock);
	ended_count++;
	pthread_mutex_unlock(&lock);
	return NULL;
}

void street_loader_want_lines(bool wanted, double lat, double lon)
{
	pthread_mutex_lock(&lock);
	lines_want.wanted = wanted;
	lines_want.lat = lat;
	lines_want.lon = lon;
	pthread_mutex_unlock(&lock);
}

bool street_loader_lines(uint32_t place, uint32_t *number, RoadsLines *lines)
{
	bool changed = false;
	pthread_mutex_lock(&lock);
	if (place < ROADS_TILES && lines_have[place] && lines_number[place] != *number) {
		*lines = lines_held[place];
		*number = lines_number[place];
		changed = true;
	}
	pthread_mutex_unlock(&lock);
	return changed;
}

void street_loader_start(const char *with_token)
{
	pthread_mutex_lock(&lock);
	(void)snprintf(token, sizeof token, "%s", with_token);
	pthread_mutex_unlock(&lock);
	for (uint32_t i = 0; i < THREADS; i++) {
		const bool lists = i >= MAKERS && i < MAKERS + LISTERS;
		const bool lines = i >= MAKERS + LISTERS;
		if (pthread_create(&threads[started_count], NULL, lines ? lines_work : lists ? list_work : make_work,
			(void *)(uintptr_t)i) != 0) {
			app_log("street: pthread_create failed for %s", lists ? "a thread of the street's list" : "a street thread");
			continue;
		}
		started_count++;
	}
}

void street_loader_want(bool wanted, double lat, double lon, double heading, bool squashed, double radius_m,
	const StreetPhoto *photos, uint32_t count)
{
	pthread_mutex_lock(&lock);
	want.wanted = wanted;
	want.lat = lat;
	want.lon = lon;
	want.heading = heading;
	want.squashed = squashed;
	want.radius_m = radius_m;
	want.count = count < STREET_SHOWN_MAX ? count : STREET_SHOWN_MAX;
	if (want.count > 0)
		memcpy(want.photos, photos, want.count * sizeof want.photos[0]);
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
	const uint32_t count = store_count;
	if (*number != store_number && count > 0)
		memcpy(photos, store, count * sizeof store[0]);
	*number = store_number;
	pthread_mutex_unlock(&lock);
	return count;
}

bool street_loader_settled(double lat, double lon, double reach_m)
{
	bool settled = true;
	pthread_mutex_lock(&lock);
	for (int32_t rows_off = -CELLS_EACH_WAY; rows_off <= CELLS_EACH_WAY && settled; rows_off++) {
		for (int32_t columns_off = -CELLS_EACH_WAY; columns_off <= CELLS_EACH_WAY && settled; columns_off++) {
			int32_t row;
			int32_t column;
			street_cell_near(lat, lon, rows_off, columns_off, &row, &column);
			if (street_cell_away(row, column, lat, lon) > reach_m)
				continue;
			const Cell *const cell = cell_of(row, column);
			settled = cell && cell->answered;
		}
	}
	pthread_mutex_unlock(&lock);
	return settled;
}

bool street_loader_failed(const char *id)
{
	pthread_mutex_lock(&lock);
	const bool failed = is_bad(id);
	pthread_mutex_unlock(&lock);
	return failed;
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
	if (started_count == 0)
		return true;
	bool over = false;
	for (uint32_t ms = 0; ms <= STOP_WAIT_MS && !over; ms += 10) {
		pthread_mutex_lock(&lock);
		over = ended_count == started_count;
		pthread_mutex_unlock(&lock);
		if (!over)
			nanosleep(&(struct timespec){ .tv_nsec = 10 * 1000 * 1000 }, NULL);
	}
	if (!over) {
		app_log("street: the street's threads were still busy after %d ms, and are left to the exit", STOP_WAIT_MS);
		return false;
	}
	for (uint32_t i = 0; i < started_count; i++)
		pthread_join(threads[i], NULL);
	started_count = 0;
	ended_count = 0;
	for (uint32_t i = 0; i < done_count; i++)
		street_loaded_free(&done[i]);
	done_count = 0;
	// Neither the token nor an address is left in memory past its use.
	memset(token, 0, sizeof token);
	memset(known, 0, sizeof known);
	return true;
}
