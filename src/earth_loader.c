#include "earth_loader.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "app_log.h"
#include "files.h"
#include "http.h"
#include "json.h"
#include "threads.h"

enum {
	// Six requests at once: the ground's and the buildings' threads don't run beside these, which do their work.
	WORKERS = 6,
	// What has arrived and not yet been taken, a few hundred kilobytes each.
	DONE_MAX = 12,
	FETCH_TIMEOUT_S = 30,
	IDLE_MS = 15,
	// How long after the thread before it a thread makes its first connection.
	FIRST_APART_MS = 600,
	STOP_WAIT_MS = 3000,
	// A session that can't be opened is tried again after this long, and one whose requests Google refuses is
	// opened anew, but no sooner than this after it was opened: a session lasts some hours, and each is one of the
	// thousand a month Cesium gives.
	SESSION_RETRY_S = 30,
	SESSION_LEAST_S = 600,
	REFUSALS_BEFORE_NEW = 6,
	FAILURES_LOGGED = 10,
	// A picture's side at the most, texels: Google's are 256 or 512 a side, and 512 by 1,024 for a mesh of a
	// city from a few kilometres up, which the first builds halved and so showed at half its sharpness.
	PICTURE_MOST = 1024,
	URL_MAX = 1536,
	KEY_MAX = 256,
	SERVER_MAX = 128,
	LOGO_MOST = 256,
};

// Where Cesium says which tiles an asset is, and the asset that is Google's Photorealistic 3D Tiles.
static const char ENDPOINT_URL[] = "https://api.cesium.com/v1/assets/2275207/endpoint";
static const char TOKEN_PATH[] = "game:/ion.token";

// Everything below is under the lock, which is never destroyed (xsdk:docs/PITFALLS.md, "A mutex locked after it's
// freed").
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static char token[EARTH_TOKEN_MAX];
static char server[SERVER_MAX];
static char key[KEY_MAX];
static char session[KEY_MAX];
static bool session_open;
static bool session_opening;
static time_t session_at;
static time_t session_retry_at;
static uint32_t refusals;
static EarthWant wanted[EARTH_WANTS_MAX];
static uint32_t wanted_count;
static struct {
	uint32_t node;
	uint32_t generation;
	bool busy;
} fetching[WORKERS];
static EarthLoaded done[DONE_MAX];
static uint32_t done_count;
static uint32_t busy_count;
static Image logos[EARTH_LOGOS];
static char credit[EARTH_CREDIT_MAX];
static EarthLoaderCounts counts;
static uint32_t failures_logged;
static bool first_mesh_logged;
static uint32_t workers_ended;

static pthread_t threads[WORKERS];
static uint32_t threads_started;

static double seconds_now(void)
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (double)now.tv_sec + (double)now.tv_nsec * 1e-9;
}

bool earth_loader_token(char found[EARTH_TOKEN_MAX])
{
	found[0] = 0;
	size_t size_bytes = 0;
	uint8_t *const bytes = files_read(TOKEN_PATH, EARTH_TOKEN_MAX - 1, &size_bytes);
	if (!bytes)
		return false;
	// A token is letters, digits, dots, dashes and underscores; the file may end with a line's end.
	size_t length = 0;
	bool sound = true;
	for (size_t i = 0; i < size_bytes; i++) {
		const char c = (char)bytes[i];
		const bool of_token = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' ||
			c == '-' || c == '_';
		if (of_token)
			found[length++] = c;
		else if (c != '\n' && c != '\r' && c != ' ')
			sound = false;
	}
	free(bytes);
	found[length] = 0;
	if (!sound || length < 16) {
		app_log("earth: %s is no access token: %u characters, %s", TOKEN_PATH, (unsigned)length,
			sound ? "too few" : "some of them not a token's");
		found[0] = 0;
		return false;
	}
	return true;
}

static void note_trouble(const char *what, const char *why)
{
	pthread_mutex_lock(&lock);
	(void)snprintf(counts.trouble, sizeof counts.trouble, "%.48s: %.44s", what, why);
	pthread_mutex_unlock(&lock);
	app_log("earth: %s: %s", what, why);
}

