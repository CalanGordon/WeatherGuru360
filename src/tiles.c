#include "tiles.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static const double PI = 3.14159265358979323846;
// A tile is split while one of its pixels would cover more than this many of the screen's.
static const double SPLIT_PIXELS = 1.2;
// A skirt hangs this far below its patch's edge, as a part of the tile's side: further than the land's height can
// differ between a patch and a coarser one beside it, whose grid has half as many vertices along the edge.
static const double SKIRT_PART = 0.03;
// The horizon is taken this much further than it is, so no patch at the limb is dropped a frame early.
static const double HORIZON_SLACK = 0.01;
// Toward the poles a tile's columns crowd together; there the split works from between its two scales, and never
// from less than this part of the tile's height.
static const double POLAR_LEAST = 0.03;
// Ground seen at a slant is squeezed on screen the way it slants. The sampler's anisotropic filter still shows most
// of what the other way holds, so the split gives up only the fourth root of the squeeze, and of no less than this
// cosine of the slant: about a level at the horizon, where the air hides it.
static const double SLANT_LEAST = 0.05;

typedef struct {
	double x;
	double y;
	double z;
} Point;

static Point point_at(double lat, double lon)
{
	const double c = cos(lat);
	return (Point){ c * sin(lon), sin(lat), c * cos(lon) };
}

static double point_dot(Point a, Point b)
{
	return a.x * b.x + a.y * b.y + a.z * b.z;
}

static Point point_sub(Point a, Point b)
{
	return (Point){ a.x - b.x, a.y - b.y, a.z - b.z };
}

static Point point_of(Vec3 v)
{
	return (Point){ v.x, v.y, v.z };
}

static double clamp(double value, double low, double high)
{
	return value < low ? low : value > high ? high : value;
}

double tile_span(uint32_t z)
{
	return PI / (double)(1u << z);
}

void tile_center(TileKey key, double *lat, double *lon)
{
	const double span = tile_span(tile_z(key));
	*lat = PI / 2.0 - ((double)tile_row(key) + 0.5) * span;
	*lon = -PI + ((double)tile_col(key) + 0.5) * span;
}

TileRect tile_rect_in(TileKey key, TileKey ancestor)
{
	const uint32_t levels = tile_z(key) - tile_z(ancestor);
	const float part = 1.0f / (float)(1u << levels);
	const uint32_t col = tile_col(key) - (tile_col(ancestor) << levels);
	const uint32_t row = tile_row(key) - (tile_row(ancestor) << levels);
	return (TileRect){ (float)col * part, (float)row * part, part, part };
}

TileRect tile_rect_in_map(TileKey key)
{
	const float w = 1.0f / (float)(2u << tile_z(key));
	const float h = 1.0f / (float)(1u << tile_z(key));
	return (TileRect){ (float)tile_col(key) * w, (float)tile_row(key) * h, w, h };
}

// One vertex: i across and j down the grid, hanging as a skirt or not.
static void grid_vertex(double span, uint32_t i, uint32_t j, bool skirt, float vertex[TILE_VERTEX_FLOATS])
{
	const double s = (double)i / TILE_SEGMENTS;
	const double t = (double)j / TILE_SEGMENTS;
	const double lat = (0.5 - t) * span;
	const double lon = (s - 0.5) * span;
	// The cosine less 1, as -2 sin^2 of half the angle: near 0 the plain difference would lose every digit.
	const double half_lat = sin(lat / 2.0);
	const double half_lon = sin(lon / 2.0);
	vertex[0] = (float)s;
	vertex[1] = (float)t;
	vertex[2] = skirt ? 1.0f : 0.0f;
	vertex[3] = (float)sin(lat);
	vertex[4] = (float)(-2.0 * half_lat * half_lat);
	vertex[5] = (float)sin(lon);
	vertex[6] = (float)(-2.0 * half_lon * half_lon);
}

void tile_grid_vertices(uint32_t z, float vertices[][TILE_VERTEX_FLOATS])
{
	const double span = tile_span(z);
	const uint32_t side = TILE_SEGMENTS + 1;
	for (uint32_t j = 0; j < side; j++)
		for (uint32_t i = 0; i < side; i++)
			grid_vertex(span, i, j, false, vertices[j * side + i]);
	float (*const skirts)[TILE_VERTEX_FLOATS] = vertices + TILE_GRID_VERTICES;
	for (uint32_t k = 0; k < side; k++) {
		grid_vertex(span, k, 0, true, skirts[k]);
		grid_vertex(span, k, TILE_SEGMENTS, true, skirts[side + k]);
		grid_vertex(span, 0, k, true, skirts[2 * side + k]);
		grid_vertex(span, TILE_SEGMENTS, k, true, skirts[3 * side + k]);
	}
}