// The text between a mark and the next of `ends`, or false if the mark isn't there or the text doesn't fit.
static bool text_after(const char *text, const char *mark, const char *ends, char *found, size_t room)
{
	const char *const at = strstr(text, mark);
	if (!at)
		return false;
	const char *const from = at + strlen(mark);
	const size_t length = strcspn(from, ends);
	if (length == 0 || length >= room)
		return false;
	memcpy(found, from, length);
	found[length] = 0;
	return true;
}

// A logo's picture, its colours multiplied by its cover, as the blend that lays it over the frame takes them.
static void fetch_logo(CURL *curl, const char *url, uint32_t which)
{
	HttpAnswer answer;
	Image logo = { 0 };
	if (http_fetch(curl, url, FETCH_TIMEOUT_S, &answer) &&
		image_decode(&logo, answer.bytes, answer.size_bytes, "a logo")) {
		while (logo.width > LOGO_MOST || logo.height > LOGO_MOST) {
			Image half;
			if (!image_halve(&half, &logo))
				break;
			image_free(&logo);
			logo = half;
		}
		for (size_t i = 0; i < (size_t)logo.width * logo.height; i++) {
			const uint32_t pixel = logo.argb[i];
			const uint32_t cover = pixel >> 24;
			uint32_t word = cover << 24;
			for (uint32_t shift = 0; shift < 24; shift += 8)
				word |= ((pixel >> shift & 0xFF) * cover + 127) / 255 << shift;
			logo.argb[i] = word;
		}
		pthread_mutex_lock(&lock);
		image_free(&logos[which]);
		logos[which] = logo;
		pthread_mutex_unlock(&lock);
	} else if (!answer.bytes || answer.http_status != 200) {
		app_log("earth: logo %u didn't arrive: %s", (unsigned)which, answer.error);
	}
	free(answer.bytes);
}

// Reads what Cesium asks to be shown with the tiles: the logos, which are fetched, and its line of text.
static void read_credits(CURL *curl, Json endpoint)
{
	static char html[1024];
	static char url[URL_MAX];
	Json list = { 0 };
	Json entry = { 0 };
	Json value = { 0 };
	uint32_t logo_count = 0;
	char text[EARTH_CREDIT_MAX] = "";
	for (bool more = json_member(endpoint, "attributions", &list) && json_first(list, &entry); more;
		more = json_next(&entry)) {
		if (!json_member(entry, "html", &value) || !json_string(value, html, sizeof html))
			continue;
		if (strstr(html, "<img")) {
			if (logo_count < EARTH_LOGOS && text_after(html, "src=\"", "\"", url, sizeof url) &&
				strncmp(url, "https://", 8) == 0)
				fetch_logo(curl, url, logo_count++);
			continue;
		}
		// The words of it, with what is between angle brackets left out.
		size_t length = strlen(text);
		if (length > 0 && length + 2 < sizeof text) {
			text[length++] = ' ';
			text[length] = 0;
		}
		bool in_tag = false;
		for (const char *at = html; *at && length + 1 < sizeof text; at++) {
			if (*at == '<')
				in_tag = true;
			else if (*at == '>')
				in_tag = false;
			else if (!in_tag && (unsigned char)*at >= 32 && (unsigned char)*at < 127)
				text[length++] = *at;
		}
		text[length] = 0;
	}
	pthread_mutex_lock(&lock);
	memcpy(credit, text, sizeof credit);
	pthread_mutex_unlock(&lock);
}

// Opens a session: asks Cesium where Google's tiles are, with the user's token, then fetches Google's first tile
// set, whose tiles' names carry the session. True once that set waits to be taken.
static bool open_session(CURL *curl)
{
	static char header[EARTH_TOKEN_MAX + 32];
	static char root_url[URL_MAX];
	static char found_key[KEY_MAX];
	static char found_session[KEY_MAX];
	static char found_server[SERVER_MAX];
	pthread_mutex_lock(&lock);
	(void)snprintf(header, sizeof header, "Authorization: Bearer %s", token);
	pthread_mutex_unlock(&lock);

	HttpAnswer answer;
	const double start = seconds_now();
	if (!http_fetch_as(curl, ENDPOINT_URL, header, FETCH_TIMEOUT_S, &answer)) {
		// 401 is a token Cesium doesn't know, and 404 one that may not use Google's tiles.
		note_trouble("Cesium ion didn't say where Google's tiles are", answer.error);
		free(answer.bytes);
		return false;
	}
	const Json endpoint = json_text((const char *)answer.bytes, answer.size_bytes);
	Json options = { 0 };
	Json value = { 0 };
	const bool told = json_member(endpoint, "options", &options) && json_member(options, "url", &value) &&
		json_string(value, root_url, sizeof root_url) && strncmp(root_url, "https://", 8) == 0 &&
		text_after(root_url, "key=", "&", found_key, sizeof found_key);
	const size_t host = told ? strcspn(root_url + 8, "/") : 0;
	if (!told || host == 0 || host + 8 >= sizeof found_server) {
		note_trouble("Cesium ion's answer", "it names no tile set with a key");
		free(answer.bytes);
		return false;
	}
	memcpy(found_server, root_url, host + 8);
	found_server[host + 8] = 0;
	read_credits(curl, endpoint);
	free(answer.bytes);

	if (!http_fetch_packed(curl, root_url, FETCH_TIMEOUT_S, &answer)) {
		note_trouble("Google's first tile set didn't arrive", answer.error);
		free(answer.bytes);
		return false;
	}
	EarthLoaded loaded = { .kind = EARTH_LOADED_ROOT, .node = EARTH_NONE };
	bool read = earth_tree_create(&loaded.set, EARTH_SET_NODES_MAX, EARTH_SET_NAMES_BYTES);
	read = read && earth_tree_read(&loaded.set, (const char *)answer.bytes, answer.size_bytes);
	if (read)
		earth_tree_trim(&loaded.set);
	// The session is in the name of every file the set gives; a set that names none may need none.
	found_session[0] = 0;
	for (uint32_t i = 0; read && i < loaded.set.count && !found_session[0]; i++)
		(void)text_after(earth_uri(&loaded.set, i), "session=", "&", found_session, sizeof found_session);
	const uint32_t size_bytes = (uint32_t)answer.size_bytes;
	free(answer.bytes);
	if (!read) {
		earth_tree_free(&loaded.set);
		note_trouble("Google's first tile set", "it is no tile set");
		return false;
	}
	const uint32_t tiles = loaded.set.count;
	// What waited from the last session belongs to it. The threads still fetching have each a place kept.
	bool queued = false;
	while (!queued && !http_stopping()) {
		pthread_mutex_lock(&lock);
		if (done_count + busy_count < DONE_MAX) {
			done[done_count++] = loaded;
			memcpy(server, found_server, sizeof server);
			memcpy(key, found_key, sizeof key);
			memcpy(session, found_session, sizeof session);
			session_at = time(NULL);
			session_open = true;
			refusals = 0;
			wanted_count = 0;
			counts.sessions++;
			counts.network_bytes += size_bytes;
			counts.trouble[0] = 0;
			queued = true;
		}
		pthread_mutex_unlock(&lock);
		if (!queued)
			nanosleep(&(struct timespec){ .tv_nsec = IDLE_MS * 1000 * 1000 }, NULL);
	}
	if (!queued) {
		earth_tree_free(&loaded.set);
		return false;
	}
	app_log("earth: a session with Google's tiles is open through Cesium ion after %.2f s: %u tiles in the first set "
		"of %u bytes, %s", seconds_now() - start, (unsigned)tiles, (unsigned)size_bytes,
		found_session[0] ? "which names a session" : "which names no session");
	return true;
}

// A mesh that reaches no further than this from its middle, in Earth radii, 500 m, has its heights kept as a
// grid: a cell is then 20 m at the most, and of the finest meshes a metre or two.
static const float GRID_REACH_MOST = 0.00008f;

static void free_parts(EarthLoaded *loaded)
{
	for (uint32_t i = 0; i < loaded->part_count; i++) {
		free(loaded->parts[i].vertices);
		free(loaded->parts[i].indices);
		free(loaded->parts[i].blocks);
		earth_crown_free(&loaded->parts[i].crown);
	}
	loaded->part_count = 0;
	free(loaded->grid);
	loaded->grid = NULL;
}