void tile_grid_indices(uint16_t *indices)
{
	const uint32_t side = TILE_SEGMENTS + 1;
	uint16_t *next = indices;
	for (uint32_t j = 0; j < TILE_SEGMENTS; j++) {
		for (uint32_t i = 0; i < TILE_SEGMENTS; i++) {
			// Seen from outside with north up: a is the cell's top left, b its top right, c and d below them.
			const uint16_t a = (uint16_t)(j * side + i);
			const uint16_t b = (uint16_t)(a + 1);
			const uint16_t c = (uint16_t)(a + side);
			const uint16_t d = (uint16_t)(c + 1);
			*next++ = a;
			*next++ = c;
			*next++ = b;
			*next++ = b;
			*next++ = c;
			*next++ = d;
		}
	}
	// Each skirt joins an edge's vertices to the ones hanging below them; nothing culls, so either winding draws.
	for (uint32_t edge = 0; edge < 4; edge++) {
		for (uint32_t k = 0; k < TILE_SEGMENTS; k++) {
			const uint32_t on_edge[4] = { k, TILE_SEGMENTS * side + k, k * side, k * side + TILE_SEGMENTS };
			const uint32_t step = edge < 2 ? 1 : side;
			const uint16_t a = (uint16_t)on_edge[edge];
			const uint16_t b = (uint16_t)(on_edge[edge] + step);
			const uint16_t c = (uint16_t)(TILE_GRID_VERTICES + edge * side + k);
			const uint16_t d = (uint16_t)(c + 1);
			*next++ = a;
			*next++ = c;
			*next++ = b;
			*next++ = b;
			*next++ = c;
			*next++ = d;
		}
	}
}

void tile_place(TileKey key, Vec3 eye, TilePlace *place)
{
	const double exact[3] = { (double)eye.x, (double)eye.y, (double)eye.z };
	tile_place_exact(key, exact, place);
}

void tile_place_exact(TileKey key, const double eye[3], TilePlace *place)
{
	double lat = 0.0;
	double lon = 0.0;
	tile_center(key, &lat, &lon);
	const Point centre = point_at(lat, lon);
	place->centre_from_eye[0] = (float)(centre.x - eye[0]);
	place->centre_from_eye[1] = (float)(centre.y - eye[1]);
	place->centre_from_eye[2] = (float)(centre.z - eye[2]);
	place->skirt = (float)(tile_span(tile_z(key)) * SKIRT_PART);
	place->centre_trig[0] = (float)sin(lat);
	place->centre_trig[1] = (float)cos(lat);
	place->centre_trig[2] = (float)sin(lon);
	place->centre_trig[3] = (float)cos(lon);
}

Vec3 tile_vertex_from_eye(const TilePlace *place, const float vertex[TILE_VERTEX_FLOATS], float lift)
{
	// As src/shaders/tile.vert: the differences of the sines and cosines from the middle's, by the angle sum
	// formulas, and the position's difference from the middle's built from those, every term small.
	const float sin_lat = place->centre_trig[0];
	const float cos_lat = place->centre_trig[1];
	const float sin_lon = place->centre_trig[2];
	const float cos_lon = place->centre_trig[3];
	const float more_sin_lat = sin_lat * vertex[4] + cos_lat * vertex[3];
	const float more_cos_lat = cos_lat * vertex[4] - sin_lat * vertex[3];
	const float more_sin_lon = sin_lon * vertex[6] + cos_lon * vertex[5];
	const float more_cos_lon = cos_lon * vertex[6] - sin_lon * vertex[5];
	const Vec3 offset = {
		cos_lat * more_sin_lon + more_cos_lat * sin_lon + more_cos_lat * more_sin_lon,
		more_sin_lat,
		cos_lat * more_cos_lon + more_cos_lat * cos_lon + more_cos_lat * more_cos_lon,
	};
	const Vec3 centre = { cos_lat * sin_lon, sin_lat, cos_lat * cos_lon };
	const Vec3 normal = vec3_add(centre, offset);
	const Vec3 from_eye = { place->centre_from_eye[0], place->centre_from_eye[1], place->centre_from_eye[2] };
	return vec3_add(vec3_add(from_eye, offset), vec3_scale(normal, lift - vertex[2] * place->skirt));
}