// How leafy a picture is about a place in it, 0 to 255: the average of the texel there and those about it.
static uint8_t leafy_about(const Image *picture, float u, float v)
{
	const int32_t x = (int32_t)(u * (float)picture->width);
	const int32_t y = (int32_t)(v * (float)picture->height);
	uint32_t sum = 0;
	for (int32_t down = -1; down <= 1; down++) {
		for (int32_t across = -1; across <= 1; across++) {
			int32_t at_x = x + across;
			int32_t at_y = y + down;
			at_x = at_x < 0 ? 0 : at_x >= (int32_t)picture->width ? (int32_t)picture->width - 1 : at_x;
			at_y = at_y < 0 ? 0 : at_y >= (int32_t)picture->height ? (int32_t)picture->height - 1 : at_y;
			sum += earth_leafy(picture->argb[(size_t)at_y * picture->width + (size_t)at_x]);
		}
	}
	return (uint8_t)(sum / 9);
}

// A picture's colour about a place in it, 0xAARRGGBB: the average of the texel there and those about it.
static uint32_t shade_about(const Image *picture, float u, float v)
{
	const int32_t x = (int32_t)(u * (float)picture->width);
	const int32_t y = (int32_t)(v * (float)picture->height);
	uint32_t sums[3] = { 0, 0, 0 };
	for (int32_t down = -1; down <= 1; down++) {
		for (int32_t across = -1; across <= 1; across++) {
			int32_t at_x = x + across;
			int32_t at_y = y + down;
			at_x = at_x < 0 ? 0 : at_x >= (int32_t)picture->width ? (int32_t)picture->width - 1 : at_x;
			at_y = at_y < 0 ? 0 : at_y >= (int32_t)picture->height ? (int32_t)picture->height - 1 : at_y;
			const uint32_t argb = picture->argb[(size_t)at_y * picture->width + (size_t)at_x];
			sums[0] += argb >> 16 & 0xFF;
			sums[1] += argb >> 8 & 0xFF;
			sums[2] += argb & 0xFF;
		}
	}
	return 0xFF000000u | sums[0] / 9 << 16 | sums[1] / 9 << 8 | sums[2] / 9;
}