// What choosing a view's tiles needs of the camera.
typedef struct {
	Point eye;
	Point eye_unit;
	Point forward;
	Point right;
	Point up;
	double eye_lat;
	double eye_lon;
	// The angle at the Earth's centre from under the camera to its horizon.
	double horizon;
	double tan_x;
	double tan_y;
	// How high the ground the camera looks at stands, and as high as any may, in Earth radii.
	double ground;
	double highest;
	TileHeights heights;
	void *context;
	uint32_t spared;
	// The angle a pixel covers, in radians.
	double pixel_angle;
	TileSeen *seen;
	uint32_t count;
	uint32_t max;
} Choice;

static Point point_scale(Point a, double by)
{
	return (Point){ a.x * by, a.y * by, a.z * by };
}

// Whether any of a tile might show, its ground between `low` and `high` above the sphere: it is this side of the
// horizon, and a ball that holds it at all those heights meets the view's pyramid. `centre` and `radius` are of
// the ball that holds it on the sphere.
static bool tile_shows(const Choice *choice, Point centre, double radius, double low, double high)
{
	const double from_under = acos(clamp(point_dot(centre, choice->eye_unit), -1.0, 1.0));
	const double reach = 2.0 * asin(clamp(radius / 2.0, 0.0, 1.0));
	// Land that stands high shows from past the horizon the sea has.
	const double past = acos(1.0 / (1.0 + high));
	if (from_under - reach > choice->horizon + past + HORIZON_SLACK)
		return false;
	const double held = radius * (1.0 + high) + (high - low) / 2.0;
	const Point from_eye = point_sub(point_scale(centre, 1.0 + (low + high) / 2.0), choice->eye);
	const double ahead = point_dot(from_eye, choice->forward);
	const double across = point_dot(from_eye, choice->right);
	const double above = point_dot(from_eye, choice->up);
	if (ahead < -held)
		return false;
	const double side = sqrt(1.0 + choice->tan_x * choice->tan_x);
	const double top = sqrt(1.0 + choice->tan_y * choice->tan_y);
	return (fabs(across) - ahead * choice->tan_x) / side <= held &&
		(fabs(above) - ahead * choice->tan_y) / top <= held;
}

// The ball about a tile's middle that holds it on the sphere: its corners are its furthest points.
static double tile_ball(uint32_t z, uint32_t row, uint32_t col, Point *centre)
{
	const double span = tile_span(z);
	const double lat_top = PI / 2.0 - (double)row * span;
	const double lon_left = -PI + (double)col * span;
	*centre = point_at(lat_top - span / 2.0, lon_left + span / 2.0);
	double radius = 0.0;
	for (uint32_t corner = 0; corner < 4; corner++) {
		const Point at = point_at(corner < 2 ? lat_top : lat_top - span, corner % 2 ? lon_left + span : lon_left);
		const Point off = point_sub(at, *centre);
		radius = fmax(radius, sqrt(point_dot(off, off)));
	}
	return radius * 1.02;
}
static void visit(Choice *choice, uint32_t z, uint32_t row, uint32_t col)
{
	const double span = tile_span(z);
	const double lat_top = PI / 2.0 - (double)row * span;
	const double lat_bottom = lat_top - span;
	const double lon_left = -PI + (double)col * span;
	const double lon_centre = lon_left + span / 2.0;

	// The ground of the tile nearest the camera: under the camera if that is in the tile, else on its edge.
	double lon_off = choice->eye_lon - lon_centre;
	lon_off -= 2.0 * PI * floor((lon_off + PI) / (2.0 * PI));
	const Point nearest =
		point_at(clamp(choice->eye_lat, lat_bottom, lat_top), lon_centre + clamp(lon_off, -span / 2.0, span / 2.0));
	// How far that is, at the height the ground the camera looks at has.
	const Point to_nearest = point_sub(point_scale(nearest, 1.0 + choice->ground), choice->eye);
	const double distance = sqrt(point_dot(to_nearest, to_nearest));

	if (z >= TILE_Z_MIN) {
		Point centre;
		const double radius = tile_ball(z, row, col, &centre);
		if (!tile_shows(choice, centre, radius, 0.0, choice->highest))
			return;
		const double least_lat = lat_bottom < 0.0 && lat_top > 0.0 ? 0.0 : fmin(fabs(lat_top), fabs(lat_bottom));
		const double polar = sqrt(fmax(cos(least_lat), POLAR_LEAST));
		// The cosine of the angle between the ground's own up, at its nearest, and the way to the camera from there.
		const double slant = fmax(-point_dot(to_nearest, nearest) / distance, SLANT_LEAST);
		const bool fine_enough =
			span * polar * sqrt(sqrt(slant)) <= SPLIT_PIXELS * TILE_PIXELS * distance * choice->pixel_angle;
		// Splitting adds three patches; one that can't be split for want of room is drawn as it is.
		if (z == TILE_Z_MAX || fine_enough || choice->count + 4 > choice->max) {
			// It was kept for land as high as any; if its own is known and doesn't reach the view, it goes.
			float low = 0.0f;
			float high = 0.0f;
			if (choice->heights && choice->heights(choice->context, tile_key(z, row, col), &low, &high) &&
				!tile_shows(choice, centre, radius, low, high)) {
				choice->spared++;
				return;
			}
			if (choice->count < choice->max)
				choice->seen[choice->count++] = (TileSeen){ tile_key(z, row, col), (float)distance };
			return;
		}
	}
	for (uint32_t child = 0; child < 4; child++)
		visit(choice, z + 1, row * 2 + child / 2, col * 2 + child % 2);
}

// What choosing needs of a camera, for a frame screen_height pixels high.
static Choice choice_of(const Camera *camera, float screen_height)
{
	Choice choice = {
		.eye = { camera->eye_exact[0], camera->eye_exact[1], camera->eye_exact[2] },
		.forward = point_of(camera->forward),
		.right = point_of(camera->right),
		.up = point_of(camera->up),
		.tan_x = camera->tan_half_fov_x,
		.tan_y = camera->tan_half_fov_y,
		.ground = camera->ground,
		.pixel_angle = 2.0 * (double)camera->tan_half_fov_y / (double)screen_height,
	};
	const double distance = sqrt(point_dot(choice.eye, choice.eye));
	choice.eye_unit = (Point){ choice.eye.x / distance, choice.eye.y / distance, choice.eye.z / distance };
	choice.eye_lat = asin(clamp(choice.eye_unit.y, -1.0, 1.0));
	choice.eye_lon = atan2(choice.eye_unit.x, choice.eye_unit.z);
	choice.horizon = acos(clamp(1.0 / distance, -1.0, 1.0));
	return choice;
}

uint32_t tiles_select(const Camera *camera, float screen_height, float highest, TileHeights heights, void *context,
	TileSeen *seen, uint32_t max, uint32_t *spared)
{
	Choice choice = choice_of(camera, screen_height);
	choice.highest = highest;
	choice.heights = heights;
	choice.context = context;
	choice.seen = seen;
	choice.max = max;
	visit(&choice, 0, 0, 0);
	visit(&choice, 0, 0, 1);
	if (spared)
		*spared = choice.spared;
	return choice.count;
}

static uint32_t table_start(TileKey key)
{
	return (key * 2654435761u) >> 22;
}

static void table_put(TileCache *cache, TileKey key, int32_t slot)
{
	uint32_t at = table_start(key);
	while (cache->table[at] >= 0)
		at = (at + 1) % TILE_TABLE;
	cache->table[at] = (int16_t)slot;
}

void tile_cache_init(TileCache *cache)
{
	memset(cache, 0, sizeof *cache);
	for (uint32_t i = 0; i < TILE_SLOTS; i++)
		cache->slots[i].key = TILE_NONE;
	for (uint32_t i = 0; i < TILE_TABLE; i++)
		cache->table[i] = -1;
}

int32_t tile_cache_find(const TileCache *cache, TileKey key)
{
	for (uint32_t at = table_start(key); cache->table[at] >= 0; at = (at + 1) % TILE_TABLE)
		if (cache->slots[cache->table[at]].key == key)
			return cache->table[at];
	return -1;
}

int32_t tile_cache_take(TileCache *cache, TileKey key, uint32_t frame, float seconds)
{
	if (tile_cache_find(cache, key) >= 0)
		return -1;
	int32_t slot = -1;
	for (uint32_t i = 0; i < TILE_SLOTS; i++) {
		if (cache->slots[i].key == TILE_NONE) {
			slot = (int32_t)i;
			break;
		}
		if (slot < 0 || cache->slots[i].used_frame < cache->slots[slot].used_frame)
			slot = (int32_t)i;
	}
	if (cache->slots[slot].key != TILE_NONE) {
		if (cache->slots[slot].used_frame + TILE_KEEP_FRAMES > frame)
			return -1;
		// The table has no way to forget one tile, so it is made again without it.
		cache->slots[slot].key = TILE_NONE;
		cache->held--;
		for (uint32_t i = 0; i < TILE_TABLE; i++)
			cache->table[i] = -1;
		for (uint32_t i = 0; i < TILE_SLOTS; i++)
			if (cache->slots[i].key != TILE_NONE)
				table_put(cache, cache->slots[i].key, (int32_t)i);
	}
	// New tiles count as drawn now, so the next arrivals don't take their slots before they are ever shown.
	cache->slots[slot] = (TileSlot){ .key = key, .used_frame = frame, .ready_seconds = seconds };
	cache->held++;
	table_put(cache, key, slot);
	return slot;
}