// Makes a tile's file into what the GPU takes. False, with the reason, if it can't. `leafy` gets, from
// malloc, how leafy each part's picture is at each of its vertices, for the trees (earth_foliage), and
// `shade` its colour there, for the ground's grey (earth_lumps).
static bool make_parts(const uint8_t *bytes, size_t size_bytes, EarthLoaded *loaded, float *pictures_s,
	char why[EARTH_WHY_MAX], uint8_t *leafy[EARTH_PARTS_MAX], uint32_t *shade[EARTH_PARTS_MAX])
{
	static const char no_memory[] = "there is no memory for it";
	EarthMesh mesh;
	if (!earth_mesh_read(bytes, size_bytes, &mesh, why))
		return false;
	earth_mesh_origin(&mesh, loaded->origin);
	memcpy(loaded->copyright, mesh.copyright, sizeof loaded->copyright);
	EarthSpan span = { 0 };
	for (uint32_t i = 0; i < mesh.part_count; i++) {
		const EarthPart *const from = &mesh.parts[i];
		// xsdk draws with 16-bit indices here, and a part with no picture has nothing to show.
		if (from->vertex_count > 0xFFFF || !from->picture)
			continue;
		EarthLoadedPart *const part = &loaded->parts[loaded->part_count];
		memset(part, 0, sizeof *part);
		part->vertices = malloc((size_t)from->vertex_count * EARTH_VERTEX_FLOATS * sizeof part->vertices[0]);
		part->indices = malloc((size_t)from->index_count * sizeof part->indices[0]);
		loaded->part_count++;
		if (!part->vertices || !part->indices) {
			(void)snprintf(why, EARTH_WHY_MAX, "%s", no_memory);
			return false;
		}
		earth_mesh_vertices(&mesh, i, part->vertices, &span);
		for (uint32_t k = 0; k < from->index_count; k++)
			part->indices[k] = (uint16_t)earth_mesh_index(from, k);
		part->vertex_count = from->vertex_count;
		part->index_count = from->index_count;
		loaded->triangles += from->index_count / 3;

		const double start = seconds_now();
		Image picture;
		if (!image_decode(&picture, from->picture, from->picture_bytes, "a tile's picture")) {
			(void)snprintf(why, EARTH_WHY_MAX, "a picture of it didn't decode");
			return false;
		}
		uint8_t *const greens = picture.width > 0 && picture.height > 0 ? malloc(from->vertex_count) : NULL;
		for (uint32_t k = 0; k < from->vertex_count && greens; k++)
			greens[k] = leafy_about(&picture, part->vertices[(size_t)k * EARTH_VERTEX_FLOATS + 3],
				part->vertices[(size_t)k * EARTH_VERTEX_FLOATS + 4]);
		leafy[loaded->part_count - 1] = greens;
		uint32_t *const shades = picture.width > 0 && picture.height > 0 ?
			malloc((size_t)from->vertex_count * sizeof shades[0]) : NULL;
		for (uint32_t k = 0; k < from->vertex_count && shades; k++)
			shades[k] = shade_about(&picture, part->vertices[(size_t)k * EARTH_VERTEX_FLOATS + 3],
				part->vertices[(size_t)k * EARTH_VERTEX_FLOATS + 4]);
		shade[loaded->part_count - 1] = shades;
		const bool fits = image_fit_blocks(&picture, PICTURE_MOST);
		// With its halvings where the GPU can keep them, so that it doesn't glitter from further off.
		const uint32_t levels = fits ? image_dxt1_levels(picture.width, picture.height) : 0;
		part->blocks = fits ?
			malloc(image_dxt1_words(picture.width, picture.height, levels) * sizeof part->blocks[0]) : NULL;
		if (part->blocks && !image_to_dxt1_levels(&picture, levels, part->blocks)) {
			free(part->blocks);
			part->blocks = NULL;
		}
		if (part->blocks) {
			part->levels = levels;
			part->width = picture.width;
			part->height = picture.height;
		}
		image_free(&picture);
		*pictures_s += (float)(seconds_now() - start);
		if (!part->blocks) {
			(void)snprintf(why, EARTH_WHY_MAX, "%s", no_memory);
			return false;
		}
	}
	if (loaded->part_count == 0 || span.count == 0) {
		(void)snprintf(why, EARTH_WHY_MAX, "none of its parts can be drawn");
		return false;
	}
	loaded->reach = span.reach;
	loaded->mean_radius = (float)(span.radius_sum / span.count);
	loaded->highest = span.highest;
	// What of a mesh of a street or a few hangs in the air and touches nothing is left out, before anything
	// is made of the mesh.
	if (loaded->reach < GRID_REACH_MOST) {
		EarthAdriftPart adrift[EARTH_PARTS_MAX];
		for (uint32_t i = 0; i < loaded->part_count; i++)
			adrift[i] = (EarthAdriftPart){ loaded->parts[i].vertices, loaded->parts[i].vertex_count,
				loaded->parts[i].indices, loaded->parts[i].index_count, leafy[i] };
		const double start = seconds_now();
		loaded->adrift_looked = earth_adrift(loaded->origin, adrift, loaded->part_count, &loaded->adrift);
		loaded->adrift_s = (float)(seconds_now() - start);
		for (uint32_t i = 0; i < loaded->part_count && loaded->adrift_looked; i++)
			loaded->parts[i].index_count = adrift[i].index_count;
		loaded->triangles -= loaded->adrift_looked ? loaded->adrift.triangles : 0;
	}
	// A mesh of a street or a few has its heights kept as a grid, for the camera and the car to stand on.
	if (loaded->reach < GRID_REACH_MOST) {
		EarthGridPart parts[EARTH_PARTS_MAX];
		for (uint32_t i = 0; i < loaded->part_count; i++)
			parts[i] = (EarthGridPart){ loaded->parts[i].vertices, loaded->parts[i].vertex_count,
				loaded->parts[i].indices, loaded->parts[i].index_count };
		loaded->grid = malloc(sizeof *loaded->grid);
		if (loaded->grid)
			earth_grid_make(loaded->grid, loaded->origin, parts, loaded->part_count);
	}
	// What of the mesh is a tree's crown is said in its vertices, for the shaders to sway and to leaf.
	EarthFoliagePart foliage[EARTH_PARTS_MAX];
	for (uint32_t i = 0; i < loaded->part_count; i++)
		foliage[i] =
			(EarthFoliagePart){ loaded->parts[i].vertices, loaded->parts[i].vertex_count, leafy[i], shade[i] };
	loaded->leaves = earth_foliage(loaded->grid, loaded->origin, foliage, loaded->part_count);
	// And what of it is a low lump on the ground, a parked car, for the shaders to press flat on a road.
	earth_lumps(loaded->grid, loaded->origin, foliage, loaded->part_count, &loaded->lumps);
	// And the crowns again by themselves, for the leaves drawn about them.
	const double length = sqrt(loaded->origin[0] * loaded->origin[0] + loaded->origin[1] * loaded->origin[1] +
		loaded->origin[2] * loaded->origin[2]);
	const double up[3] = { loaded->origin[0] / length, loaded->origin[1] / length, loaded->origin[2] / length };
	for (uint32_t i = 0; i < loaded->part_count && loaded->leaves > 0 && length > 0.0; i++) {
		EarthLoadedPart *const part = &loaded->parts[i];
		if (earth_crown_make(part->vertices, part->vertex_count, part->indices, part->index_count, up, &part->crown))
			loaded->crown_triangles += part->crown.index_count / 3;
	}
	return true;
}

static bool make_mesh(const uint8_t *bytes, size_t size_bytes, EarthLoaded *loaded, float *pictures_s,
	char why[EARTH_WHY_MAX])
{
	uint8_t *leafy[EARTH_PARTS_MAX] = { NULL };
	uint32_t *shade[EARTH_PARTS_MAX] = { NULL };
	const bool made = make_parts(bytes, size_bytes, loaded, pictures_s, why, leafy, shade);
	for (uint32_t i = 0; i < EARTH_PARTS_MAX; i++) {
		free(leafy[i]);
		free(shade[i]);
	}
	return made;
}

// Fetches a file the view wants and makes it ready. The result is always something to queue.
static void load(CURL *curl, const EarthWant *want, EarthLoaded *loaded, char url[URL_MAX])
{
	memset(loaded, 0, sizeof *loaded);
	loaded->kind = EARTH_LOADED_FAILED;
	loaded->node = want->node;
	loaded->generation = want->generation;
	pthread_mutex_lock(&lock);
	const bool addressed = earth_address(url, URL_MAX, server, want->uri, session, key);
	pthread_mutex_unlock(&lock);
	char why[EARTH_WHY_MAX] = "its address is too long";
	HttpAnswer answer = { 0 };
	const double start = seconds_now();
	// A tile set is text, which Google sends gzipped at half its length or less; a mesh is mostly its JPEG.
	const bool answered = addressed && (want->content == EARTH_CONTENT_TILESET ?
		http_fetch_quick_packed(curl, url, FETCH_TIMEOUT_S, &answer) :
		http_fetch_quick(curl, url, FETCH_TIMEOUT_S, &answer));
	float pictures_s = 0.0f;
	bool made = false;
	if (answered && want->content == EARTH_CONTENT_TILESET) {
		made = earth_tree_create(&loaded->set, EARTH_SET_NODES_MAX, EARTH_SET_NAMES_BYTES) &&
			earth_tree_read(&loaded->set, (const char *)answer.bytes, answer.size_bytes);
		if (made)
			earth_tree_trim(&loaded->set);
		if (!made) {
			earth_tree_free(&loaded->set);
			(void)snprintf(why, sizeof why, "it is no tile set");
		}
	} else if (answered) {
		made = make_mesh(answer.bytes, answer.size_bytes, loaded, &pictures_s, why);
		if (!made)
			free_parts(loaded);
	}
	const float took = (float)(seconds_now() - start);
	if (made)
		loaded->kind = want->content == EARTH_CONTENT_TILESET ? EARTH_LOADED_SET : EARTH_LOADED_MESH;
	// A file Google no longer has is not asked for again. One it refuses may mean the session has ended.
	const bool refused = addressed && !answered &&
		(answer.http_status == 400 || answer.http_status == 401 || answer.http_status == 403);
	loaded->gone = addressed && !answered && answer.http_status == 404;

	pthread_mutex_lock(&lock);
	if (made) {
		counts.sets += loaded->kind == EARTH_LOADED_SET;
		counts.meshes += loaded->kind == EARTH_LOADED_MESH;
		counts.network_bytes += answer.size_bytes;
		if (took > counts.slowest_s) {
			counts.slowest_s = took;
			counts.slowest_pictures_s = pictures_s;
		}
		refusals = 0;
	} else if (!http_stopping()) {
		counts.failed++;
		refusals += refused;
		if (refused && refusals >= REFUSALS_BEFORE_NEW && session_open && time(NULL) - session_at >= SESSION_LEAST_S) {
			session_open = false;
			session_retry_at = 0;
		}
	}
	const bool log_first = made && loaded->kind == EARTH_LOADED_MESH && !first_mesh_logged;
	first_mesh_logged = first_mesh_logged || log_first;
	const bool log_failure = !made && !http_stopping() && failures_logged < FAILURES_LOGGED;
	failures_logged += log_failure;
	pthread_mutex_unlock(&lock);
	if (log_first) {
		app_log("earth: the first mesh took %.2f s, %.2f of them its pictures: %u bytes, %u parts, %u triangles, the "
			"first picture %ux%u, from \"%s\"", (double)took, (double)pictures_s, (unsigned)answer.size_bytes,
			(unsigned)loaded->part_count, (unsigned)loaded->triangles, (unsigned)loaded->parts[0].width,
			(unsigned)loaded->parts[0].height, loaded->copyright);
	}
	// Never the address: it holds the key and the session.
	if (log_failure)
		app_log("earth: a %s failed after %.1f s: %s", want->content == EARTH_CONTENT_TILESET ? "tile set" : "mesh",
			(double)took, answered || !addressed ? why : answer.error);
	free(answer.bytes);
}