// The slot of the nearest held tile at or above a tile, from level `from` up, or -1.
static int32_t held_above(const TileCache *cache, TileKey key, uint32_t from)
{
	while (tile_z(key) > from)
		key = tile_parent(key);
	for (;; key = tile_parent(key)) {
		const int32_t slot = tile_cache_find(cache, key);
		if (slot >= 0 || tile_z(key) <= TILE_Z_MIN)
			return slot;
	}
}

void tiles_plan(TileCache *cache, const TileSeen *seen, uint32_t count, uint32_t frame, float seconds, bool plain,
	TilePatch *patches, TileKey *wanted, uint32_t *wanted_count)
{
	// How blurred each wanted tile's patch shows, in levels, and how far it is, kept in step with `wanted`.
	int32_t blur[TILE_WANTED_MAX] = { 0 };
	float distance[TILE_WANTED_MAX] = { 0 };
	uint32_t wanting = 0;
	for (uint32_t i = 0; i < count; i++) {
		const TileKey key = seen[i].key;
		TilePatch *const patch = &patches[i];
		*patch = (TilePatch){ .key = key, .own = -1, .under = -1, .fade = 1.0f };
		if (plain)
			continue;
		patch->own = held_above(cache, key, tile_z(key));
		patch->under = patch->own;
		if (patch->own >= 0) {
			TileSlot *const own = &cache->slots[patch->own];
			own->used_frame = frame;
			const float age = seconds - own->ready_seconds;
			if (age < TILE_FADE_SECONDS) {
				patch->fade = age < 0.0f ? 0.0f : age / TILE_FADE_SECONDS;
				patch->under = tile_z(own->key) > TILE_Z_MIN ? held_above(cache, tile_parent(own->key), TILE_Z_MAX) : -1;
				if (patch->under >= 0)
					cache->slots[patch->under].used_frame = frame;
			}
		}
		if (patch->own >= 0 && cache->slots[patch->own].key == key)
			continue;

		// This tile is wanted: it goes in among the others by how blurred its patch shows, then by how near it is.
		const int32_t shown_z = patch->own >= 0 ? (int32_t)tile_z(cache->slots[patch->own].key) : TILE_MAP_Z;
		const int32_t blurred = (int32_t)tile_z(key) - shown_z;
		uint32_t at = wanting;
		while (at > 0 && (blur[at - 1] < blurred || (blur[at - 1] == blurred && distance[at - 1] > seen[i].distance)))
			at--;
		if (at >= TILE_WANTED_MAX)
			continue;
		const uint32_t last = wanting < TILE_WANTED_MAX ? wanting : TILE_WANTED_MAX - 1;
		for (uint32_t move = last; move > at; move--) {
			wanted[move] = wanted[move - 1];
			blur[move] = blur[move - 1];
			distance[move] = distance[move - 1];
		}
		wanted[at] = key;
		blur[at] = blurred;
		distance[at] = seen[i].distance;
		if (wanting < TILE_WANTED_MAX)
			wanting++;
	}
	*wanted_count = wanting;
}

void tile_url(TileKey key, char url[TILE_NAME_MAX])
{
	(void)snprintf(url, TILE_NAME_MAX, "https://tiles.maps.eox.at/wmts/1.0.0/s2cloudless/default/WGS84/%u/%u/%u.jpg",
		(unsigned)tile_z(key), (unsigned)tile_row(key), (unsigned)tile_col(key));
}

void tile_cache_folder(TileKey key, char path[TILE_NAME_MAX])
{
	(void)snprintf(path, TILE_NAME_MAX, "game:/cache/s2/%u/%u/%u", (unsigned)tile_z(key),
		(unsigned)(tile_row(key) / TILE_FOLDER_SIDE), (unsigned)(tile_col(key) / TILE_FOLDER_SIDE));
}

void tile_cache_path(TileKey key, char path[TILE_NAME_MAX])
{
	(void)snprintf(path, TILE_NAME_MAX, "game:/cache/s2/%u/%u/%u/%u_%u.jpg", (unsigned)tile_z(key),
		(unsigned)(tile_row(key) / TILE_FOLDER_SIDE), (unsigned)(tile_col(key) / TILE_FOLDER_SIDE),
		(unsigned)(tile_row(key) % TILE_FOLDER_SIDE), (unsigned)(tile_col(key) % TILE_FOLDER_SIDE));
}