// The most wanted file no thread is fetching, with the worker marked as fetching it; false if there is none or no
// room for what it would make.
static bool next_wanted(uint32_t worker, EarthWant *want)
{
	if (done_count + busy_count >= DONE_MAX)
		return false;
	for (uint32_t i = 0; i < wanted_count; i++) {
		bool taken = false;
		for (uint32_t k = 0; k < WORKERS; k++)
			taken = taken || (fetching[k].busy && fetching[k].node == wanted[i].node &&
				fetching[k].generation == wanted[i].generation);
		// What has arrived and not been taken is still on the list: the drawing thread hasn't seen it yet.
		for (uint32_t k = 0; k < done_count; k++)
			taken = taken || (done[k].node == wanted[i].node && done[k].generation == wanted[i].generation &&
				done[k].kind != EARTH_LOADED_ROOT);
		if (taken)
			continue;
		*want = wanted[i];
		fetching[worker].node = want->node;
		fetching[worker].generation = want->generation;
		fetching[worker].busy = true;
		busy_count++;
		return true;
	}
	return false;
}

static void *work(void *context)
{
	const uint32_t worker = (uint32_t)(uintptr_t)context;
	threads_move(worker, "an Earth thread");
	CURL *curl = NULL;
	// One want and one result at a time for each thread, off its stack: they are a few kilobytes.
	EarthWant *const want = malloc(sizeof *want);
	EarthLoaded *const loaded = malloc(sizeof *loaded);
	char *const url = malloc(URL_MAX);
	// A thread's first connection is a TLS handshake, which takes the console's processor a second or so: six at
	// once, while the maps were still being made ready, left four of them unanswered for so long that Google hung
	// up after 13 s. So the threads make their first one after another.
	bool first = worker > 0;
	while (want && loaded && url && !http_stopping()) {
		if (!http_online()) {
			(void)http_sleep(1);
			continue;
		}
		if (!curl)
			curl = http_open();
		pthread_mutex_lock(&lock);
		const bool open_now = curl && !session_open && !session_opening && time(NULL) >= session_retry_at;
		session_opening = session_opening || open_now;
		const bool wait_turn = first && session_open;
		const bool fetch = curl && session_open && !wait_turn && next_wanted(worker, want);
		pthread_mutex_unlock(&lock);
		if (open_now) {
			const bool opened = open_session(curl);
			pthread_mutex_lock(&lock);
			session_opening = false;
			if (!opened)
				session_retry_at = time(NULL) + SESSION_RETRY_S;
			pthread_mutex_unlock(&lock);
			continue;
		}
		if (wait_turn) {
			first = false;
			for (uint32_t waited = 0; waited < worker * FIRST_APART_MS && !http_stopping(); waited += IDLE_MS)
				nanosleep(&(struct timespec){ .tv_nsec = IDLE_MS * 1000 * 1000 }, NULL);
			continue;
		}
		if (!fetch) {
			nanosleep(&(struct timespec){ .tv_nsec = IDLE_MS * 1000 * 1000 }, NULL);
			continue;
		}
		load(curl, want, loaded, url);
		pthread_mutex_lock(&lock);
		fetching[worker].busy = false;
		busy_count--;
		// Its tile is where the tree has it now, which may not be where it was when asked for.
		loaded->node = fetching[worker].node;
		loaded->generation = fetching[worker].generation;
		// next_wanted left room for it.
		done[done_count++] = *loaded;
		pthread_mutex_unlock(&lock);
	}
	free(want);
	free(loaded);
	free(url);
	http_close(curl);
	pthread_mutex_lock(&lock);
	workers_ended++;
	pthread_mutex_unlock(&lock);
	return NULL;
}

void earth_loader_start(const char *with_token)
{
	pthread_mutex_lock(&lock);
	(void)snprintf(token, sizeof token, "%s", with_token);
	pthread_mutex_unlock(&lock);
	for (uint32_t i = 0; i < WORKERS; i++) {
		if (pthread_create(&threads[threads_started], NULL, work, (void *)(uintptr_t)i) != 0) {
			app_log("earth: pthread_create failed for thread %u", (unsigned)i);
			continue;
		}
		threads_started++;
	}
}

bool earth_loader_stop(void)
{
	bool ended = false;
	for (uint32_t ms = 0; ms <= STOP_WAIT_MS && !ended; ms += 10) {
		pthread_mutex_lock(&lock);
		ended = workers_ended == threads_started;
		pthread_mutex_unlock(&lock);
		if (!ended)
			nanosleep(&(struct timespec){ .tv_nsec = 10 * 1000 * 1000 }, NULL);
	}
	if (!ended) {
		app_log("earth: an Earth thread was still busy after %d ms, and is left to the exit", STOP_WAIT_MS);
		return false;
	}
	for (uint32_t i = 0; i < threads_started; i++)
		pthread_join(threads[i], NULL);
	threads_started = 0;
	for (uint32_t i = 0; i < done_count; i++)
		earth_loaded_free(&done[i]);
	done_count = 0;
	for (uint32_t i = 0; i < EARTH_LOGOS; i++)
		image_free(&logos[i]);
	// The token, the key and the session are not left in memory past their use.
	memset(token, 0, sizeof token);
	memset(key, 0, sizeof key);
	memset(session, 0, sizeof session);
	return true;
}

void earth_loader_moved(const uint32_t *remap, uint32_t count, uint32_t generation, uint32_t new_generation)
{
	pthread_mutex_lock(&lock);
	for (uint32_t i = 0; i < WORKERS; i++) {
		if (!fetching[i].busy || fetching[i].generation != generation || fetching[i].node >= count ||
			remap[fetching[i].node] == EARTH_NONE)
			continue;
		fetching[i].node = remap[fetching[i].node];
		fetching[i].generation = new_generation;
	}
	for (uint32_t i = 0; i < done_count; i++) {
		if (done[i].kind == EARTH_LOADED_ROOT || done[i].generation != generation || done[i].node >= count ||
			remap[done[i].node] == EARTH_NONE)
			continue;
		done[i].node = remap[done[i].node];
		done[i].generation = new_generation;
	}
	// The list is of the tree as it was: the next frame's takes its place.
	wanted_count = 0;
	pthread_mutex_unlock(&lock);
}

void earth_loader_want(const EarthWant *wants, uint32_t count)
{
	pthread_mutex_lock(&lock);
	wanted_count = count < EARTH_WANTS_MAX ? count : EARTH_WANTS_MAX;
	memcpy(wanted, wants, wanted_count * sizeof wanted[0]);
	pthread_mutex_unlock(&lock);
}

bool earth_loader_take(EarthLoaded *loaded)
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

void earth_loaded_free(EarthLoaded *loaded)
{
	free_parts(loaded);
	if (loaded->set.nodes || loaded->set.names)
		earth_tree_free(&loaded->set);
}

bool earth_loader_take_logo(uint32_t which, Image *logo)
{
	pthread_mutex_lock(&lock);
	const bool any = which < EARTH_LOGOS && logos[which].argb != NULL;
	if (any) {
		*logo = logos[which];
		memset(&logos[which], 0, sizeof logos[which]);
	}
	pthread_mutex_unlock(&lock);
	return any;
}

void earth_loader_credit(char found[EARTH_CREDIT_MAX])
{
	pthread_mutex_lock(&lock);
	memcpy(found, credit, sizeof credit);
	pthread_mutex_unlock(&lock);
}

void earth_loader_counts(EarthLoaderCounts *out)
{
	pthread_mutex_lock(&lock);
	*out = counts;
	out->busy = busy_count;
	pthread_mutex_unlock(&lock);
}
