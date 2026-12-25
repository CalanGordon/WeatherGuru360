// Checks of the code that needs no console: the camera, the sun, the stars, the ground's tiles, the pictures and
// the forecast. The build workflow compiles and runs this on GitHub's machine before it builds the app, so a globe
// drawn mirrored, a sun on the wrong side, a view with a hole in its tiles, a map that doesn't decode or a forecast
// read the wrong way round stops the build and never reaches the console.
//
//   cc -std=gnu17 -isystem third_party/stb tests/host_test.c src/app_log.c src/camera.c src/files.c src/forecast.c
//     src/gzip.c src/image.c src/mesh.c src/sun.c src/tiles.c stb_impl.o -lm -pthread
// It reads the maps from assets/ and the samples from tests/, so it runs from the repository's root.

#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../src/aircraft.h"
#include "../src/cams.h"
#include "../src/app_log.h"
#include "../src/atlas.h"
#include "../src/camera.h"
#include "../src/car.h"
#include "../src/city.h"
#include "../src/cloudcast.h"
#include "../src/clouds.h"
#include "../src/earth.h"
#include "../src/files.h"
#include "../src/fleet.h"
#include "../src/forecast.h"
#include "../src/guard.h"
#include "../src/hangar.h"
#include "../src/roadbed.h"
#include "../src/roads.h"
#include "../src/sound.h"
#include "../src/gzip.h"
#include "../src/image.h"
#include "../src/json.h"
#include "../src/leaves.h"
#include "../src/mesh.h"
#include "../src/minimap.h"
#include "../src/motor.h"
#include "../src/street.h"
#include "../src/sun.h"
#include "../src/terrain.h"
#include "../src/tiles.h"
#include "../src/traffic.h"
#include "../src/vecmath.h"

static uint32_t failed;

static void check(const char *name, bool passed)
{
	app_check(name, passed);
	failed += !passed;
}

static bool near(float value, float wanted, float slack)
{
	return fabsf(value - wanted) <= slack;
}

// UTC from a date and time, without the time zone mktime would apply.
static time_t utc_time(int year, int month, int day, int hour)
{
	struct tm tm = { .tm_year = year - 1900, .tm_mon = month - 1, .tm_mday = day, .tm_hour = hour };
	return timegm(&tm);
}

static void check_axes(void)
{
	const Vec3 origin = sphere_point(0.0f, 0.0f);
	const Vec3 east = sphere_point(0.0f, 90.0f * APP_DEGREES);
	const Vec3 pole = sphere_point(90.0f * APP_DEGREES, 0.0f);
	check("axes: latitude 0, longitude 0 is +z", near(origin.z, 1.0f, 1e-6f) && near(origin.x, 0.0f, 1e-6f));
	check("axes: longitude 90 east is +x", near(east.x, 1.0f, 1e-6f) && near(east.z, 0.0f, 1e-6f));
	check("axes: the north pole is +y", near(pole.y, 1.0f, 1e-6f));
}

static void check_camera(void)
{
	const float width = 1280.0f;
	const float height = 720.0f;
	Camera camera = { .lat = 20.0f * APP_DEGREES, .lon = -40.0f * APP_DEGREES, .altitude = 2.0f };
	camera_update(&camera, width / height);
	float x = 0.0f;
	float y = 0.0f;

	bool seen = camera_project(&camera, sphere_point(camera.lat, camera.lon), width, height, &x, &y);
	check("camera: the place it looks at is the frame's centre",
		seen && near(x, width / 2.0f, 0.5f) && near(y, height / 2.0f, 0.5f));

	seen = camera_project(&camera, sphere_point(camera.lat, camera.lon + 10.0f * APP_DEGREES), width, height, &x, &y);
	check("camera: a place to the east is right of the centre", seen && x > width / 2.0f + 20.0f);
	seen = camera_project(&camera, sphere_point(camera.lat + 10.0f * APP_DEGREES, camera.lon), width, height, &x, &y);
	check("camera: a place to the north is above the centre",
		seen && y < height / 2.0f - 20.0f && near(x, width / 2.0f, 0.5f));

	// The globe's edge as the camera sees it is where a ray from the eye grazes the sphere, an angle asin(1 / d) off
	// the way it looks; that is inside the frame at this height, and the same in pixels as a point of the limb.
	const float distance = 1.0f + camera.altitude;
	const float limb = asinf(1.0f / distance);
	const float limb_pixels = tanf(limb) / camera.tan_half_fov_y * height / 2.0f;
	const Vec3 to_limb = vec3_add(vec3_scale(camera.forward, cosf(limb)), vec3_scale(camera.up, sinf(limb)));
	const Vec3 limb_point = vec3_add(camera.eye, vec3_scale(to_limb, sqrtf(distance * distance - 1.0f)));
	seen = camera_project(&camera, limb_point, width, height, &x, &y);
	check("camera: the limb lands where the field of view puts it",
		seen && near(height / 2.0f - y, limb_pixels, 0.5f) && limb_pixels < height / 2.0f);
	check("camera: the limb's point is on the globe", near(sqrtf(vec3_dot(limb_point, limb_point)), 1.0f, 1e-4f));

	// Depth runs from 0 at the near plane to 1 at the far one, and all the ground the camera can see lies between, at
	// every height: from the place it looks at to the limb.
	bool depths = true;
	for (float altitude = CAMERA_ALTITUDE_MIN; altitude <= CAMERA_ALTITUDE_MAX; altitude *= 1.5f) {
		camera.altitude = altitude;
		camera_update(&camera, width / height);
		const float *const m = camera.view_projection.m;
		const float far_off = 1.0f + altitude;
		const float edge = asinf(1.0f / far_off);
		const Vec3 to_edge = vec3_add(vec3_scale(camera.forward, cosf(edge)), vec3_scale(camera.up, sinf(edge)));
		const Vec3 points[2] = {
			sphere_point(camera.lat, camera.lon),
			vec3_add(camera.eye, vec3_scale(to_edge, sqrtf(far_off * far_off - 1.0f))),
		};
		for (int i = 0; i < 2; i++) {
			const Vec3 p = points[i];
			const float z = m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14];
			const float w = m[3] * p.x + m[7] * p.y + m[11] * p.z + m[15];
			depths = depths && w > 0.0f && z / w > 0.0f && z / w < 1.0f;
		}
	}
	check("camera: the ground it sees, from below it to the limb, lies between the near and far planes", depths);

	// Tipped up 60 degrees and turned to face east: the place it looks at stays at the centre, the camera hangs
	// behind it, and east is up the frame with north to its left.
	Camera tipped = {
		.lat = 20.0f * APP_DEGREES,
		.lon = -40.0f * APP_DEGREES,
		.altitude = 0.4f,
		.tilt = 60.0f * APP_DEGREES,
		.heading = 90.0f * APP_DEGREES,
	};
	camera_update(&tipped, width / height);
	seen = camera_project(&tipped, sphere_point(tipped.lat, tipped.lon), width, height, &x, &y);
	check("camera: tipped and turned, the place it looks at is still the frame's centre",
		seen && near(x, width / 2.0f, 0.5f) && near(y, height / 2.0f, 0.5f));
	seen = camera_project(&tipped, sphere_point(tipped.lat, tipped.lon + 3.0f * APP_DEGREES), width, height, &x, &y);
	const bool east_up = seen && y < height / 2.0f - 20.0f && near(x, width / 2.0f, 2.0f);
	seen = camera_project(&tipped, sphere_point(tipped.lat + 3.0f * APP_DEGREES, tipped.lon), width, height, &x, &y);
	check("camera: facing east, east is up the frame and north to its left", east_up && seen && x < width / 2.0f - 20.0f);
	check("camera: its height is how far it is above the ground, less than how far from the place it looks at",
		near(tipped.height, sqrtf(vec3_dot(tipped.eye, tipped.eye)) - 1.0f, 1e-5f) && tipped.height > 0.0f &&
			tipped.height < tipped.altitude);
	// Close to the ground the camera moves a few centimetres a frame, less than a float of its position can tell
	// apart: its exact position follows each step, by the step's length.
	Camera low = { .lat = 48.2 * (double)APP_DEGREES, .lon = 16.4 * (double)APP_DEGREES,
		.altitude = CAMERA_ALTITUDE_MIN, .tilt = 70.0f * APP_DEGREES };
	camera_update(&low, width / height);
	const double step = 5e-9;
	bool followed = fabs(low.eye_exact[0] - (double)low.eye.x) < 1e-7 &&
		fabs(low.eye_exact[1] - (double)low.eye.y) < 1e-7 && fabs(low.eye_exact[2] - (double)low.eye.z) < 1e-7;
	for (uint32_t i = 0; i < 8; i++) {
		const double before[3] = { low.eye_exact[0], low.eye_exact[1], low.eye_exact[2] };
		low.lat += step;
		camera_update(&low, width / height);
		const double moved = sqrt((low.eye_exact[0] - before[0]) * (low.eye_exact[0] - before[0]) +
			(low.eye_exact[1] - before[1]) * (low.eye_exact[1] - before[1]) +
			(low.eye_exact[2] - before[2]) * (low.eye_exact[2] - before[2]));
		followed = followed && fabs(moved - step) < step * 0.02;
	}
	check("camera: close to the ground its exact position moves by each step of 3 cm, which a float can't hold",
		followed);
	// Right-handed: right across up points back along the view.
	check("camera: its axes are unit vectors at right angles",
		near(vec3_dot(tipped.forward, tipped.forward), 1.0f, 1e-5f) &&
			near(vec3_dot(tipped.right, tipped.right), 1.0f, 1e-5f) && near(vec3_dot(tipped.up, tipped.up), 1.0f, 1e-5f) &&
			near(vec3_dot(tipped.forward, tipped.right), 0.0f, 1e-5f) &&
			near(vec3_dot(tipped.forward, tipped.up), 0.0f, 1e-5f) &&
			near(vec3_dot(vec3_cross(tipped.right, tipped.up), tipped.forward), -1.0f, 1e-5f));

	// The air is drawn from the same axes: the ray through the frame's top right corner.
	camera.altitude = 2.0f;
	camera_update(&camera, width / height);
	const Vec3 corner_ray = vec3_add(camera.forward, vec3_add(vec3_scale(camera.right, camera.tan_half_fov_x),
		vec3_scale(camera.up, camera.tan_half_fov_y)));
	seen = camera_project(&camera, vec3_add(camera.eye, corner_ray), width, height, &x, &y);
	check("camera: the ray through the top right corner lands there", seen && near(x, width, 0.5f) && near(y, 0.0f, 0.5f));
}

static void check_sun(void)
{
	float lat = 0.0f;
	float lon = 0.0f;
	sun_subsolar_point(utc_time(2026, 6, 21, 12), &lat, &lon);
	check("sun: at the June solstice, noon UTC, it is over the Tropic of Cancer near Greenwich",
		near(lat / APP_DEGREES, 23.44f, 0.3f) && near(lon / APP_DEGREES, 0.4f, 1.0f));
	sun_subsolar_point(utc_time(2026, 12, 21, 12), &lat, &lon);
	check("sun: at the December solstice it is over the Tropic of Capricorn",
		near(lat / APP_DEGREES, -23.44f, 0.3f) && near(lon / APP_DEGREES, -0.5f, 1.0f));
	sun_subsolar_point(utc_time(2026, 3, 20, 18), &lat, &lon);
	check("sun: at the March equinox, 18:00 UTC, it is over the equator near 90 west",
		near(lat / APP_DEGREES, 0.0f, 0.6f) && near(lon / APP_DEGREES, -88.2f, 1.5f));
	sun_subsolar_point(utc_time(2026, 11, 3, 0), &lat, &lon);
	// The equation of time is at its most, about 16.4 minutes, so the sun is 4.1 degrees ahead of the clock's.
	check("sun: in early November it runs 16 minutes ahead of the clock", near(lon / APP_DEGREES, 180.0f - 4.1f, 0.5f));
	const Vec3 direction = sun_direction(utc_time(2026, 6, 21, 12));
	check("sun: its direction is a unit vector toward that place",
		near(sqrtf(vec3_dot(direction, direction)), 1.0f, 1e-5f) && direction.z > 0.9f && direction.y > 0.39f);
}

static void check_stars(void)
{
	float (*const stars)[STAR_VERTEX_FLOATS] = malloc(sizeof(float[STARS][STAR_VERTEX_FLOATS]));
	if (!stars) {
		check("stars: memory", false);
		return;
	}
	mesh_stars(stars);
	bool unit = true;
	bool sized = true;
	uint32_t bright = 0;
	for (uint32_t i = 0; i < STARS; i++) {
		const float *const v = stars[i];
		unit = unit && near(v[0] * v[0] + v[1] * v[1] + v[2] * v[2], 1.0f, 1e-4f);
		sized = sized && v[6] >= 1.0f && v[6] <= 3.0f && v[3] > 0.0f && v[3] <= 1.0f && v[5] > 0.0f && v[5] <= 1.0f;
		bright += v[4] > 0.5f;
	}
	check("stars: each is a direction, with a colour and a width of 1 to 3 pixels", unit && sized);
	check("stars: few are bright", bright > STARS / 50 && bright < STARS / 4);
	free(stars);
}

static const double PI_D = 3.14159265358979323846;

// A point of the unit sphere, in doubles: what the tiles' arithmetic in floats is held to.
typedef struct {
	double x;
	double y;
	double z;
} Spot;

static Spot spot_at(double lat, double lon)
{
	const double c = cos(lat);
	return (Spot){ c * sin(lon), sin(lat), c * cos(lon) };
}

static void check_tile_keys(void)
{
	const TileKey deep = tile_key(TILE_Z_MAX, 8191, 16383);
	check("tiles: a key keeps its level, row and column, to the last tile of the finest level",
		tile_z(deep) == TILE_Z_MAX && tile_row(deep) == 8191 && tile_col(deep) == 16383 && deep != TILE_NONE &&
			tile_z(TILE_NONE) > TILE_Z_MAX);
	const TileKey parent = tile_parent(deep);
	check("tiles: a tile's parent is the tile over it a level up",
		tile_z(parent) == TILE_Z_MAX - 1 && tile_row(parent) == 4095 && tile_col(parent) == 8191);

	const TileRect self = tile_rect_in(deep, deep);
	const TileRect in_parent = tile_rect_in(deep, parent);
	check("tiles: a tile fills its own texture, and a quarter of its parent's",
		self.x == 0.0f && self.y == 0.0f && self.w == 1.0f && self.h == 1.0f && in_parent.x == 0.5f &&
			in_parent.y == 0.5f && in_parent.w == 0.5f && in_parent.h == 0.5f);
	// Row 13 of level 5 is the second of the four rows under level 3's row 3, and column 22 the third under column 5.
	const TileRect in_far = tile_rect_in(tile_key(5, 13, 22), tile_key(3, 3, 5));
	check("tiles: a tile two levels down is a sixteenth of the texture, at its place in it",
		in_far.x == 0.5f && in_far.y == 0.25f && in_far.w == 0.25f && in_far.h == 0.25f);

	const TileKey tile = tile_key(4, 5, 20);
	const TileRect in_map = tile_rect_in_map(tile);
	double lat = 0.0;
	double lon = 0.0;
	tile_center(tile, &lat, &lon);
	// A map of the whole Earth has longitude across it from 180 west and latitude down it from the north pole.
	const float u = (float)((lon + PI_D) / (2.0 * PI_D));
	const float v = (float)((PI_D / 2.0 - lat) / PI_D);
	check("tiles: a tile's place in a map of the whole Earth is its longitudes and latitudes",
		near(in_map.x + in_map.w / 2.0f, u, 1e-6f) && near(in_map.y + in_map.h / 2.0f, v, 1e-6f) &&
			near(in_map.w, 1.0f / 32.0f, 1e-7f) && near(in_map.h, 1.0f / 16.0f, 1e-7f));

	char url[TILE_NAME_MAX];
	char path[TILE_NAME_MAX];
	char folder[TILE_NAME_MAX];
	tile_url(deep, url);
	tile_cache_path(deep, path);
	tile_cache_folder(deep, folder);
	check("tiles: a tile's address at EOX is its level, row and column",
		strcmp(url, "https://tiles.maps.eox.at/wmts/1.0.0/s2cloudless/default/WGS84/13/8191/16383.jpg") == 0);
	check("tiles: its file in the cache is in a folder of 64 rows and columns",
		strcmp(path, "game:/cache/s2/13/127/255/63_63.jpg") == 0 && strcmp(folder, "game:/cache/s2/13/127/255") == 0);
}

// The furthest any vertex of a tile's patch, as the vertex shader's arithmetic places it from the camera, lies from
// where the sphere has it; the skirts' lower edges hang below the sphere by the skirt's depth.
static double patch_error(TileKey key, Vec3 eye, float lift)
{
	static float vertices[TILE_VERTICES][TILE_VERTEX_FLOATS];
	tile_grid_vertices(tile_z(key), vertices);
	TilePlace place;
	tile_place(key, eye, &place);
	const double span = tile_span(tile_z(key));
	double lat = 0.0;
	double lon = 0.0;
	tile_center(key, &lat, &lon);
	double worst = 0.0;
	for (uint32_t i = 0; i < TILE_VERTICES; i++) {
		const float *const vertex = vertices[i];
		const Spot spot = spot_at(lat + (0.5 - (double)vertex[1]) * span, lon + ((double)vertex[0] - 0.5) * span);
		const double hang = 1.0 + (double)lift - (double)vertex[2] * (double)place.skirt;
		const Vec3 got = tile_vertex_from_eye(&place, vertex, lift);
		worst = fmax(worst, fabs(spot.x * hang - (double)eye.x - (double)got.x));
		worst = fmax(worst, fabs(spot.y * hang - (double)eye.y - (double)got.y));
		worst = fmax(worst, fabs(spot.z * hang - (double)eye.z - (double)got.z));
	}
	return worst;
}

static void check_tile_patches(void)
{
	// A tile of the coarsest level from far off, one at the pole, and one of the finest from 10 km above it: Vienna's.
	const TileKey coarse = tile_key(TILE_Z_MIN, 1, 3);
	const TileKey polar = tile_key(3, 0, 9);
	const TileKey fine = tile_key(TILE_Z_MAX, 1902, 8938);
	const Vec3 far_eye = vec3_scale(sphere_point(18.0f * APP_DEGREES, -40.0f * APP_DEGREES), 3.3f);
	double lat = 0.0;
	double lon = 0.0;
	tile_center(fine, &lat, &lon);
	const Vec3 low_eye = vec3_scale(sphere_point((float)lat, (float)lon), 1.0f + CAMERA_ALTITUDE_MIN);
	const double coarse_error = patch_error(coarse, far_eye, 0.0f);
	const double polar_error = patch_error(polar, far_eye, 0.0f);
	const double fine_error = patch_error(fine, low_eye, 0.0f);
	// The same on land 3 km high, the camera 300 m above that.
	const float high = 0.00047f;
	const Vec3 high_eye = vec3_scale(sphere_point((float)lat, (float)lon), 1.0f + high + CAMERA_ALTITUDE_MIN);
	const double high_error = patch_error(fine, high_eye, high);
	app_log("tiles: a patch's vertices are off the sphere by at most %.1e from far, %.1e at the pole, %.1e from 300 m",
		coarse_error, polar_error, fine_error);
	check("tiles: a coarse patch's vertices are on the sphere where the tile is", coarse_error < 3e-6);
	check("tiles: a patch at the pole is too", polar_error < 3e-6);
	// A radius is 6,371 km, so this is 13 mm: a position on the whole sphere in floats would be out by half a metre.
	check("tiles: from 300 m up, a patch's vertices are right to a couple of centimetres", fine_error < 2e-9);
	check("tiles: and on land 3 km high they stand that high, right to a few centimetres", high_error < 1e-8);

	static float vertices[TILE_VERTICES][TILE_VERTEX_FLOATS];
	static uint16_t indices[TILE_INDICES];
	tile_grid_vertices(tile_z(coarse), vertices);
	tile_grid_indices(indices);
	TilePlace place;
	tile_place(coarse, far_eye, &place);
	bool in_range = true;
	for (uint32_t i = 0; i < TILE_INDICES; i++)
		in_range = in_range && indices[i] < TILE_VERTICES;
	check("tiles: every index of a patch names a vertex", in_range);
	bool outward = in_range;
	for (uint32_t i = 0; i < TILE_SEGMENTS * TILE_SEGMENTS * 6 && outward; i += 3) {
		const Vec3 a = vec3_add(tile_vertex_from_eye(&place, vertices[indices[i]], 0.0f), far_eye);
		const Vec3 b = vec3_add(tile_vertex_from_eye(&place, vertices[indices[i + 1]], 0.0f), far_eye);
		const Vec3 c = vec3_add(tile_vertex_from_eye(&place, vertices[indices[i + 2]], 0.0f), far_eye);
		const Vec3 normal = vec3_cross(vec3_sub(b, a), vec3_sub(c, a));
		outward = vec3_dot(normal, vec3_add(a, vec3_add(b, c))) > 0.0f;
	}
	check("tiles: every triangle of a patch's grid is counter-clockwise seen from outside", outward);
}

static bool tile_holds(TileKey key, double lat, double lon)
{
	const double span = tile_span(tile_z(key));
	const double top = PI_D / 2.0 - (double)tile_row(key) * span;
	const double left = -PI_D + (double)tile_col(key) * span;
	return lat <= top && lat > top - span && lon >= left && lon < left + span;
}

// Chooses a view's tiles and looks through a grid of the frame's pixels: each one that shows ground must show ground
// of exactly one of the tiles. Returns how many tiles, or 0 if a pixel's ground is in none or in several, a level is
// out of range, or the tiles ran out of room.
static uint32_t view_tiles(
	float lat_degrees, float lon_degrees, float altitude, float tilt_degrees, float heading_degrees, TileKey *under)
{
	enum { WIDTH = 1280, HEIGHT = 720, ACROSS = 31, DOWN = 17 };
	Camera camera = {
		.lat = lat_degrees * APP_DEGREES,
		.lon = lon_degrees * APP_DEGREES,
		.altitude = altitude,
		.tilt = tilt_degrees * APP_DEGREES,
		.heading = heading_degrees * APP_DEGREES,
	};
	camera_update(&camera, (float)WIDTH / HEIGHT);
	static TileSeen seen[TILE_PATCHES_MAX];
	const uint32_t count = tiles_select(&camera, HEIGHT, 0.0f, NULL, NULL, seen, TILE_PATCHES_MAX, NULL);
	bool ok = count > 0 && count < TILE_PATCHES_MAX;
	for (uint32_t i = 0; i < count; i++)
		ok = ok && tile_z(seen[i].key) >= TILE_Z_MIN && tile_z(seen[i].key) <= TILE_Z_MAX && seen[i].distance > 0.0f;
	const Spot eye = { camera.eye.x, camera.eye.y, camera.eye.z };
	uint32_t ground = 0;
	for (uint32_t j = 0; j < DOWN && ok; j++) {
		for (uint32_t i = 0; i < ACROSS && ok; i++) {
			// The ray through the pixel, and where it first meets the sphere.
			const double across = (((double)i + 0.37) / ACROSS * 2.0 - 1.0) * (double)camera.tan_half_fov_x;
			const double up = (1.0 - ((double)j + 0.41) / DOWN * 2.0) * (double)camera.tan_half_fov_y;
			const Spot ray = {
				(double)camera.forward.x + across * (double)camera.right.x + up * (double)camera.up.x,
				(double)camera.forward.y + across * (double)camera.right.y + up * (double)camera.up.y,
				(double)camera.forward.z + across * (double)camera.right.z + up * (double)camera.up.z,
			};
			const double a = ray.x * ray.x + ray.y * ray.y + ray.z * ray.z;
			const double b = 2.0 * (eye.x * ray.x + eye.y * ray.y + eye.z * ray.z);
			const double c = eye.x * eye.x + eye.y * eye.y + eye.z * eye.z - 1.0;
			const double root = b * b - 4.0 * a * c;
			if (root <= 0.0)
				continue;
			const double along = (-b - sqrt(root)) / (2.0 * a);
			// A ray that climbs away from the globe meets it only behind the camera.
			if (along <= 0.0)
				continue;
			const Spot hit = { eye.x + ray.x * along, eye.y + ray.y * along, eye.z + ray.z * along };
			const double lat = asin(fmax(fmin(hit.y, 1.0), -1.0));
			const double lon = atan2(hit.x, hit.z);
			uint32_t holding = 0;
			for (uint32_t k = 0; k < count; k++)
				holding += tile_holds(seen[k].key, lat, lon);
			ok = holding == 1;
			ground++;
		}
	}
	if (under) {
		*under = TILE_NONE;
		for (uint32_t k = 0; k < count; k++)
			if (tile_holds(seen[k].key, (double)camera.lat, (double)camera.lon))
				*under = seen[k].key;
	}
	app_log("tiles: from %.4f radii off %.1f, %.1f, tipped %.0f: %u tiles, %u of the pixels tried show ground%s",
		(double)altitude, (double)lat_degrees, (double)lon_degrees, (double)tilt_degrees, (unsigned)count,
		(unsigned)ground, ok ? "" : ", NOT each in one tile");
	return ok && ground > 0 ? count : 0;
}

static void check_tile_views(void)
{
	check("tile views: from where the app starts, each pixel's ground is in one tile",
		view_tiles(18.0f, -40.0f, 2.3f, 0.0f, 0.0f, NULL));
	check("tile views: and from as high as the camera goes",
		view_tiles(0.1f, 0.1f, CAMERA_ALTITUDE_MAX, 0.0f, 0.0f, NULL));
	check("tile views: and over the date line, near the pole", view_tiles(84.0f, 179.9f, 0.3f, 0.0f, 0.0f, NULL));
	check("tile views: and from 130 km over Sydney", view_tiles(-33.9f, 151.2f, 0.02f, 0.0f, 0.0f, NULL));
	check("tile views: and from as low as the camera goes, over Vienna",
		view_tiles(48.2f, 16.4f, CAMERA_ALTITUDE_MIN, 0.0f, 0.0f, NULL));
	// Tipped up, the frame holds ground from just below the camera out to the horizon, and still has room for it.
	check("tile views: and tipped up to the horizon from there, facing north-east",
		view_tiles(48.2f, 16.4f, CAMERA_ALTITUDE_MIN, 75.0f, 30.0f, NULL));
	check("tile views: and tipped as far as the camera tips, from 300 km off Sydney, facing south-west",
		view_tiles(-33.9f, 151.2f, 0.05f, 80.0f, -140.0f, NULL));
	check("tile views: and tipped from far out, the limb across the frame",
		view_tiles(18.0f, -40.0f, 2.3f, 50.0f, 90.0f, NULL));

	// Coming down, the tile under the camera gets finer, from the coarsest level to the finest, and at each height one
	// of its pixels covers about one of the screen's.
	static const float altitudes[] = {
		CAMERA_ALTITUDE_MAX, 2.3f, 0.5f, 0.1f, 0.02f, 0.004f, 0.0015f, CAMERA_ALTITUDE_MIN,
	};
	enum { ALTITUDES = sizeof altitudes / sizeof altitudes[0] };
	const double pixel_angle = 2.0 * tan((double)CAMERA_FOV_Y / 2.0) / 720.0;
	bool finer = true;
	bool matched = true;
	uint32_t z_before = 0;
	uint32_t z_first = 0;
	for (uint32_t i = 0; i < ALTITUDES; i++) {
		TileKey under = TILE_NONE;
		const bool chosen = view_tiles(18.3f, -40.7f, altitudes[i], 0.0f, 0.0f, &under) > 0 && under != TILE_NONE;
		const uint32_t z = chosen ? tile_z(under) : 0;
		const double pixels = chosen ? tile_span(z) / TILE_PIXELS / (double)altitudes[i] / pixel_angle : 0.0;
		app_log("tiles: at %.4f radii up the ground below is level %u, %.2f screen pixels to one of its own",
			(double)altitudes[i], (unsigned)z, pixels);
		finer = finer && chosen && z >= z_before;
		// The coarsest level is finer than a far view needs, and the finest coarser than a near one would like.
		matched = matched && (z == TILE_Z_MIN || pixels > 0.55) && (z == TILE_Z_MAX || pixels <= 1.3);
		z_before = z;
		if (i == 0)
			z_first = z;
	}
	check("tile views: the ground below gets finer as the camera comes down, from the coarsest level to the finest",
		finer && z_first == TILE_Z_MIN && z_before == TILE_Z_MAX);
	check("tile views: at each height a pixel of the tile below covers about a pixel of the screen", matched);

	Camera camera = { .lat = 0.3f, .lon = 0.5f, .altitude = 0.5f };
	camera_update(&camera, 1280.0f / 720.0f);
	TileSeen few[8];
	const uint32_t count = tiles_select(&camera, 720.0f, 0.0f, NULL, NULL, few, 8, NULL);
	check("tile views: a view takes no more tiles than there is room for", count > 0 && count <= 8);
}

static void check_tile_cache(void)
{
	static TileCache cache;
	tile_cache_init(&cache);
	const bool empty = tile_cache_find(&cache, tile_key(9, 0, 100)) < 0 && cache.held == 0;
	bool filled = true;
	for (uint32_t i = 0; i < TILE_SLOTS; i++)
		filled = filled && tile_cache_take(&cache, tile_key(9, i / 16, i % 16 + 100), 10, 1.0f) == (int32_t)i;
	bool found = true;
	for (uint32_t i = 0; i < TILE_SLOTS; i++)
		found = found && tile_cache_find(&cache, tile_key(9, i / 16, i % 16 + 100)) == (int32_t)i;
	check("tile cache: nothing is held at first, and each tile taken is then found in its slot",
		empty && filled && found && cache.held == TILE_SLOTS);
	check("tile cache: a tile that is held isn't taken again", tile_cache_take(&cache, tile_key(9, 0, 100), 11, 1.0f) < 0);
	const TileKey newcomer = tile_key(9, 40, 7);
	check("tile cache: when every slot was drawn in the last few frames, none is given up",
		tile_cache_take(&cache, newcomer, 10 + TILE_KEEP_FRAMES - 1, 1.0f) < 0 && tile_cache_find(&cache, newcomer) < 0);

	// All drawn again but slot 77, which is then the one given up.
	enum { STALE = 77 };
	for (uint32_t i = 0; i < TILE_SLOTS; i++)
		if (i != STALE)
			cache.slots[i].used_frame = 200;
	const int32_t slot = tile_cache_take(&cache, newcomer, 201, 2.0f);
	bool kept = true;
	for (uint32_t i = 0; i < TILE_SLOTS; i++)
		if (i != STALE)
			kept = kept && tile_cache_find(&cache, tile_key(9, i / 16, i % 16 + 100)) == (int32_t)i;
	check("tile cache: a new tile takes the slot drawn longest ago, and the others stay found",
		slot == STALE && tile_cache_find(&cache, newcomer) == STALE &&
			tile_cache_find(&cache, tile_key(9, STALE / 16, STALE % 16 + 100)) < 0 && kept && cache.held == TILE_SLOTS);
}

static void check_tile_plan(void)
{
	static TileCache cache;
	tile_cache_init(&cache);
	// Three patches over one tile of level 3: two of level 5, the second listed the nearer, and one of level 6.
	const TileKey coarse_key = tile_key(3, 3, 5);
	const TileKey far_key = tile_key(5, 13, 23);
	const TileKey near_key = tile_key(5, 13, 22);
	const TileKey fine_key = tile_key(6, 28, 44);
	const TileSeen seen[3] = { { far_key, 0.9f }, { near_key, 0.5f }, { fine_key, 0.7f } };
	TilePatch patches[3];
	TileKey wanted[TILE_WANTED_MAX];
	uint32_t wanted_count = 99;
	tiles_plan(&cache, seen, 3, 1, 0.0f, true, patches, wanted, &wanted_count);
	check("tile plan: the plain view shows the built-in map everywhere and asks for nothing",
		wanted_count == 0 && patches[0].own < 0 && patches[1].own < 0 && patches[2].own < 0 &&
			patches[2].key == fine_key);
	tiles_plan(&cache, seen, 3, 1, 0.0f, false, patches, wanted, &wanted_count);
	check("tile plan: with nothing held, the most blurred patch's tile is asked for first, then the nearest",
		wanted_count == 3 && wanted[0] == fine_key && wanted[1] == near_key && wanted[2] == far_key &&
			patches[1].own < 0 && patches[1].under < 0 && patches[1].fade == 1.0f);

	// The tile over all three arrives, and a tenth of a second later is a quarter faded in over the built-in map.
	const int32_t coarse_slot = tile_cache_take(&cache, coarse_key, 2, 10.0f);
	tiles_plan(&cache, seen, 3, 3, 10.1f, false, patches, wanted, &wanted_count);
	check("tile plan: a patch shows the nearest tile held above it, fading in, and its own is still asked for",
		coarse_slot >= 0 && patches[0].own == coarse_slot && patches[2].own == coarse_slot && patches[0].under < 0 &&
			near(patches[0].fade, 0.25f, 1e-3f) && wanted_count == 3 && wanted[0] == fine_key &&
			cache.slots[coarse_slot].used_frame == 3);

	// A patch's own tile arrives: it fades in over the one above, which the other patches show whole.
	const int32_t near_slot = tile_cache_take(&cache, near_key, 3, 20.0f);
	tiles_plan(&cache, seen, 3, 4, 20.2f, false, patches, wanted, &wanted_count);
	check("tile plan: a patch's own tile fades in over the one that was there, and is asked for no more",
		near_slot >= 0 && patches[1].own == near_slot && patches[1].under == coarse_slot &&
			near(patches[1].fade, 0.5f, 1e-3f) && patches[0].own == coarse_slot && patches[0].under == coarse_slot &&
			patches[0].fade == 1.0f && wanted_count == 2 && wanted[0] == fine_key && wanted[1] == far_key);

	// More tiles wanted than are asked for at once, listed from the furthest: the nearest are the ones asked for.
	enum { MANY = 40 };
	TileSeen many[MANY];
	TilePatch many_patches[MANY];
	for (uint32_t i = 0; i < MANY; i++)
		many[i] = (TileSeen){ tile_key(7, 100, i), (float)(MANY - i) };
	tile_cache_init(&cache);
	tiles_plan(&cache, many, MANY, 1, 0.0f, false, many_patches, wanted, &wanted_count);
	bool nearest_first = wanted_count == TILE_WANTED_MAX;
	for (uint32_t i = 0; i < TILE_WANTED_MAX && nearest_first; i++)
		nearest_first = wanted[i] == tile_key(7, 100, MANY - 1 - i);
	check("tile plan: of more tiles than are asked for at once, the nearest are asked for, nearest first", nearest_first);
}

// A whole file, from malloc, or NULL.
static unsigned char *read_file(const char *path, size_t *size_bytes)
{
	FILE *const file = fopen(path, "rb");
	if (!file)
		return NULL;
	unsigned char *bytes = NULL;
	if (fseek(file, 0, SEEK_END) == 0) {
		const long size = ftell(file);
		rewind(file);
		bytes = size > 0 ? malloc((size_t)size) : NULL;
		if (bytes && fread(bytes, 1, (size_t)size, file) != (size_t)size) {
			free(bytes);
			bytes = NULL;
		}
		*size_bytes = (size_t)size;
	}
	fclose(file);
	return bytes;
}

static uint32_t colour_distance(uint32_t a, uint32_t b)
{
	uint32_t most = 0;
	for (uint32_t shift = 0; shift < 24; shift += 8) {
		const int32_t difference = (int32_t)(a >> shift & 0xFF) - (int32_t)(b >> shift & 0xFF);
		const uint32_t size = (uint32_t)(difference < 0 ? -difference : difference);
		most = size > most ? size : most;
	}
	return most;
}

static void check_pictures(void)
{
	// A picture made here: red rises across and green down, so a lookup's place can be read from its colour.
	Image ramp = { .width = 64, .height = 32, .argb = malloc(64 * 32 * sizeof(uint32_t)) };
	if (!ramp.argb) {
		check("pictures: memory", false);
		return;
	}
	for (uint32_t y = 0; y < ramp.height; y++)
		for (uint32_t x = 0; x < ramp.width; x++)
			ramp.argb[y * ramp.width + x] = 0xFF000000 | x * 4 << 16 | y * 8 << 8;
	const uint32_t north_west = image_at(&ramp, 80.0f * APP_DEGREES, -170.0f * APP_DEGREES);
	const uint32_t south_east = image_at(&ramp, -80.0f * APP_DEGREES, 170.0f * APP_DEGREES);
	check("pictures: a lookup far north and west reads the map's top left",
		(north_west >> 16 & 0xFF) < 16 && (north_west >> 8 & 0xFF) < 32);
	check("pictures: a lookup far south and east reads the map's bottom right",
		(south_east >> 16 & 0xFF) > 232 && (south_east >> 8 & 0xFF) > 216);
	Image half;
	const bool halved = image_halve(&half, &ramp);
	check("pictures: a halved picture is half the size and averages four pixels",
		halved && half.width == 32 && half.height == 16 && (half.argb[0] >> 16 & 0xFF) == 2 &&
			(half.argb[0] >> 8 & 0xFF) == 4 && half.argb[0] >> 24 == 0xFF);
	if (halved)
		image_free(&half);
	image_free(&ramp);

	// The day map as the app decodes it, then its small copy, as src/globe.c makes it, and the four places the
	// console's check of its first frame compares (src/main.c, check_places): they must differ in the map.
	size_t size_bytes = 0;
	unsigned char *bytes = read_file("assets/earth_day.jpg", &size_bytes);
	Image day = { 0 };
	const bool day_decoded = bytes && image_decode(&day, bytes, size_bytes, "the day map");
	free(bytes);
	check("pictures: the day map decodes, twice as wide as high and at most 8192 wide",
		day_decoded && day.width == day.height * 2 && day.width <= 8192);
	if (day_decoded) {
		Image small = day;
		bool ok = true;
		while (ok && small.width > 512) {
			Image next;
			ok = image_halve(&next, &small);
			if (small.argb != day.argb)
				image_free(&small);
			small = next;
		}
		if (ok) {
			const uint32_t atlantic = image_at(&small, 5.0f * APP_DEGREES, -30.0f * APP_DEGREES);
			const uint32_t amazon = image_at(&small, -5.0f * APP_DEGREES, -62.0f * APP_DEGREES);
			const uint32_t sahara = image_at(&small, 23.0f * APP_DEGREES, -2.0f * APP_DEGREES);
			app_log("pictures: the Atlantic is %06X, the Amazon %06X, the Sahara %06X", (unsigned)atlantic,
				(unsigned)amazon, (unsigned)sahara);
			check("pictures: the day map's sea, forest and desert differ as the console's check needs",
				colour_distance(amazon, sahara) > 60 && colour_distance(atlantic, amazon) > 30 &&
					colour_distance(atlantic, sahara) > 60);
			check("pictures: the sea is bluer than red, and the desert redder than blue",
				(atlantic & 0xFF) > (atlantic >> 16 & 0xFF) + 20 && (sahara >> 16 & 0xFF) > (sahara & 0xFF) + 20);
		} else {
			check("pictures: the day map's small copy", false);
		}
		if (small.argb != day.argb)
			image_free(&small);
		image_free(&day);
	}

	bytes = read_file("assets/earth_night.jpg", &size_bytes);
	Image night = { 0 };
	const bool night_decoded = bytes && image_decode(&night, bytes, size_bytes, "the night map");
	free(bytes);
	check("pictures: the night map decodes, twice as wide as high", night_decoded && night.width == night.height * 2);
	if (night_decoded) {
		// The shader takes the lights from the night map's red: under a fifth on dark ground, ice included, and
		// high in a city.
		const uint32_t new_york = image_at(&night, 40.7f * APP_DEGREES, -74.0f * APP_DEGREES);
		const uint32_t ice = image_at(&night, -80.0f * APP_DEGREES, 0.0f);
		const uint32_t sea = image_at(&night, 0.0f, -30.0f * APP_DEGREES);
		app_log("pictures: by night New York is %06X, Antarctica %06X, the Atlantic %06X", (unsigned)new_york,
			(unsigned)ice, (unsigned)sea);
		check("pictures: the night map's red is high in a city and under a fifth on ice and sea",
			(new_york >> 16 & 0xFF) > 150 && (ice >> 16 & 0xFF) < 51 && (sea >> 16 & 0xFF) < 51);
		image_free(&night);
	}

	// A clouds map as NOAA sent it on 2026-12-22: a progressive, grey JPEG, white where no satellite sees.
	bytes = read_file("tests/clouds_sample.jpg", &size_bytes);
	Gray clouds = { 0 };
	const bool clouds_decoded = bytes && gray_decode(&clouds, bytes, size_bytes, "the clouds sample");
	free(bytes);
	check("pictures: NOAA's progressive grey JPEG decodes, twice as wide as high",
		clouds_decoded && clouds.width == clouds.height * 2);
	if (clouds_decoded) {
		const uint32_t rows = clouds.height * 35 / 180;
		const size_t pole = (size_t)clouds.width / 2;
		const size_t equator = (size_t)(clouds.height / 2) * clouds.width;
		const uint8_t pole_before = clouds.pixels[pole];
		uint32_t tropics_before = 0;
		for (uint32_t x = 0; x < clouds.width; x++)
			tropics_before += clouds.pixels[equator + x];
		const bool dropped = gray_drop_near_white(&clouds, 0, rows, 247, 4) &&
			gray_drop_near_white(&clouds, clouds.height - rows, rows, 247, 4);
		uint32_t tropics_after = 0;
		for (uint32_t x = 0; x < clouds.width; x++)
			tropics_after += clouds.pixels[equator + x];
		uint32_t white_left = 0;
		for (uint32_t y = 0; y < rows; y++)
			for (uint32_t x = 0; x < clouds.width; x++)
				white_left += clouds.pixels[(size_t)y * clouds.width + x] >= 247;
		check("pictures: the unseen white past the poles is dropped, and the tropics are left as they were",
			dropped && pole_before >= 247 && clouds.pixels[pole] == 0 && white_left == 0 &&
				tropics_after == tropics_before && tropics_before > 0);
		Gray half;
		const bool halved_gray = gray_halve(&half, &clouds);
		check("pictures: a halved grey picture is half the size",
			halved_gray && half.width == clouds.width / 2 && half.height == clouds.height / 2);
		if (halved_gray)
			gray_free(&half);
		gray_free(&clouds);
	}
}

// A DAP2 answer made here, as PacIOOS's server makes one: text, then the values as big-endian floats and the three
// axes as big-endian doubles, each with its count twice. The caller frees it.
static void put_u32(uint8_t **at, uint32_t value)
{
	for (int shift = 24; shift >= 0; shift -= 8)
		*(*at)++ = (uint8_t)(value >> shift);
}

static void put_double(uint8_t **at, double value)
{
	uint64_t word;
	memcpy(&word, &value, sizeof word);
	put_u32(at, (uint32_t)(word >> 32));
	put_u32(at, (uint32_t)word);
}

static void put_axis(uint8_t **at, uint32_t count, double first, double step)
{
	put_u32(at, count);
	put_u32(at, count);
	for (uint32_t i = 0; i < count; i++)
		put_double(at, first + step * i);
}

typedef float (*FieldValue)(uint32_t step, double lat, double lon);

static uint8_t *make_answer(uint32_t steps, uint32_t rows, uint32_t cols, double lat_first, double lat_step,
	double lon_first, double lon_step, FieldValue value, size_t *size_bytes)
{
	static const char text[] =
		"Dataset {\n  GRID {\n    ARRAY:\n      Float32 made[time = 2];\n  } made;\n} made;\n\nData:\n";
	const uint32_t count = steps * rows * cols;
	*size_bytes = sizeof text - 1 + 8 + (size_t)count * 4 + 3 * 8 + ((size_t)steps + rows + cols) * 8;
	uint8_t *const bytes = malloc(*size_bytes);
	uint8_t *at = bytes;
	memcpy(at, text, sizeof text - 1);
	at += sizeof text - 1;
	put_u32(&at, count);
	put_u32(&at, count);
	for (uint32_t step = 0; step < steps; step++) {
		for (uint32_t row = 0; row < rows; row++) {
			for (uint32_t col = 0; col < cols; col++) {
				const float number = value(step, lat_first + lat_step * row, lon_first + lon_step * col);
				uint32_t word;
				memcpy(&word, &number, sizeof word);
				put_u32(&at, word);
			}
		}
	}
	put_axis(&at, steps, 1797940800.0, FORECAST_STEP_SECONDS);
	put_axis(&at, rows, lat_first, lat_step);
	put_axis(&at, cols, lon_first, lon_step);
	return bytes;
}

// As cold as the scale goes everywhere, but for one place as hot as it goes: 40 north, 100 west.
static float hot_spot(uint32_t step, double lat, double lon)
{
	(void)step;
	return lat == 40.0 && lon == 260.0 ? 328.15f : 213.15f;
}

// Freezing at the first step and 23 degrees at the second, everywhere.
static float warming(uint32_t step, double lat, double lon)
{
	(void)lat;
	(void)lon;
	return step == 0 ? 273.15f : 296.15f;
}

// An answer as UCAR's server gives a layer of the model's clouds: `steps` steps from `first_hour` hours after the
// server's moment, three hours apart, of the whole Earth a degree apart, each value from `value`; with the
// latitudes from `north` down.
typedef float (*CoverValue)(uint32_t step, uint32_t row, uint32_t col);

static void put_float(uint8_t **at, float value)
{
	uint32_t word;
	memcpy(&word, &value, sizeof word);
	put_u32(at, word);
}

static uint8_t *make_cover_answer(uint32_t steps, double first_hour, float north, CoverValue value, size_t *size_bytes)
{
	static const char text[] =
		"Dataset {\n    Grid {\n     ARRAY:\n        Float32 made[time = 2][lat = 181][lon = 360];\n"
		"     MAPS:\n        Float64 time[time = 2];\n    } made;\n} made;\nData:\n";
	const uint32_t count = steps * CLOUDCAST_ROWS * CLOUDCAST_COLS;
	*size_bytes = sizeof text - 1 + 8 + (size_t)count * 4 + 8 + (size_t)steps * 8 + 8 + CLOUDCAST_ROWS * 4 + 8 +
		CLOUDCAST_COLS * 4;
	uint8_t *const bytes = malloc(*size_bytes);
	uint8_t *at = bytes;
	memcpy(at, text, sizeof text - 1);
	at += sizeof text - 1;
	put_u32(&at, count);
	put_u32(&at, count);
	for (uint32_t step = 0; step < steps; step++) {
		for (uint32_t row = 0; row < CLOUDCAST_ROWS; row++) {
			for (uint32_t col = 0; col < CLOUDCAST_COLS; col++)
				put_float(&at, value(step, row, col));
		}
	}
	put_axis(&at, steps, first_hour, 3.0);
	put_u32(&at, CLOUDCAST_ROWS);
	put_u32(&at, CLOUDCAST_ROWS);
	for (uint32_t row = 0; row < CLOUDCAST_ROWS; row++)
		put_float(&at, north - (float)row * (north / 90.0f));
	put_u32(&at, CLOUDCAST_COLS);
	put_u32(&at, CLOUDCAST_COLS);
	for (uint32_t col = 0; col < CLOUDCAST_COLS; col++)
		put_float(&at, (float)col);
	return bytes;
}

// Clear but for the sky about 40 north, 100 west, all of it covered at the second step and half at the first;
// and one place the server has no number for.
static float one_cloud(uint32_t step, uint32_t row, uint32_t col)
{
	if (row == 120 && col == 30)
		return NAN;
	const bool there = row >= 47 && row <= 53 && col >= 257 && col <= 263;
	return there ? (step == 0 ? 50.0f : 100.0f) : 0.0f;
}

static float no_cloud(uint32_t step, uint32_t row, uint32_t col)
{
	(void)step;
	(void)row;
	(void)col;
	return 0.0f;
}

// A real answer of UCAR's server, gzipped, unpacked. NULL if it isn't there.
static uint8_t *read_packed(const char *path, size_t *size_bytes)
{
	size_t packed_bytes = 0;
	uint8_t *const packed = read_file(path, &packed_bytes);
	uint8_t *bytes = NULL;
	*size_bytes = 0;
	if (packed && !gzip_unpack(packed, packed_bytes, &bytes, size_bytes))
		bytes = NULL;
	free(packed);
	return bytes;
}

// The clouds of the forecast model: what UCAR's server is asked and what it answers, the map the three layers
// make, the map of a moment on its cube, and the file kept of them.
static void check_cloudcast(void)
{
	char url[CLOUDCAST_URL_MAX];
	cloudcast_layer_url(0, 240, 22, url);
	const bool asked = strcmp(url, "https://thredds.ucar.edu/thredds/dodsC/grib/NCEP/GFS/Global_onedeg/Best.dods"
		"?Low_cloud_cover_low_cloud[240:1:261][0:1:180][0:1:359]") == 0;
	cloudcast_times_url(url);
	check("cloudcast: the requests are the ones the server was seen to answer", asked &&
		strcmp(url, "https://thredds.ucar.edu/thredds/dodsC/grib/NCEP/GFS/Global_onedeg/Best.dods?time") == 0 &&
		strcmp(cloudcast_layer_name(2), "high") == 0);

	// What the server said on 24 December 2026: its text about the data, its times, and each layer at 12:00 UTC.
	const double moment = (double)utc_time(2026, 11, 24, 0);
	size_t about_bytes = 0;
	uint8_t *const about = read_packed("tests/gfs/about.das.gz", &about_bytes);
	double reference = 0.0;
	check("cloudcast: the server's text says its times count from 24 November 2026, 00:00 UTC",
		about && cloudcast_reference((const char *)about, about_bytes, &reference) && reference == moment);
	free(about);
	static const char other[] = "Attributes {\n    reftime {\n        String units \"Hour since 2001-01-01T00:00:00Z\";\n"
		"    }\n    time1 {\n        String units \"Hour since 2002-01-01T00:00:00Z\";\n    }\n    time {\n"
		"        String long_name \"time\";\n        String units \"hour since 2028-02-29T06:30:00Z\";\n    }\n}\n";
	static const char none[] = "Attributes {\n    time {\n        String units \"days since 2028-02-29\";\n    }\n}\n";
	double leap = 0.0;
	check("cloudcast: of several axes it is the one named time whose moment is read, a leap day's too, and a text "
		"that counts otherwise gives none", cloudcast_reference(other, sizeof other - 1, &leap) &&
		leap == (double)utc_time(2028, 2, 29, 6) + 1800.0 && !cloudcast_reference(none, sizeof none - 1, &leap) &&
		!cloudcast_reference(other, 40, &leap));

	size_t times_bytes = 0;
	uint8_t *const times = read_file("tests/gfs/time.dods", &times_bytes);
	static double hours[CLOUDCAST_TIMES_MAX];
	const uint32_t count = times ? cloudcast_times(times, times_bytes, hours, CLOUDCAST_TIMES_MAX) : 0;
	uint32_t first = 0;
	uint32_t late = 0;
	check("cloudcast: the server's 371 times are three hours apart from its moment, and the step 12 hours before "
		"24 December, 12:00, is its 240th, with 21 more after it", count == 371 && hours[0] == 0.0 && hours[244] == 732.0 &&
		cloudcast_first(hours, count, moment, (double)utc_time(2026, 12, 24, 0), CLOUDCAST_STEPS, &first) && first == 240);
	check("cloudcast: a moment between the server's times, or with too few after it, or before them all, isn't found",
		count == 371 && !cloudcast_first(hours, count, moment, (double)utc_time(2026, 12, 24, 1), 4, &late) &&
		!cloudcast_first(hours, count, moment, moment + 1104.0 * 3600.0, 4, &late) &&
		cloudcast_first(hours, count, moment, moment + 1104.0 * 3600.0, 3, &late) && late == 368 &&
		!cloudcast_first(hours, count, moment, moment - 3.0 * 3600.0, 2, &late) &&
		cloudcast_times(times, times_bytes, hours, 100) == 0 && cloudcast_times(times, times_bytes - 9, hours, 2048) == 0);
	free(times);

	static const char *const paths[CLOUDCAST_LAYERS] = {
		"tests/gfs/low.dods.gz", "tests/gfs/middle.dods.gz", "tests/gfs/high.dods.gz",
	};
	CloudcastLayer layers[CLOUDCAST_LAYERS];
	char why[CLOUDCAST_WHY_MAX];
	bool read = true;
	bool of_this_earth = true;
	for (uint32_t layer = 0; layer < CLOUDCAST_LAYERS; layer++) {
		size_t size_bytes = 0;
		uint8_t *const answer = read_packed(paths[layer], &size_bytes);
		const bool there = answer != NULL;
		const bool parsed = there && cloudcast_layer_parse(&layers[layer], moment, answer, size_bytes, why);
		free(answer);
		if (!parsed) {
			app_log("cloudcast: %s: %s", paths[layer], there ? why : "not there");
			memset(&layers[layer], 0, sizeof layers[layer]);
			read = false;
			continue;
		}
		read = read && layers[layer].steps == 1 && layers[layer].times[0] == (double)utc_time(2026, 12, 24, 12);
		// Bytes read the wrong way round give no such sky: a tenth to nine tenths of it covered, some of it
		// wholly and some not at all.
		uint32_t whole = 0;
		uint32_t clear = 0;
		double sum = 0.0;
		for (uint32_t i = 0; i < CLOUDCAST_ROWS * CLOUDCAST_COLS; i++) {
			whole += layers[layer].percent[i] == 100;
			clear += layers[layer].percent[i] == 0;
			sum += layers[layer].percent[i];
		}
		const double mean = sum / (CLOUDCAST_ROWS * CLOUDCAST_COLS);
		app_log("cloudcast: the model's %s cloud covers %.0f%% of the sample's places on average, %u of them wholly "
			"and %u not at all", cloudcast_layer_name(layer), mean, (unsigned)whole, (unsigned)clear);
		of_this_earth = of_this_earth && mean > 10.0 && mean < 90.0 && whole > 500 && clear > 500;
	}
	check("cloudcast: the server's three layers read as one step each, of 24 December 2026, 12:00 UTC", read);
	check("cloudcast: each layer covers a part of the sky, some of it wholly and some not at all", read && of_this_earth);

	// The values a place's covers come to in the map.
	const float clear_value = (float)cloudcast_value(0.0f, 0.0f, 0.0f) / 255.0f;
	const float full = CLOUDS_FULL - CLOUDS_CLEAR;
	const float low_deck = ((float)cloudcast_value(1.0f, 0.0f, 0.0f) / 255.0f - CLOUDS_CLEAR) / full;
	const float low_half = ((float)cloudcast_value(0.5f, 0.0f, 0.0f) / 255.0f - CLOUDS_CLEAR) / full;
	const float storm = ((float)cloudcast_value(1.0f, 1.0f, 1.0f) / 255.0f - CLOUDS_CLEAR) / full;
	CloudsLayer drawn;
	clouds_layer(0.01f, &drawn);
	const float middle_deck = ((float)cloudcast_value(0.0f, 1.0f, 0.0f) / 255.0f - CLOUDS_CLEAR) / full;
	const float low_middle = ((float)cloudcast_value(1.0f, 1.0f, 0.0f) / 255.0f - CLOUDS_CLEAR) / full;
	check("cloudcast: a clear sky is the map's clear; low cloud alone is none, and thickens what is over it; "
		"middle cloud alone is a deck; and all three layers stand the tallest, short of the map's whole",
		near(clear_value, CLOUDS_CLEAR, 0.003f) && near(low_deck, 0.0f, 0.003f) && near(low_half, 0.0f, 0.003f) &&
		middle_deck > drawn.crisp[0] && low_middle > middle_deck + 0.05f &&
		cloudcast_value(1.0f, 1.0f, 0.0f) > cloudcast_value(1.0f, 0.0f, 0.0f) &&
		cloudcast_value(0.0f, 0.0f, 1.0f) > cloudcast_value(0.0f, 0.0f, 0.5f) && storm > 0.7f && storm < 0.9f &&
		cloudcast_value(2.0f, -1.0f, 0.0f) == cloudcast_value(1.0f, 0.0f, 0.0f));

	Cloudcast sample;
	const bool made = read && cloudcast_make(&sample, layers, why);
	if (made) {
		uint32_t least = 255;
		uint32_t most = 0;
		for (uint32_t i = 0; i < CLOUDCAST_ROWS * CLOUDCAST_COLS; i++) {
			least = sample.values[i] < least ? sample.values[i] : least;
			most = sample.values[i] > most ? sample.values[i] : most;
		}
		check("cloudcast: the sample's map runs from a clear sky to all three layers' cloud",
			sample.steps == 1 && least == cloudcast_value(0.0f, 0.0f, 0.0f) && most == cloudcast_value(1.0f, 1.0f, 1.0f) &&
			cloudcast_holds(&sample, sample.times[0]) && !cloudcast_holds(&sample, sample.times[0] + 1.0));
		// Along the edge two faces of the cube meet at, both hold the same, though the sample's clouds change
		// there as they do anywhere: a little inside a face's edge, and a little past it, which is the next face.
		CloudcastWrap edge_wrap;
		CloudcastCube edge_cube;
		const bool edge_room = cloudcast_wrap_make(&edge_wrap) && cloudcast_cube_make(&edge_cube);
		bool meet = edge_room && cloudcast_cube_fill(&sample, &edge_wrap, sample.times[0], &edge_cube);
		uint32_t sloped = 0;
		for (uint32_t face = 0; face < CLOUDCAST_FACES && meet; face++) {
			for (uint32_t k = 1; k + 1 < CLOUDCAST_FACE_SIZE; k++) {
				const float along = (2.0f * (float)k + 1.0f) / (float)CLOUDCAST_FACE_SIZE - 1.0f;
				for (uint32_t edge = 0; edge < 4; edge++) {
					const float to = edge % 2 ? 1.0f : -1.0f;
					// Inside the edge, past it, and three texels in from it.
					const float across[3] = { 0.999f * to, 1.001f * to, 0.95f * to };
					float found[3];
					for (uint32_t place = 0; place < 3; place++) {
						const Vec3 direction = edge < 2 ? clouds_face_direction(face, across[place], along)
							: clouds_face_direction(face, along, across[place]);
						found[place] = cloudcast_cube_at(&edge_cube, direction.x, direction.y, direction.z);
					}
					meet = meet && fabsf(found[0] - found[1]) < 0.006f;
					sloped += fabsf(found[0] - found[2]) > 0.02f;
				}
			}
		}
		app_log("cloudcast: of %u places along the cube's edges, the sample's clouds change at %u",
			(unsigned)(CLOUDCAST_FACES * (CLOUDCAST_FACE_SIZE - 2) * 4), (unsigned)sloped);
		check("cloudcast: two faces of the cube hold the same along the edge they meet at, where the clouds change",
			meet && sloped > 100);
		if (edge_room) {
			cloudcast_cube_free(&edge_cube);
			cloudcast_wrap_free(&edge_wrap);
		}
		cloudcast_free(&sample);
	} else {
		check("cloudcast: the sample's three layers make a map", false);
	}
	for (uint32_t layer = 0; layer < CLOUDCAST_LAYERS; layer++)
		cloudcast_layer_free(&layers[layer]);

	// Answers made here: two steps with one cloud, a clear sky, and ones the app must refuse.
	size_t size_bytes = 0;
	uint8_t *answer = make_cover_answer(2, 720.0, 90.0f, one_cloud, &size_bytes);
	CloudcastLayer low;
	CloudcastLayer clear_layer;
	CloudcastLayer refused;
	const bool low_read = cloudcast_layer_parse(&low, moment, answer, size_bytes, why);
	check("cloudcast: an answer of two steps reads, its times as moments, a place the server has no number for as clear",
		low_read && low.steps == 2 && low.times[0] == moment + 720.0 * 3600.0 && low.times[1] == low.times[0] + 10800.0 &&
		low.percent[50 * CLOUDCAST_COLS + 260] == 50 && low.percent[(CLOUDCAST_ROWS + 50) * CLOUDCAST_COLS + 260] == 100 &&
		low.percent[120 * CLOUDCAST_COLS + 30] == 0 && low.percent[0] == 0);
	check("cloudcast: an answer cut short is refused, with why",
		!cloudcast_layer_parse(&refused, moment, answer, size_bytes - 100, why) && why[0] && !refused.percent);
	free(answer);
	answer = make_cover_answer(1, 720.0, -90.0f, one_cloud, &size_bytes);
	check("cloudcast: an answer that runs from the south pole up is refused, as the app counts on the north first",
		!cloudcast_layer_parse(&refused, moment, answer, size_bytes, why) && why[0]);
	free(answer);
	static const char error[] = "Error {\n    code = 400;\n    message = \"Illegal Range for dimension 0\";\n};\n";
	check("cloudcast: what the server says in place of an answer is the reason given",
		!cloudcast_layer_parse(&refused, moment, (const uint8_t *)error, sizeof error - 1, why) &&
		strstr(why, "Illegal Range") != NULL);
	answer = make_cover_answer(2, 720.0, 90.0f, no_cloud, &size_bytes);
	const bool clear_read = cloudcast_layer_parse(&clear_layer, moment, answer, size_bytes, why);
	free(answer);
	answer = make_cover_answer(2, 723.0, 90.0f, no_cloud, &size_bytes);
	CloudcastLayer other_hours;
	const bool other_read = cloudcast_layer_parse(&other_hours, moment, answer, size_bytes, why);
	free(answer);
	if (!low_read || !clear_read || !other_read) {
		check("cloudcast: the answers made here read", false);
		return;
	}
	const CloudcastLayer mixed[CLOUDCAST_LAYERS] = { low, clear_layer, other_hours };
	Cloudcast cast;
	check("cloudcast: layers of other hours than one another make no map",
		!cloudcast_make(&cast, mixed, why) && why[0] && !cast.values);
	// The cloud is the middle layer's: low cloud alone makes none.
	const CloudcastLayer alike[CLOUDCAST_LAYERS] = { clear_layer, low, clear_layer };
	const bool cast_made = cloudcast_make(&cast, alike, why);
	check("cloudcast: three layers of the same steps make a map a step", cast_made && cast.steps == 2);
	if (!cast_made)
		return;
	// The cloud's place, and a place far from it.
	const float lat = 40.0f * APP_DEGREES;
	const float lon = -100.0f * APP_DEGREES;
	const double start = cast.times[0];
	const float deck = (float)cloudcast_value(0.0f, 1.0f, 0.0f) / 255.0f;
	const float half = (float)cloudcast_value(0.0f, 0.5f, 0.0f) / 255.0f;
	check("cloudcast: the map's value at a place and a moment is between its steps and its places: the cloud at 40 "
		"north, 100 west, grows from the first step to the second, and far from it the sky is clear",
		near(cloudcast_at(&cast, start, lat, lon), half, 0.005f) &&
		near(cloudcast_at(&cast, start + 10800.0, lat, lon), deck, 0.005f) &&
		near(cloudcast_at(&cast, start + 5400.0, lat, lon), (half + deck) / 2.0f, 0.005f) &&
		near(cloudcast_at(&cast, start + 5400.0, -lat, lon), clear_value, 0.005f) &&
		near(cloudcast_at(&cast, start + 5400.0, lat, lon + APP_PI), clear_value, 0.005f) &&
		near(cloudcast_at(&cast, start - 99.0, lat, lon), half, 0.005f) &&
		near(cloudcast_at(&cast, start, 43.5f * APP_DEGREES, lon), (half + clear_value) / 2.0f, 0.01f));

	// A moment's map on the cube: the cloud is where a lookup toward its place finds it, as it is at that moment,
	// and nowhere else; every level is the one before it averaged; and a moment outside the steps fills nothing.
	CloudcastWrap wrap;
	CloudcastCube cube;
	const bool room = cloudcast_wrap_make(&wrap) && cloudcast_cube_make(&cube);
	check("cloudcast: there is room for the cube and what wraps a map onto it", room);
	if (room) {
		const bool filled = cloudcast_cube_fill(&cast, &wrap, start + 5400.0, &cube);
		const Vec3 toward = sphere_point(lat, lon);
		const Vec3 away = sphere_point(-lat, lon);
		const Vec3 pole = sphere_point(90.0f * APP_DEGREES, 0.0f);
		const Vec3 seam = sphere_point(0.0f, -0.2f * APP_DEGREES);
		bool everywhere = true;
		uint32_t cloudy = 0;
		for (uint32_t face = 0; face < CLOUDCAST_FACES && filled; face++) {
			for (uint32_t j = 0; j < CLOUDCAST_FACE_SIZE; j += 3) {
				for (uint32_t i = 0; i < CLOUDCAST_FACE_SIZE; i += 3) {
					float toward[3];
					cloudcast_texel_toward(face, i, j, toward);
					const Vec3 direction = { toward[0], toward[1], toward[2] };
					const float on_cube = cloudcast_cube_at(&cube, direction.x, direction.y, direction.z);
					const float on_map = cloudcast_at(&cast, start + 5400.0, asinf(direction.y),
						atan2f(direction.x, direction.z));
					everywhere = everywhere && fabsf(on_cube - on_map) < 0.012f;
					cloudy += on_cube > clear_value + 0.05f;
				}
			}
		}
		check("cloudcast: the cube holds the map of the moment, the cloud toward its place and a clear sky elsewhere, "
			"at the pole and across the meridian the map starts at too", filled && everywhere && cloudy > 2 && cloudy < 40 &&
			near(cloudcast_cube_at(&cube, toward.x, toward.y, toward.z), (half + deck) / 2.0f, 0.012f) &&
			near(cloudcast_cube_at(&cube, away.x, away.y, away.z), clear_value, 0.005f) &&
			near(cloudcast_cube_at(&cube, pole.x, pole.y, pole.z), clear_value, 0.005f) &&
			near(cloudcast_cube_at(&cube, seam.x, seam.y, seam.z), clear_value, 0.005f));
		// A level's texel is the average of the four under it, and the last level is the whole face's.
		bool averaged = filled;
		for (uint32_t level = 1; level < CLOUDCAST_FACE_LEVELS && averaged; level++) {
			const uint32_t fine = CLOUDCAST_FACE_SIZE >> (level - 1);
			for (uint32_t face = 0; face < CLOUDCAST_FACES; face++) {
				uint32_t sum_fine = 0;
				uint32_t sum_coarse = 0;
				for (uint32_t i = 0; i < fine * fine; i++)
					sum_fine += cube.levels[level - 1][(size_t)face * fine * fine + i];
				for (uint32_t i = 0; i < fine * fine / 4; i++)
					sum_coarse += cube.levels[level][(size_t)face * (fine * fine / 4) + i];
				averaged = averaged && fabsf((float)sum_fine / 4.0f - (float)sum_coarse) <= (float)(fine * fine) / 8.0f;
			}
		}
		check("cloudcast: each smaller level of the cube is the one before it averaged", averaged);
		const uint8_t before = cube.levels[0][0];
		cube.levels[0][0] = 77;
		check("cloudcast: a moment outside the steps held fills no cube",
			!cloudcast_cube_fill(&cast, &wrap, start - 60.0, &cube) && cube.levels[0][0] == 77 &&
			!cloudcast_cube_fill(&cast, &wrap, start + 10801.0, &cube) && cloudcast_cube_fill(&cast, &wrap, start, &cube) &&
			cube.levels[0][0] == before);
		cloudcast_cube_free(&cube);
		cloudcast_wrap_free(&wrap);
	}

	// The file kept in the cache gives back the same clouds, and a file cut short or of another layout none.
	uint8_t *packed = NULL;
	const size_t packed_bytes = cloudcast_pack(&cast, &packed);
	Cloudcast back;
	const bool unpacked = packed_bytes > 0 && cloudcast_unpack(&back, packed, packed_bytes);
	check("cloudcast: the file kept of the clouds gives them back as they were",
		unpacked && back.steps == cast.steps && back.times[1] == cast.times[1] &&
		memcmp(back.values, cast.values, (size_t)cast.steps * CLOUDCAST_ROWS * CLOUDCAST_COLS) == 0);
	if (unpacked)
		cloudcast_free(&back);
	if (packed_bytes > 0) {
		const bool cut = cloudcast_unpack(&back, packed, packed_bytes - 1);
		packed[7] ^= 1;
		check("cloudcast: a file cut short, or of another layout, gives none",
			!cut && !cloudcast_unpack(&back, packed, packed_bytes) && !back.values);
	}
	free(packed);
	cloudcast_free(&cast);
	cloudcast_layer_free(&low);
	cloudcast_layer_free(&clear_layer);
	cloudcast_layer_free(&other_hours);
}

static void check_forecast(void)
{
	// What PacIOOS sent on 22 December 2026 for the temperature at two times, five latitudes and four longitudes,
	// and the same gzipped; the numbers below are from the server's own text of it.
	size_t size_bytes = 0;
	uint8_t *const sample = read_file("tests/pacioos_tmp2m.dods", &size_bytes);
	size_t packed_bytes = 0;
	uint8_t *const packed = read_file("tests/pacioos_tmp2m.dods.gz", &packed_bytes);
	check("forecast: the server's sample and its gzipped copy are read", sample && packed && size_bytes == 521);
	if (!sample || !packed)
		return;
	uint8_t *unpacked = NULL;
	size_t unpacked_bytes = 0;
	check("gzip: a gzip file is known by its first bytes, and an answer as it is isn't",
		gzip_is(packed, packed_bytes) && !gzip_is(sample, size_bytes));
	check("gzip: the gzipped sample, its name in its header, unpacks to the sample byte for byte",
		gzip_unpack(packed, packed_bytes, &unpacked, &unpacked_bytes) && unpacked_bytes == size_bytes &&
			memcmp(unpacked, sample, size_bytes) == 0);
	free(unpacked);
	check("gzip: one cut short doesn't unpack, nor do bytes that aren't gzip",
		!gzip_unpack(packed, packed_bytes - 40, &unpacked, &unpacked_bytes) && !unpacked &&
			!gzip_unpack(sample, size_bytes, &unpacked, &unpacked_bytes) && !unpacked);

	ForecastGrid grid;
	char why[FORECAST_WHY_MAX];
	const bool parsed = forecast_parse(&grid, sample, size_bytes, why);
	check("forecast: the sample reads as 2 times, 5 latitudes from the north pole and 4 longitudes round the Earth",
		parsed && grid.steps == 2 && grid.rows == 5 && grid.cols == 4 && grid.lat_first == 90.0 &&
			grid.lat_step == -45.0 && grid.lon_first == 0.0 && grid.lon_step == 90.0 && grid.around);
	if (!parsed) {
		app_log("forecast: %s", why);
		return;
	}
	check("forecast: its times are 12:00 and 15:00 UTC on 22 December 2026",
		grid.times[0] == (double)utc_time(2026, 12, 22, 12) && grid.times[1] == (double)utc_time(2026, 12, 22, 15));
	// The server's text gives 251.1834 at the pole, 300.0834 at the equator at 90 east, and 282.2166 at 45 north on
	// the meridian at the second time.
	check("forecast: its values are the server's own: the pole, the equator at 90 east, and 45 north three hours on",
		near(grid.values[0], 251.1834f, 1e-3f) && near(grid.values[2 * 4 + 1], 300.0834f, 1e-3f) &&
			near(grid.values[5 * 4 + 1 * 4], 282.2166f, 1e-3f));
	const float east = 90.0f * APP_DEGREES;
	check("forecast: the value at a place and a time on the grid is the grid's",
		near(forecast_at(&grid, grid.times[0], 0.0f, east), 300.0834f, 1e-3f) &&
			near(forecast_at(&grid, grid.times[1], 45.0f * APP_DEGREES, 0.0f), 282.2166f, 1e-3f));
	check("forecast: halfway between two times it is halfway between their values",
		near(forecast_at(&grid, grid.times[0] + 5400.0, 45.0f * APP_DEGREES, 0.0f), (282.2834f + 282.2166f) / 2.0f, 1e-3f));
	// Between the last longitude, 270 east, and the first, at the equator: 301.4834 and 300.3834.
	check("forecast: between the last longitude and the first it goes round, by either name for the place",
		near(forecast_at(&grid, grid.times[0], 0.0f, -45.0f * APP_DEGREES), 300.9334f, 1e-3f) &&
			near(forecast_at(&grid, grid.times[0], 0.0f, 315.0f * APP_DEGREES), 300.9334f, 1e-3f));
	check("forecast: before the first time it is the first's, and past the last the last's",
		near(forecast_at(&grid, grid.times[0] - 99999.0, 0.0f, east), 300.0834f, 1e-3f) &&
			near(forecast_at(&grid, grid.times[1] + 99999.0, 45.0f * APP_DEGREES, 0.0f), 282.2166f, 1e-3f));
	forecast_free(&grid);

	check("forecast: a sample cut short is refused, with the reason",
		!forecast_parse(&grid, sample, size_bytes - 9, why) && why[0] != 0 && !grid.values);
	static const char refusal[] =
		"Error {\n    code=404;\n    message=\"Not Found: Your query produced no matching results.\";\n}\n";
	check("forecast: what the server says when it refuses is given as the reason",
		!forecast_parse(&grid, (const uint8_t *)refusal, sizeof refusal - 1, why) && strstr(why, "Not Found") != NULL);
	// A value in the sample is no number: the longitudes are no longer evenly stepped.
	sample[size_bytes - 8] = 0x7F;
	sample[size_bytes - 7] = 0xF8;
	check("forecast: an axis with a value that is no number is refused", !forecast_parse(&grid, sample, size_bytes, why));
	free(sample);
	free(packed);

	uint32_t step = 9;
	float part = 9.0f;
	const double times[3] = { 100.0, 110.0, 120.0 };
	bool steps = forecast_step_at(times, 3, 105.0, &step, &part) && step == 0 && near(part, 0.5f, 1e-6f);
	steps = steps && forecast_step_at(times, 3, 110.0, &step, &part) && step == 1 && part == 0.0f;
	steps = steps && forecast_step_at(times, 3, 120.0, &step, &part) && step == 1 && part == 1.0f;
	check("forecast: a moment is found between its two steps, and on a step", steps);
	bool outside = !forecast_step_at(times, 3, 99.0, &step, &part) && step == 0 && part == 0.0f;
	outside = outside && !forecast_step_at(times, 3, 121.0, &step, &part) && step == 1 && part == 1.0f;
	check("forecast: a moment outside the steps takes the nearest end, and is said to be outside", outside);

	check("forecast: the three hours a moment is in start on the hour, at 12:00 for 13:23",
		forecast_window_start((double)utc_time(2026, 12, 22, 13) + 1380.0) == (double)utc_time(2026, 12, 22, 12) &&
			forecast_window_start((double)utc_time(2026, 12, 22, 12)) == (double)utc_time(2026, 12, 22, 12));
	// The request PacIOOS answered on 22 December 2026 with 17 times, 181 latitudes and 360 longitudes, begun
	// 12 hours sooner, which the server has too: its hours go back for years.
	char url[FORECAST_URL_MAX];
	forecast_url(FORECAST_TEMPERATURE, 1797940800.0, url);
	check("forecast: the request is the one the server was seen to answer",
		strcmp(url, "https://pae-paha.pacioos.hawaii.edu/erddap/griddap/ncep_global.dods"
			"?tmp2m[(1797897600):1:(1798124400)][(90):2:(-90)][(0):2:(359.5)]") == 0);
	check("forecast: 12 hours back and 51 on in steps of three is 22 steps", FORECAST_STEPS == 22);

	check("forecast: kelvin shows as Celsius, and a kilogram a square metre a second as millimetres an hour",
		near(forecast_shown(FORECAST_TEMPERATURE, 273.15f), 0.0f, 1e-4f) &&
			near(forecast_shown(FORECAST_RAIN, 0.001f), 3.6f, 1e-4f) &&
			forecast_shown(FORECAST_HUMIDITY, 55.0f) == 55.0f);
	bool scales = true;
	for (uint32_t field = 0; field < FORECAST_FIELDS; field++) {
		float before = -1000.0f;
		for (float at = 0.0f; at <= 1.0f; at += 0.125f) {
			const float shown = forecast_from_part((ForecastField)field, at);
			scales = scales && near(forecast_part((ForecastField)field, shown), at, 1e-4f) && shown > before;
			before = shown;
		}
		float ticks[FORECAST_TICKS_MAX];
		const uint32_t count = forecast_ticks((ForecastField)field, ticks);
		scales = scales && count >= 3 && count <= FORECAST_TICKS_MAX;
		for (uint32_t i = 1; i < count; i++)
			scales = scales && forecast_part((ForecastField)field, ticks[i]) > forecast_part((ForecastField)field, ticks[i - 1]);
	}
	check("forecast: each field's scale and its inverse agree, and the legend's marks go up along it", scales);
	check("forecast: values off a scale's ends stay at its ends",
		forecast_part(FORECAST_TEMPERATURE, -90.0f) == 0.0f && forecast_part(FORECAST_TEMPERATURE, 70.0f) == 1.0f &&
			forecast_part(FORECAST_RAIN, -1.0f) == 0.0f && forecast_part(FORECAST_RAIN, 500.0f) == 1.0f);

	// A grid as the app asks for it, a degree apart, with one hot place: on the map it is where the globe's maps
	// have 40 north, 100 west, which is 80 of 360 degrees across and 50 of 180 down.
	uint8_t *answer = make_answer(2, 181, 360, 90.0, -1.0, 0.0, 1.0, hot_spot, &size_bytes);
	const bool made = forecast_parse(&grid, answer, size_bytes, why);
	free(answer);
	static uint8_t map[FORECAST_MAP_WIDTH * FORECAST_MAP_HEIGHT];
	uint32_t hottest = 0;
	if (made) {
		forecast_paint(&grid, 1, FORECAST_TEMPERATURE, map);
		for (uint32_t i = 0; i < sizeof map; i++)
			hottest = map[i] > map[hottest] ? i : hottest;
	}
	const uint32_t hot_x = hottest % FORECAST_MAP_WIDTH;
	const uint32_t hot_y = hottest / FORECAST_MAP_WIDTH;
	app_log("forecast: the hot place is painted brightest at pixel (%u, %u), %u there", (unsigned)hot_x, (unsigned)hot_y,
		(unsigned)map[hottest]);
	check("forecast: a hot place at 40 north, 100 west is painted there on the map, and nowhere else",
		made && map[hottest] > 120 && hot_x >= 113 && hot_x <= 114 && hot_y >= 70 && hot_y <= 71 && map[0] == 0 &&
			map[hot_y * FORECAST_MAP_WIDTH + (hot_x + FORECAST_MAP_WIDTH / 2) % FORECAST_MAP_WIDTH] == 0 &&
			map[(FORECAST_MAP_HEIGHT - 1 - hot_y) * FORECAST_MAP_WIDTH + hot_x] == 0);
	if (made) {
		check("forecast: the place itself reads as hot as it is, and a degree away as cold",
			near(forecast_at(&grid, grid.times[0], 40.0f * APP_DEGREES, -100.0f * APP_DEGREES), 328.15f, 0.05f) &&
				near(forecast_at(&grid, grid.times[0], 39.0f * APP_DEGREES, -100.0f * APP_DEGREES), 213.15f, 0.05f));
		forecast_free(&grid);
	}

	answer = make_answer(2, 91, 180, 90.0, -2.0, 0.0, 2.0, warming, &size_bytes);
	const bool warmed = forecast_parse(&grid, answer, size_bytes, why);
	free(answer);
	if (warmed) {
		forecast_paint(&grid, 0, FORECAST_TEMPERATURE, map);
		const uint8_t freezing = map[sizeof map / 2];
		forecast_paint(&grid, 1, FORECAST_TEMPERATURE, map);
		// Of the scale's 115 degrees from 60 below, freezing is 60 up and 23 degrees is 83 up.
		check("forecast: freezing everywhere paints every pixel 133 of 255, and 23 degrees 184",
			freezing == 133 && map[0] == 184 && map[sizeof map - 1] == 184 && map[sizeof map / 2] == 184);
		forecast_free(&grid);
	}
	check("forecast: grids a degree and two degrees apart both read", made && warmed);

	static uint32_t ramp[FORECAST_RAMP_SIZE];
	forecast_ramp(FORECAST_TEMPERATURE, ramp);
	// 22 degrees is a stop of the scale, yellow; a map's byte for it is 82 of 115 of the way along.
	const uint32_t mild = ramp[(uint32_t)(forecast_part(FORECAST_TEMPERATURE, 22.0f) * 255.0f + 0.5f)];
	check("forecast: the temperature's colours are lilac at the coldest, yellow at 22 degrees, dark red at the hottest",
		(ramp[0] & 0xFFFFFF) == 0xF1E4FF && (ramp[255] & 0xFFFFFF) == 0x4B0B1F && (mild >> 16 & 0xFF) > 240 &&
			(mild >> 8 & 0xFF) > 200 && (mild & 0xFF) < 90 && ramp[0] >> 24 == ramp[255] >> 24 && ramp[0] >> 24 > 150);
	forecast_ramp(FORECAST_RAIN, ramp);
	bool covers = ramp[0] >> 24 == 0 && ramp[255] >> 24 > 230;
	for (uint32_t i = 1; i < FORECAST_RAMP_SIZE; i++)
		covers = covers && ramp[i] >> 24 >= ramp[i - 1] >> 24;
	// A tenth of a millimetre an hour is where the rain starts to show.
	const uint32_t drizzle = (uint32_t)(forecast_part(FORECAST_RAIN, 0.1f) * 255.0f);
	check("forecast: the rain's colours cover nothing where it is dry, and more the heavier it is",
		covers && ramp[drizzle] >> 24 == 0 && ramp[drizzle + 12] >> 24 > 0);
}

// A map made here for the clouds' cube: what it holds at a latitude and longitude, 0 to 255, smooth all over, brightest
// at 90 east on the equator and darkest opposite, with more to the north than to the south.
static float cloud_map_value(float lat, float lon)
{
	return 128.0f + 90.0f * sinf(lon) * cosf(lat) + 30.0f * sinf(lat);
}

// Whether the layer's top, for a camera, shows only inside the bounds worked out for it, and the bounds end within
// `slack` pixels of where it does, on the sides it doesn't run off the frame by.
static bool bounds_fit(const Camera *camera, uint32_t width, uint32_t height, float slack)
{
	CloudsLayer layer;
	clouds_layer(camera->height, &layer);
	uint32_t rect[4] = { 0, 0, 0, 0 };
	if (!clouds_bounds(&layer, camera, width, height, rect))
		return false;
	float low_x = 1e9f;
	float high_x = -1e9f;
	float low_y = 1e9f;
	float high_y = -1e9f;
	bool inside = true;
	// Points all over the top's sphere, in a spiral from pole to pole.
	enum { POINTS = 40000 };
	for (uint32_t i = 0; i < POINTS; i++) {
		const float lat = asinf(2.0f * ((float)i + 0.5f) / POINTS - 1.0f);
		const float lon = (float)i * 2.399963f;
		const Vec3 point = vec3_scale(sphere_point(lat, lon), 1.0f + layer.top);
		float x = 0.0f;
		float y = 0.0f;
		if (!camera_project(camera, point, (float)width, (float)height, &x, &y))
			continue;
		low_x = fminf(low_x, x);
		high_x = fmaxf(high_x, x);
		low_y = fminf(low_y, y);
		high_y = fmaxf(high_y, y);
		if (x < 0.0f || y < 0.0f || x >= (float)width || y >= (float)height)
			continue;
		inside = inside && x >= (float)rect[0] && x <= (float)(rect[0] + rect[2]) && y >= (float)rect[1] &&
			y <= (float)(rect[1] + rect[3]);
	}
	// A side the sphere runs off the frame by ends at the frame's edge; any other, close to the furthest point.
	const bool left = low_x < 0.0f ? rect[0] == 0 : (float)rect[0] >= low_x - slack;
	const bool right = high_x >= (float)width ? rect[0] + rect[2] == width : (float)(rect[0] + rect[2]) <= high_x + slack;
	const bool top = low_y < 0.0f ? rect[1] == 0 : (float)rect[1] >= low_y - slack;
	const bool bottom =
		high_y >= (float)height ? rect[1] + rect[3] == height : (float)(rect[1] + rect[3]) <= high_y + slack;
	return inside && left && right && top && bottom;
}

static void check_clouds(void)
{
	// The cube's faces, as a cube texture's lookup has them: each face's middle looks along its axis, and a place on
	// a face is found again from the direction it looks along.
	static const Vec3 axes[CLOUDS_FACES] = {
		{ 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 },
	};
	bool middles = true;
	bool found_again = true;
	for (uint32_t face = 0; face < CLOUDS_FACES; face++) {
		const Vec3 middle = clouds_face_direction(face, 0.0f, 0.0f);
		middles = middles && near(middle.x, axes[face].x, 1e-6f) && near(middle.y, axes[face].y, 1e-6f) &&
			near(middle.z, axes[face].z, 1e-6f);
		for (int32_t j = -2; j <= 2; j++) {
			for (int32_t i = -2; i <= 2; i++) {
				const float s = (float)i * 0.45f;
				const float t = (float)j * 0.45f;
				float s_back = 9.0f;
				float t_back = 9.0f;
				const Vec3 direction = vec3_scale(clouds_face_direction(face, s, t), 3.0f);
				found_again = found_again && clouds_face_of(direction, &s_back, &t_back) == face &&
					near(s_back, s, 1e-5f) && near(t_back, t, 1e-5f);
			}
		}
	}
	check("clouds: each face of the cube looks along its axis: +x, -x, +y, -y, +z, -z", middles);
	check("clouds: a place on a face is found again from the direction it looks along", found_again);
	// Vulkan's cube: on the +x face s runs toward -z and t toward -y; on +y, s toward +x and t toward +z; on +z, s
	// toward +x and t toward -y.
	const Vec3 x_face = clouds_face_direction(0, 0.5f, 0.25f);
	const Vec3 y_face = clouds_face_direction(2, 0.5f, 0.25f);
	const Vec3 z_face = clouds_face_direction(4, 0.5f, 0.25f);
	check("clouds: across and down each face run the way a cube texture's lookup takes them",
		near(x_face.z, -0.5f, 1e-6f) && near(x_face.y, -0.25f, 1e-6f) && near(y_face.x, 0.5f, 1e-6f) &&
			near(y_face.z, 0.25f, 1e-6f) && near(z_face.x, 0.5f, 1e-6f) && near(z_face.y, -0.25f, 1e-6f));

	// A map wrapped onto the cube reads the same from the cube, toward any direction, as from the map.
	Gray map = { .width = 1024, .height = 512, .pixels = malloc(1024 * 512) };
	CloudsCube cube;
	if (!map.pixels) {
		check("clouds: memory", false);
		return;
	}
	for (uint32_t y = 0; y < map.height; y++) {
		const float lat = APP_PI / 2.0f - ((float)y + 0.5f) / (float)map.height * APP_PI;
		for (uint32_t x = 0; x < map.width; x++) {
			const float lon = ((float)x + 0.5f) / (float)map.width * 2.0f * APP_PI - APP_PI;
			map.pixels[y * map.width + x] = (uint8_t)(cloud_map_value(lat, lon) + 0.5f);
		}
	}
	const bool made = clouds_cube_make(&cube, &map);
	check("clouds: a map is wrapped onto a cube", made);
	if (made) {
		float worst = 0.0f;
		for (uint32_t i = 0; i < 20000; i++) {
			const float lat = asinf(2.0f * ((float)i + 0.5f) / 20000.0f - 1.0f) * 0.98f;
			const float lon = fmodf((float)i * 2.399963f, 2.0f * APP_PI) - APP_PI;
			const float read = clouds_cube_at(&cube, sphere_point(lat, lon), 0) * 255.0f;
			worst = fmaxf(worst, fabsf(read - cloud_map_value(lat, lon)));
		}
		app_log("clouds: the cube is at most %.2f of 255 from the map it was made from", (double)worst);
		check("clouds: the cube holds toward every direction what the map holds there", worst <= 2.5f);
		// The smallest level is each face's average: most toward 90 east, least opposite, more north than south.
		const float east = clouds_cube_at(&cube, sphere_point(0.0f, 90.0f * APP_DEGREES), CLOUDS_FACE_LEVELS - 1);
		const float west = clouds_cube_at(&cube, sphere_point(0.0f, -90.0f * APP_DEGREES), CLOUDS_FACE_LEVELS - 1);
		const float north = clouds_cube_at(&cube, sphere_point(89.0f * APP_DEGREES, 0.0f), CLOUDS_FACE_LEVELS - 1);
		const float south = clouds_cube_at(&cube, sphere_point(-89.0f * APP_DEGREES, 0.0f), CLOUDS_FACE_LEVELS - 1);
		check("clouds: the cube's smallest level holds each face's average",
			east > 0.72f && east < 0.85f && west > 0.15f && west < 0.28f && north > 0.57f && north < 0.63f &&
				south > 0.37f && south < 0.43f);
		// A level between reads close to the finest, as the map is smooth.
		const Vec3 somewhere = sphere_point(35.0f * APP_DEGREES, 50.0f * APP_DEGREES);
		check("clouds: a smaller level of the cube reads as the finest does where the map is smooth",
			near(clouds_cube_at(&cube, somewhere, 4), clouds_cube_at(&cube, somewhere, 0), 0.02f));
		clouds_cube_free(&cube);
	}
	gray_free(&map);

	// The noise: it uses the whole of a byte, and repeats, so it changes no more from one face of its cube to the
	// one opposite than between neighbours inside.
	enum { SIDE = CLOUDS_NOISE_SIZE };
	uint8_t *const noise = malloc(SIDE * SIDE * SIDE);
	if (!noise) {
		check("clouds: memory for the noise", false);
		return;
	}
	clouds_noise(noise);
	uint32_t least = 255;
	uint32_t most = 0;
	uint32_t sum = 0;
	int32_t step_inside = 0;
	int32_t step_round = 0;
	for (uint32_t k = 0; k < SIDE; k++) {
		for (uint32_t j = 0; j < SIDE; j++) {
			for (uint32_t i = 0; i < SIDE; i++) {
				const int32_t here = noise[(k * SIDE + j) * SIDE + i];
				least = (uint32_t)here < least ? (uint32_t)here : least;
				most = (uint32_t)here > most ? (uint32_t)here : most;
				sum += (uint32_t)here;
				const int32_t steps[3] = {
					abs(here - noise[(k * SIDE + j) * SIDE + (i + 1) % SIDE]),
					abs(here - noise[(k * SIDE + (j + 1) % SIDE) * SIDE + i]),
					abs(here - noise[((k + 1) % SIDE * SIDE + j) * SIDE + i]),
				};
				const bool edges[3] = { i == SIDE - 1, j == SIDE - 1, k == SIDE - 1 };
				for (uint32_t axis = 0; axis < 3; axis++) {
					int32_t *const step = edges[axis] ? &step_round : &step_inside;
					*step = steps[axis] > *step ? steps[axis] : *step;
				}
			}
		}
	}
	free(noise);
	const uint32_t mean = sum / (SIDE * SIDE * SIDE);
	app_log("clouds: the noise runs from %u to %u about %u, and steps by at most %d inside and %d round its edges",
		(unsigned)least, (unsigned)most, (unsigned)mean, (int)step_inside, (int)step_round);
	check("clouds: the noise uses the whole of a byte, about its middle",
		least == 0 && most == 255 && mean > 70 && mean < 185);
	check("clouds: the noise repeats from each face of its cube to the one opposite",
		step_round > 0 && step_round <= step_inside);

	// The layer: the clouds' true heights from near the ground, several times those from far out, never lower from
	// higher up; and the small billows are left out from far out.
	CloudsLayer low;
	CloudsLayer far;
	clouds_layer(0.01f, &low);
	clouds_layer(3.0f, &far);
	bool rising = true;
	float before = 0.0f;
	for (float height = 0.001f; height < 12.0f; height *= 1.3f) {
		CloudsLayer layer;
		clouds_layer(height, &layer);
		rising = rising && layer.top >= before && layer.base > 0.0f && layer.top > layer.base * 2.0f;
		before = layer.top;
	}
	check("clouds: from near the ground the layer is 2 to 13 km up",
		near(low.base * 6371.0f, 1.9f, 0.2f) && near(low.top * 6371.0f, 12.7f, 0.5f));
	check("clouds: from far out the layer is drawn several times higher, and never lower from higher up",
		rising && far.top > low.top * 3.0f && far.top < low.top * 5.0f);
	check("clouds: crisp cloud is thicker than soft, stops shorter, and needs more of the map's value",
		low.crisp[3] > 4.0f * low.soft[3] && low.crisp[2] > low.soft[2] && low.crisp[0] > 0.1f && low.soft[0] == 0.0f &&
			far.crisp[3] == low.crisp[3] && low.amount > 0.1f && low.frequency > 10.0f);
	check("clouds: from under their top they hide the air behind them, and from far over it none of it",
		clouds_hide_air(&low, low.top * 0.5f) == 1.0f && clouds_hide_air(&low, low.top * 1.5f) > 0.4f &&
			clouds_hide_air(&low, low.top * 1.5f) < 0.6f && clouds_hide_air(&far, 3.0f) == 0.0f);
	check("clouds: their shadows fall from inside the layer",
		clouds_shadow_height(&far) > far.base && clouds_shadow_height(&far) < far.top);
	// A camera in the layer has no cloud about it, so that the ground it looks at shows; and from near the
	// ground the shadows are half what they are from far out.
	CloudsLayer street;
	CloudsLayer inside;
	clouds_layer(0.00001f, &street);
	clouds_layer(0.0010f, &inside);
	check("clouds: a camera inside the layer has none of it for further about it than the base is under it, and "
		"one under the base, or high over the top, has all of it", street.clear == 0.0f &&
		inside.clear > 0.0010f - inside.base && inside.clear < 2.0f * (0.0010f - inside.base) && low.clear == 0.0f &&
		far.clear == 0.0f);
	// A car on a plateau 2 km high is under the clouds, not in them; from far over the plateau the layer is
	// where it is over the sea; and a camera in the layer that looks along the ground has more room than
	// one that looks straight down.
	Camera plateau = { .lat = 0.3, .lon = 0.2, .altitude = 0.00001f, .tilt = 60.0f * APP_DEGREES,
		.ground = 0.000314f, .under = 0.000314f };
	camera_update(&plateau, 16.0f / 9.0f);
	CloudsLayer over_plateau;
	clouds_layer_for(&plateau, &over_plateau);
	Camera aloft = plateau;
	aloft.altitude = 0.01f;
	aloft.tilt = 0.0f;
	camera_update(&aloft, 16.0f / 9.0f);
	CloudsLayer from_high;
	CloudsLayer from_high_level;
	clouds_layer_for(&aloft, &from_high);
	clouds_layer(aloft.height, &from_high_level);
	check("clouds: over a plateau the layer stands on the land for a camera near it, and from far over it where "
		"it is over the sea", plateau.height > street.base && plateau.height < over_plateau.base &&
		near(over_plateau.base - street.base, 0.000314f, 1e-5f) && over_plateau.clear == 0.0f &&
		near(from_high.base, from_high_level.base, 1e-7f));
	Camera down_in = { .lat = 0.3, .lon = 0.2, .altitude = 0.0010f };
	camera_update(&down_in, 16.0f / 9.0f);
	Camera along_in = down_in;
	along_in.tilt = 60.0f * APP_DEGREES;
	along_in.altitude = 0.0020f;
	camera_update(&along_in, 16.0f / 9.0f);
	CloudsLayer room_down;
	CloudsLayer room_along;
	clouds_layer_for(&down_in, &room_down);
	clouds_layer_for(&along_in, &room_along);
	app_log("clouds: a camera %.1f km up that looks straight down has %.1f km about it clear of cloud, and one "
		"%.1f km up that looks 60 degrees from straight down %.1f km", (double)(down_in.height * 6371.0f),
		(double)(room_down.clear * 6371.0f), (double)(along_in.height * 6371.0f),
		(double)(room_along.clear * 6371.0f));
	// The way down through the layer, along the middle of each view.
	check("clouds: a camera in the layer has the way it looks down through it clear, straight or slanted",
		room_down.clear > down_in.height - room_down.base &&
		room_along.clear > (along_in.height - room_along.base) / cosf(60.0f * APP_DEGREES));
	check("clouds: their shadows are about half as dark from the street as from far out",
		clouds_shadow(0.00001f) > 0.4f * CLOUDS_SHADOW && clouds_shadow(0.00001f) < 0.7f * CLOUDS_SHADOW &&
		clouds_shadow(1.0f) == CLOUDS_SHADOW);

	// The part of the frame the layer shows in: all of it from inside the layer, and from outside no more than the
	// layer's top covers, with nothing of the top left out.
	const uint32_t width = 640;
	const uint32_t height = 360;
	const float aspect = (float)width / (float)height;
	Camera out = { .lat = 10.0f * APP_DEGREES, .lon = 20.0f * APP_DEGREES, .altitude = 2.3f };
	camera_update(&out, aspect);
	CloudsLayer layer;
	clouds_layer(out.height, &layer);
	uint32_t rect[4] = { 0, 0, 0, 0 };
	const bool seen = clouds_bounds(&layer, &out, width, height, rect);
	// From straight over a place, the Earth is a disc in the frame's middle.
	const float disc = tanf(asinf((1.0f + layer.top) / (1.0f + out.height))) / out.tan_half_fov_y * (float)height;
	check("clouds: from far out the layer's part of the frame is the Earth's disc, in the middle",
		seen && near((float)rect[2], disc, 8.0f) && near((float)rect[3], disc, 8.0f) &&
			near((float)rect[0] + (float)rect[2] / 2.0f, (float)width / 2.0f, 2.0f) &&
			near((float)rect[1] + (float)rect[3] / 2.0f, (float)height / 2.0f, 2.0f));
	check("clouds: from far out none of the layer shows outside its part of the frame",
		bounds_fit(&out, width, height, 5.0f));
	Camera tipped = { .lat = -30.0f * APP_DEGREES, .lon = 140.0f * APP_DEGREES, .altitude = 1.2f,
		.tilt = 25.0f * APP_DEGREES, .heading = 40.0f * APP_DEGREES };
	camera_update(&tipped, aspect);
	check("clouds: nor from a view tipped and turned, with the Earth off to one side",
		bounds_fit(&tipped, width, height, 5.0f));
	Camera horizon = { .lat = 50.0f * APP_DEGREES, .lon = -100.0f * APP_DEGREES, .altitude = 0.3f,
		.tilt = 70.0f * APP_DEGREES, .heading = -120.0f * APP_DEGREES };
	camera_update(&horizon, aspect);
	check("clouds: nor from a view tipped toward the horizon", bounds_fit(&horizon, width, height, 5.0f));
	Camera within = { .lat = 0.0f, .lon = 0.0f, .altitude = 0.001f, .tilt = 60.0f * APP_DEGREES };
	camera_update(&within, aspect);
	clouds_layer(within.height, &layer);
	check("clouds: from inside the layer its part of the frame is all of it",
		clouds_bounds(&layer, &within, width, height, rect) && rect[0] == 0 && rect[1] == 0 && rect[2] == width &&
			rect[3] == height);

	// From under the layer a ray that meets the ground comes to no cloud: looking down from a street none of
	// the frame has any, and looking along it only what is over the horizon.
	Camera down = { .lat = 0.0f, .lon = 0.0f, .altitude = 0.00001f };
	camera_update(&down, aspect);
	clouds_layer(down.height, &layer);
	Camera along = { .lat = 0.0f, .lon = 0.0f, .altitude = CAMERA_ALTITUDE_MIN, .tilt = 80.0f * APP_DEGREES };
	camera_update(&along, aspect);
	uint32_t sky[4] = { 0, 0, 0, 0 };
	const bool some = clouds_bounds(&layer, &along, width, height, sky);
	// The horizon is where a ray leaves the camera level, less the dip of so low a camera, which is little.
	const float level = tanf(10.0f * APP_DEGREES) / along.tan_half_fov_y;
	const float horizon_row = (1.0f - level) / 2.0f * (float)height;
	app_log("clouds: from %.0f m up, looking 80 degrees from straight down, the layer's part of a frame %u high "
		"is its rows %u to %u, with the horizon at row %.1f", (double)(along.height * EARTH_RADIUS_M),
		(unsigned)height, (unsigned)sky[1], (unsigned)(sky[1] + sky[3]), (double)horizon_row);
	check("clouds: from under them, looking down, none of the frame has any, and looking along the ground "
		"only what is over the horizon", down.height < layer.base && !clouds_bounds(&layer, &down, width, height, rect) &&
		along.height < layer.base && some && sky[0] == 0 && sky[1] == 0 && sky[2] == width &&
		(float)(sky[1] + sky[3]) >= horizon_row && (float)(sky[1] + sky[3]) < horizon_row + 20.0f);

	// The shader's constants, as its block has them.
	float constants[CLOUDS_CONSTANTS];
	const Vec3 sun = { 0.0f, 0.6f, 0.8f };
	clouds_layer(out.height, &layer);
	clouds_constants(&layer, &out, sun, 0.75f, height, constants);
	const float top = 1.0f + layer.top;
	check("clouds: the shader's constants hold the camera, the sun, the layer and the map's levels",
		near(constants[0], out.eye.x, 1e-6f) && near(constants[3], 0.75f, 1e-6f) && near(constants[5], 0.6f, 1e-6f) &&
			near(constants[9], top * top, 1e-6f) && near(constants[11] * (layer.top - layer.base), 1.0f, 1e-4f) &&
			near(constants[12], CLOUDS_CLEAR, 1e-6f) && near(constants[15], 1.318f, 0.01f) &&
			near(constants[16], layer.frequency, 1e-6f) && near(constants[7], 0.0f, 1e-6f) &&
			near(constants[21], 0.6f * layer.light_reach * layer.frequency, 1e-6f) &&
			constants[23] == layer.clear &&
			near(constants[24], layer.crisp[0], 1e-6f) && near(constants[27], layer.crisp[3], 1e-6f) &&
			near(constants[31], layer.soft[3], 1e-6f) && near(constants[32], 326.0f, 0.1f) &&
			near(constants[33] * constants[32], 0.5f, 1e-5f));
	// Their constant for the air between: from the ground, cloud 80 km off is mostly lost in it and cloud 2 km
	// overhead is not; from as high as the camera goes, none is lost.
	float low_constants[CLOUDS_CONSTANTS];
	Camera low_down = { .lat = 0.0f, .lon = 0.0f, .altitude = CAMERA_ALTITUDE_MIN, .tilt = 60.0f * APP_DEGREES };
	camera_update(&low_down, aspect);
	clouds_layer(low_down.height, &layer);
	clouds_constants(&layer, &low_down, sun, 1.0f, height, low_constants);
	const float km = 1.0f / 6371.0f;
	Camera high = { .lat = 0.0f, .lon = 0.0f, .altitude = CAMERA_ALTITUDE_MAX };
	camera_update(&high, aspect);
	float high_constants[CLOUDS_CONSTANTS];
	clouds_layer(high.height, &layer);
	clouds_constants(&layer, &high, sun, 1.0f, height, high_constants);
	check("clouds: from the ground far cloud fades into the air and cloud overhead doesn't, and from space none does",
		expf(-80.0f * km * low_constants[19]) < 0.2f && expf(-2.0f * km * low_constants[19]) > 0.9f &&
			expf(-high_constants[19]) > 0.999f && near(constants[19], 0.0f, 1e-3f));
	Camera middling = { .lat = 0.0f, .lon = 0.0f, .altitude = 30.0f * km };
	camera_update(&middling, aspect);
	check("camera: it is low over the ground from under 8 km, not from over 60, and partly so between",
		near(camera_low(&within), 1.0f, 1e-6f) && near(camera_low(&high), 0.0f, 1e-6f) &&
			camera_low(&middling) > 0.2f && camera_low(&middling) < 0.8f);

	// The satellites' map as NOAA sends it: white where no satellite sees, toward the poles, and a white line down
	// its first columns. Neither is cloud, and what is left is as it was.
	enum { MAP_WIDTH = 64, MAP_HEIGHT = 32, MAP_GREY = 100 };
	static uint8_t sent[MAP_WIDTH * MAP_HEIGHT];
	memset(sent, MAP_GREY, sizeof sent);
	for (uint32_t y = 0; y < MAP_HEIGHT; y++) {
		sent[y * MAP_WIDTH] = 255;
		sent[y * MAP_WIDTH + 1] = 180;
	}
	memset(sent, 255, 3 * MAP_WIDTH);
	sent[16 * MAP_WIDTH + 40] = 255;
	Gray as_sent = { .width = MAP_WIDTH, .height = MAP_HEIGHT, .pixels = sent };
	clouds_clean_map(&as_sent);
	bool mended = true;
	for (uint32_t y = 10; y < 22; y++)
		for (uint32_t x = 0; x < MAP_WIDTH; x++)
			mended = mended && (sent[y * MAP_WIDTH + x] == MAP_GREY || (y == 16 && x == 40));
	check("clouds: the white line down the map's first columns is taken out, and the map beside it left", mended);
	check("clouds: the white toward the poles is taken out, and white near the equator left",
		sent[MAP_WIDTH + 20] == 0 && sent[16 * MAP_WIDTH + 40] == 255);

	// A map with its ground in it, as infrared has: warm and dark at the equator, cold and bright toward the poles,
	// nothing where no satellite saw, a small cloud as much colder than its ground over each, and a storm as wide
	// as its surroundings.
	enum { LIFT_WIDTH = 144, LIFT_HEIGHT = 72, LIFT_CLOUD = 80, LIFT_STORM = 230 };
	static uint8_t infrared[LIFT_WIDTH * LIFT_HEIGHT];
	for (uint32_t y = 4; y < LIFT_HEIGHT; y++) {
		const uint32_t from_equator = y < LIFT_HEIGHT / 2 ? LIFT_HEIGHT / 2 - 1 - y : y - LIFT_HEIGHT / 2;
		memset(infrared + y * LIFT_WIDTH, (int)(60 + 2 * from_equator), LIFT_WIDTH);
	}
	for (uint32_t i = 0; i < 4; i++) {
		infrared[(34 + i / 2) * LIFT_WIDTH + 20 + i % 2] += LIFT_CLOUD;
		infrared[(10 + i / 2) * LIFT_WIDTH + 20 + i % 2] += LIFT_CLOUD;
	}
	for (uint32_t y = 28; y < 44; y++)
		memset(infrared + y * LIFT_WIDTH + 80, LIFT_STORM, 16);
	Gray with_ground = { .width = LIFT_WIDTH, .height = LIFT_HEIGHT, .pixels = infrared };
	clouds_lift_map(&with_ground);
	const int32_t over_warm = infrared[34 * LIFT_WIDTH + 20];
	const int32_t over_cold = infrared[10 * LIFT_WIDTH + 20];
	const int32_t storm = infrared[36 * LIFT_WIDTH + 88];
	check("clouds: the ground is taken out of the map, warm or cold, and what no satellite saw stays empty",
		infrared[34 * LIFT_WIDTH + 50] == 0 && infrared[32 * LIFT_WIDTH + 50] == 0 &&
			infrared[10 * LIFT_WIDTH + 50] == 0 && infrared[5 * LIFT_WIDTH + 50] == 0 &&
			infrared[2 * LIFT_WIDTH + 50] == 0);
	check("clouds: a cloud as much colder than its ground shows over cold ground as it does over warm",
		over_warm > 100 && over_cold > 100 && abs(over_warm - over_cold) < 50);
	check("clouds: a storm as wide as its surroundings is still cloud, and thicker than the small ones",
		storm > 200 && storm > over_warm && storm > over_cold);
}

static void check_files(void)
{
	// Folders made here, under tests/, and taken away again at the end.
	static const char folder[] = "tests/files_made/a/b";
	static const char path[] = "tests/files_made/a/b/kept.bin";
	static const uint8_t first[] = "what a thread fetched";
	static const uint8_t second[] = "what it fetched three hours later, which is longer";
	files_make_folders(folder);
	files_make_folders(folder);
	const bool kept = files_keep(path, first, sizeof first);
	size_t size_bytes = 0;
	size_t part_bytes = 0;
	uint8_t *read = files_read(path, 64, &size_bytes);
	check("files: a file kept in folders made for it reads back whole, and nothing is left of its .part",
		kept && read && size_bytes == sizeof first && memcmp(read, first, sizeof first) == 0 &&
			!files_read("tests/files_made/a/b/kept.bin.part", 64, &part_bytes));
	free(read);
	const bool again = files_keep(path, second, sizeof second);
	read = files_read(path, 64, &size_bytes);
	check("files: a file kept again takes the first one's place",
		again && read && size_bytes == sizeof second && memcmp(read, second, sizeof second) == 0);
	free(read);
	check("files: a file larger than is asked for isn't read, nor one that isn't there, nor is one kept in no folder",
		!files_read(path, 8, &size_bytes) && !files_read("tests/files_made/a/none.bin", 64, &size_bytes) &&
			!files_keep("tests/files_made/none/kept.bin", first, sizeof first));
	(void)remove(path);
	(void)rmdir("tests/files_made/a/b");
	(void)rmdir("tests/files_made/a");
	(void)rmdir("tests/files_made");
}

#include "city_test.h"

// A picture of heights as the server would send it: the pixel for a height in metres.
static uint32_t height_pixel(double metres)
{
	return 0xFF000000u | (uint32_t)lround((metres + 32768.0) * 256.0);
}

// A tile of heights from a file, or NULL.
static int16_t *heights_from(const char *path)
{
	size_t size_bytes = 0;
	uint8_t *const bytes = read_file(path, &size_bytes);
	Image picture;
	int16_t *heights = NULL;
	if (bytes && image_decode(&picture, bytes, size_bytes, path)) {
		heights = terrain_decode(picture.argb, picture.width, picture.height);
		image_free(&picture);
	}
	free(bytes);
	return heights;
}

// What tiles_select is told of every tile's land, for the checks: the two heights `context` points at.
static bool land_between(void *context, TileKey key, float *low, float *high)
{
	(void)key;
	const float *const heights = context;
	*low = heights[0];
	*high = heights[1];
	return true;
}

static void check_terrain(void)
{
	static Terrain terrain;
	terrain_init(&terrain);
	static uint32_t picture[TERRAIN_PIXELS * TERRAIN_PIXELS];

	// A pixel's colour is its height: 1,000.5 m, the sea's floor, and Everest.
	const double metres[3] = { 1000.5, -50.0, 8848.0 };
	const int16_t steps[3] = { 2001, 0, 17696 };
	bool decoded = true;
	for (uint32_t k = 0; k < 3; k++) {
		for (uint32_t i = 0; i < TERRAIN_PIXELS * TERRAIN_PIXELS; i++)
			picture[i] = height_pixel(metres[k]);
		int16_t *const heights = terrain_decode(picture, TERRAIN_PIXELS, TERRAIN_PIXELS);
		decoded = decoded && heights && heights[0] == steps[k] && heights[TERRAIN_PIXELS * TERRAIN_PIXELS - 1] == steps[k];
		free(heights);
	}
	check("terrain: a pixel's colour is read as its height in half metres, and the sea's floor as the sea", decoded);
	check("terrain: a picture that isn't 256 pixels square is no tile", !terrain_decode(picture, 128, 256));
	check("terrain: with no tile held, the land is at the sea's level",
		terrain_height(&terrain, 0.5, 0.5, TERRAIN_ZOOM_MAX, NULL) == 0.0f);

	// The whole Earth's tile, built into the app, and one of the Alps as Amazon sent it: zoom 5, column 16, row 11.
	const double degrees = 3.14159265358979323846 / 180.0;
	int16_t *const world = heights_from("assets/land_0.png");
	int16_t *const alps = heights_from("tests/land_sample.png");
	check("terrain: the built-in tile and the sample decode", world && alps);
	if (!world || !alps) {
		free(world);
		free(alps);
		return;
	}
	const TerrainKey alps_key = terrain_key(5, 16, 11);
	check("terrain: the whole Earth's tile is held", terrain_put(&terrain, terrain_key(0, 0, 0), world));
	uint32_t found = 99;
	const float tibet = terrain_height(&terrain, 33.0 * degrees, 88.0 * degrees, TERRAIN_ZOOM_MAX, &found);
	const float pacific = terrain_height(&terrain, 0.0, -140.0 * degrees, 3, NULL);
	const float coarse_alps = terrain_height(&terrain, 45.9 * degrees, 7.0 * degrees, 5, NULL);
	app_log("terrain: from the whole Earth's tile, Tibet is %.0f m high, the Pacific %.0f and the Alps %.0f",
		(double)tibet, (double)pacific, (double)coarse_alps);
	check("terrain: in it Tibet stands over 4,000 m, and the Pacific is sea",
		tibet > 4000.0f && tibet < 6500.0f && pacific == 0.0f && found == 0);
	check("terrain: the Alps' tile is the one that holds Mont Blanc",
		terrain_tile_at(45.83 * degrees, 6.86 * degrees, 5) == alps_key && !terrain_holds(&terrain, alps_key));
	check("terrain: and it is held", terrain_put(&terrain, alps_key, alps) && terrain_holds(&terrain, alps_key));
	float highest = 0.0f;
	for (double lat = 45.7; lat <= 46.0; lat += 0.01)
		for (double lon = 6.7; lon <= 7.1; lon += 0.01)
			highest = fmaxf(highest, terrain_height(&terrain, lat * degrees, lon * degrees, TERRAIN_ZOOM_MAX, &found));
	const float plain = terrain_height(&terrain, 45.05 * degrees, 9.7 * degrees, 5, NULL);
	const float sea = terrain_height(&terrain, 43.5 * degrees, 8.5 * degrees, 5, NULL);
	app_log("terrain: from the Alps' tile, the highest about Mont Blanc is %.0f m, the Po's plain %.0f and the sea %.0f",
		(double)highest, (double)plain, (double)sea);
	check("terrain: about Mont Blanc the land stands over 2,800 m, finer than the whole Earth's tile has it",
		highest > 2800.0f && highest < 4900.0f && highest > coarse_alps + 300.0f && found == 5);
	check("terrain: the Po's plain is low, and the Ligurian Sea is sea", plain >= 0.0f && plain < 300.0f && sea == 0.0f);
	uint32_t elsewhere = 99;
	(void)terrain_height(&terrain, 10.0 * degrees, 100.0 * degrees, 5, &elsewhere);
	check("terrain: a place with no tile of its zoom takes its height from the nearest held above", elsewhere == 0);

	char url[TERRAIN_NAME_MAX];
	char path[TERRAIN_NAME_MAX];
	char folder[TERRAIN_NAME_MAX];
	terrain_url(alps_key, url);
	terrain_cache_path(terrain_key(11, 1100, 700), path);
	terrain_cache_folder(terrain_key(11, 1100, 700), folder);
	check("terrain: a tile's address is its zoom, column and row",
		strcmp(url, "https://s3.amazonaws.com/elevation-tiles-prod/terrarium/5/16/11.png") == 0);
	check("terrain: its file in the cache is in a folder of 64 rows and columns",
		strcmp(path, "game:/cache/dem/11/10/17/60_12.png") == 0 && strcmp(folder, "game:/cache/dem/11/10/17") == 0);

	// Land that rises 20 m a pixel to the east, in a tile of zoom 9 just north of the equator at longitude 0, where
	// a pixel is as wide as a cell of a level 11 patch's grid: 305.75 m.
	for (uint32_t i = 0; i < TERRAIN_PIXELS * TERRAIN_PIXELS; i++)
		picture[i] = height_pixel(100.0 + 20.0 * (double)(i % TERRAIN_PIXELS));
	const TerrainKey ramp_key = terrain_key(9, 256, 255);
	const TileKey patch = tile_key(11, 1021, 2051);
	const TileKey beside = tile_key(11, 1021, 2052);
	check("terrain: a patch of level 11 takes its heights from zoom 9", terrain_zoom_for(patch) == 9 &&
		terrain_zoom_for(tile_key(TILE_Z_MAX, 0, 0)) == TERRAIN_ZOOM_MAX &&
		terrain_zoom_for(tile_key(TILE_Z_MIN, 0, 0)) == 0);
	TerrainKey wanted[8];
	const TileKey two[2] = { patch, beside };
	check("terrain: two patches over one tile want that tile, once",
		terrain_wanted(two, 2, wanted, 8) == 1 && wanted[0] == ramp_key);
	const TileKey mixed[2] = { patch, tile_key(4, 3, 9) };
	const uint32_t mixed_count = terrain_wanted(mixed, 2, wanted, 8);
	check("terrain: of the tiles patches want, the coarsest come first",
		mixed_count >= 2 && terrain_zoom(wanted[0]) == 2 && wanted[mixed_count - 1] == ramp_key);
	check("terrain: until its tile is held, a patch's relief would come from the whole Earth's",
		terrain_coarsest(&terrain, patch) == 0);
	check("terrain: the tile is held",
		terrain_put(&terrain, ramp_key, terrain_decode(picture, TERRAIN_PIXELS, TERRAIN_PIXELS)));
	check("terrain: and then from its own zoom", terrain_coarsest(&terrain, patch) == 9);
	const uint32_t generation = terrain.generation;
	check("terrain: a tile held twice is held once, and each that arrives is counted",
		!terrain_put(&terrain, ramp_key, terrain_decode(picture, TERRAIN_PIXELS, TERRAIN_PIXELS)) &&
			terrain.generation == generation && terrain.held == 3 && generation == 3);

	static uint32_t relief[TERRAIN_RELIEF_WORDS];
	static uint32_t relief_beside[TERRAIN_RELIEF_WORDS];
	TerrainPatch made;
	TerrainPatch made_beside;
	terrain_relief(&terrain, patch, relief, &made);
	terrain_relief(&terrain, beside, relief_beside, &made_beside);
	const uint32_t side = TILE_SEGMENTS + 1;
	const float cell_m = (float)(tile_span(11) / TILE_SEGMENTS * TERRAIN_EARTH_RADIUS_M);
	bool rises = true;
	bool joined = true;
	bool hung = true;
	for (uint32_t j = 0; j < side; j++) {
		for (uint32_t i = 0; i < side; i++) {
			float lift = 0.0f;
			float east = 0.0f;
			float north = 0.0f;
			terrain_relief_vertex(relief + (size_t)(j * side + i) * TERRAIN_VERTEX_WORDS, &lift, &east, &north);
			float first = 0.0f;
			float first_east = 0.0f;
			float first_north = 0.0f;
			terrain_relief_vertex(relief + (size_t)(j * side) * TERRAIN_VERTEX_WORDS, &first, &first_east, &first_north);
			const float rise_m = (lift - first) * (float)TERRAIN_EARTH_RADIUS_M;
			rises = rises && near(rise_m, 20.0f * (float)i, 1.0f) && near(east, 20.0f / cell_m, 0.002f) &&
				near(north, 0.0f, 0.002f);
		}
		// The patch's east edge is the west edge of the patch beside it.
		joined = joined && memcmp(relief + (size_t)(j * side + TILE_SEGMENTS) * TERRAIN_VERTEX_WORDS,
			relief_beside + (size_t)(j * side) * TERRAIN_VERTEX_WORDS, TERRAIN_VERTEX_WORDS * sizeof relief[0]) == 0;
		// The skirts: north, south, west and east, each vertex as the edge's it hangs from.
		const uint32_t edges[4] = { j, TILE_SEGMENTS * side + j, j * side, j * side + TILE_SEGMENTS };
		for (uint32_t edge = 0; edge < 4; edge++)
			hung = hung && memcmp(relief + (size_t)(TILE_GRID_VERTICES + edge * side + j) * TERRAIN_VERTEX_WORDS,
				relief + (size_t)edges[edge] * TERRAIN_VERTEX_WORDS, TERRAIN_VERTEX_WORDS * sizeof relief[0]) == 0;
	}
	const float metre = 1.0f / (float)TERRAIN_EARTH_RADIUS_M;
	app_log("terrain: the patch's relief is from %.0f m to %.0f m, made of zoom %u", (double)(made.low / metre),
		(double)(made.high / metre), (unsigned)made.coarsest);
	check("terrain: a patch's relief has the land's height at each vertex, and its slope east and north", rises);
	check("terrain: two patches give the vertices they share the same relief, so the ground has no crack", joined);
	check("terrain: a skirt's vertices have the relief of the edge they hang from", hung);
	check("terrain: the relief says how low and how high its land is, and what zoom it came from",
		near((made.high - made.low) / metre, 640.0f, 2.0f) && made.low > 0.0f && made.coarsest == 9 &&
			near((made_beside.low - made.low) / metre, 640.0f, 2.0f));

	// The land for buildings to stand on: the ground's own heights at the corners of its finest cells, which are
	// the vertices of a patch of its finest level, here one a little north of the equator at 0.1 east, clear of
	// the equator, where the tile of heights ends.
	const TileKey finest = tile_key(TILE_Z_MAX, (1u << TILE_Z_MAX) / 2 - 2, (1u << TILE_Z_MAX) + 5);
	static float ground[(TILE_SEGMENTS + 1) * (TILE_SEGMENTS + 1)];
	const uint32_t ground_zoom = terrain_ground(&terrain, (int64_t)tile_row(finest) * TILE_SEGMENTS,
		(int64_t)tile_col(finest) * TILE_SEGMENTS, side, side, ground);
	TerrainPatch finest_made;
	terrain_relief(&terrain, finest, relief, &finest_made);
	float apart = 0.0f;
	for (uint32_t k = 0; k < side * side; k++) {
		float lift = 0.0f;
		float east = 0.0f;
		float north = 0.0f;
		terrain_relief_vertex(relief + (size_t)k * TERRAIN_VERTEX_WORDS, &lift, &east, &north);
		apart = fmaxf(apart, fabsf(lift * (float)TERRAIN_EARTH_RADIUS_M - ground[k]));
	}
	app_log("terrain: the land for buildings is from %.1f m to %.1f m across a patch, %.4f m from its relief at most",
		(double)ground[0], (double)ground[side - 1], (double)apart);
	check("terrain: the land buildings stand on is the ground's relief, vertex for vertex",
		ground_zoom == 9 && finest_made.coarsest == 9 && apart < 0.01f && ground[side - 1] - ground[0] > 30.0f &&
			near(ground[(side - 1) * side] - ground[0], 0.0f, 0.5f));
	TerrainKey under[4];
	// A degree north of the equator, where no edge of a tile is near.
	const uint32_t under_count = terrain_ground_tiles((int64_t)4050 * TILE_SEGMENTS - 2,
		(int64_t)tile_col(finest) * TILE_SEGMENTS - 2, side + 4, side + 4, under, 4);
	check("terrain: and comes, at its finest, from the one tile of zoom 11 over it",
		under_count == 1 && under[0] == terrain_key(11, 1024, 1018));
	const uint32_t across_count = terrain_ground_tiles((int64_t)(1u << TILE_Z_MAX) / 2 * TILE_SEGMENTS - 2, -2, 5, 5,
		under, 4);
	check("terrain: or from four, where it lies across the equator and 180 west",
		across_count == 4 && under[0] == terrain_key(11, 2047, 1023) && under[1] == terrain_key(11, 0, 1023) &&
			under[2] == terrain_key(11, 2047, 1024) && under[3] == terrain_key(11, 0, 1024));

	// More tiles than are held: the one looked up longest ago goes, the whole Earth's never, nor those just touched.
	terrain_touch(&terrain, &ramp_key, 1);
	for (uint32_t i = 0; i < TERRAIN_HELD; i++) {
		(void)terrain_put(&terrain, terrain_key(10, i, 0), terrain_decode(picture, TERRAIN_PIXELS, TERRAIN_PIXELS));
		terrain_touch(&terrain, &ramp_key, 1);
	}
	check("terrain: with more tiles than it holds, the oldest go, but not the whole Earth's nor one the view needs",
		terrain.held == TERRAIN_HELD && terrain_holds(&terrain, terrain_key(0, 0, 0)) && terrain_holds(&terrain, ramp_key) &&
			!terrain_holds(&terrain, alps_key) && terrain_holds(&terrain, terrain_key(10, TERRAIN_HELD - 1, 0)));
	terrain_free(&terrain);

	// The reliefs held: one being drawn from is never written over.
	static ReliefCache reliefs;
	relief_cache_init(&reliefs);
	const int32_t first_slot = relief_cache_take(&reliefs, patch, 10);
	check("terrain: a patch's relief is given a slot, and found there",
		first_slot >= 0 && relief_cache_find(&reliefs, patch) == first_slot && relief_cache_find(&reliefs, beside) < 0);
	const int32_t better_slot = relief_cache_take(&reliefs, patch, 11);
	check("terrain: made again of better heights it is given another, as the first may still be drawn from",
		better_slot >= 0 && better_slot != first_slot && relief_cache_find(&reliefs, patch) == better_slot);
	uint32_t given = 0;
	for (uint32_t i = 0; i < RELIEF_SLOTS + 8; i++)
		given += relief_cache_take(&reliefs, tile_key(12, 7, i), 12) >= 0;
	check("terrain: with every slot drawn from in the last frames, there is none to give",
		given == RELIEF_SLOTS - 2 && relief_cache_take(&reliefs, beside, 13) < 0);
	const int32_t later = relief_cache_take(&reliefs, beside, 20);
	check("terrain: later, a slot no longer drawn from is given",
		later == first_slot && relief_cache_find(&reliefs, beside) == later &&
			relief_cache_find(&reliefs, patch) == better_slot);

	// The camera stands on the land: 6.4 km up, the place it looks at is the frame's centre, and its height above
	// the sphere has the land's in it.
	const float width = 1280.0f;
	const float height = 720.0f;
	Camera camera = { .lat = 0.5, .lon = 1.5, .altitude = 0.001f, .ground = 0.001f, .under = 0.0004f };
	camera_update(&camera, width / height);
	float x = 0.0f;
	float y = 0.0f;
	const bool seen = camera_project(
		&camera, vec3_scale(sphere_point((float)camera.lat, (float)camera.lon), 1.001f), width, height, &x, &y);
	check("camera: on land, the place it looks at is on the land, at the frame's centre",
		seen && near(x, width / 2.0f, 1.0f) && near(y, height / 2.0f, 1.0f));
	check("camera: its height is above the sphere, and it knows how far above the land under it that is",
		near(camera.height, 0.002f, 1e-6f) && near(camera.clear, 0.0016f, 1e-6f));

	// Low over the equator and looking at the horizon, the bottom of the frame meets the sea 4 km ahead: the tiles
	// under and behind the camera show only if their land stands high.
	Camera level = { .lat = 0.0, .lon = 0.2, .altitude = 0.002f, .tilt = 80.0f * APP_DEGREES };
	camera_update(&level, width / height);
	static TileSeen seen_tiles[TILE_PATCHES_MAX];
	uint32_t spared = 0;
	const uint32_t over_sea = tiles_select(&level, height, 0.0f, NULL, NULL, seen_tiles, TILE_PATCHES_MAX, NULL);
	const uint32_t over_any =
		tiles_select(&level, height, TERRAIN_HIGHEST, NULL, NULL, seen_tiles, TILE_PATCHES_MAX, NULL);
	float land[2] = { 0.0f, 0.0f };
	const uint32_t known_flat =
		tiles_select(&level, height, TERRAIN_HIGHEST, land_between, land, seen_tiles, TILE_PATCHES_MAX, &spared);
	app_log("terrain: a level view from 2 km takes %u tiles of a plain sphere, %u if the land may stand 9 km high",
		(unsigned)over_sea, (unsigned)over_any);
	check("terrain: a view takes more tiles where the land may stand high than of a plain sphere",
		over_any > over_sea && over_sea > 0 && over_any < TILE_PATCHES_MAX);
	check("terrain: and is spared those whose land is known not to reach it",
		known_flat == over_sea && spared == over_any - over_sea);
	land[1] = TERRAIN_HIGHEST;
	check("terrain: but none whose land is known to stand as high as any",
		tiles_select(&level, height, TERRAIN_HIGHEST, land_between, land, seen_tiles, TILE_PATCHES_MAX, &spared) ==
			over_any && spared == 0);

	// Over land 4.5 km high, a camera 300 m above it is 300 m from the ground, and the ground is as fine as it comes.
	Camera plateau = { .lat = 0.55, .lon = 1.5, .altitude = CAMERA_ALTITUDE_MIN, .ground = 0.0007f, .under = 0.0007f };
	camera_update(&plateau, width / height);
	const uint32_t count = tiles_select(&plateau, height, TERRAIN_HIGHEST, NULL, NULL, seen_tiles, TILE_PATCHES_MAX, NULL);
	float nearest = 1.0f;
	uint32_t nearest_z = 0;
	for (uint32_t i = 0; i < count; i++) {
		if (seen_tiles[i].distance < nearest) {
			nearest = seen_tiles[i].distance;
			nearest_z = tile_z(seen_tiles[i].key);
		}
	}
	check("terrain: over high land, the ground under the camera is as far as the camera is above the land",
		count > 0 && near(nearest, CAMERA_ALTITUDE_MIN, CAMERA_ALTITUDE_MIN * 0.05f) && nearest_z == TILE_Z_MAX);
}

static void check_city_near(void)
{
	// The tiles about a place in Vienna, where a tile is 1.6 km wide.
	const double lat = 48.2082 * (double)APP_DEGREES;
	const double lon = 16.3738 * (double)APP_DEGREES;
	uint32_t at_x = 0;
	uint32_t at_y = 0;
	city_tile_at(lat, lon, &at_x, &at_y);
	uint32_t keys[CITY_NEAR_MAX];
	const uint32_t count = city_tiles_near(lat, lon, 2600.0, keys, CITY_NEAR_MAX);
	bool apart_and_near = count >= 9;
	double before = 0.0;
	bool in_order = true;
	for (uint32_t i = 0; i < count; i++) {
		for (uint32_t j = 0; j < i; j++)
			apart_and_near = apart_and_near && keys[i] != keys[j];
		double tile_lat = 0.0;
		double tile_lon = 0.0;
		double width_m = 0.0;
		city_tile_middle(city_key_x(keys[i]), city_key_y(keys[i]), &tile_lat, &tile_lon, &width_m);
		const double north_m = (tile_lat - lat) * CITY_EARTH_RADIUS_M;
		const double east_m = (tile_lon - lon) * cos(lat) * CITY_EARTH_RADIUS_M;
		const double from_middle = hypot(north_m, east_m);
		// No tile further than the radius and half a tile's diagonal has any part within the radius.
		apart_and_near = apart_and_near && from_middle <= 2600.0 + width_m * 0.72;
		in_order = in_order && from_middle >= before - 1.0;
		before = from_middle;
	}
	check("city: the tiles near a place are each a different one, none of them out of reach, the place's own first",
		apart_and_near && in_order && keys[0] == city_key(at_x, at_y));
	check("city: a tile's key gives back its column and row",
		city_key_x(city_key(16383, 5)) == 16383 && city_key_y(city_key(16383, 5)) == 5 && city_key(0, 0) != CITY_NONE);

	// The corner four tiles meet at, a tile's width and half from the seam at 180 degrees: a hundred metres about
	// it reach those four and no more, and three kilometres reach tiles on both sides of the seam.
	double corner_lat = 0.0;
	double corner_lon = 0.0;
	double width_m = 0.0;
	city_tile_middle(16382, 8000, &corner_lat, &corner_lon, &width_m);
	corner_lat += 0.5 * width_m / CITY_EARTH_RADIUS_M;
	corner_lon += 0.5 * width_m / (CITY_EARTH_RADIUS_M * cos(corner_lat));
	const uint32_t at_corner = city_tiles_near(corner_lat, corner_lon, 100.0, keys, CITY_NEAR_MAX);
	bool four = at_corner == 4;
	for (uint32_t i = 0; i < at_corner; i++)
		four = four && (city_key_x(keys[i]) == 16382 || city_key_x(keys[i]) == 16383) &&
			(city_key_y(keys[i]) == 7999 || city_key_y(keys[i]) == 8000);
	check("city: a hundred metres about the corner of four tiles reach those four", four);
	const uint32_t by_seam = city_tiles_near(corner_lat, corner_lon, 3000.0, keys, CITY_NEAR_MAX);
	bool west = false;
	bool east = false;
	for (uint32_t i = 0; i < by_seam; i++) {
		west = west || city_key_x(keys[i]) == 0;
		east = east || city_key_x(keys[i]) == 16383;
	}
	check("city: by the seam at 180 degrees the tiles near go round it", west && east);
	check("city: no more tiles are given than are asked for, the nearest of them",
		city_tiles_near(lat, lon, 2600.0, keys, 3) == 3 && keys[0] == city_key(at_x, at_y));

	// The server's description of its tiles, and others that must send no request anywhere.
	static const char described[] = "{\"tilejson\":\"3.0.0\",\"tiles\":[\"https://tiles.openfreemap.org/planet/"
		"20261216_001001_pt/{z}/{x}/{y}.pbf\"],\"minzoom\":0,\"maxzoom\":14}";
	static const char elsewhere[] =
		"{\"tiles\":[\"https://tiles.example.org/planet/20261216_001001_pt/{z}/{x}/{y}.pbf\"]}";
	static const char climbing[] = "{\"tiles\":[\"https://tiles.openfreemap.org/planet/../other/{z}/{x}/{y}.pbf\"]}";
	static const char spaced[] = "{ \"tiles\" : [ \"https://tiles.openfreemap.org/planet/v9/{z}/{x}/{y}.pbf\" ] }";
	char base[CITY_BASE_MAX] = "";
	check("city: the address the tiles are under is read from the server's description of them",
		city_tiles_base(described, sizeof described - 1, base) &&
			strcmp(base, "https://tiles.openfreemap.org/planet/20261216_001001_pt") == 0 &&
			city_tiles_base(spaced, sizeof spaced - 1, base) &&
			strcmp(base, "https://tiles.openfreemap.org/planet/v9") == 0);
	check("city: an address on another server, one that climbs out of its folder, and a description cut short are "
		  "refused",
		!city_tiles_base(elsewhere, sizeof elsewhere - 1, base) &&
			!city_tiles_base(climbing, sizeof climbing - 1, base) && !city_tiles_base(described, 60, base) &&
			!city_tiles_base("", 0, base));
}


static void check_city_view(void)
{
	// A tile on the equator, seen straight down from a kilometre over its middle by a view that takes in 500 m of
	// the ground each way: east is to its right and north up.
	const double eye[3] = { 0.0, 0.0, 1.0 + 1000.0 / CITY_EARTH_RADIUS_M };
	float place[CITY_PLACE_CONSTANTS];
	city_place(0.0, 0.0, 0.0, eye, 0.0, 0.0, 1.0f, place);
	// On land a kilometre high the tile's middle is where the camera is, and a metre east of it is as much
	// longer as the land is further from the Earth's centre than the sea.
	float high[CITY_PLACE_CONSTANTS];
	city_place(0.0, 0.0, 1000.0, eye, 0.0, 0.0, 1.0f, high);
	check("city view: a tile on high land is placed that high, its metres as much longer",
		near(place[2], -1000.0f / (float)CITY_EARTH_RADIUS_M, 1e-9f) && near(high[2], 0.0f, 1e-9f) &&
			near(high[4] - place[4], 1000.0f / (float)CITY_EARTH_RADIUS_M, 2e-7f) && place[4] == 1.0f &&
			near(high[9] - place[9], 1000.0f / (float)CITY_EARTH_RADIUS_M, 2e-7f));
	const float down[3] = { 0.0f, 0.0f, -1.0f };
	const float away[3] = { 0.0f, 0.0f, 1.0f };
	const float east[3] = { 1.0f, 0.0f, 0.0f };
	const float north[3] = { 0.0f, 1.0f, 0.0f };
	const CityPart under = { .west_m = -50.0f, .south_m = -50.0f, .east_m = 50.0f, .north_m = 50.0f, .top_m = 20.0f };
	const CityPart far_east = { .west_m = 900.0f, .south_m = -50.0f, .east_m = 1000.0f, .north_m = 50.0f, .top_m = 20.0f };
	const CityPart far_south = {
		.west_m = -50.0f, .south_m = -1000.0f, .east_m = 50.0f, .north_m = -900.0f, .top_m = 20.0f,
	};
	const CityPart on_edge = { .west_m = 450.0f, .south_m = -50.0f, .east_m = 560.0f, .north_m = 50.0f, .top_m = 20.0f };
	// A kilometre east, a low block and a tower nearly as high as the camera, for a view that looks level.
	const CityPart low = { .west_m = 1000.0f, .south_m = -50.0f, .east_m = 1100.0f, .north_m = 50.0f, .top_m = 20.0f };
	const CityPart tall = { .west_m = 1000.0f, .south_m = -50.0f, .east_m = 1100.0f, .north_m = 50.0f, .top_m = 950.0f };
	const float south[3] = { 0.0f, -1.0f, 0.0f };
	check("city view: a part under the camera shows", city_part_shows(&under, place, down, east, north, 0.5f, 0.5f));
	check("city view: and doesn't to a view turned the other way",
		!city_part_shows(&under, place, away, east, north, 0.5f, 0.5f));
	check("city view: a part past the view's east edge, or past its south edge, doesn't show",
		!city_part_shows(&far_east, place, down, east, north, 0.5f, 0.5f) &&
		!city_part_shows(&far_south, place, down, east, north, 0.5f, 0.5f));
	check("city view: a wider view shows it", city_part_shows(&far_east, place, down, east, north, 1.2f, 0.5f));
	check("city view: a part across the edge shows", city_part_shows(&on_edge, place, down, east, north, 0.5f, 0.5f));
	// Looking east, south is to the right and away from the Earth's middle is up: the view takes in a hundred
	// metres over and under its own height at a kilometre.
	check("city view: a view that looks level from high up shows a tower that reaches it, and not a low block",
		city_part_shows(&tall, place, east, south, away, 0.5f, 0.1f) &&
		!city_part_shows(&low, place, east, south, away, 0.5f, 0.1f));
}

static void check_city_sample(void)
{
	// A tile as OpenFreeMap sent it on 22 December 2026, gzipped as it came: the middle of Vienna, column 8937,
	// row 5681 (assets/README.md has whose it is).
	enum { SAMPLE_X = 8937, SAMPLE_Y = 5681 };
	size_t packed_bytes = 0;
	uint8_t *const packed = read_file("tests/osm_sample.pbf.gz", &packed_bytes);
	uint8_t *tile = NULL;
	size_t tile_bytes = 0;
	const bool unpacked = packed && gzip_unpack(packed, packed_bytes, &tile, &tile_bytes);
	check("city: the sample of the server's tiles is read and unpacks", unpacked && tile_bytes > 100000);
	free(packed);
	if (!unpacked)
		return;
	CityMesh mesh;
	char why[CITY_WHY_MAX] = "";
	const clock_t start = clock();
	const bool made = city_mesh_make(&mesh, tile, tile_bytes, SAMPLE_X, SAMPLE_Y, NULL, why);
	const double seconds = (double)(clock() - start) / CLOCKS_PER_SEC;
	free(tile);
	check("city: the middle of Vienna, as the server sent it, makes a mesh that can be drawn",
		made && city_test_sound(&mesh) && mesh.buildings > 500 && mesh.index_count > 30000);
	if (!made) {
		app_log("city: the sample made no mesh: %s", why);
		return;
	}
	app_log("city: Vienna's middle, %u bytes: %u buildings and %u left out, %u vertices and %u triangles in %u "
			"parts, the tallest %.0f m, made in %.3f s",
		(unsigned)tile_bytes, (unsigned)mesh.buildings, (unsigned)mesh.left_out, (unsigned)mesh.vertex_count,
		(unsigned)(mesh.index_count / 3), (unsigned)mesh.part_count, (double)mesh.tallest_m, seconds);
	// As crowded a tile as an old city has: a mesh that left many of its buildings out would show streets of gaps.
	check("city: the mesh has room for all the buildings of the middle of Vienna, in more parts than one",
		mesh.left_out == 0 && mesh.buildings > 2000 && mesh.part_count > 1);
	// The cathedral's spire is 136 m, and nothing in the middle of Vienna is three times that.
	check("city: its tallest roof is a tower's and no skyscraper's", mesh.tallest_m > 40.0f && mesh.tallest_m < 400.0f);
	// Its parks: the Stadtpark, the Volksgarten, the Burggarten and the gardens along the Ring.
	app_log("city: and %u trees, %u left out, in %u parts of their own after the buildings'", (unsigned)mesh.trees,
		(unsigned)mesh.trees_left_out, (unsigned)mesh.tree_parts);
	check("city: the parks of the middle of Vienna are planted with trees, in parts after the buildings'",
		mesh.trees > 30 && mesh.tree_parts >= 1 && mesh.tree_parts < mesh.part_count &&
			mesh.vertex_count > mesh.trees * CITY_TREE_VERTICES);
	// The middle of Vienna is blocks built round courtyards. A roof cut wrongly lies over itself or over a hole,
	// and its triangles then come to more than the roof is to cover.
	const CityTestFound roofs = city_test_find(&mesh, (CityTestBox){ -4000.0f, -4000.0f, 4000.0f, 4000.0f });
	app_log("city: of its %u holes, %u are cut out of the roofs, whose %u triangles cover %.0f m2 of the %.0f they "
		"are to", (unsigned)mesh.holes, (unsigned)mesh.holes_cut, (unsigned)roofs.roof_triangles,
		(double)roofs.roof_m2, (double)mesh.roof_m2);
	check("city: its courtyards are open: nearly every hole is cut out of its roof",
		mesh.holes > 200 && mesh.holes_cut * 100 >= mesh.holes * 95);
	check("city: its roofs cover what its outlines go round less the holes cut, to a part in a hundred",
		fabsf(roofs.roof_m2 - mesh.roof_m2) <= 0.01f * mesh.roof_m2);
	double lat = 0.0;
	double lon = 0.0;
	double width_m = 0.0;
	city_tile_middle(SAMPLE_X, SAMPLE_Y, &lat, &lon, &width_m);
	// A tile's outlines run a little past its edges, where they are cut.
	const double reach = width_m * 0.5 * 1.1 * CITY_UNITS_PER_METRE;
	const double roof = ((double)mesh.tallest_m + 0.2) * CITY_UNITS_PER_METRE;
	bool within = true;
	double highest = 0.0;
	for (uint32_t i = 0; i < mesh.vertex_count; i++) {
		const uint32_t *const words = mesh.vertices + (size_t)i * CITY_VERTEX_WORDS;
		const double east = (double)(int16_t)(words[0] & 0xFFFFu);
		const double north = (double)(int16_t)(words[0] >> 16);
		const double up = (double)(int16_t)(words[1] & 0xFFFFu);
		within = within && fabs(east) <= reach && fabs(north) <= reach && up >= 0.0 && up <= roof;
		highest = up > highest ? up : highest;
	}
	check("city: every vertex of it lies in the tile or just past its edges, from the ground to the tallest roof",
		within && fabs(highest / CITY_UNITS_PER_METRE - (double)mesh.tallest_m) < 0.2);
	// Its buildings' parts are each of one corner of the tile, so a view of a street needs few of them.
	double boxes_m2 = 0.0;
	const uint32_t built_parts = mesh.part_count - mesh.tree_parts;
	for (uint32_t p = 0; p < built_parts; p++)
		boxes_m2 += ((double)mesh.parts[p].east_m - (double)mesh.parts[p].west_m) *
			((double)mesh.parts[p].north_m - (double)mesh.parts[p].south_m);
	const double share = boxes_m2 / (double)built_parts / (width_m * width_m);
	app_log("city: the box about a part of it is %.0f%% of the tile on average", share * 100.0);
	check("city: a part of it holds neighbours: the box about one is a third of the tile at most, on average",
		built_parts > 1 && share <= 0.33);
	city_mesh_free(&mesh);
}

// A text grown a piece at a time, for the tile sets and meshes the checks make.
typedef struct {
	char *text;
	size_t length;
	size_t room;
} Text;

static void text_add(Text *text, const char *format, ...)
{
	va_list arguments;
	va_start(arguments, format);
	const int added = vsnprintf(text->text + text->length, text->room - text->length, format, arguments);
	va_end(arguments);
	if (added > 0 && text->length + (size_t)added < text->room)
		text->length += (size_t)added;
}

static void check_json(void)
{
	static const char sample[] =
		" { \"name\" : \"a \\\"b\\\" } ] c\\/d\", \"list\":[1, -2.5e3, [3,4], {\"x\":[]} , \"]\"],\n"
		"\"deep\":{\"list\":[7],\"name\":\"inner\"}, \"flag\":true, \"none\":null, \"last\": 0.125 }";
	const Json all = json_text(sample, sizeof sample - 1);
	Json value = { 0 };
	Json inner = { 0 };
	char text[32];
	double number = 0.0;
	check("json: an object is told from an array, a string and a number",
		json_kind(all) == '{' && json_member(all, "list", &value) && json_kind(value) == '[' &&
		json_member(all, "name", &value) && json_kind(value) == '"' && json_member(all, "last", &value) &&
		json_kind(value) == '0' && json_member(all, "flag", &value) && json_kind(value) == 't');
	check("json: a string comes with its escaped quotes and slashes undone, whatever brackets it holds",
		json_member(all, "name", &value) && json_string(value, text, sizeof text) &&
		strcmp(text, "a \"b\" } ] c/d") == 0);
	check("json: a string longer than its room is refused and left empty",
		json_member(all, "name", &value) && !json_string(value, text, 5) && text[0] == 0);
	check("json: a member is found past members that hold lists and objects, and one of the same name inside "
		"another object is not taken for it",
		json_member(all, "last", &value) && json_number(value, &number) && number == 0.125 &&
		json_member(all, "deep", &inner) && json_member(inner, "name", &value) &&
		json_string(value, text, sizeof text) && strcmp(text, "inner") == 0);
	check("json: a member that isn't there isn't found", !json_member(all, "lis", &value) &&
		!json_member(all, "x", &value));
	bool walked = json_member(all, "list", &inner) && json_count(inner) == 5 && json_first(inner, &value) &&
		json_number(value, &number) && number == 1.0;
	walked = walked && json_next(&value) && json_number(value, &number) && number == -2500.0;
	walked = walked && json_next(&value) && json_count(value) == 2;
	walked = walked && json_next(&value) && json_kind(value) == '{';
	walked = walked && json_next(&value) && json_string(value, text, sizeof text) && strcmp(text, "]") == 0;
	check("json: a list's elements come in order, numbers with signs and exponents, and end after the last",
		walked && !json_next(&value));
	check("json: an empty list has no first element", json_member(all, "deep", &inner) &&
		json_member(json_text("{\"x\":[ ]}", 9), "x", &value) && json_count(value) == 0 &&
		!json_first(value, &inner));
	static const char cut[] = "{\"a\":[1,2,{\"b\":\"c";
	check("json: a text cut short has no end, and a whole one ends at its last character",
		json_after(json_text(cut, sizeof cut - 1)) == NULL && json_after(all) == sample + sizeof sample - 1);
	check("json: a word is no number, and neither is a string", json_member(all, "flag", &value) &&
		!json_number(value, &number) && json_member(all, "name", &value) && !json_number(value, &number));
}

enum { EARTH_TEST_ROOM = 256 * 1024 };

// A tile of a square of land about latitude 0, longitude 0, `side` metres across, with the four tiles that
// quarter it under it, down to `levels`: each has a mesh, named for its level and place, but the one named as
// `set_at`, whose file is a tile set and which has nothing under it.
static void add_tile(Text *text, uint32_t level, uint32_t i, uint32_t j, uint32_t levels, double side,
	const char *set_at)
{
	const double size = side / (double)(1u << level);
	char name[32];
	(void)snprintf(name, sizeof name, "%u_%u_%u", (unsigned)level, (unsigned)i, (unsigned)j);
	const bool set = set_at && strcmp(name, set_at) == 0;
	text_add(text, "{\"children\":[");
	for (uint32_t child = 0; child < 4 && level < levels && !set; child++) {
		text_add(text, "%s", child ? "," : "");
		add_tile(text, level + 1, i * 2 + child % 2, j * 2 + child / 2, levels, side, set_at);
	}
	text_add(text, "],\"boundingVolume\":{\"box\":[%.3f,%.3f,%.3f,100,0,0,0,%.3f,0,0,0,%.3f]},", EARTH_RADIUS_M,
		-side / 2.0 + ((double)i + 0.5) * size, -side / 2.0 + ((double)j + 0.5) * size, size / 2.0, size / 2.0);
	text_add(text, "\"geometricError\":%.3f,\"refine\":\"REPLACE\",", size / 10.0);
	text_add(text, "\"content\":{\"uri\":\"/v1/t/%s.%s\"}}", name, set ? "json?part=1" : "glb");
}

static size_t make_tile_set(char *json, uint32_t levels, double side, const char *set_at)
{
	Text text = { json, 0, EARTH_TEST_ROOM };
	text_add(&text, "{\"asset\":{\"version\":\"1.0\"},\"geometricError\":1e11,\"root\":");
	add_tile(&text, 0, 0, 0, levels, side, set_at);
	text_add(&text, "}");
	return text.length;
}

static uint32_t tile_named(const EarthTree *tree, const char *name)
{
	for (uint32_t i = 0; i < tree->count; i++)
		if (strcmp(earth_uri(tree, i), name) == 0)
			return i;
	return EARTH_NONE;
}

static void hold(EarthTree *tree, const char *name, uint8_t state)
{
	const uint32_t tile = tile_named(tree, name);
	if (tile != EARTH_NONE)
		tree->nodes[tile].state = state;
}

static bool is_drawn(const EarthTree *tree, const EarthChosen *chosen, const char *name)
{
	const uint32_t tile = tile_named(tree, name);
	for (uint32_t i = 0; i < chosen->drawn_count; i++)
		if (chosen->drawn[i] == tile)
			return true;
	return false;
}

static void check_earth_tree(void)
{
	const double side = 4000.0;
	const double stretch = EARTH_RADIUS_M / EARTH_POLAR_RADIUS_M;
	double place[3];
	earth_place((const double[3]){ EARTH_RADIUS_M, 0.0, 0.0 }, place);
	bool placed = fabs(place[0]) < 1e-12 && fabs(place[1]) < 1e-12 && fabs(place[2] - 1.0) < 1e-12;
	earth_place((const double[3]){ 0.0, EARTH_RADIUS_M, 0.0 }, place);
	placed = placed && fabs(place[0] - 1.0) < 1e-12 && fabs(place[1]) < 1e-12 && fabs(place[2]) < 1e-12;
	earth_place((const double[3]){ 0.0, 0.0, EARTH_POLAR_RADIUS_M }, place);
	check("earth: Google's Earth lies on the app's sphere: latitude 0, longitude 0 at +z, 90 east at +x, and the "
		"north pole, 21 km nearer the centre, at +y",
		placed && fabs(place[0]) < 1e-12 && fabs(place[1] - 1.0) < 1e-12 && fabs(place[2]) < 1e-12);
	// A place at latitude 45 on the flattened Earth: its height above the equator's plane over its distance from
	// the poles' axis is the polar radius over the equator's, squared.
	const double flat = EARTH_POLAR_RADIUS_M / EARTH_RADIUS_M;
	const double on_sphere = atan(flat);
	check("earth: the sphere's latitude is turned back to the map's, the same at the equator and the poles and up "
		"to a tenth of a degree more between",
		fabs(earth_latitude(on_sphere) - 0.785398163) < 1e-8 && earth_latitude(0.0) == 0.0 &&
		fabs(earth_latitude(1.5707963) - 1.5707963) < 1e-6 && fabs(earth_latitude(-on_sphere) + 0.785398163) < 1e-8 &&
		earth_latitude(on_sphere) - on_sphere > 0.0016 && earth_latitude(on_sphere) - on_sphere < 0.0035);
	check("earth: and the map's latitude back to the sphere's, to where it came from",
		fabs(earth_sphere_latitude(0.785398163) - on_sphere) < 1e-8 && earth_sphere_latitude(0.0) == 0.0 &&
		fabs(earth_sphere_latitude(earth_latitude(-1.2)) + 1.2) < 1e-12 &&
		fabs(earth_latitude(earth_sphere_latitude(0.3)) - 0.3) < 1e-12);

	char *const json = malloc(EARTH_TEST_ROOM);
	EarthTree set;
	EarthTree tree;
	if (!json || !earth_tree_create(&set, EARTH_SET_NODES_MAX, EARTH_SET_NAMES_BYTES) ||
		!earth_tree_create(&tree, 64, 4096)) {
		check("earth: there is memory for a tile set", false);
		return;
	}
	size_t size = make_tile_set(json, 2, side, "2_3_3");
	const bool read = earth_tree_read(&set, json, size);
	check("earth: a tile set is read whole, a tile for each of its own and a name for each file",
		read && set.count == 21 && !set.full && tile_named(&set, "/v1/t/0_0_0.glb") == 0 &&
		tile_named(&set, "/v1/t/2_1_2.glb") != EARTH_NONE && tile_named(&set, "/v1/t/2_3_3.json?part=1") != EARTH_NONE);
	const uint32_t one = tile_named(&set, "/v1/t/1_1_0.glb");
	const uint32_t nested = tile_named(&set, "/v1/t/2_3_3.json?part=1");
	if (!read || one == EARTH_NONE || nested == EARTH_NONE) {
		check("earth: the tile set's tiles are found by name", false);
		return;
	}
	const EarthNode *node = &set.nodes[one];
	// The tile east of the middle and south of it: +x is east, +y north, and the box is 100 m thick up and down.
	check("earth: a tile's box is where its tile set has it, in the app's axes and Earth radii",
		fabs(node->centre[0] - 1000.0 / EARTH_RADIUS_M) < 1e-12 &&
		fabs(node->centre[1] + 1000.0 * stretch / EARTH_RADIUS_M) < 1e-12 && fabs(node->centre[2] - 1.0) < 1e-12 &&
		near(node->axes[0][2], (float)(100.0 / EARTH_RADIUS_M), 1e-10f) &&
		near(node->axes[1][0], (float)(1000.0 / EARTH_RADIUS_M), 1e-10f) &&
		near(node->axes[2][1], (float)(1000.0 * stretch / EARTH_RADIUS_M), 1e-10f) &&
		node->radius * EARTH_RADIUS_M > 1417.0 && node->radius * EARTH_RADIUS_M < 1450.0);
	check("earth: a tile has its error in Earth radii, its depth, and the four tiles under it",
		near(node->error, (float)(200.0 / EARTH_RADIUS_M), 1e-10f) && node->depth == 1 && node->child_count == 4 &&
		set.nodes[node->first_child].depth == 2 && set.nodes[0].depth == 0 && set.nodes[0].child_count == 4 &&
		strcmp(earth_uri(&set, node->first_child + 3), "/v1/t/2_3_1.glb") == 0);
	check("earth: a file named .json is a tile set, whatever follows its question mark, and the rest are meshes",
		set.nodes[nested].content == EARTH_CONTENT_TILESET && set.nodes[nested].child_count == 0 &&
		node->content == EARTH_CONTENT_MESH && node->state == EARTH_WAITING);

	const bool rooted = earth_tree_graft(&tree, EARTH_NONE, &set);
	const uint32_t under = tile_named(&tree, "/v1/t/2_3_3.json?part=1");
	check("earth: a tile set becomes an empty tree's root, tile for tile", rooted && tree.count == 21 &&
		under == nested && strcmp(earth_uri(&tree, one), "/v1/t/1_1_0.glb") == 0 &&
		!earth_tree_graft(&tree, EARTH_NONE, &set));
	size = make_tile_set(json, 1, side / 4.0, NULL);
	const bool again = earth_tree_read(&set, json, size) && set.count == 5;
	const bool grafted = again && under != EARTH_NONE && earth_tree_graft(&tree, under, &set);
	const EarthNode *const parent = &tree.nodes[under != EARTH_NONE ? under : 0];
	check("earth: a tile set goes under the tile whose file it is, which is then held, its tiles a level deeper "
		"each and under their own names",
		grafted && tree.count == 26 && parent->state == EARTH_HELD && parent->child_count == 1 &&
		parent->first_child == 21 && tree.nodes[21].depth == 3 && tree.nodes[21].child_count == 4 &&
		tree.nodes[21].first_child == 22 && tree.nodes[22].depth == 4 &&
		strcmp(earth_uri(&tree, 25), "/v1/t/1_1_1.glb") == 0 && strcmp(earth_uri(&tree, 21), "/v1/t/0_0_0.glb") == 0);
	check("earth: nothing goes under a tile that has tiles under it already", !earth_tree_graft(&tree, under, &set));
	size = make_tile_set(json, 3, side, NULL);
	const uint32_t leaf = tile_named(&tree, "/v1/t/2_0_0.glb");
	check("earth: a tile set a tree has no room for is refused, the tree left as it was and said to be full",
		earth_tree_read(&set, json, size) && set.count == 85 && leaf != EARTH_NONE &&
		!earth_tree_graft(&tree, leaf, &set) && tree.count == 26 && tree.full && tree.nodes[leaf].child_count == 0);
	check("earth: what is no tile set is refused", !earth_tree_read(&set, "{\"root\":[]}", 11) && set.count == 0 &&
		!earth_tree_read(&set, "{\"root\":{\"geometricError\":1}}", 29));

	char url[128];
	const bool with_both = earth_address(url, sizeof url, "https://tiles.example", "/v1/a.glb", "S1", "K1") &&
		strcmp(url, "https://tiles.example/v1/a.glb?session=S1&key=K1") == 0;
	const bool with_key = earth_address(url, sizeof url, "https://tiles.example", "/v1/a.json?session=S0", "S1", "K1") &&
		strcmp(url, "https://tiles.example/v1/a.json?session=S0&key=K1") == 0;
	check("earth: a file's address is the server, its name, and the session and the key where the name hasn't them",
		with_both && with_key);
	check("earth: an address that doesn't fit, or a name that is no path, is refused and left empty",
		!earth_address(url, 40, "https://tiles.example", "/v1/a.glb", "S1", "K1") && url[0] == 0 &&
		!earth_address(url, sizeof url, "https://tiles.example", "a.glb", "S1", "K1"));
	earth_tree_free(&tree);
	earth_tree_free(&set);
	free(json);
}

// A view straight down on latitude 0, longitude 0 from so many metres up, north up the frame, 1280 by 720.
static EarthView view_down(double metres)
{
	const float tan_half_y = tanf(20.0f * APP_PI / 180.0f);
	return (EarthView){
		.eye = { 0.0, 0.0, 1.0 + metres / EARTH_RADIUS_M },
		.forward = { 0.0f, 0.0f, -1.0f },
		.right = { 1.0f, 0.0f, 0.0f },
		.up = { 0.0f, 1.0f, 0.0f },
		.tan_half_x = tan_half_y * 16.0f / 9.0f,
		.tan_half_y = tan_half_y,
		.pixels = 720.0f / (2.0f * tan_half_y),
		.most_error = 16.0f,
	};
}

static void check_earth_view(void)
{
	char *const json = malloc(EARTH_TEST_ROOM);
	EarthTree tree;
	static EarthChosen chosen;
	if (!json || !earth_tree_create(&tree, 256, 16384)) {
		check("earth: there is memory for a tile set", false);
		return;
	}
	// A square 4 km across: its one tile is wrong by 400 m, the four under it by 200 m and the sixteen under
	// those by 100 m. From 20 km up 400 m is 20 pixels and 200 m is 10.
	if (!earth_tree_read(&tree, json, make_tile_set(json, 2, 4000.0, NULL))) {
		check("earth: the view's tile set is read", false);
		return;
	}
	static const char *const under[4] = { "/v1/t/1_0_0.glb", "/v1/t/1_1_0.glb", "/v1/t/1_0_1.glb", "/v1/t/1_1_1.glb" };
	EarthView view = view_down(20000.0);
	earth_select(&tree, &view, 0, &chosen);
	bool wants_under = chosen.want_count == 5 && chosen.wants[0] == 0;
	for (uint32_t i = 0; i < 4 && wants_under; i++)
		wants_under = tree.nodes[chosen.wants[1 + i]].depth == 1;
	check("earth: with no mesh held nothing is drawn, and the view asks for its tile and the four under it, the "
		"coarsest first", chosen.drawn_count == 0 && !chosen.whole && chosen.wanted == 5 && wants_under);
	hold(&tree, "/v1/t/0_0_0.glb", EARTH_HELD);
	earth_select(&tree, &view, 0, &chosen);
	check("earth: a tile too coarse for the view is drawn while those under it aren't held", chosen.drawn_count == 1 &&
		chosen.drawn[0] == 0 && chosen.whole && chosen.want_count == 4 && chosen.finest == 0);
	for (uint32_t i = 0; i < 3; i++)
		hold(&tree, under[i], EARTH_HELD);
	earth_select(&tree, &view, 0, &chosen);
	bool three = chosen.drawn_count == 4 && chosen.standing_count == 1 && chosen.drawn[3] == 0 &&
		chosen.standing[3] == 1 && chosen.marks[3] == EARTH_MARK_KINDS * 16 + 1 && chosen.whole &&
		chosen.want_count == 1 && chosen.wants[0] == tile_named(&tree, under[3]);
	for (uint32_t i = 0; i < 3 && three; i++)
		three = is_drawn(&tree, &chosen, under[i]) && !chosen.standing[i] &&
			chosen.marks[i] == EARTH_MARK_KINDS * 16 + 2;
	check("earth: with one of the four missing the three held are drawn, and the coarse tile after them stands in "
		"for the fourth, its mark under theirs so it shows through none of them", three);
	hold(&tree, under[3], EARTH_HELD);
	earth_select(&tree, &view, 0, &chosen);
	bool four = chosen.drawn_count == 4 && chosen.whole && chosen.want_count == 0 && chosen.finest == 1 &&
		chosen.standing_count == 0 && chosen.passed_count == 1 && chosen.passed[0] == 0;
	for (uint32_t i = 0; i < 4; i++)
		four = four && is_drawn(&tree, &chosen, under[i]) && chosen.marks[i] == 0;
	check("earth: once all four are held they are drawn in its place with no mark, nothing finer is asked for, "
		"and the coarse tile is one the view went through", four);

	hold(&tree, "/v1/t/0_0_0.glb", EARTH_WAITING);
	view = view_down(100000.0);
	earth_select(&tree, &view, 0, &chosen);
	check("earth: from further off the coarse tile is what the view wants, and the four finer ones held stand in "
		"for it until it comes", chosen.drawn_count == 4 && chosen.whole && chosen.want_count == 1 &&
		chosen.wants[0] == 0);
	hold(&tree, under[2], EARTH_WAITING);
	earth_select(&tree, &view, 0, &chosen);
	check("earth: three of them stand in as far as they go, the view isn't whole, and they ask for nothing",
		chosen.drawn_count == 3 && chosen.standing_count == 0 && !chosen.whole && chosen.want_count == 1 &&
		chosen.wants[0] == 0);
	const uint32_t root_retry = 100;
	tree.nodes[0].state = EARTH_FAILED;
	tree.nodes[0].retry_frame = root_retry;
	earth_select(&tree, &view, root_retry - 1, &chosen);
	const bool waits = chosen.want_count == 0;
	earth_select(&tree, &view, root_retry, &chosen);
	check("earth: a tile whose file failed isn't asked for again until its time comes", waits &&
		chosen.want_count == 1 && chosen.wants[0] == 0);

	// From 1.2 km up the sixteen are wanted, but the frame is 0.9 km by 1.6 km of the square's 4 km.
	hold(&tree, "/v1/t/0_0_0.glb", EARTH_HELD);
	hold(&tree, under[2], EARTH_HELD);
	view = view_down(1200.0);
	earth_select(&tree, &view, 0, &chosen);
	bool middle = chosen.drawn_count == 4 && chosen.want_count > 0 && chosen.wanted <= 12;
	for (uint32_t i = 0; i < chosen.want_count; i++)
		middle = middle && tree.nodes[chosen.wants[i]].depth == 2;
	check("earth: close to, only the tiles in the frame are asked for", middle &&
		tile_named(&tree, "/v1/t/2_0_0.glb") != chosen.wants[0]);
	bool no_corner = true;
	for (uint32_t i = 0; i < chosen.want_count; i++)
		no_corner = no_corner && chosen.wants[i] != tile_named(&tree, "/v1/t/2_0_0.glb") &&
			chosen.wants[i] != tile_named(&tree, "/v1/t/2_3_3.glb");
	check("earth: and none of the square's far corners", no_corner);

	// The same view with one quarter's tile not held, and one of the sixteen held: that one is drawn, its
	// quarter's tile stands in for the rest of the quarter, and the square's tile for the quarter not held.
	hold(&tree, under[3], EARTH_WAITING);
	hold(&tree, "/v1/t/2_1_1.glb", EARTH_HELD);
	earth_select(&tree, &view, 0, &chosen);
	uint32_t at_fine = EARTH_NONE;
	uint32_t at_quarter = EARTH_NONE;
	for (uint32_t i = 0; i < chosen.drawn_count; i++) {
		if (chosen.drawn[i] == tile_named(&tree, "/v1/t/2_1_1.glb"))
			at_fine = i;
		if (chosen.drawn[i] == tile_named(&tree, under[0]))
			at_quarter = i;
	}
	const uint32_t last = chosen.drawn_count - 1;
	check("earth: a fine tile is drawn before the tile standing in over it, and that before the one over both, "
		"each with a mark one under the last", chosen.drawn_count == 5 && chosen.standing_count == 4 &&
		chosen.whole && at_fine < at_quarter && at_quarter < last && chosen.drawn[last] == 0 &&
		!chosen.standing[at_fine] && chosen.marks[at_fine] == EARTH_MARK_KINDS * 16 + 3 &&
		chosen.standing[at_quarter] && chosen.marks[at_quarter] == EARTH_MARK_KINDS * 16 + 2 &&
		chosen.standing[last] && chosen.marks[last] == EARTH_MARK_KINDS * 16 + 1);
	const EarthNode *const missing = &tree.nodes[tile_named(&tree, under[3])];
	bool worst_first = chosen.want_count > 0 && chosen.wants[0] >= missing->first_child &&
		chosen.wants[0] < missing->first_child + missing->child_count;
	for (uint32_t i = 0; i < chosen.want_count; i++)
		worst_first = worst_first && chosen.wants[i] != tile_named(&tree, under[3]);
	check("earth: what shows the worst is asked for first, the finest tiles of the quarter with only the square's "
		"tile over it, and the quarter's own, a level between, is passed over", worst_first);
	hold(&tree, under[3], EARTH_HELD);
	hold(&tree, "/v1/t/2_1_1.glb", EARTH_WAITING);

	// A tile far from the eye may be wrong by more, up to twice; and which meshes the eye's place has no use for.
	EarthView relaxed = view_down(20000.0);
	relaxed.relax_from = 0.001f;
	check("earth: a tile may be wrong by twice as much from twice as far as a view says, and no more than that",
		earth_allowed(&view, 1.0f) == 16.0f && earth_allowed(&relaxed, 0.0005f) == 16.0f &&
		fabsf(earth_allowed(&relaxed, 0.0015f) - 24.0f) < 0.01f && earth_allowed(&relaxed, 0.01f) == 32.0f);
	const EarthView from_20 = view_down(20000.0);
	const EarthView from_100 = view_down(100000.0);
	EarthView from_behind = view_down(20000.0);
	from_behind.eye[2] = -3.0;
	const EarthNode *const fine = &tree.nodes[tile_named(&tree, "/v1/t/2_1_1.glb")];
	check("earth: from 20 km up the square's tile is of use and from 100 km its finest are finer than any view "
		"wants, as is any tile the Earth hides", earth_surplus(&tree.nodes[0], &from_20) < 1.0f &&
		earth_surplus(fine, &from_20) < 2.0f && earth_surplus(fine, &from_100) > 4.0f &&
		earth_surplus(fine, &from_behind) > 1000.0f);

	view = view_down(20000.0);
	view.forward[2] = 1.0f;
	view.right[0] = -1.0f;
	earth_select(&tree, &view, 0, &chosen);
	check("earth: a view that looks away from the tiles draws none and asks for none",
		chosen.drawn_count == 0 && chosen.want_count == 0 && chosen.whole);
	view.eye[2] = -3.0;
	earth_select(&tree, &view, 0, &chosen);
	check("earth: nor does one from the far side of the Earth, which hides them", chosen.drawn_count == 0 &&
		chosen.want_count == 0);
	view.eye[2] = 3.0;
	view.forward[2] = -1.0f;
	view.right[0] = 1.0f;
	earth_select(&tree, &view, 0, &chosen);
	check("earth: from this side, as far off, the one coarse tile is drawn", chosen.drawn_count == 1 &&
		chosen.drawn[0] == 0);

	// A place 500 m east and north of the middle is over the tile of that quarter, and over its finest tile held.
	double direction[3] = { 500.0 / EARTH_RADIUS_M, 500.0 / EARTH_RADIUS_M, 1.0 };
	const double length = sqrt(direction[0] * direction[0] + direction[1] * direction[1] + 1.0);
	for (uint32_t k = 0; k < 3; k++)
		direction[k] /= length;
	const bool finest = earth_find(&tree, direction) == tile_named(&tree, under[3]);
	hold(&tree, under[3], EARTH_WAITING);
	const bool coarser = earth_find(&tree, direction) == 0;
	check("earth: the finest tile held over a place is found, a coarser one when that goes, and none over a place "
		"the tiles don't reach", finest && coarser &&
		earth_find(&tree, (const double[3]){ 1.0, 0.0, 0.0 }) == EARTH_NONE);

	// The same square with a tile set in place of one of the four: the coarse tile over them is asked for first,
	// so there is something to draw while the set is on its way, then the set, then the meshes beside it.
	bool coarse_first = earth_tree_read(&tree, json, make_tile_set(json, 2, 4000.0, "1_1_0"));
	view = view_down(20000.0);
	earth_select(&tree, &view, 0, &chosen);
	coarse_first = coarse_first && chosen.want_count == 5 && chosen.wants[0] == 0 &&
		chosen.wants[1] == tile_named(&tree, "/v1/t/1_1_0.json?part=1");
	for (uint32_t i = 2; i < 5 && coarse_first; i++)
		coarse_first = tree.nodes[chosen.wants[i]].depth == 1 &&
			tree.nodes[chosen.wants[i]].content == EARTH_CONTENT_MESH;
	check("earth: a coarse tile is asked for before a tile set under it, and the set before the meshes beside it",
		coarse_first);
	earth_tree_free(&tree);
	free(json);
}

// A lattice of 49 by 49 vertices over 60 m of ground at latitude 0, longitude 0, each as high as `height`
// says, for the checks of the trees.
enum { FOLIAGE_SIDE = 49, FOLIAGE_VERTICES = FOLIAGE_SIDE * FOLIAGE_SIDE };
static const float FOLIAGE_SPAN_M = 60.0f;

static float foliage_tree(float x, float y, float at_x, float at_y)
{
	const float away = (x - at_x) * (x - at_x) + (y - at_y) * (y - at_y);
	return away < 9.0f ? 7.0f * (1.0f - away / 9.0f) : 0.0f;
}

// A house 30 m by 26 m and 8 m high, a tree 6 m across and 7 m high in the open, and another at the edge.
static float foliage_height(float x, float y)
{
	if (x >= -29.0f && x <= 1.0f && y >= -29.0f && y <= -3.0f)
		return 8.0f;
	return foliage_tree(x, y, 15.0f, 15.0f) + foliage_tree(x, y, 29.0f, -15.0f);
}

static uint32_t foliage_level(const float *vertices, uint32_t column, uint32_t row)
{
	return (uint32_t)floorf(vertices[((size_t)row * FOLIAGE_SIDE + column) * EARTH_VERTEX_FLOATS + 3] / 2.0f);
}

static void check_earth_foliage(void)
{
	check("earth: a leaf's green is leafy, and a road's grey, a brick's red, the sea's blue and a copper roof's "
		"green aren't", earth_leafy(0xFF3C5A32) > 150 && earth_leafy(0xFF808080) == 0 && earth_leafy(0xFFA05040) == 0 &&
		earth_leafy(0xFF204060) == 0 && earth_leafy(0xFF648C78) < 40);

	const double origin[3] = { 0.0, 0.0, 1.0 };
	float *const vertices = malloc((size_t)FOLIAGE_VERTICES * EARTH_VERTEX_FLOATS * sizeof vertices[0]);
	uint16_t *const indices = malloc((size_t)(FOLIAGE_SIDE - 1) * (FOLIAGE_SIDE - 1) * 6 * sizeof indices[0]);
	uint8_t *const leafy = malloc(FOLIAGE_VERTICES);
	EarthGrid *const grid = malloc(sizeof *grid);
	if (!vertices || !indices || !leafy || !grid) {
		check("earth: there is memory for a mesh with trees", false);
		return;
	}
	// Everything is as green as a leaf: the lawn, the house's roof and the trees.
	const float step = FOLIAGE_SPAN_M / (float)(FOLIAGE_SIDE - 1);
	for (uint32_t row = 0; row < FOLIAGE_SIDE; row++) {
		for (uint32_t column = 0; column < FOLIAGE_SIDE; column++) {
			const float x = -FOLIAGE_SPAN_M / 2.0f + (float)column * step;
			const float y = -FOLIAGE_SPAN_M / 2.0f + (float)row * step;
			float *const vertex = vertices + ((size_t)row * FOLIAGE_SIDE + column) * EARTH_VERTEX_FLOATS;
			vertex[0] = (float)(x / EARTH_RADIUS_M);
			vertex[1] = (float)(y / EARTH_RADIUS_M);
			vertex[2] = (float)(foliage_height(x, y) / EARTH_RADIUS_M);
			// A picture coordinate a little out of the picture is brought into it.
			vertex[3] = (float)column / (float)(FOLIAGE_SIDE - 1) * 1.02f - 0.01f;
			vertex[4] = (float)row / (float)(FOLIAGE_SIDE - 1);
			leafy[row * FOLIAGE_SIDE + column] = 200;
		}
	}
	uint32_t index_count = 0;
	for (uint32_t row = 0; row + 1 < FOLIAGE_SIDE; row++) {
		for (uint32_t column = 0; column + 1 < FOLIAGE_SIDE; column++) {
			const uint16_t corner = (uint16_t)(row * FOLIAGE_SIDE + column);
			const uint16_t quad[6] = { corner, (uint16_t)(corner + 1), (uint16_t)(corner + FOLIAGE_SIDE),
				(uint16_t)(corner + FOLIAGE_SIDE), (uint16_t)(corner + 1), (uint16_t)(corner + FOLIAGE_SIDE + 1) };
			memcpy(indices + index_count, quad, sizeof quad);
			index_count += 6;
		}
	}
	const EarthGridPart grid_part = { vertices, FOLIAGE_VERTICES, indices, index_count };
	earth_grid_make(grid, origin, &grid_part, 1);
	const EarthFoliagePart part = { vertices, FOLIAGE_VERTICES, leafy, NULL };
	const uint32_t leaves = earth_foliage(grid, origin, &part, 1);
	// The tree in the open is at column and row 36, the lawn's middle at 24 and 40, the roof's at 12 and 10,
	// and the tree at the edge at column 47, row 12.
	uint32_t wrong_u = 0;
	uint32_t lawn = 0;
	uint32_t roof = 0;
	uint32_t roof_at = 0;
	for (uint32_t i = 0; i < FOLIAGE_VERTICES; i++) {
		const float u = vertices[(size_t)i * EARTH_VERTEX_FLOATS + 3];
		const float own = u - 2.0f * floorf(u / 2.0f);
		const float was = (float)(i % FOLIAGE_SIDE) / (float)(FOLIAGE_SIDE - 1) * 1.02f - 0.01f;
		wrong_u += own < 0.0f || own > 1.0f || fabsf(own - fminf(fmaxf(was, 0.0f), 1.0f)) > 1e-5f;
		const float x = -FOLIAGE_SPAN_M / 2.0f + (float)(i % FOLIAGE_SIDE) * step;
		const float y = -FOLIAGE_SPAN_M / 2.0f + (float)(i / FOLIAGE_SIDE) * step;
		lawn += foliage_height(x, y) == 0.0f && u >= 2.0f;
		if (foliage_height(x, y) == 8.0f && u >= 2.0f && roof++ == 0)
			roof_at = i;
	}
	app_log("earth: the trees' check: %u vertices sway, the tree's top has level %u, its foot %u, the roof %u, the "
		"tree at the edge %u; %u vertices of the lawn sway and %u of the roof, the first of them at column %u, "
		"row %u", (unsigned)leaves, (unsigned)foliage_level(vertices, 36, 36),
		(unsigned)foliage_level(vertices, 39, 36), (unsigned)foliage_level(vertices, 12, 10),
		(unsigned)foliage_level(vertices, 47, 12), (unsigned)lawn, (unsigned)roof,
		(unsigned)(roof_at % FOLIAGE_SIDE), (unsigned)(roof_at / FOLIAGE_SIDE));
	check("earth: a tree's top sways whole, and less toward its foot",
		foliage_level(vertices, 36, 36) == EARTH_LEAF_LEVELS && foliage_level(vertices, 37, 36) > 0 &&
		foliage_level(vertices, 38, 36) < EARTH_LEAF_LEVELS);
	check("earth: a lawn doesn't sway, nor a wide roof however green, and a tree at the mesh's edge hardly",
		lawn == 0 && foliage_level(vertices, 12, 10) == 0 && foliage_level(vertices, 8, 16) == 0 &&
		foliage_level(vertices, 48, 12) == 0 && foliage_level(vertices, 47, 12) < EARTH_LEAF_LEVELS && leaves > 4 &&
		leaves < 60);
	check("earth: a vertex keeps its picture coordinate, within the picture, under its level", wrong_u == 0);

	// The crowns again by themselves, for the leaves: only triangles whose corners all sway, each corner with
	// the way leaves stand out of the crown there, which at the tree's top is up and on its east side east and
	// up; and the same from a mesh wound the other way round.
	const double up[3] = { 0.0, 0.0, 1.0 };
	EarthCrown crown;
	EarthCrown turned;
	const bool has_crown = earth_crown_make(vertices, FOLIAGE_VERTICES, indices, index_count, up, &crown);
	for (uint32_t i = 0; i + 2 < index_count; i += 3) {
		const uint16_t second = indices[i + 1];
		indices[i + 1] = indices[i + 2];
		indices[i + 2] = second;
	}
	const bool has_turned = earth_crown_make(vertices, FOLIAGE_VERTICES, indices, index_count, up, &turned);
	uint32_t crown_wrong = 0;
	float top_up = 0.0f;
	float side_east = 0.0f;
	float side_up = 0.0f;
	float turned_apart = 0.0f;
	for (uint32_t i = 0; has_crown && i < crown.index_count; i++)
		crown_wrong += crown.indices[i] >= crown.vertex_count;
	for (uint32_t i = 0; has_crown && i < crown.vertex_count; i++) {
		const float *const vertex = crown.vertices + (size_t)i * EARTH_CROWN_FLOATS;
		const float *const out = vertex + EARTH_VERTEX_FLOATS;
		const float length = sqrtf(out[0] * out[0] + out[1] * out[1] + out[2] * out[2]);
		crown_wrong += vertex[3] < 2.0f || fabsf(length - 1.0f) > 1e-3f;
		const uint32_t column =
			(uint32_t)lroundf(((float)(vertex[0] * EARTH_RADIUS_M) + FOLIAGE_SPAN_M / 2.0f) / step);
		const uint32_t row = (uint32_t)lroundf(((float)(vertex[1] * EARTH_RADIUS_M) + FOLIAGE_SPAN_M / 2.0f) / step);
		if (column == 36 && row == 36)
			top_up = out[2];
		if (column == 37 && row == 36) {
			side_east = out[0];
			side_up = out[2];
		}
		for (uint32_t k = 0; has_turned && k < turned.vertex_count; k++) {
			const float *const other = turned.vertices + (size_t)k * EARTH_CROWN_FLOATS;
			if (other[0] != vertex[0] || other[1] != vertex[1])
				continue;
			for (uint32_t axis = 0; axis < 3; axis++)
				turned_apart = fmaxf(turned_apart, fabsf(other[EARTH_VERTEX_FLOATS + axis] - out[axis]));
		}
	}
	app_log("earth: the crowns' check: %u triangles of %u vertices; the way out at the tree's top is %.2f up, and on "
		"its east side %.2f east and %.2f up; a mesh wound the other way has them within %.4f",
		has_crown ? (unsigned)(crown.index_count / 3) : 0u, has_crown ? (unsigned)crown.vertex_count : 0u,
		(double)top_up, (double)side_east, (double)side_up, (double)turned_apart);
	check("earth: a tree's crown is taken out by itself for its leaves, with the way out of it at each corner, "
		"whichever way round the mesh is wound", has_crown && has_turned && crown.index_count >= 12 &&
		crown.index_count % 3 == 0 && crown.vertex_count <= leaves && crown.index_count == turned.index_count &&
		crown_wrong == 0 && top_up > 0.9f && side_east > 0.2f && side_up > 0.2f && turned_apart < 1e-3f);
	earth_crown_free(&crown);
	earth_crown_free(&turned);

	// The same tree with a picture that isn't green there doesn't sway; nor does any of a mesh too coarse to
	// tell a tree by, or one with no grid.
	for (uint32_t i = 0; i < FOLIAGE_VERTICES; i++) {
		vertices[(size_t)i * EARTH_VERTEX_FLOATS + 3] = 0.5f;
		leafy[i] = 0;
	}
	const uint32_t grey = earth_foliage(grid, origin, &part, 1);
	for (uint32_t i = 0; i < FOLIAGE_VERTICES; i++) {
		vertices[(size_t)i * EARTH_VERTEX_FLOATS + 0] *= 4.0f;
		vertices[(size_t)i * EARTH_VERTEX_FLOATS + 1] *= 4.0f;
		leafy[i] = 200;
	}
	earth_grid_make(grid, origin, &grid_part, 1);
	const uint32_t coarse = earth_foliage(grid, origin, &part, 1);
	vertices[3] = 1.5f;
	const uint32_t no_grid = earth_foliage(NULL, origin, &part, 1);
	EarthCrown none;
	const bool has_none = earth_crown_make(vertices, FOLIAGE_VERTICES, indices, index_count, up, &none);
	check("earth: a mesh with no tree has no crown taken out of it", !has_none && !none.vertices && !none.indices &&
		none.index_count == 0);
	check("earth: what isn't green doesn't sway, nor anything of a mesh too coarse to tell a tree by or with no "
		"grid, whose picture coordinates are still kept within the picture", grey == 0 && coarse == 0 &&
		no_grid == 0 && vertices[3] == 1.0f);
	free(grid);
	free(leafy);
	free(indices);
	free(vertices);
}

// A street for the check of what stands on a road: level ground with a house 15 m by 12.5 m and 8 m high,
// a parked car in the open, one against the house's wall and one at the mesh's edge, each 1.4 m high, a
// hedge of 1.2 m, and a pavement 0.15 m over the road. By the lattice's columns and rows.
static float lumps_height(uint32_t column, uint32_t row)
{
	if (column >= 2 && column <= 14 && row >= 2 && row <= 12)
		return 8.0f;
	if ((column >= 16 && column <= 17 && row >= 30 && row <= 33) ||
		(column >= 15 && column <= 16 && row >= 5 && row <= 8) ||
		(column >= 47 && row >= 10 && row <= 13))
		return 1.4f;
	if (column >= 30 && column <= 31 && row >= 20 && row <= 30)
		return 1.2f;
	return column >= 36 && row >= 30 ? 0.15f : 0.0f;
}

static uint32_t lumps_level(const float *vertices, uint32_t column, uint32_t row)
{
	return (uint32_t)floorf(vertices[((size_t)row * FOLIAGE_SIDE + column) * EARTH_VERTEX_FLOATS + 4] / 2.0f);
}

static void check_earth_lumps(void)
{
	const double origin[3] = { 0.0, 0.0, 1.0 };
	float *const vertices = malloc((size_t)FOLIAGE_VERTICES * EARTH_VERTEX_FLOATS * sizeof vertices[0]);
	uint16_t *const indices = malloc((size_t)(FOLIAGE_SIDE - 1) * (FOLIAGE_SIDE - 1) * 6 * sizeof indices[0]);
	uint8_t *const leafy = malloc(FOLIAGE_VERTICES);
	uint32_t *const shade = malloc(FOLIAGE_VERTICES * sizeof shade[0]);
	EarthGrid *const grid = malloc(sizeof *grid);
	if (!vertices || !indices || !leafy || !shade || !grid) {
		check("earth: there is memory for a mesh with a street", false);
		return;
	}
	const float step = FOLIAGE_SPAN_M / (float)(FOLIAGE_SIDE - 1);
	for (uint32_t row = 0; row < FOLIAGE_SIDE; row++) {
		for (uint32_t column = 0; column < FOLIAGE_SIDE; column++) {
			const uint32_t i = row * FOLIAGE_SIDE + column;
			const float height = lumps_height(column, row);
			float *const vertex = vertices + (size_t)i * EARTH_VERTEX_FLOATS;
			vertex[0] = (float)((-FOLIAGE_SPAN_M / 2.0f + (float)column * step) / EARTH_RADIUS_M);
			vertex[1] = (float)((-FOLIAGE_SPAN_M / 2.0f + (float)row * step) / EARTH_RADIUS_M);
			vertex[2] = (float)(height / EARTH_RADIUS_M);
			vertex[3] = (float)column / (float)(FOLIAGE_SIDE - 1);
			// A picture coordinate a little out of the picture is brought into it.
			vertex[4] = (float)row / (float)(FOLIAGE_SIDE - 1) * 1.02f - 0.01f;
			// The road is grey, the cars red, the hedge green.
			leafy[i] = height == 1.2f ? 200 : 0;
			shade[i] = height == 1.4f ? 0xFFB02020u : height == 1.2f ? 0xFF3C5A32u : 0xFF5A5A5Cu;
		}
	}
	uint32_t index_count = 0;
	for (uint32_t row = 0; row + 1 < FOLIAGE_SIDE; row++) {
		for (uint32_t column = 0; column + 1 < FOLIAGE_SIDE; column++) {
			const uint16_t corner = (uint16_t)(row * FOLIAGE_SIDE + column);
			const uint16_t quad[6] = { corner, (uint16_t)(corner + 1), (uint16_t)(corner + FOLIAGE_SIDE),
				(uint16_t)(corner + FOLIAGE_SIDE), (uint16_t)(corner + 1), (uint16_t)(corner + FOLIAGE_SIDE + 1) };
			memcpy(indices + index_count, quad, sizeof quad);
			index_count += 6;
		}
	}
	const EarthGridPart grid_part = { vertices, FOLIAGE_VERTICES, indices, index_count };
	earth_grid_make(grid, origin, &grid_part, 1);
	const EarthFoliagePart part = { vertices, FOLIAGE_VERTICES, leafy, shade };
	EarthLumps lumps;
	earth_lumps(grid, origin, &part, 1, &lumps);
	uint32_t wrong_v = 0;
	uint32_t level_ground = 0;
	uint32_t house = 0;
	for (uint32_t i = 0; i < FOLIAGE_VERTICES; i++) {
		const float v = vertices[(size_t)i * EARTH_VERTEX_FLOATS + 4];
		const float own = v - 2.0f * floorf(v / 2.0f);
		const float was = (float)(i / FOLIAGE_SIDE) / (float)(FOLIAGE_SIDE - 1) * 1.02f - 0.01f;
		wrong_v += own < 0.0f || own > 1.0f || fabsf(own - fminf(fmaxf(was, 0.0f), 1.0f)) > 1e-5f;
		const float height = lumps_height(i % FOLIAGE_SIDE, i / FOLIAGE_SIDE);
		level_ground += (height == 0.0f || height == 0.15f) && v >= 2.0f;
		house += height == 8.0f && v >= 2.0f;
	}
	const uint32_t in_open = lumps_level(vertices, 16, 31);
	app_log("earth: the lumps' check: %u vertices go down onto a road; the car's roof has level %u, the car against "
		"the wall %u, the car at the edge %u and %u, the hedge %u; %u vertices of level ground have a level and "
		"%u of the house; the ground's grey is %.3f %.3f %.3f", (unsigned)lumps.vertices, (unsigned)in_open,
		(unsigned)lumps_level(vertices, 16, 6), (unsigned)lumps_level(vertices, 47, 11),
		(unsigned)lumps_level(vertices, 48, 11), (unsigned)lumps_level(vertices, 30, 25), (unsigned)level_ground,
		(unsigned)house, (double)lumps.grey[0], (double)lumps.grey[1], (double)lumps.grey[2]);
	check("earth: a parked car's roof goes down by its height onto the road, in steps of 9 cm",
		fabsf((float)in_open * (float)EARTH_LUMP_STEP_M - 1.4f) < 0.06f && lumps_level(vertices, 17, 32) == in_open);
	check("earth: the road, a pavement and a house stay as they are, and so does a hedge, which is green",
		level_ground == 0 && house == 0 && lumps_level(vertices, 30, 25) == 0 && lumps_level(vertices, 31, 22) == 0);
	check("earth: a car against a wall stays, as the wall's foot would go with it, and one at the mesh's edge goes "
		"down less, and not at all on the edge itself, where the next mesh's vertices wouldn't go with it",
		lumps_level(vertices, 16, 6) == 0 && lumps_level(vertices, 15, 6) == 0 && lumps_level(vertices, 47, 11) > 0 &&
		lumps_level(vertices, 47, 11) < in_open && lumps_level(vertices, 48, 11) == 0);
	check("earth: a vertex keeps its second picture coordinate, within the picture, under its lump's level, and "
		"only a few vertices have one", wrong_v == 0 && lumps.vertices >= 8 && lumps.vertices <= 24);
	check("earth: the grey a pressed car is painted is the road's own, from the picture at the ground's vertices",
		lumps.has_grey && fabsf(lumps.grey[0] - 90.0f / 255.0f) < 0.01f &&
		fabsf(lumps.grey[2] - 92.0f / 255.0f) < 0.01f);

	// With no grid, and with a mesh too coarse to tell a car from the ground, nothing goes down.
	for (uint32_t i = 0; i < FOLIAGE_VERTICES; i++) {
		float *const vertex = vertices + (size_t)i * EARTH_VERTEX_FLOATS;
		vertex[4] = (float)(i / FOLIAGE_SIDE) / (float)(FOLIAGE_SIDE - 1);
	}
	EarthLumps none;
	earth_lumps(NULL, origin, &part, 1, &none);
	uint32_t without = none.vertices;
	for (uint32_t i = 0; i < FOLIAGE_VERTICES; i++) {
		float *const vertex = vertices + (size_t)i * EARTH_VERTEX_FLOATS;
		vertex[0] *= 5.0f;
		vertex[1] *= 5.0f;
	}
	earth_grid_make(grid, origin, &grid_part, 1);
	earth_lumps(grid, origin, &part, 1, &none);
	without += none.vertices;
	for (uint32_t i = 0; i < FOLIAGE_VERTICES; i++)
		without += vertices[(size_t)i * EARTH_VERTEX_FLOATS + 4] >= 2.0f;
	check("earth: a mesh with no grid, or one too coarse to tell a car from the ground, has nothing that goes down",
		without == 0 && !none.has_grey);
	free(grid);
	free(shade);
	free(leafy);
	free(indices);
	free(vertices);
}

// A mesh for the check of what hangs in the air: level ground 40 m a side in two parts that meet down its
// middle, in vertices a tenth of a millimetre apart, and over it pieces that share no corner with it or with
// one another: a shard 6 m up and one that touches only that; a post that stands 5 cm over the ground, in
// two triangles, and a sign that touches only the post; an arm within a metre of the mesh's edge; a green
// crown with no trunk; a sheet 16 m long; a shard half a metre over the ground and one 20 cm over it; and
// in a part of its own, a shard 7 m up.
enum { ADRIFT_SIDE = 21, ADRIFT_HALF = 11, ADRIFT_GROUND_INDICES = (ADRIFT_SIDE - 1) * (ADRIFT_HALF - 1) * 6 };
typedef struct {
	float vertices[3][300 * EARTH_VERTEX_FLOATS];
	uint16_t indices[3][1300];
	uint8_t leafy[3][300];
	uint32_t counts[3];
	uint32_t index_counts[3];
	uint16_t wire;
	uint16_t second;
	uint16_t post;
	uint16_t sign;
	uint16_t arm;
	uint16_t crown;
	uint16_t sheet;
	uint16_t low;
	uint16_t lower;
} AdriftMesh;

static uint16_t adrift_vertex(AdriftMesh *mesh, uint32_t part, float east, float north, float up)
{
	float *const vertex = mesh->vertices[part] + (size_t)mesh->counts[part] * EARTH_VERTEX_FLOATS;
	vertex[0] = (float)(east / EARTH_RADIUS_M);
	vertex[1] = (float)(north / EARTH_RADIUS_M);
	vertex[2] = (float)(up / EARTH_RADIUS_M);
	vertex[3] = 0.5f;
	vertex[4] = 0.5f;
	return (uint16_t)mesh->counts[part]++;
}

// A triangle of its own, by its corners' metres east, north and up: its first vertex.
static uint16_t adrift_shard(AdriftMesh *mesh, uint32_t part, const float corners[9])
{
	const uint16_t first = (uint16_t)mesh->counts[part];
	for (uint32_t k = 0; k < 3; k++)
		mesh->indices[part][mesh->index_counts[part]++] =
			adrift_vertex(mesh, part, corners[k * 3], corners[k * 3 + 1], corners[k * 3 + 2]);
	return first;
}

static void adrift_ground(AdriftMesh *mesh, uint32_t part, uint32_t first_column, float shift_m)
{
	for (uint32_t row = 0; row < ADRIFT_SIDE; row++) {
		for (uint32_t column = 0; column < ADRIFT_HALF; column++)
			(void)adrift_vertex(mesh, part, -20.0f + 2.0f * (float)(first_column + column) +
				(column == 0 ? shift_m : 0.0f), -20.0f + 2.0f * (float)row, 0.0f);
	}
	for (uint32_t row = 0; row + 1 < ADRIFT_SIDE; row++) {
		for (uint32_t column = 0; column + 1 < ADRIFT_HALF; column++) {
			const uint32_t corner = row * ADRIFT_HALF + column;
			uint16_t *const six = mesh->indices[part] + mesh->index_counts[part];
			six[0] = (uint16_t)corner;
			six[1] = (uint16_t)(corner + 1);
			six[2] = (uint16_t)(corner + ADRIFT_HALF);
			six[3] = (uint16_t)(corner + 1);
			six[4] = (uint16_t)(corner + ADRIFT_HALF + 1);
			six[5] = (uint16_t)(corner + ADRIFT_HALF);
			mesh->index_counts[part] += 6;
		}
	}
}

static void adrift_mesh(AdriftMesh *mesh)
{
	static const float wire[9] = { 5.0f, 0.0f, 6.0f, 6.5f, 0.0f, 6.2f, 5.5f, 1.0f, 7.5f };
	static const float second[9] = { 6.6f, 0.0f, 6.2f, 8.0f, 0.2f, 6.5f, 7.0f, 1.0f, 7.0f };
	static const float post[9] = { -8.0f, 5.0f, 0.05f, -7.6f, 5.0f, 0.05f, -7.8f, 5.0f, 5.0f };
	static const float sign[9] = { -7.8f, 5.1f, 4.8f, -6.0f, 5.1f, 4.5f, -7.0f, 5.1f, 3.6f };
	static const float arm[9] = { 19.2f, -10.0f, 6.0f, 19.9f, -10.0f, 6.0f, 19.5f, -9.0f, 6.5f };
	static const float crown[9] = { 10.0f, 10.0f, 5.0f, 12.0f, 10.0f, 5.0f, 11.0f, 12.0f, 6.5f };
	static const float sheet[9] = { -18.0f, -15.0f, 9.0f, -2.0f, -15.0f, 9.0f, -10.0f, -13.0f, 9.5f };
	static const float low[9] = { 0.0f, -8.0f, 0.5f, 1.0f, -8.0f, 0.5f, 0.5f, -7.0f, 1.5f };
	static const float lower[9] = { 4.0f, -8.0f, 0.2f, 5.0f, -8.0f, 0.2f, 4.5f, -7.0f, 1.2f };
	static const float alone[9] = { -5.0f, -5.0f, 7.0f, -4.0f, -5.0f, 7.0f, -4.5f, -4.0f, 7.8f };
	memset(mesh, 0, sizeof *mesh);
	adrift_ground(mesh, 0, 0, 0.0f);
	adrift_ground(mesh, 1, ADRIFT_HALF - 1, 0.0001f);
	mesh->wire = adrift_shard(mesh, 1, wire);
	mesh->second = adrift_shard(mesh, 1, second);
	mesh->post = adrift_shard(mesh, 1, post);
	const uint16_t post_top = adrift_vertex(mesh, 1, -7.4f, 5.0f, 5.0f);
	mesh->indices[1][mesh->index_counts[1]++] = (uint16_t)(mesh->post + 1);
	mesh->indices[1][mesh->index_counts[1]++] = post_top;
	mesh->indices[1][mesh->index_counts[1]++] = (uint16_t)(mesh->post + 2);
	mesh->sign = adrift_shard(mesh, 1, sign);
	mesh->arm = adrift_shard(mesh, 1, arm);
	mesh->crown = adrift_shard(mesh, 1, crown);
	for (uint32_t k = 0; k < 3; k++)
		mesh->leafy[1][mesh->crown + k] = 200;
	mesh->sheet = adrift_shard(mesh, 1, sheet);
	mesh->low = adrift_shard(mesh, 1, low);
	mesh->lower = adrift_shard(mesh, 1, lower);
	(void)adrift_shard(mesh, 2, alone);
}

static uint32_t adrift_uses(const EarthAdriftPart *part, uint16_t vertex)
{
	uint32_t uses = 0;
	for (uint32_t i = 0; i < part->index_count; i++)
		uses += part->indices[i] == vertex;
	return uses;
}

static void check_earth_adrift(void)
{
	const double origin[3] = { 0.0, 0.0, 1.0 };
	AdriftMesh *const mesh = malloc(sizeof *mesh);
	if (!mesh) {
		check("earth: there is memory for a mesh with pieces adrift", false);
		return;
	}
	adrift_mesh(mesh);
	EarthAdriftPart parts[3];
	for (uint32_t p = 0; p < 3; p++)
		parts[p] = (EarthAdriftPart){ mesh->vertices[p], mesh->counts[p], mesh->indices[p], mesh->index_counts[p],
			mesh->leafy[p] };
	EarthAdrift found;
	const bool looked = earth_adrift(origin, parts, 3, &found);
	app_log("earth: the check of what is adrift: %u pieces, %u of them small; %u kept at the edge, %u green, %u "
		"as they touch; %u adrift, %u triangles of them gone; the parts have %u, %u and %u indices left of %u, "
		"%u and %u", (unsigned)found.pieces, (unsigned)found.small, (unsigned)found.at_edge, (unsigned)found.green,
		(unsigned)found.touching, (unsigned)found.adrift, (unsigned)found.triangles, (unsigned)parts[0].index_count,
		(unsigned)parts[1].index_count, (unsigned)parts[2].index_count, (unsigned)mesh->index_counts[0],
		(unsigned)mesh->index_counts[1], (unsigned)mesh->index_counts[2]);
	check("earth: a mesh's pieces are counted, two halves of its ground one piece where they meet in vertices a "
		"hair apart", looked && found.pieces == 11 && found.small == 9);
	check("earth: a shard that hangs over the road is left out, and one that touches only it, and one half a "
		"metre over the ground", found.adrift == 4 && found.triangles == 3 &&
		parts[1].index_count == mesh->index_counts[1] - 9 && adrift_uses(&parts[1], mesh->wire) == 0 &&
		adrift_uses(&parts[1], mesh->second) == 0 && adrift_uses(&parts[1], mesh->low) == 0);
	check("earth: a post that stands on the ground is kept, though no corner of it is the ground's, and the sign "
		"that only it holds up, and a shard 20 cm over the ground", found.touching == 3 &&
		adrift_uses(&parts[1], mesh->post) == 1 && adrift_uses(&parts[1], (uint16_t)(mesh->post + 1)) == 2 &&
		adrift_uses(&parts[1], mesh->sign) == 1 && adrift_uses(&parts[1], mesh->lower) == 1);
	check("earth: a piece at the mesh's edge is kept, as the next mesh may hold it up, and a green one, which is "
		"a tree's, and a sheet 16 m long, which is no shard", found.at_edge == 1 && found.green == 1 &&
		adrift_uses(&parts[1], mesh->arm) == 1 && adrift_uses(&parts[1], mesh->crown) == 1 &&
		adrift_uses(&parts[1], mesh->sheet) == 1);
	check("earth: the triangles that are kept are in the order they had, the ground's untouched",
		parts[0].index_count == ADRIFT_GROUND_INDICES && parts[1].indices[ADRIFT_GROUND_INDICES - 1] ==
		(ADRIFT_SIDE - 2) * ADRIFT_HALF + ADRIFT_HALF - 2 + ADRIFT_HALF &&
		parts[1].indices[ADRIFT_GROUND_INDICES] == mesh->post &&
		parts[1].indices[ADRIFT_GROUND_INDICES + 6] == mesh->sign &&
		parts[1].indices[parts[1].index_count - 3] == mesh->lower);
	check("earth: a part that is nothing but a piece adrift keeps it, as a part with no triangle is none",
		parts[2].index_count == 3);

	// With no word of what is green, the crown is a shard as the others are.
	adrift_mesh(mesh);
	for (uint32_t p = 0; p < 3; p++)
		parts[p] = (EarthAdriftPart){ mesh->vertices[p], mesh->counts[p], mesh->indices[p], mesh->index_counts[p],
			NULL };
	const bool plain = earth_adrift(origin, parts, 3, &found);
	check("earth: with nothing known of its picture, a crown that hangs in the air goes as a shard does",
		plain && found.green == 0 && found.adrift == 5 && found.triangles == 4 &&
		adrift_uses(&parts[1], mesh->crown) == 0);
	// And ground with nothing over it is left as it came.
	adrift_mesh(mesh);
	parts[0] = (EarthAdriftPart){ mesh->vertices[0], mesh->counts[0], mesh->indices[0], mesh->index_counts[0], NULL };
	const bool whole = earth_adrift(origin, parts, 1, &found);
	check("earth: a mesh that is all one piece has nothing taken out of it", whole && found.pieces == 1 &&
		found.small == 0 && found.adrift == 0 && parts[0].index_count == ADRIFT_GROUND_INDICES);
	// A mesh a third of which hangs in the air isn't one this knows what to make of.
	static float few[7 * EARTH_VERTEX_FLOATS];
	static const float few_at[7][3] = { { -10.0f, -10.0f, 0.0f }, { 10.0f, -10.0f, 0.0f }, { 10.0f, 10.0f, 0.0f },
		{ -10.0f, 10.0f, 0.0f }, { 0.0f, 0.0f, 5.0f }, { 1.0f, 0.0f, 5.0f }, { 0.0f, 1.0f, 5.5f } };
	uint16_t few_indices[9] = { 0, 1, 2, 0, 2, 3, 4, 5, 6 };
	for (uint32_t i = 0; i < 7; i++) {
		for (uint32_t k = 0; k < 3; k++)
			few[(size_t)i * EARTH_VERTEX_FLOATS + k] = (float)(few_at[i][k] / EARTH_RADIUS_M);
	}
	parts[0] = (EarthAdriftPart){ few, 7, few_indices, 9, NULL };
	const bool spared = earth_adrift(origin, parts, 1, &found);
	check("earth: a mesh that would lose more than a tenth of its triangles keeps them all", spared && found.spared &&
		found.pieces == 2 && found.small == 1 && found.adrift == 0 && found.triangles == 0 &&
		parts[0].index_count == 9 && few_indices[6] == 4);
	free(mesh);
}

// The tiles the little map's ground is drawn of, from straight above.
static void check_earth_map(void)
{
	char *const json = malloc(EARTH_TEST_ROOM);
	EarthTree tree;
	if (!json || !earth_tree_create(&tree, 256, 16384) ||
		!earth_tree_read(&tree, json, make_tile_set(json, 2, 4000.0, NULL))) {
		check("earth: there is a tile set for the map's ground", false);
		return;
	}
	// The square 4 km across again: its one tile wrong by 400 m, the four under it by 200 m, the sixteen under
	// those by 100 m, a kilometre a side. Every one of them held.
	for (uint32_t i = 0; i < tree.count; i++)
		tree.nodes[i].state = EARTH_HELD;
	const uint32_t quarter = tile_named(&tree, "/v1/t/1_1_1.glb");
	const uint32_t sixteenth = tile_named(&tree, "/v1/t/2_2_2.glb");
	// A map 300 m about a place 500 m east and north of the middle lies in one tile of each level.
	const double place[3] = { 500.0 / EARTH_RADIUS_M, 500.0 / EARTH_RADIUS_M, 1.0 };
	const float reach = (float)(300.0 / EARTH_RADIUS_M);
	const float metre = (float)(1.0 / EARTH_RADIUS_M);
	uint32_t nodes[8];
	uint8_t marks[8];
	uint32_t count = earth_map_tiles(&tree, place, reach, 250.0f * metre, nodes, marks, 8);
	const bool coarsest = count == 1 && nodes[0] == quarter && marks[0] == EARTH_MAP_FINE;
	count = earth_map_tiles(&tree, place, reach, 120.0f * metre, nodes, marks, 8);
	check("earth: the map's ground is the coarsest tile that is fine enough for it, and none of those over or "
		"under that one", coarsest && count == 1 && nodes[0] == sixteenth && marks[0] == EARTH_MAP_FINE);
	tree.nodes[sixteenth].state = EARTH_WAITING;
	count = earth_map_tiles(&tree, place, reach, 120.0f * metre, nodes, marks, 8);
	check("earth: where no tile fine enough is held, the finest held over the place stands in",
		count == 1 && nodes[0] == quarter && marks[0] == 2);

	// A map about the square's middle lies over four of the sixteen. One of them isn't held: the three are
	// drawn first, and the tile over the fourth after them, kept off their pixels by its lesser mark.
	const double middle[3] = { 0.0, 0.0, 1.0 };
	count = earth_map_tiles(&tree, middle, reach, 120.0f * metre, nodes, marks, 8);
	bool three = count == 4 && nodes[3] == quarter && marks[3] == 2;
	for (uint32_t i = 0; i < 3 && three; i++)
		three = marks[i] == EARTH_MAP_FINE && tree.nodes[nodes[i]].depth == 2 && nodes[i] != sixteenth;
	tree.nodes[quarter].state = EARTH_WAITING;
	count = earth_map_tiles(&tree, middle, reach, 120.0f * metre, nodes, marks, 8);
	check("earth: finer tiles that don't cover the map are drawn before the coarse one that stands in under them, "
		"whichever it is", three && count == 4 && nodes[3] == 0 && marks[3] == 1 && marks[2] == EARTH_MAP_FINE);
	tree.nodes[quarter].state = EARTH_HELD;
	tree.nodes[sixteenth].state = EARTH_HELD;
	// With room for two tiles, four are too many, and so are the four twice as coarse: the one tile over
	// them all, four times as coarse as asked for, is the map's ground.
	count = earth_map_tiles(&tree, middle, reach, 120.0f * metre, nodes, marks, 2);
	check("earth: a map with room for fewer tiles than are fine enough takes coarser ones", count == 1 &&
		nodes[0] == 0 && marks[0] == EARTH_MAP_FINE);
	count = earth_map_tiles(&tree, (const double[3]){ 1.0, 0.0, 0.0 }, reach, 120.0f * metre, nodes, marks, 8);
	check("earth: a map of a place the tiles don't reach has no ground", count == 0);
	earth_tree_free(&tree);
	free(json);
}

// A tree that nears full forgets the tile sets no view has gone under for a while, and closes up over them.
static void check_earth_prune(void)
{
	char *const json = malloc(EARTH_TEST_ROOM);
	EarthTree set;
	EarthTree tree;
	uint32_t remap[64];
	if (!json || !earth_tree_create(&set, EARTH_SET_NODES_MAX, EARTH_SET_NAMES_BYTES) ||
		!earth_tree_create(&tree, 64, 8192)) {
		check("earth: memory for the tests of a tree's pruning", false);
		free(json);
		return;
	}
	// The first set, 21 tiles; under its tile 2_3_3 a set of 5, one of them a tile set's, with a set of 5 under
	// that one; and under its tile 2_0_0, taken last, a set of 5 of half the size.
	bool made = earth_tree_read(&set, json, make_tile_set(json, 2, 4000.0, "2_3_3")) &&
		earth_tree_graft(&tree, EARTH_NONE, &set);
	const uint32_t first = tile_named(&tree, "/v1/t/2_3_3.json?part=1");
	const uint32_t other = tile_named(&tree, "/v1/t/2_0_0.glb");
	const uint32_t names_before = tree.names_bytes;
	made = made && first != EARTH_NONE && other != EARTH_NONE &&
		earth_tree_read(&set, json, make_tile_set(json, 1, 1000.0, "1_1_1")) && earth_tree_graft(&tree, first, &set);
	const uint32_t inner = tile_named(&tree, "/v1/t/1_1_1.json?part=1");
	made = made && inner != EARTH_NONE && earth_tree_read(&set, json, make_tile_set(json, 1, 250.0, NULL)) &&
		earth_tree_graft(&tree, inner, &set);
	const uint32_t names_gone = tree.names_bytes - names_before;
	made = made && earth_tree_read(&set, json, make_tile_set(json, 1, 500.0, NULL));
	if (made) {
		tree.nodes[other].content = EARTH_CONTENT_TILESET;
		made = earth_tree_graft(&tree, other, &set);
	}
	if (!made || tree.count != 36) {
		check("earth: four tile sets make a tree of 36 tiles to prune", false);
		earth_tree_free(&tree);
		earth_tree_free(&set);
		free(json);
		return;
	}
	const uint32_t names_all = tree.names_bytes;
	tree.nodes[first].seen_frame = 100;
	tree.nodes[inner].seen_frame = 1000;
	tree.nodes[other].seen_frame = 1000;
	const uint32_t gone = earth_tree_prune(&tree, 1000, 300, remap);
	bool moved = gone == 10 && tree.count == 26 && tree.graft_count == 2 && !tree.full &&
		tree.names_bytes == names_all - names_gone;
	for (uint32_t i = 0; i < 36; i++)
		moved = moved && remap[i] == (i < 21 ? i : i < 31 ? EARTH_NONE : i - 10);
	check("earth: a tile set no view has gone under for a while is forgotten with the set under it, however lately "
		"that one was seen, and the sets taken after them move down into their room", moved);
	const EarthNode *const cut = &tree.nodes[first];
	const EarthNode *const kept = &tree.nodes[other];
	check("earth: the tile whose set was forgotten waits for its file again, under its own name",
		cut->state == EARTH_WAITING && cut->child_count == 0 && cut->first_child == EARTH_NONE &&
		strcmp(earth_uri(&tree, first), "/v1/t/2_3_3.json?part=1") == 0);
	check("earth: a set that stays is under its tile still, its tiles under each other and under their own names",
		kept->state == EARTH_HELD && kept->child_count == 1 && kept->first_child == 21 &&
		tree.nodes[21].child_count == 4 && tree.nodes[21].first_child == 22 && tree.nodes[21].depth == 3 &&
		fabsf(tree.nodes[21].error * (float)EARTH_RADIUS_M - 50.0f) < 0.01f &&
		strcmp(earth_uri(&tree, 21), "/v1/t/0_0_0.glb") == 0 && strcmp(earth_uri(&tree, 25), "/v1/t/1_1_1.glb") == 0 &&
		strcmp(earth_uri(&tree, 22), "/v1/t/1_0_0.glb") == 0);

	const bool again = earth_tree_read(&set, json, make_tile_set(json, 1, 1000.0, "1_1_1")) &&
		earth_tree_graft(&tree, first, &set) && tree.count == 31 && tree.nodes[first].first_child == 26 &&
		tree.graft_count == 3;
	tree.nodes[first].seen_frame = 1000;
	bool still = again && earth_tree_prune(&tree, 1200, 300, remap) == 0 && tree.count == 31;
	for (uint32_t i = 0; i < 31; i++)
		still = still && remap[i] == i;
	check("earth: a set forgotten is taken again when its file comes again, and nothing goes while every set has "
		"been seen lately", still);

	// From 5 km up the view wants the sixteen tiles of 1 km, two of which are the sets' tiles. From 20 km, with
	// the four of 2 km held, it wants nothing finer than those.
	EarthChosen chosen;
	EarthView view = view_down(5000.0);
	earth_select(&tree, &view, 2000, &chosen);
	const bool marked = tree.nodes[first].seen_frame == 2000 && tree.nodes[other].seen_frame == 2000;
	hold(&tree, "/v1/t/1_0_0.glb", EARTH_HELD);
	hold(&tree, "/v1/t/1_1_0.glb", EARTH_HELD);
	hold(&tree, "/v1/t/1_0_1.glb", EARTH_HELD);
	hold(&tree, "/v1/t/1_1_1.glb", EARTH_HELD);
	view = view_down(20000.0);
	earth_select(&tree, &view, 2500, &chosen);
	check("earth: a view that goes under a tile set marks it with its frame, and one from too far to want the tiles "
		"under it leaves the mark as it was",
		marked && tree.nodes[first].seen_frame == 2000 && tree.nodes[other].seen_frame == 2000);
	check("earth: so from far off every set but the first is forgotten in time, and not before",
		earth_tree_prune(&tree, 2900, 900, remap) == 0 && earth_tree_prune(&tree, 2901, 900, remap) == 10 &&
		tree.count == 21 && tree.graft_count == 1 && tree.nodes[first].state == EARTH_WAITING &&
		tree.nodes[other].state == EARTH_WAITING && tree.nodes[other].child_count == 0);
	earth_tree_free(&tree);
	earth_tree_free(&set);
	free(json);
}

// A label of the atlas whose text holds `part`, or NULL.
static const AtlasLabel *label_with(const AtlasLabel *labels, uint32_t count, const char *part)
{
	for (uint32_t i = 0; i < count; i++) {
		if (strstr(labels[i].text, part))
			return &labels[i];
	}
	return NULL;
}

// How many letters a label has, counted here as the font draws them: a byte of UTF-8 that starts one.
static uint32_t label_letters(const AtlasLabel *label)
{
	uint32_t count = 0;
	for (const char *at = label->text; *at; at++)
		count += ((unsigned char)*at & 0xC0) != 0x80;
	return count;
}

// The ribbons a view is given to draw (atlas_runs): how many, and into `missed` how many ends of the level's other
// ribbons lie in the frame on this side of the Earth, which should be none. `vertices` are every ribbon's.
static uint32_t ribbons_chosen(const Atlas *atlas, const Camera *camera, float (*vertices)[ATLAS_VERTEX_FLOATS],
	float width, float height, uint32_t *missed, uint32_t *runs_most)
{
	const uint32_t level = atlas_level(camera->clear);
	uint8_t *const chosen = calloc(atlas->ribbon_count, 1);
	uint32_t count = 0;
	*missed = 0;
	*runs_most = 0;
	if (!chosen)
		return 0;
	for (uint32_t kind = 0; kind < ATLAS_LINE_KINDS; kind++) {
		static AtlasRun runs[ATLAS_RUNS_MAX];
		const uint32_t run_count = atlas_runs(atlas, camera, level, kind, runs, ATLAS_RUNS_MAX);
		if (run_count > *runs_most)
			*runs_most = run_count;
		for (uint32_t run = 0; run < run_count; run++) {
			for (uint32_t i = 0; i < runs[run].count; i++, count++)
				chosen[runs[run].first + i]++;
		}
	}
	const float *const m = camera->ground_projection.m;
	for (uint32_t ribbon = atlas->level_first[level]; ribbon < atlas->level_first[level + 1]; ribbon++) {
		// A ribbon is in one run at the most.
		if (chosen[ribbon] > 1)
			*missed += 1000;
		if (chosen[ribbon])
			continue;
		const float *const first = vertices[ribbon * ATLAS_RIBBON_VERTICES];
		for (int end = 0; end < 2; end++) {
			const double towards[3] = { (double)first[end * 3], (double)first[end * 3 + 1],
				(double)first[end * 3 + 2] };
			const double from_eye[3] = { towards[0] - camera->eye_exact[0], towards[1] - camera->eye_exact[1],
				towards[2] - camera->eye_exact[2] };
			if (towards[0] * from_eye[0] + towards[1] * from_eye[1] + towards[2] * from_eye[2] >= 0.0)
				continue;
			const float x = (float)from_eye[0];
			const float y = (float)from_eye[1];
			const float z = (float)from_eye[2];
			const float w = m[3] * x + m[7] * y + m[11] * z + m[15];
			if (w <= 0.0f)
				continue;
			const float at_x = ((m[0] * x + m[4] * y + m[8] * z + m[12]) / w * 0.5f + 0.5f) * width;
			const float at_y = (0.5f - (m[1] * x + m[5] * y + m[9] * z + m[13]) / w * 0.5f) * height;
			*missed += at_x >= 0.0f && at_x < width && at_y >= 0.0f && at_y < height;
		}
	}
	free(chosen);
	return count;
}

// The atlas the build made of Natural Earth's files (tools/atlas.c): the borders as ribbons and the names a view
// shows. The build says where it is; without that, as on a machine that only compiles this, there is nothing to
// check and the check fails saying so.
static void check_atlas(void)
{
	const char *const folder = getenv("APP_ATLAS");
	char path[512];
	(void)snprintf(path, sizeof path, "%s/atlas.bin", folder ? folder : ".");
	size_t size_bytes = 0;
	uint8_t *const file = read_file(path, &size_bytes);
	Atlas atlas;
	const bool opened = file && atlas_open(&atlas, file, size_bytes);
	check("atlas: the file the build made of Natural Earth's borders and names is read", opened);
	if (!opened) {
		free(file);
		return;
	}
	const uint32_t fine = atlas.level_first[1] - atlas.level_first[0];
	const uint32_t middling = atlas.level_first[2] - atlas.level_first[1];
	const uint32_t coarse = atlas.level_first[3] - atlas.level_first[2];
	printf("atlas: %u lines in %u ribbons: %u, %u and %u by the level of detail, %u, %u and %u of them of agreed "
		"borders; and %u places\n", (unsigned)atlas.line_count, (unsigned)atlas.ribbon_count, (unsigned)fine,
		(unsigned)middling, (unsigned)coarse, (unsigned)atlas.level_agreed[0], (unsigned)atlas.level_agreed[1],
		(unsigned)atlas.level_agreed[2], (unsigned)atlas.place_count);
	check("atlas: it has the world's borders at three levels of detail, most of each agreed, and thousands of places",
		fine > 20000 && fine < 150000 && middling > 2000 && middling < fine / 2 && coarse > 300 &&
		coarse < middling / 2 && atlas.level_agreed[0] > fine / 2 && atlas.level_agreed[0] < fine &&
		atlas.level_agreed[1] > middling / 2 && atlas.level_agreed[2] > coarse / 2 &&
		atlas.ribbon_count == fine + middling + coarse && atlas.place_count > 8000);

	// A file cut short, and one with a line that runs past its corners, are refused.
	Atlas broken;
	const bool cut_refused = !atlas_open(&broken, file, size_bytes - 1);
	uint8_t *const copy = malloc(size_bytes);
	bool line_refused = false;
	if (copy) {
		memcpy(copy, file, size_bytes);
		memset(copy + ATLAS_HEADER_BYTES + 4, 0xFF, 2);
		line_refused = !atlas_open(&broken, copy, size_bytes);
		free(copy);
	}
	check("atlas: a file cut short and a line that runs past its corners are refused", cut_refused && line_refused);

	// The ribbons: every vertex has both ends of its line on the unit sphere, a short way apart, the four of a
	// ribbon the same two ends and one corner each.
	float (*const vertices)[ATLAS_VERTEX_FLOATS] =
		malloc((size_t)atlas.ribbon_count * ATLAS_RIBBON_BYTES);
	bool ribbons_right = vertices != NULL;
	double longest = 0.0;
	double longest_coarse = 0.0;
	if (vertices) {
		atlas_ribbons(&atlas, vertices);
		for (uint32_t ribbon = 0; ribbon < atlas.ribbon_count && ribbons_right; ribbon++) {
			const float *const first = vertices[ribbon * ATLAS_RIBBON_VERTICES];
			static const float CORNERS[ATLAS_RIBBON_VERTICES] = { 1.0f, -1.0f, 2.0f, -2.0f };
			for (uint32_t i = 0; i < ATLAS_RIBBON_VERTICES; i++) {
				const float *const vertex = vertices[ribbon * ATLAS_RIBBON_VERTICES + i];
				ribbons_right = ribbons_right && memcmp(vertex, first, 6 * sizeof(float)) == 0 &&
					vertex[6] == CORNERS[i];
			}
			const double from = sqrt((double)first[0] * first[0] + (double)first[1] * first[1] +
				(double)first[2] * first[2]);
			const double to = sqrt((double)first[3] * first[3] + (double)first[4] * first[4] +
				(double)first[5] * first[5]);
			const double apart = sqrt(pow((double)first[3] - first[0], 2.0) + pow((double)first[4] - first[1], 2.0) +
				pow((double)first[5] - first[2], 2.0));
			if (ribbon < fine)
				longest = fmax(longest, apart);
			longest_coarse = fmax(longest_coarse, apart);
			ribbons_right = ribbons_right && fabs(from - 1.0) < 1e-6 && fabs(to - 1.0) < 1e-6 && apart > 0.0;
		}
		free(vertices);
	}
	printf("atlas: the longest ribbon is %.0f km, of the finest %.0f km\n", longest_coarse * 6371.0, longest * 6371.0);
	check("atlas: each ribbon has its line's two ends on the sphere, apart, and its four corners; the finest are "
		"under 110 km long", ribbons_right && longest < 0.017 && longest_coarse < 0.16);
	uint16_t indices[2 * ATLAS_RIBBON_INDICES];
	atlas_ribbon_indices(indices, 2);
	static const uint16_t TWO[2 * ATLAS_RIBBON_INDICES] = { 0, 1, 2, 2, 1, 3, 4, 5, 6, 6, 5, 7 };
	check("atlas: a ribbon's indices make two triangles of its four corners",
		memcmp(indices, TWO, sizeof TWO) == 0);

	// Under Google's tiles a place has the latitude src/earth.c gives it, and the series the vertex shader is
	// given comes to the same place as dividing by the length does.
	const double degree = M_PI / 180.0;
	bool squashed_right = true;
	for (double lat = -85.0; lat <= 85.0; lat += 5.0) {
		double towards[3];
		atlas_towards(0.3, lat * degree, towards);
		const float as_float[3] = { (float)towards[0], (float)towards[1], (float)towards[2] };
		atlas_squash(towards);
		squashed_right = squashed_right && fabs(asin(towards[1]) - earth_sphere_latitude(lat * degree)) < 1e-12;
		float series[4];
		atlas_squash_series(true, series);
		const float yy = as_float[1] * as_float[1];
		const float grow = 1.0f + yy * (series[1] + yy * (series[2] + yy * series[3]));
		squashed_right = squashed_right && fabs((double)(as_float[0] * grow) - towards[0]) < 3e-7 &&
			fabs((double)(as_float[1] * series[0] * grow) - towards[1]) < 3e-7 &&
			fabs((double)(as_float[2] * grow) - towards[2]) < 3e-7;
	}
	float plain[4];
	atlas_squash_series(false, plain);
	check("atlas: under Google's tiles a place has their latitude, by division and by the shader's series alike",
		squashed_right && plain[0] == 1.0f && plain[1] == 0.0f && plain[2] == 0.0f && plain[3] == 0.0f);

	const float width = 1280.0f;
	const float height = 720.0f;
	// A view is given only the ribbons it may show: none with an end in the frame is left out, from far out,
	// from a tipped view near the ground and from one that looks along the ground; and from near the ground
	// they are a small share of the level's.
	float (*const every)[ATLAS_VERTEX_FLOATS] = malloc((size_t)atlas.ribbon_count * ATLAS_RIBBON_BYTES);
	if (every) {
		atlas_ribbons(&atlas, every);
		const Camera views[] = {
			{ .lat = 10.0 * degree, .lon = 20.0 * degree, .altitude = 2.3f },
			{ .lat = 48.0 * degree, .lon = 10.0 * degree, .altitude = 0.4f },
			{ .lat = 47.6 * degree, .lon = 7.6 * degree, .altitude = 0.05f, .tilt = 1.0f, .heading = 2.0f },
			{ .lat = 47.6 * degree, .lon = 7.6 * degree, .altitude = 0.004f, .tilt = 1.45f, .heading = 5.0f },
			{ .lat = 49.0 * degree, .lon = -100.0 * degree, .altitude = 0.01f, .tilt = 1.3f, .heading = 1.57f },
			{ .lat = -22.0 * degree, .lon = -65.0 * degree, .altitude = 0.02f },
		};
		bool none_missed = true;
		bool few_chosen = true;
		for (size_t i = 0; i < sizeof views / sizeof views[0]; i++) {
			Camera camera = views[i];
			camera_update(&camera, width / height);
			const uint32_t level = atlas_level(camera.clear);
			const uint32_t of = atlas.level_first[level + 1] - atlas.level_first[level];
			uint32_t missed = 0;
			uint32_t runs_most = 0;
			const uint32_t chosen = ribbons_chosen(&atlas, &camera, every, width, height, &missed, &runs_most);
			printf("atlas: from %.0f km, tipped %.0f degrees, %u of the level's %u ribbons are drawn in %u runs at "
				"most, and %u ends in the frame are left out\n", (double)camera.altitude * 6371.0,
				(double)camera.tilt / degree, (unsigned)chosen, (unsigned)of, (unsigned)runs_most, (unsigned)missed);
			none_missed = none_missed && missed == 0 && chosen > 0;
			if (camera.altitude < 0.06f)
				few_chosen = few_chosen && chosen < of / 4;
		}
		check("atlas: no ribbon with an end in a view's frame is left undrawn", none_missed);
		check("atlas: a view from near the ground is given under a quarter of the borders to draw", few_chosen);
		free(every);
	} else {
		check("atlas: there is memory for every ribbon", false);
	}

	// The names a view shows. From 2,500 km over Europe: countries and capitals, none over another, all in the
	// frame, and Paris where Paris is.
	const AtlasView view = { .width = width, .height = height, .cell_width = 10.0f, .cell_height = 20.0f };
	static AtlasLabel labels[ATLAS_LABELS_MAX];
	Camera europe = { .lat = 48.0 * degree, .lon = 10.0 * degree, .altitude = 0.4f };
	camera_update(&europe, width / height);
	uint32_t count = atlas_labels(&atlas, &europe, &view, labels, ATLAS_LABELS_MAX);
	uint32_t countries = 0;
	uint32_t capitals = 0;
	bool apart = true;
	bool inside = true;
	for (uint32_t i = 0; i < count; i++) {
		countries += labels[i].kind == ATLAS_COUNTRY;
		capitals += labels[i].kind == ATLAS_CAPITAL;
		const float right = (float)labels[i].x + (float)label_letters(&labels[i]) * 10.0f;
		inside = inside && labels[i].x >= 0 && right <= width && labels[i].y >= 0 && (float)labels[i].y + 20.0f <= height;
		for (uint32_t j = 0; j < i; j++) {
			const float other_right = (float)labels[j].x + (float)label_letters(&labels[j]) * 10.0f;
			const bool meet = (float)labels[i].x < other_right && (float)labels[j].x < right &&
				labels[i].y < labels[j].y + 20 && labels[j].y < labels[i].y + 20;
			apart = apart && !meet;
		}
	}
	printf("atlas: from 2,500 km over Europe %u names show, %u of countries and %u of capitals; the first are", count,
		countries, capitals);
	for (uint32_t i = 0; i < count && i < 8; i++)
		printf("%s %s", i ? "," : "", labels[i].text);
	printf("\n");
	check("atlas: from 2,500 km over Europe, countries and capitals are named, none over another, all in the frame",
		count > 8 && countries > 3 && capitals > 3 && apart && inside);
	check("atlas: France is named, and Germany", label_with(labels, count, "France") && label_with(labels, count,
		"Germany"));

	// A box the app's text has taken is left clear, and with the whole frame taken there is no name.
	const AtlasBox half = { 0.0f, 0.0f, width / 2.0f, height };
	const AtlasBox whole = { 0.0f, 0.0f, width, height };
	AtlasView taken = view;
	taken.taken = &half;
	taken.taken_count = 1;
	const uint32_t right_half = atlas_labels(&atlas, &europe, &taken, labels, ATLAS_LABELS_MAX);
	bool clear = right_half > 0;
	for (uint32_t i = 0; i < right_half; i++)
		clear = clear && (float)labels[i].x >= width / 2.0f;
	taken.taken = &whole;
	check("atlas: no name goes where the app's own text is",
		clear && atlas_labels(&atlas, &europe, &taken, labels, ATLAS_LABELS_MAX) == 0);

	// From far out only countries are named; from 20 km over Paris, Paris has its mark at the frame's middle, on
	// a map's sphere and, with the camera at the latitude Google's tiles have Paris at, on theirs.
	Camera far_out = { .lat = 10.0 * degree, .lon = 20.0 * degree, .altitude = 2.3f };
	camera_update(&far_out, width / height);
	count = atlas_labels(&atlas, &far_out, &view, labels, ATLAS_LABELS_MAX);
	bool only_countries = count > 3;
	for (uint32_t i = 0; i < count; i++)
		only_countries = only_countries && labels[i].kind == ATLAS_COUNTRY;
	check("atlas: from 14,000 km only countries are named", only_countries);

	uint32_t paris_at = atlas.place_count;
	for (uint32_t i = 0; i < atlas.place_count; i++) {
		const AtlasPlace place = atlas_place(&atlas, i);
		if (place.kind == ATLAS_CAPITAL && strcmp(place.name, "Paris") == 0)
			paris_at = i;
	}
	bool paris_right = paris_at < atlas.place_count;
	if (paris_right) {
		const AtlasPlace paris = atlas_place(&atlas, paris_at);
		paris_right = fabs(paris.lat / degree - 48.86) < 0.1 && fabs(paris.lon / degree - 2.35) < 0.1;
		for (int squashed = 0; squashed < 2 && paris_right; squashed++) {
			Camera over = { .lat = squashed ? earth_sphere_latitude(paris.lat) : paris.lat, .lon = paris.lon,
				.altitude = 0.003f, .ground = 0.00001f };
			camera_update(&over, width / height);
			AtlasView close = view;
			close.squashed = squashed != 0;
			count = atlas_labels(&atlas, &over, &close, labels, ATLAS_LABELS_MAX);
			const AtlasLabel *const label = label_with(labels, count, "Paris");
			// The mark's middle is the place: half a letter in from the text's left, half a line down.
			paris_right = label && abs(label->x + 5 - 640) <= 1 && abs(label->y + 10 - 360) <= 1;
			// And with the wrong sphere it is 10 km off, at the edge of a frame from 19 km up or past it.
			close.squashed = !close.squashed;
			count = atlas_labels(&atlas, &over, &close, labels, ATLAS_LABELS_MAX);
			const AtlasLabel *const wrong = label_with(labels, count, "Paris");
			paris_right = paris_right && (!wrong || abs(wrong->y + 10 - 360) > 100);
		}
	}
	check("atlas: Paris has its mark at the middle of a view of Paris, on a map's sphere and on Google's",
		paris_right);

	// A mountain has its height after its name, and stands that high.
	Camera alps = { .lat = 45.83 * degree, .lon = 6.86 * degree, .altitude = 0.004f };
	camera_update(&alps, width / height);
	count = atlas_labels(&atlas, &alps, &view, labels, ATLAS_LABELS_MAX);
	const AtlasLabel *const blanc = label_with(labels, count, "Blanc");
	if (blanc)
		printf("atlas: over Mont Blanc: %s\n", blanc->text);
	check("atlas: Mont Blanc is named with its height", blanc && blanc->kind == ATLAS_PEAK && strstr(blanc->text, " m"));

	check("atlas: the finest borders are drawn from under 1,500 km and the coarsest from over 10,000 km",
		atlas_level(0.0f) == 0 && atlas_level(0.2f) == 0 && atlas_level(0.3f) == 1 && atlas_level(1.5f) == 1 &&
		atlas_level(1.6f) == 2 && atlas_level(4.0f) == 2);
	check("atlas: the borders show from 6 km up and not from under 1.5 km", atlas_borders_shown(0.001f) == 1.0f &&
		atlas_borders_shown(1000.0f / 6371000.0f) == 0.0f && atlas_borders_shown(3500.0f / 6371000.0f) > 0.2f &&
		atlas_borders_shown(3500.0f / 6371000.0f) < 0.8f);
	atlas_close(&atlas);
	free(file);
}

static void put_le_u32(uint8_t *bytes, uint32_t value)
{
	for (uint32_t i = 0; i < 4; i++)
		bytes[i] = (uint8_t)(value >> (8 * i));
}

static void put_le_float(uint8_t *bytes, float value)
{
	uint32_t bits;
	memcpy(&bits, &value, sizeof bits);
	put_le_u32(bytes, bits);
}

// A tile's file as Google's are: one mesh of one triangle, placed by a matrix, with a picture of four bytes.
static size_t make_glb(uint8_t *glb, size_t room, const char *place, uint32_t last_index)
{
	enum { BIN_BYTES = 72 };
	Text json = { (char *)glb + 20, 0, room - 20 - 8 - BIN_BYTES - 4 };
	text_add(&json, "{\"asset\":{\"version\":\"2.0\",\"copyright\":\"Google;Somebody Else\"},");
	text_add(&json, "\"buffers\":[{\"byteLength\":%d}],\"bufferViews\":[", (int)BIN_BYTES);
	text_add(&json, "{\"buffer\":0,\"byteLength\":36},{\"buffer\":0,\"byteOffset\":36,\"byteLength\":24},");
	text_add(&json, "{\"buffer\":0,\"byteOffset\":60,\"byteLength\":6},");
	text_add(&json, "{\"buffer\":0,\"byteOffset\":68,\"byteLength\":4}],");
	text_add(&json, "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},");
	text_add(&json, "{\"bufferView\":1,\"componentType\":5126,\"count\":3,\"type\":\"VEC2\"},");
	text_add(&json, "{\"bufferView\":2,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"}],");
	text_add(&json, "\"images\":[{\"bufferView\":3,\"mimeType\":\"image/jpeg\"}],\"textures\":[{\"source\":0}],");
	text_add(&json, "\"materials\":[{\"pbrMetallicRoughness\":{\"baseColorTexture\":{\"index\":0}}}],");
	text_add(&json, "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"TEXCOORD_0\":1},");
	text_add(&json, "\"indices\":2,\"material\":0}]}],\"nodes\":[{%s\"mesh\":0}]}", place);
	while (json.length % 4 != 0)
		json.text[json.length++] = ' ';
	put_le_u32(glb, 0x46546C67u);
	put_le_u32(glb + 4, 2);
	put_le_u32(glb + 12, (uint32_t)json.length);
	put_le_u32(glb + 16, 0x4E4F534Au);
	uint8_t *const bin = glb + 20 + json.length;
	put_le_u32(bin, BIN_BYTES);
	put_le_u32(bin + 4, 0x004E4942u);
	static const float positions[9] = { 0.0f, 0.0f, 0.0f, 100.0f, 0.0f, 0.0f, 0.0f, 50.0f, -200.0f };
	static const float coords[6] = { 0.0f, 0.0f, 1.0f, 0.0f, 0.25f, 0.75f };
	memset(bin + 8, 0, BIN_BYTES);
	for (uint32_t i = 0; i < 9; i++)
		put_le_float(bin + 8 + 4 * i, positions[i]);
	for (uint32_t i = 0; i < 6; i++)
		put_le_float(bin + 8 + 36 + 4 * i, coords[i]);
	bin[8 + 60 + 2] = 1;
	bin[8 + 60 + 4] = (uint8_t)last_index;
	memcpy(bin + 8 + 68, "\xFF\xD8\xFF\xD9", 4);
	const size_t size = 20 + json.length + 8 + BIN_BYTES;
	put_le_u32(glb + 8, (uint32_t)size);
	return size;
}

static void check_earth_mesh(void)
{
	static uint8_t glb[4096];
	static const char google_place[] = "\"matrix\":[1,0,0,0,0,0,-1,0,0,1,0,0,6378137,0,0,1],";
	const double stretch = EARTH_RADIUS_M / EARTH_POLAR_RADIUS_M;
	const float metre = (float)(1.0 / EARTH_RADIUS_M);
	EarthMesh mesh;
	char why[EARTH_WHY_MAX];
	size_t size = make_glb(glb, sizeof glb, google_place, 2);
	const bool read = earth_mesh_read(glb, size, &mesh, why);
	check("earth: a tile's file is read: its one part's three vertices, its triangle and its picture's bytes",
		read && why[0] == 0 && mesh.part_count == 1 && mesh.parts[0].vertex_count == 3 &&
		mesh.parts[0].index_count == 3 && mesh.parts[0].index_bytes == 2 && earth_mesh_index(&mesh.parts[0], 1) == 1 &&
		earth_mesh_index(&mesh.parts[0], 2) == 2 && mesh.parts[0].picture_bytes == 4 &&
		mesh.parts[0].picture && mesh.parts[0].picture[1] == 0xD8);
	check("earth: and whose it says it is", strcmp(mesh.copyright, "Google;Somebody Else") == 0);
	if (!read)
		return;
	double origin[3];
	earth_mesh_origin(&mesh, origin);
	float vertices[3 * EARTH_VERTEX_FLOATS];
	EarthSpan span = { 0 };
	earth_mesh_vertices(&mesh, 0, vertices, &span);
	// The mesh's own axes are the Earth's: x out through 0 north 0 east, y through 90 east, z through the north
	// pole. Google's matrix turns them to glTF's, y up, and reading a tile turns them back: 100 m along the
	// mesh's x is 100 m out from the Earth's centre here, and 50 m along y and 200 m back along z is 50 m east
	// and 200 m south.
	check("earth: the mesh's middle and its vertices are where its matrix puts them, in the app's axes",
		fabs(origin[0]) < 1e-12 && fabs(origin[1]) < 1e-12 && fabs(origin[2] - 1.0) < 1e-12 &&
		near(vertices[0], 0.0f, 1e-12f) && near(vertices[2], 0.0f, 1e-12f) &&
		near(vertices[5], 0.0f, 1e-12f) && near(vertices[6], 0.0f, 1e-12f) && near(vertices[7], 100.0f * metre, 1e-11f) &&
		near(vertices[10], 50.0f * metre, 1e-11f) && near(vertices[11], (float)(-200.0 * stretch) * metre, 1e-11f) &&
		near(vertices[12], 0.0f, 1e-12f));
	check("earth: each vertex has its place in the picture", near(vertices[3], 0.0f, 1e-6f) &&
		near(vertices[8], 1.0f, 1e-6f) && near(vertices[9], 0.0f, 1e-6f) && near(vertices[13], 0.25f, 1e-6f) &&
		near(vertices[14], 0.75f, 1e-6f));
	check("earth: what the vertices span is counted: the highest 100 m up, the furthest 207 m from the middle",
		span.count == 3 && near((span.highest - 1.0f) / metre, 100.0f, 1.0f) && near(span.reach / metre, 206.8f, 0.5f) &&
		span.radius_sum > 3.0 && span.radius_sum < 3.0 + 110.0 / EARTH_RADIUS_M);

	size = make_glb(glb, sizeof glb, "", 2);
	const bool plain = earth_mesh_read(glb, size, &mesh, why);
	span = (EarthSpan){ 0 };
	if (plain)
		earth_mesh_vertices(&mesh, 0, vertices, &span);
	// With no matrix the mesh's axes are glTF's: y up, which is north, and z the other way from 90 east.
	check("earth: a mesh with no matrix is turned from glTF's axes to the Earth's", plain && mesh.origin[0] == 0.0 &&
		near(vertices[7], 100.0f * metre, 1e-11f) && near(vertices[10], 200.0f * metre, 1e-11f) &&
		near(vertices[11], (float)(50.0 * stretch) * metre, 1e-11f));
	// A tile of Google's as it came, over the south-east Pacific: its box's middle in its tile set, and its
	// mesh's matrix, both to the metre. The console drew the first build's meshes a quarter turn from their
	// boxes, the Earth lying on its side, as nothing here held the one to the other.
	static const char real_place[] =
		"\"matrix\":[1,0,0,0,0,0,-1,0,0,1,0,0,-2537678,-2730416,6126498,1],";
	static const double real_box[3] = { -2069622.0, -4996509.0, -2294802.0 };
	size = make_glb(glb, sizeof glb, real_place, 2);
	double over = 0.0;
	if (earth_mesh_read(glb, size, &mesh, why)) {
		double box[3];
		earth_mesh_origin(&mesh, origin);
		earth_place(real_box, box);
		over = (origin[0] * box[0] + origin[1] * box[1] + origin[2] * box[2]) /
			sqrt((origin[0] * origin[0] + origin[1] * origin[1] + origin[2] * origin[2]) *
				(box[0] * box[0] + box[1] * box[1] + box[2] * box[2]));
	}
	check("earth: a real tile's mesh is over the middle of its own box, within a degree or two", over > 0.9995);
	size = make_glb(glb, sizeof glb, google_place, 3);
	check("earth: a triangle that names a vertex its part hasn't is refused, with the reason",
		!earth_mesh_read(glb, size, &mesh, why) && strstr(why, "vertex") != NULL);
	size = make_glb(glb, sizeof glb, google_place, 2);
	check("earth: a file cut short is refused, wherever it is cut", !earth_mesh_read(glb, size - 10, &mesh, why) &&
		why[0] != 0 && !earth_mesh_read(glb, 40, &mesh, why) && !earth_mesh_read(glb, 11, &mesh, why));
	glb[0] = 'x';
	check("earth: what is no glTF is refused", !earth_mesh_read(glb, size, &mesh, why) && strstr(why, "glTF") != NULL);
	size = make_glb(glb, sizeof glb, "\"rotation\":[0,0,0,1],", 2);
	check("earth: a mesh placed by a turn, which Google's never are, is refused rather than drawn out of place",
		!earth_mesh_read(glb, size, &mesh, why));
}

// The little map (minimap.h): a real tile's roads and names, the window of them about a place, the names
// written on the map and the roads as ribbons.
static bool minimap_has_name(const MinimapTile *tile, const char *name)
{
	for (uint32_t i = 0; i < tile->name_count; i++)
		if (strcmp(tile->names[i], name) == 0)
			return true;
	return false;
}

// The window of Vienna's middle that the little map's test makes, for the traffic's.
static MinimapWindow sample_window;
static bool sample_window_made;

static void check_minimap(void)
{
	enum { SAMPLE_X = 8937, SAMPLE_Y = 5681 };
	double lat = 0.0;
	double lon = 0.0;
	double width_m = 0.0;
	city_tile_middle(SAMPLE_X, SAMPLE_Y, &lat, &lon, &width_m);
	uint32_t x[MINIMAP_TILES_MAX];
	uint32_t y[MINIMAP_TILES_MAX];
	minimap_tile_at(lat, lon, &x[0], &y[0]);
	check("minimap: a place is in the tile the buildings' tiles have it in", x[0] == SAMPLE_X && y[0] == SAMPLE_Y);
	const uint32_t alone = minimap_tiles_about(lat, lon, 230.0, x, y);
	// 60 m from the tile's north-west corner, the square reaches into three more.
	const double metre = 1.0 / 6371008.8;
	const double corner_lat = lat + (width_m / 2.0 - 60.0) * metre;
	const double corner_lon = lon - (width_m / 2.0 - 60.0) * metre / cos(lat);
	const uint32_t four = minimap_tiles_about(corner_lat, corner_lon, 230.0, x, y);
	check("minimap: a square in a tile's middle lies over that tile, and one at its corner over four",
		alone == 1 && four == 4 && x[0] == SAMPLE_X && y[0] == SAMPLE_Y && x[1] == SAMPLE_X - 1 && y[1] == SAMPLE_Y &&
		x[2] == SAMPLE_X && y[2] == SAMPLE_Y - 1 && x[3] == SAMPLE_X - 1 && y[3] == SAMPLE_Y - 1);

	char name[MINIMAP_NAME_MAX];
	static const char street[] = "K\xC3\xA4rntner Stra\xC3\x9F" "e";
	static const char curly[] = "Rue de l\xE2\x80\x99\xC3\x89glise";
	static const char tokyo[] = "\xE4\xB8\xAD\xE5\xA4\xAE\xE9\x80\x9A\xE3\x82\x8A";
	static const char moscow[] = "\xD0\xA2\xD0\xB2\xD0\xB5\xD1\x80\xD1\x81\xD0\xBA\xD0\xB0\xD1\x8F";
	static const char long_one[] =
		"Stra\xC3\x9F" "e der \xC3\x84ltesten \xC3\x9C" "berlieferungen \xC3\xA4\xC3\xA4\xC3\xA4\xC3\xA4";
	const bool kept = minimap_name((const uint8_t *)street, sizeof street - 1, name) && strcmp(name, street) == 0;
	const bool plain = minimap_name((const uint8_t *)curly, sizeof curly - 1, name) &&
		strcmp(name, "Rue de l'\xC3\x89glise") == 0;
	const bool cyrillic = minimap_name((const uint8_t *)moscow, sizeof moscow - 1, name) && strcmp(name, moscow) == 0;
	const bool cut = minimap_name((const uint8_t *)long_one, sizeof long_one - 1, name) &&
		strlen(name) < MINIMAP_NAME_MAX && strlen(name) >= MINIMAP_NAME_MAX - 3 &&
		((uint8_t)name[strlen(name) - 1] < 0x80 || (uint8_t)name[strlen(name) - 2] >= 0xC0) &&
		strncmp(name, long_one, strlen(name)) == 0;
	check("minimap: a name keeps its accents and its Cyrillic, has its curly quote made a plain one, and is cut "
		"at a letter",
		kept && plain && cyrillic && cut);
	check("minimap: a name the font can't write, or none at all, is no name",
		!minimap_name((const uint8_t *)tokyo, sizeof tokyo - 1, name) && !minimap_name((const uint8_t *)"", 0, name));

	size_t packed_bytes = 0;
	uint8_t *const packed = read_file("tests/osm_sample.pbf.gz", &packed_bytes);
	uint8_t *bytes = NULL;
	size_t size_bytes = 0;
	const bool unpacked = packed && gzip_unpack(packed, packed_bytes, &bytes, &size_bytes);
	free(packed);
	static MinimapTile tile;
	const clock_t start = clock();
	const bool made = unpacked && minimap_tile_read(&tile, bytes, size_bytes, SAMPLE_X, SAMPLE_Y);
	const double seconds = (double)(clock() - start) / CLOCKS_PER_SEC;
	if (!made) {
		check("minimap: the middle of Vienna, as the server sent it, is read", false);
		free(bytes);
		return;
	}
	app_log("minimap: Vienna's middle: %u pieces of road, %u of named roads, %u names, %u places, %u left out, "
		"read in %.3f s", (unsigned)tile.road_count, (unsigned)tile.named_count, (unsigned)tile.name_count,
		(unsigned)tile.place_count, (unsigned)tile.left_out, seconds);
	bool sound = true;
	uint32_t kinds[MINIMAP_KINDS] = { 0 };
	for (uint32_t i = 0; i < tile.road_count && sound; i++) {
		const MinimapPiece *const piece = &tile.roads[i];
		sound = piece->kind < MINIMAP_KINDS && piece->name == MINIMAP_NO_NAME &&
			(piece->from[0] != piece->to[0] || piece->from[1] != piece->to[1]) &&
			(piece->from[0] + piece->to[0]) / 2 >= -1 && (piece->from[0] + piece->to[0]) / 2 <= MINIMAP_EXTENT &&
			(piece->from[1] + piece->to[1]) / 2 >= -1 && (piece->from[1] + piece->to[1]) / 2 <= MINIMAP_EXTENT;
		kinds[piece->kind < MINIMAP_KINDS ? piece->kind : 0]++;
	}
	for (uint32_t i = 0; i < tile.named_count && sound; i++)
		sound = tile.named[i].kind < MINIMAP_KINDS && tile.named[i].name < tile.name_count;
	check("minimap: the middle of Vienna has thousands of pieces of road, every one in the tile and of a kind, "
		"with room for them all",
		sound && tile.road_count > 1000 && tile.left_out == 0 && kinds[MINIMAP_STREET] > 200 &&
		kinds[MINIMAP_MAIN] > 20 && kinds[MINIMAP_LANE] > 50);
	check("minimap: its streets have their names, accents and all, and the place has its own",
		tile.name_count > 60 && minimap_has_name(&tile, "Graben") && minimap_has_name(&tile, "Schubertring") &&
		minimap_has_name(&tile, street) && minimap_has_name(&tile, "Wollzeile") && tile.place_count >= 1);
	static MinimapTile cut_short;
	check("minimap: a tile cut short is refused, and no bytes at all are a tile with nothing in it",
		!minimap_tile_read(&cut_short, bytes, size_bytes / 2, SAMPLE_X, SAMPLE_Y) &&
		minimap_tile_read(&cut_short, bytes, 0, SAMPLE_X, SAMPLE_Y) && cut_short.road_count == 0);
	minimap_tile_free(&cut_short);
	free(bytes);

	// The window about the tile's middle, which is by the cathedral.
	static MinimapWindow window;
	const MinimapTile *const tiles[1] = { &tile };
	const float reach = 230.0f;
	minimap_window(&window, tiles, 1, lat, lon, reach);
	bool ordered = window.known;
	bool near = true;
	for (uint32_t i = 0; i < window.road_count; i++) {
		const MinimapShown *const piece = &window.roads[i];
		ordered = ordered && (i == 0 || window.roads[i - 1].kind <= piece->kind);
		near = near && fminf(fabsf(piece->from[0]), fabsf(piece->to[0])) <= reach &&
			fminf(fabsf(piece->from[1]), fabsf(piece->to[1])) <= reach;
	}
	bool named = true;
	for (uint32_t i = 0; i < window.named_count; i++)
		named = named && window.named[i].name < window.name_count;
	app_log("minimap: the window: %u pieces, %u of named roads, %u names, the place \"%s\"",
		(unsigned)window.road_count, (unsigned)window.named_count, (unsigned)window.name_count, window.place);
	check("minimap: the window about a place has the roads within reach of it, the least first, and their names",
		ordered && near && named && window.road_count > 100 && window.road_count < tile.road_count &&
		window.name_count >= 5 && window.left_out == 0 && window.place[0] != '\0');
	// Where the tile's pieces are in the window: one's end, by the tile's own arithmetic, to a few centimetres.
	const MinimapPiece *const first = &tile.roads[0];
	const double unit = width_m / MINIMAP_EXTENT;
	float east = 0.0f;
	float north = 0.0f;
	minimap_place(&window, lat, lon, &east, &north);
	const bool middle = fabsf(east) < 0.01f && fabsf(north) < 0.01f;
	minimap_place(&window, lat + 100.0 * metre, lon + 50.0 * metre / cos(lat), &east, &north);
	check("minimap: a place is in the window where it is on the ground, metres east and north of its middle",
		middle && fabsf(east - 50.0f) < 0.5f && fabsf(north - 100.0f) < 0.5f);
	bool placed = false;
	for (uint32_t i = 0; i < window.road_count && !placed; i++)
		placed = fabs((double)window.roads[i].from[0] - ((double)first->from[0] - MINIMAP_EXTENT / 2) * unit) < 0.6 &&
			fabs((double)window.roads[i].from[1] + ((double)first->from[1] - MINIMAP_EXTENT / 2) * unit) < 0.6;
	const bool first_near = fabs(((double)first->from[0] - MINIMAP_EXTENT / 2) * unit) < reach &&
		fabs(((double)first->from[1] - MINIMAP_EXTENT / 2) * unit) < reach &&
		fabs(((double)first->to[0] - MINIMAP_EXTENT / 2) * unit) < reach &&
		fabs(((double)first->to[1] - MINIMAP_EXTENT / 2) * unit) < reach;
	check("minimap: a piece of the tile is in the window where the tile has it, or is out of its reach",
		placed || !first_near);
	// Which roads are driven one way only, and a place of the window back as a map has it.
	uint32_t oneway = 0;
	uint32_t against = 0;
	uint32_t walked = 0;
	for (uint32_t i = 0; i < tile.road_count; i++) {
		oneway += tile.roads[i].oneway == 1;
		against += tile.roads[i].oneway == 2;
		walked += tile.roads[i].oneway == 3;
	}
	app_log("minimap: %u of its pieces are driven one way only, %u of them against the way they are drawn, and %u "
		"are of streets for walking", (unsigned)(oneway + against), (unsigned)against, (unsigned)walked);
	check("minimap: an old city's middle has its one-way streets, its streets for walking, and streets that are "
		"neither", oneway + against > 50 && walked > 20 && oneway + against + walked < tile.road_count);
	double back_lat = 0.0;
	double back_lon = 0.0;
	minimap_unplace(&window, 50.0f, 100.0f, &back_lat, &back_lon);
	minimap_place(&window, back_lat, back_lon, &east, &north);
	check("minimap: a spot of the window is the place on a map that is there in the window",
		fabsf(east - 50.0f) < 0.01f && fabsf(north - 100.0f) < 0.01f &&
		fabs(back_lat - (lat + 100.0 * metre)) < 0.6 * metre && fabs(back_lon - (lon + 50.0 * metre / cos(lat))) <
		0.6 * metre / cos(lat));
	sample_window = window;
	sample_window_made = true;
	minimap_tile_free(&tile);

	// A window made by hand: a main road along the east, a street across it to the north, and a lane.
	static MinimapWindow made_up;
	memset(&made_up, 0, sizeof made_up);
	made_up.known = true;
	made_up.road_count = 3;
	made_up.roads[0] = (MinimapShown){ { 20.0f, 20.0f }, { 60.0f, 20.0f }, MINIMAP_LANE, 0xFF, 0 };
	made_up.roads[1] = (MinimapShown){ { 0.0f, -100.0f }, { 0.0f, 100.0f }, MINIMAP_STREET, 0xFF, 0 };
	made_up.roads[2] = (MinimapShown){ { -100.0f, 0.0f }, { 100.0f, 0.0f }, MINIMAP_MAIN, 0xFF, 0 };
	made_up.named_count = 5;
	made_up.named[0] = (MinimapShown){ { -100.0f, 0.0f }, { -40.0f, 0.0f }, MINIMAP_MAIN, 0, 0 };
	made_up.named[1] = (MinimapShown){ { -40.0f, 0.0f }, { 100.0f, 0.0f }, MINIMAP_MAIN, 0, 0 };
	made_up.named[2] = (MinimapShown){ { 0.0f, -100.0f }, { 0.0f, 0.0f }, MINIMAP_STREET, 1, 0 };
	made_up.named[3] = (MinimapShown){ { 0.0f, 0.0f }, { 0.0f, 100.0f }, MINIMAP_STREET, 1, 0 };
	made_up.named[4] = (MinimapShown){ { 20.0f, 20.0f }, { 60.0f, 20.0f }, MINIMAP_LANE, 2, 0 };
	made_up.name_count = 3;
	(void)snprintf(made_up.names[0], MINIMAP_NAME_MAX, "Main Road");
	(void)snprintf(made_up.names[1], MINIMAP_NAME_MAX, "North St");
	(void)snprintf(made_up.names[2], MINIMAP_NAME_MAX, "Lane");
	made_up.name_kinds[0] = MINIMAP_MAIN;
	made_up.name_kinds[1] = MINIMAP_STREET;
	made_up.name_kinds[2] = MINIMAP_LANE;
	check("minimap: the car is on the named road nearest it, and on none when none is within reach",
		minimap_street(&made_up, 40.0f, 4.0f, 18.0f) == 0 && minimap_street(&made_up, 3.0f, 60.0f, 18.0f) == 1 &&
		minimap_street(&made_up, 40.0f, 14.0f, 18.0f) == 2 && minimap_street(&made_up, -60.0f, 60.0f, 18.0f) == 0xFF);

	MinimapView view = { 0.0f, 0.0f, 0.0f, 120.0f, 120.0f, { 10.0f, 20.0f } };
	float right = 0.0f;
	float down = 0.0f;
	minimap_on_map(&view, 30.0f, 10.0f, &right, &down);
	const bool north_up = fabsf(right - 30.0f) < 0.01f && fabsf(down + 10.0f) < 0.01f;
	view.heading = APP_PI / 2.0f;
	minimap_on_map(&view, 30.0f, 10.0f, &right, &down);
	const bool east_up = fabsf(right + 10.0f) < 0.01f && fabsf(down + 30.0f) < 0.01f;
	view.heading = 0.0f;
	view.east = 30.0f;
	view.half_px = 60.0f;
	minimap_on_map(&view, 30.0f, 10.0f, &right, &down);
	check("minimap: the map has north up for a car that heads north and east up for one that heads east, with "
		"the car at its middle",
		north_up && east_up && fabsf(right) < 0.01f && fabsf(down + 5.0f) < 0.01f);

	view = (MinimapView){ 0.0f, 0.0f, 0.0f, 120.0f, 120.0f, { 10.0f, 20.0f } };
	MinimapLabel labels[MINIMAP_LABELS_MAX];
	const uint32_t written = minimap_labels(&made_up, &view, 0xFF, NULL, 0, labels);
	bool apart = written == 3;
	float boxes[MINIMAP_LABELS_MAX][4];
	for (uint32_t i = 0; i < written; i++) {
		apart = apart && minimap_label_box(&made_up, &view, &labels[i], boxes[i]);
		for (uint32_t j = 0; j < i; j++)
			apart = apart && (boxes[i][0] >= boxes[j][0] + boxes[j][2] || boxes[j][0] >= boxes[i][0] + boxes[i][2] ||
				boxes[i][1] >= boxes[j][1] + boxes[j][3] || boxes[j][1] >= boxes[i][1] + boxes[i][3]);
		// None over the middle, where the car is.
		apart = apart && !(boxes[i][0] < 10.0f && boxes[i][0] + boxes[i][2] > -10.0f && boxes[i][1] < 10.0f &&
			boxes[i][1] + boxes[i][3] > -10.0f);
	}
	check("minimap: every road's name is written once on the map, the main road's first, none over another nor "
		"over the car",
		apart && labels[0].name == 0 && boxes[0][2] == 90.0f && boxes[0][3] == 20.0f);
	const uint32_t without = minimap_labels(&made_up, &view, 0, NULL, 0, labels);
	bool skipped = without == 2;
	for (uint32_t i = 0; i < without; i++)
		skipped = skipped && labels[i].name != 0;
	// The map moves 15 m north: a name stays at its place on the ground while it still fits there.
	const uint32_t again_count = minimap_labels(&made_up, &view, 0xFF, NULL, 0, labels);
	MinimapLabel moved[MINIMAP_LABELS_MAX];
	view.north = 15.0f;
	const uint32_t moved_count = minimap_labels(&made_up, &view, 0xFF, labels, again_count, moved);
	bool stayed = moved_count == again_count;
	for (uint32_t i = 0; i < moved_count && stayed; i++) {
		bool same = false;
		for (uint32_t j = 0; j < again_count; j++)
			same = same || (moved[i].name == labels[j].name && moved[i].east == labels[j].east &&
				moved[i].north == labels[j].north);
		stayed = same;
	}
	// And a map so small that no name fits has none.
	view = (MinimapView){ 0.0f, 0.0f, 0.0f, 120.0f, 20.0f, { 10.0f, 20.0f } };
	check("minimap: the road the car is on isn't written on the map, a name stays where it is as the map moves, "
		"and a map too small for a name has none",
		skipped && stayed && minimap_labels(&made_up, &view, 0xFF, NULL, 0, labels) == 0);

	static float vertices[3 * 4 * MINIMAP_VERTEX_FLOATS];
	uint16_t indices[3 * 6];
	const uint32_t ribbons = minimap_ribbons(&made_up, vertices);
	minimap_ribbon_indices(indices, ribbons);
	// The lane's: from 20 to 60 east at 20 north, a half width longer at each end and to each side.
	const float half = minimap_width_m(MINIMAP_LANE) / 2.0f;
	bool square = ribbons == 3;
	float least[2] = { 1e9f, 1e9f };
	float most[2] = { -1e9f, -1e9f };
	for (uint32_t corner = 0; corner < 4; corner++) {
		const float *const vertex = vertices + corner * MINIMAP_VERTEX_FLOATS;
		for (uint32_t k = 0; k < 2; k++) {
			const float at = vertex[k] + vertex[2 + k];
			least[k] = fminf(least[k], at);
			most[k] = fmaxf(most[k], at);
		}
		square = square && vertex[4] == 0.0f && (vertex[0] == 20.0f || vertex[0] == 60.0f) && vertex[1] == 20.0f;
	}
	check("minimap: a piece of road is a ribbon as wide as its kind, a half width past each end, and a main road "
		"is lighter and wider than a lane",
		square && fabsf(least[0] - (20.0f - half)) < 0.001f && fabsf(most[0] - (60.0f + half)) < 0.001f &&
		fabsf(least[1] - (20.0f - half)) < 0.001f && fabsf(most[1] - (20.0f + half)) < 0.001f &&
		vertices[2 * 4 * MINIMAP_VERTEX_FLOATS + 4] > vertices[4 * MINIMAP_VERTEX_FLOATS + 4] &&
		minimap_width_m(MINIMAP_MAIN) > minimap_width_m(MINIMAP_LANE) && indices[6] == 4 && indices[7] == 5 &&
		indices[8] == 6 && indices[9] == 6 && indices[10] == 5 && indices[11] == 7);
}

// The roads a mesh is told of, and how far a place is from a road.
static void check_roadway(void)
{
	static MinimapWindow ways;
	memset(&ways, 0, sizeof ways);
	ways.known = true;
	ways.road_count = 4;
	// A lane far off, a street to the north through the middle, and a main road along the east in two pieces.
	ways.roads[0] = (MinimapShown){ { 200.0f, 200.0f }, { 240.0f, 200.0f }, MINIMAP_LANE, 0xFF, 0 };
	ways.roads[1] = (MinimapShown){ { 0.0f, -100.0f }, { 0.0f, 100.0f }, MINIMAP_STREET, 0xFF, 0 };
	ways.roads[2] = (MinimapShown){ { -100.0f, 0.0f }, { -40.0f, 0.0f }, MINIMAP_MAIN, 0xFF, 0 };
	ways.roads[3] = (MinimapShown){ { -40.0f, 0.0f }, { 100.0f, 0.0f }, MINIMAP_MAIN, 0xFF, 0 };
	const float main_half = minimap_roadway_half_m(MINIMAP_MAIN);
	const float street_half = minimap_roadway_half_m(MINIMAP_STREET);
	const float away_main = minimap_road_half_m(MINIMAP_MAIN);
	const float away_street = minimap_road_half_m(MINIMAP_STREET);

	// About a place 10 m east and 5 m north of the crossing, 30 m about: the main road and the street, each
	// cut to the circle, the longer first.
	MinimapRoadway roadway;
	const uint32_t count = minimap_roadway(&ways, 10.0f, 5.0f, 30.0f, &roadway);
	const float *const first = roadway.pieces[0];
	const float *const second = roadway.pieces[1];
	const float main_reach = sqrtf(powf(30.0f + main_half + MINIMAP_ROADWAY_SOFT_M, 2.0f) - 25.0f);
	app_log("minimap: the roadway's check: %u pieces; the first from %.1f %.1f on by %.1f %.1f, %.1f wide to its "
		"soft edge; the second from %.1f %.1f on by %.1f %.1f", (unsigned)count, (double)first[0], (double)first[1],
		(double)first[2], (double)first[3], (double)first[5], (double)second[0], (double)second[1],
		(double)second[2], (double)second[3]);
	check("minimap: a mesh's roadway is the roads that come within its reach, each cut to it, from its own middle",
		count == 2 && fabsf(first[0] + main_reach) < 0.05f && fabsf(first[1] + 5.0f) < 0.01f &&
		fabsf(first[2] - 2.0f * main_reach) < 0.1f && fabsf(first[3]) < 0.01f &&
		fabsf(first[4] * first[2] * first[2] - 1.0f) < 0.001f &&
		fabsf(first[5] - main_half - MINIMAP_ROADWAY_SOFT_M) < 0.001f && fabsf(second[0] + 10.0f) < 0.01f &&
		fabsf(second[2]) < 0.01f && second[3] > 60.0f && fabsf(second[5] - street_half - MINIMAP_ROADWAY_SOFT_M) < 0.001f);
	check("minimap: a spot on a road is all road, one over its soft edge half, and one beside it none",
		minimap_roadway_share(&roadway, 0.0f, -5.0f) == 1.0f &&
		minimap_roadway_share(&roadway, 20.0f, -5.0f + main_half - 0.1f) == 1.0f &&
		fabsf(minimap_roadway_share(&roadway, 20.0f, -5.0f + main_half + MINIMAP_ROADWAY_SOFT_M / 2.0f) - 0.5f) < 0.01f &&
		minimap_roadway_share(&roadway, 20.0f, 12.0f) == 0.0f &&
		minimap_roadway_share(&roadway, -10.0f + street_half - 0.1f, 20.0f) == 1.0f);

	// Where the main road's two pieces meet they are one piece, as they go on straight; and a mesh with no
	// road within its reach has none.
	MinimapRoadway joined;
	const uint32_t joined_count = minimap_roadway(&ways, -40.0f, 0.0f, 28.0f, &joined);
	const float joined_reach = 28.0f + main_half + MINIMAP_ROADWAY_SOFT_M;
	MinimapRoadway none;
	check("minimap: pieces of a road that go on straight from one another are one piece of the roadway",
		joined_count == 1 && fabsf(fabsf(joined.pieces[0][2]) - 2.0f * joined_reach) < 0.1f &&
		fabsf(joined.pieces[0][3]) < 0.01f && fabsf(fabsf(joined.pieces[0][0]) - joined_reach) < 0.1f);
	check("minimap: a mesh with no road within its reach has no roadway",
		minimap_roadway(&ways, 60.0f, 60.0f, 20.0f, &none) == 0 && none.count == 0 &&
		minimap_roadway_share(&none, 0.0f, 0.0f) == 0.0f);

	MinimapNear near;
	minimap_near(&ways, 30.0f, 10.0f, 40.0f, &near);
	float half = 0.0f;
	float nearest[2];
	const float beside = minimap_road_away(&ways, &near, 30.0f, 15.0f, 12.0f, &half, nearest);
	const bool beside_right = fabsf(beside - (15.0f - away_main)) < 0.01f && half == away_main &&
		fabsf(nearest[0] - 30.0f) < 0.01f && fabsf(nearest[1]) < 0.01f;
	const float on = minimap_road_away(&ways, &near, 30.0f, 3.0f, 12.0f, &half, nearest);
	const bool on_right = fabsf(on - (3.0f - away_main)) < 0.01f && half == away_main;
	const float by_street = minimap_road_away(&ways, &near, 2.0f, 30.0f, 12.0f, &half, nearest);
	const bool street_right = fabsf(by_street - (2.0f - away_street)) < 0.01f && half == away_street &&
		fabsf(nearest[0]) < 0.01f && fabsf(nearest[1] - 30.0f) < 0.01f;
	MinimapNear far;
	minimap_near(&ways, 300.0f, -300.0f, 40.0f, &far);
	check("minimap: a place is so far from the nearest road's edge, under 0 on the road, with that road's middle "
		"beside it, and nowhere near one where none is", near.count == 2 && beside_right && on_right && street_right &&
		far.count == 0 &&
		minimap_road_away(&ways, &far, 300.0f, -300.0f, 12.0f, &half, nearest) == 12.0f && half == 0.0f);
}

// The ground for the leaves' check: level at 5 m, with a road 8 m wide that goes north through the middle
// and a wall of a house 14 m east of it.
static bool leaves_test_ground(void *context, const double towards[3], float *metres, float *off_road, float *half_m)
{
	uint32_t *const asked = context;
	(*asked)++;
	const float east = (float)(towards[0] * EARTH_RADIUS_M);
	*metres = east > 14.0f ? 11.0f : 5.0f;
	if (off_road) {
		*off_road = fabsf(east) - 4.0f;
		*half_m = 4.0f;
	}
	return true;
}

static void check_leaves(void)
{
	// The picture: leaves over about half of it, the same every time, each a little other in its lightness.
	enum { SIDE = LEAVES_PICTURE_SIDE };
	uint32_t *const picture = malloc((size_t)SIDE * SIDE * 2 * sizeof picture[0]);
	Leaves *const leaves = malloc(sizeof *leaves);
	float *const vertices = malloc((size_t)LEAVES_FALLEN * 4 * LEAVES_VERTEX_FLOATS * sizeof vertices[0]);
	if (!picture || !leaves || !vertices) {
		check("leaves: there is memory for their check", false);
		return;
	}
	leaves_picture(picture, SIDE);
	leaves_picture(picture + SIDE * SIDE, SIDE);
	uint32_t leaf = 0;
	uint32_t thin = 0;
	uint32_t lightest = 0;
	uint32_t darkest = 255;
	uint32_t off_plain = 0;
	for (uint32_t i = 0; i < SIDE * SIDE; i++) {
		const uint32_t alpha = picture[i] >> 24;
		const uint32_t green = picture[i] >> 8 & 0xFF;
		leaf += alpha > 0;
		thin += alpha > 0 && alpha < 128;
		off_plain += alpha == 0 && (picture[i] & 0xFFFFFF) != 0x808080;
		if (alpha > 0) {
			lightest = green > lightest ? green : lightest;
			darkest = green < darkest ? green : darkest;
		}
	}
	app_log("leaves: the picture's check: %u of %u pixels are leaf, their green from %u to %u", (unsigned)leaf,
		(unsigned)(SIDE * SIDE), (unsigned)darkest, (unsigned)lightest);
	check("leaves: the crowns' picture is a third to two thirds leaf, each from half to whole in its alpha, lighter "
		"and darker than the photograph under it, and nothing where there is none",
		leaf > SIDE * SIDE / 3 && leaf < SIDE * SIDE * 2 / 3 && thin == 0 && off_plain == 0 && lightest > 150 &&
		darkest < 110);
	check("leaves: the picture is the same every time",
		memcmp(picture, picture + SIDE * SIDE, (size_t)SIDE * SIDE * sizeof picture[0]) == 0);

	// A car that stands on a road: leaves come to lie on the road and beside its kerbs, and nowhere else.
	uint32_t asked = 0;
	leaves_clear(leaves);
	LeavesCar car = { .towards = { 0.0, 0.0, 1.0 }, .heading = 0.0f, .speed = 0.0f, .height = 5.0f,
		.radius_m = EARTH_RADIUS_M };
	for (uint32_t step = 0; step < 60; step++)
		leaves_step(leaves, &car, 1.0f / 60.0f, leaves_test_ground, &asked);
	uint32_t off_road = 0;
	uint32_t off_ground = 0;
	uint32_t at_kerb = 0;
	uint32_t mid_road = 0;
	uint32_t near_car = 0;
	for (uint32_t i = 0; i < LEAVES_FALLEN; i++) {
		const Leaf *const one = &leaves->leaf[i];
		if (one->state == LEAVES_NOWHERE)
			continue;
		// By where each first lay: a breath of wind moves one a little now and then.
		off_road += fabsf(one->home[0]) > 4.0f + 0.8f + 0.01f;
		off_ground += one->state == LEAVES_LIES && fabsf(one->at[2] - 5.0f - LEAVES_LIE_OVER_M) > 0.001f;
		at_kerb += fabsf(one->home[0]) > 2.0f && fabsf(one->home[0]) <= 4.0f;
		mid_road += fabsf(one->home[0]) <= 2.0f;
		near_car += hypotf(one->at[0], one->at[1]) < 10.0f;
	}
	const uint32_t lay = leaves->lying;
	const uint32_t first_asked = asked;
	app_log("leaves: their check: %u lie about a car that stands, %u of them by the kerbs and %u down the road's "
		"middle, %u within 10 m of the car; the ground was asked after %u times in 60 steps", (unsigned)lay,
		(unsigned)at_kerb, (unsigned)mid_road, (unsigned)near_car, (unsigned)first_asked);
	check("leaves: leaves lie on the road about a car and just off it, on the ground, more by the kerbs than down "
		"the middle, and none anywhere else",
		lay > 150 && lay < LEAVES_FALLEN && leaves->flying < 10 && off_road == 0 && off_ground == 0 &&
		at_kerb > mid_road && near_car > 10);
	const uint32_t count = leaves_vertices(leaves, vertices);
	bool corners = count == leaves->lying + leaves->flying;
	for (uint32_t i = 0; i < count * 4 && corners; i++) {
		const float *const corner = vertices + (size_t)i * LEAVES_VERTEX_FLOATS;
		corners = fabsf(corner[0]) < LEAVES_FIELD_HALF_M + 1.0f && fabsf(corner[1]) < LEAVES_FIELD_HALF_M + 1.0f &&
			fabsf(corner[2]) < 0.5f && fabsf(corner[3]) == 1.0f && fabsf(corner[4]) == 1.0f && corner[5] >= 0.0f &&
			corner[5] < (float)LEAVES_SHADES;
	}
	uint16_t indices[12];
	leaves_indices(indices, 2);
	check("leaves: each leaf is four corners about its place, a few centimetres over the ground, and two triangles",
		corners && indices[0] == 0 && indices[5] == 3 && indices[6] == 4 && indices[11] == 7);

	// The car drives north along the road at 14 m/s for four seconds: leaves rise behind it, none of them
	// before it has come, and none faster than a leaf goes.
	uint32_t most_flying = 0;
	uint32_t ahead_raised = 0;
	float highest = 0.0f;
	bool sound = true;
	car.speed = 14.0f;
	for (uint32_t step = 0; step < 240; step++) {
		const double north = (double)step * 14.0 / 60.0 / EARTH_RADIUS_M;
		car.towards[1] = sin(north);
		car.towards[2] = cos(north);
		leaves_step(leaves, &car, 1.0f / 60.0f, leaves_test_ground, &asked);
		most_flying = leaves->flying > most_flying ? leaves->flying : most_flying;
		const float car_north = (float)step * 14.0f / 60.0f;
		for (uint32_t i = 0; i < LEAVES_FALLEN; i++) {
			const Leaf *const one = &leaves->leaf[i];
			if (one->state != LEAVES_FLIES)
				continue;
			// A breath of wind moves one now and then anywhere: those hardly leave the ground.
			ahead_raised += one->at[1] > car_north + 6.0f && one->at[2] - one->ground > 0.4f;
			highest = fmaxf(highest, one->at[2] - one->ground);
			sound = sound && isfinite(one->at[0]) && isfinite(one->at[1]) && isfinite(one->at[2]) &&
				fabsf(one->speed[0]) < 20.0f && fabsf(one->speed[1]) < 20.0f && fabsf(one->speed[2]) < 5.0f &&
				one->at[0] < 14.5f;
		}
	}
	const uint32_t raised = leaves->raised;
	app_log("leaves: a car at 14 m/s raised %u in four seconds, %u in the air at once at the most, the highest "
		"%.2f m over the road", (unsigned)raised, (unsigned)most_flying, (double)highest);
	check("leaves: a car that drives along the road raises the leaves it goes over and by, behind it and not ahead "
		"of it, no higher than a few metres, and none goes through a wall",
		raised > 20 && most_flying > 8 && ahead_raised == 0 && highest > 0.3f && highest < 4.0f && sound);
	// The car stops, and the leaves settle on the ground again within a few seconds.
	car.speed = 0.0f;
	for (uint32_t step = 0; step < 720; step++)
		leaves_step(leaves, &car, 1.0f / 60.0f, leaves_test_ground, &asked);
	uint32_t still_high = 0;
	for (uint32_t i = 0; i < LEAVES_FALLEN; i++)
		still_high += leaves->leaf[i].state == LEAVES_FLIES && leaves->leaf[i].at[2] - leaves->leaf[i].ground > 0.5f;
	app_log("leaves: twelve seconds after the car stopped %u lie and %u are in the air, %u of them over half a metre",
		(unsigned)leaves->lying, (unsigned)leaves->flying, (unsigned)still_high);
	check("leaves: once the car has stopped the leaves settle on the ground again, and it raised no more",
		still_high == 0 && leaves->flying < 10 && leaves->raised == raised && leaves->lying > 100);
	// With no car to follow there are none.
	leaves_clear(leaves);
	check("leaves: cleared, there are none", leaves_vertices(leaves, vertices) == 0 && !leaves->placed);
	free(vertices);
	free(leaves);
	free(picture);
}

static uint32_t parts_apart(uint32_t a, uint32_t b)
{
	uint32_t most = 0;
	for (uint32_t shift = 0; shift < 24; shift += 8) {
		const int32_t apart = (int32_t)(a >> shift & 0xFF) - (int32_t)(b >> shift & 0xFF);
		const uint32_t size = (uint32_t)(apart < 0 ? -apart : apart);
		most = size > most ? size : most;
	}
	return most;
}

static void check_dxt(void)
{
	// Three blocks side by side: one colour all over, a ramp from black to white across, and one of two colours
	// in a pattern.
	enum { WIDTH = 12, HEIGHT = 4 };
	uint32_t pixels[WIDTH * HEIGHT];
	static const uint32_t ramp[4] = { 0x000000, 0x555555, 0xAAAAAA, 0xFFFFFF };
	for (uint32_t y = 0; y < HEIGHT; y++) {
		for (uint32_t x = 0; x < 4; x++) {
			pixels[y * WIDTH + x] = 0xFF336699u;
			pixels[y * WIDTH + 4 + x] = 0xFF000000u | ramp[x];
			pixels[y * WIDTH + 8 + x] = (x + y) % 2 ? 0xFFC02010u : 0xFF204080u;
		}
	}
	const Image image = { WIDTH, HEIGHT, pixels };
	uint16_t words[WIDTH * HEIGHT / 4];
	image_to_dxt1(&image, words);
	uint32_t worst[3] = { 0, 0, 0 };
	for (uint32_t i = 0; i < WIDTH * HEIGHT; i++) {
		const uint32_t block = i % WIDTH / 4;
		const uint32_t shown = image_dxt1_pixel(words + block * 4, i % 4, i / WIDTH);
		const uint32_t apart = parts_apart(shown, pixels[i]);
		worst[block] = apart > worst[block] ? apart : worst[block];
	}
	check("dxt1: a block of one colour comes back as that colour, to what 5 and 6 bits hold", worst[0] <= 7);
	check("dxt1: a ramp of four shades comes back as four shades, each near its own", worst[1] <= 16 &&
		image_dxt1_pixel(words + 4, 0, 0) < image_dxt1_pixel(words + 4, 1, 0) &&
		image_dxt1_pixel(words + 4, 1, 3) < image_dxt1_pixel(words + 4, 2, 3) &&
		image_dxt1_pixel(words + 4, 2, 2) < image_dxt1_pixel(words + 4, 3, 2));
	check("dxt1: every block's first colour is the greater number, so none has DXT1's see-through black",
		words[0] >= words[1] && words[4] > words[5] && words[8] > words[9]);
	check("dxt1: two colours, one redder and the other bluer, each come back near their own in a pattern of both",
		parts_apart(image_dxt1_pixel(words + 8, 1, 0), 0xC02010) <= 16 &&
		parts_apart(image_dxt1_pixel(words + 8, 0, 0), 0x204080) <= 16 &&
		parts_apart(image_dxt1_pixel(words + 8, 2, 3), 0xC02010) <= 16 &&
		parts_apart(image_dxt1_pixel(words + 8, 3, 3), 0x204080) <= 16);

	Image odd = { 6, 5, malloc(30 * sizeof(uint32_t)) };
	Image large = { 64, 32, malloc(64 * 32 * sizeof(uint32_t)) };
	if (!odd.argb || !large.argb) {
		check("dxt1: there is memory for a picture", false);
		return;
	}
	for (uint32_t i = 0; i < 30; i++)
		odd.argb[i] = 0xFF000000u | i;
	for (uint32_t i = 0; i < 64 * 32; i++)
		large.argb[i] = 0xFF808080u;
	const bool fitted = image_fit_blocks(&odd, 512);
	check("dxt1: a picture whose sides aren't multiples of 4 is stretched to the next, corner to corner",
		fitted && odd.width == 8 && odd.height == 8 && (odd.argb[0] & 0xFF) == 0 && (odd.argb[63] & 0xFF) == 29 &&
		(odd.argb[7] & 0xFF) == 5);
	check("dxt1: a picture longer than the most a side may be is halved until it isn't",
		image_fit_blocks(&large, 16) && large.width == 16 && large.height == 8 && large.argb[0] == 0xFF808080u);
	image_free(&odd);
	image_free(&large);

	// A picture's smaller levels: a board of black and white squares a pixel across, 256 a side, is grey from
	// its first halving on, which is what keeps it from glittering where a pixel of the screen covers many.
	enum { SIDE = 256 };
	Image board = { SIDE, SIDE, malloc(SIDE * SIDE * sizeof(uint32_t)) };
	const uint32_t levels = image_dxt1_levels(SIDE, SIDE);
	const size_t level_words = image_dxt1_words(SIDE, SIDE, levels);
	uint16_t *const packed = malloc(level_words * sizeof packed[0]);
	if (!board.argb || !packed) {
		check("dxt1: there is memory for a picture's levels", false);
		return;
	}
	for (uint32_t i = 0; i < SIDE * SIDE; i++)
		board.argb[i] = (i % SIDE + i / SIDE) % 2 ? 0xFFFFFFFFu : 0xFF000000u;
	check("dxt1: a picture with sides that are powers of two, 256 or more, has three levels, and no other has",
		levels == 3 && image_dxt1_levels(512, 1024) == 3 && image_dxt1_levels(1024, 256) == 3 &&
		image_dxt1_levels(128, 512) == 1 && image_dxt1_levels(500, 512) == 1 && image_dxt1_levels(4, 4) == 1 &&
		image_dxt1_levels(384, 256) == 1);
	check("dxt1: three levels take the picture's words, a quarter of them and a sixteenth",
		level_words == SIDE * SIDE / 4 + SIDE * SIDE / 16 + SIDE * SIDE / 64 &&
		image_dxt1_words(512, 1024, 1) == 512 * 1024 / 4);
	const bool made = image_to_dxt1_levels(&board, levels, packed);
	const uint16_t *const second = packed + SIDE * SIDE / 4;
	const uint16_t *const third = second + SIDE * SIDE / 16;
	const uint32_t black = image_dxt1_pixel(packed, 0, 0);
	const uint32_t white = image_dxt1_pixel(packed, 1, 0);
	bool grey = made;
	for (uint32_t block = 0; block < SIDE / 16 * (SIDE / 16) && grey; block += 37)
		grey = parts_apart(image_dxt1_pixel(third + block * 4, block % 4, block % 3), 0x808080) <= 12;
	check("dxt1: a board of black and white pixels is itself at its first level and grey at the next two",
		grey && parts_apart(black, 0x000000) <= 16 && parts_apart(white, 0xFFFFFF) <= 16 &&
		parts_apart(image_dxt1_pixel(second, 2, 1), 0x808080) <= 12 &&
		parts_apart(image_dxt1_pixel(second + (SIDE / 8 * SIDE / 8 - 1) * 4, 3, 3), 0x808080) <= 12);
	free(packed);
	image_free(&board);
}

// A mesh's heights as a grid (earth.h): a square of level ground 96 m across and 40 m up, with a roof 16 m
// across 20 m over its middle.
static void check_earth_grid(void)
{
	enum { ACROSS = 25, GROUND = ACROSS * ACROSS, CELLS = (ACROSS - 1) * (ACROSS - 1) };
	static float vertices[(GROUND + 4) * EARTH_VERTEX_FLOATS];
	static uint16_t indices[CELLS * 6 + 6];
	const double lat = 0.7;
	const double lon = -1.9;
	const double up[3] = { cos(lat) * sin(lon), sin(lat), cos(lat) * cos(lon) };
	const double level = sqrt(up[0] * up[0] + up[2] * up[2]);
	const double east[3] = { up[2] / level, 0.0, -up[0] / level };
	const double north[3] = { up[1] * east[2] - up[2] * east[1], up[2] * east[0] - up[0] * east[2],
		up[0] * east[1] - up[1] * east[0] };
	const double metre = 1.0 / EARTH_RADIUS_M;
	const double origin[3] = { up[0] * (1.0 + 40.0 * metre), up[1] * (1.0 + 40.0 * metre),
		up[2] * (1.0 + 40.0 * metre) };
	for (uint32_t i = 0; i < GROUND + 4; i++) {
		// The ground's corners 4 m apart, then the roof's four.
		const double east_m = i < GROUND ? ((double)(i % ACROSS) - 12.0) * 4.0 : (i - GROUND) % 2 ? 8.0 : -8.0;
		const double north_m = i < GROUND ? ((double)(i / ACROSS) - 12.0) * 4.0 : (i - GROUND) / 2 ? 8.0 : -8.0;
		const double up_m = i < GROUND ? 0.0 : 20.0;
		for (int axis = 0; axis < 3; axis++)
			vertices[i * EARTH_VERTEX_FLOATS + axis] =
				(float)((east[axis] * east_m + north[axis] * north_m + up[axis] * up_m) * metre);
	}
	uint32_t count = 0;
	for (uint32_t row = 0; row + 1 < ACROSS; row++) {
		for (uint32_t column = 0; column + 1 < ACROSS; column++) {
			const uint16_t corner = (uint16_t)(row * ACROSS + column);
			const uint16_t cell[6] = { corner, (uint16_t)(corner + 1), (uint16_t)(corner + ACROSS), (uint16_t)(corner + 1),
				(uint16_t)(corner + ACROSS + 1), (uint16_t)(corner + ACROSS) };
			memcpy(indices + count, cell, sizeof cell);
			count += 6;
		}
	}
	const uint16_t roof[6] = { GROUND, GROUND + 1, GROUND + 2, GROUND + 1, GROUND + 3, GROUND + 2 };
	memcpy(indices + count, roof, sizeof roof);
	count += 6;
	const EarthGridPart part = { vertices, GROUND + 4, indices, count };
	static EarthGrid grid;
	earth_grid_make(&grid, origin, &part, 1);

	// So many metres east and north of the middle: the height there, or under 0 where the grid has none.
	const double asked[][2] = { { 30.0, -20.0 }, { -41.0, 44.0 }, { 0.0, 0.0 }, { 4.0, -5.0 }, { 13.0, 0.0 },
		{ 60.0, 0.0 }, { 0.0, -70.0 } };
	float found[sizeof asked / sizeof asked[0]];
	for (uint32_t i = 0; i < sizeof asked / sizeof asked[0]; i++) {
		double direction[3];
		double length = 0.0;
		for (int axis = 0; axis < 3; axis++) {
			direction[axis] = up[axis] + (east[axis] * asked[i][0] + north[axis] * asked[i][1]) * metre;
			length += direction[axis] * direction[axis];
		}
		length = sqrt(length);
		for (int axis = 0; axis < 3; axis++)
			direction[axis] /= length;
		float height = 0.0f;
		found[i] = earth_grid_height(&grid, direction, &height) ? height * (float)EARTH_RADIUS_M : -1.0f;
	}
	printf("earth: a grid of a mesh's heights has %.2f and %.2f m on its street, %.2f and %.2f on its roof and %.2f "
		"beside the roof\n", (double)found[0], (double)found[1], (double)found[2], (double)found[3], (double)found[4]);
	check("earth: a mesh's heights as a grid give the street's height on the street and the roof's on the roof",
		near(found[0], 40.0f, 0.3f) && near(found[1], 40.0f, 0.3f) && near(found[2], 60.0f, 0.3f) &&
			near(found[3], 60.0f, 0.3f) && near(found[4], 40.0f, 0.3f));
	const double under[3] = { -up[0], -up[1], -up[2] };
	float height = 0.0f;
	check("earth: the grid has no height for a place outside its mesh, nor for the other side of the Earth",
		found[5] < 0.0f && found[6] < 0.0f && !earth_grid_height(&grid, under, &height));
	// A mesh with nothing in it gives a grid with nothing in it.
	static EarthGrid empty;
	const EarthGridPart nothing = { vertices, 0, indices, 0 };
	earth_grid_make(&empty, origin, &nothing, 1);
	check("earth: a mesh of no triangles makes a grid with no heights", !earth_grid_height(&empty, up, &height));
}

// The ground the car's checks drive on: level and 100 m up, and north of a line a wall, a slope or a drop.
enum { GROUND_LEVEL, GROUND_WALL, GROUND_SLOPE, GROUND_DROP };

typedef struct {
	double start[3];
	double north[3];
	double radius_m;
	int kind;
	// How many metres north of the start the line is.
	double line_m;
} CarTestGround;

static double car_test_north(const CarTestGround *ground, const double towards[3])
{
	double north_m = 0.0;
	for (int axis = 0; axis < 3; axis++)
		north_m += (towards[axis] - ground->start[axis]) * ground->north[axis];
	return north_m * ground->radius_m;
}

static bool car_test_ground(void *context, const double towards[3], float *metres)
{
	const CarTestGround *const ground = context;
	const double past = car_test_north(ground, towards) - ground->line_m;
	*metres = 100.0f;
	if (ground->kind == GROUND_WALL && past > 0.0)
		*metres = 103.0f;
	if (ground->kind == GROUND_SLOPE && past > 0.0)
		*metres = 100.0f + (float)(past * 0.1);
	if (ground->kind == GROUND_DROP && past > 0.0)
		*metres = 95.0f;
	return true;
}

// The traffic's vehicles (src/fleet.h): the file the build made of the models (tools/fleet.c), and the sums a
// vehicle is drawn with. The build says where the file is; without it the first check fails saying so.
static void check_fleet(void)
{
	const char *const folder = getenv("APP_ATLAS");
	char path[512];
	(void)snprintf(path, sizeof path, "%s/fleet.bin", folder ? folder : ".");
	size_t size_bytes = 0;
	uint8_t *const file = read_file(path, &size_bytes);
	static Fleet fleet;
	const bool opened = file && fleet_open(&fleet, file, size_bytes);
	check("fleet: the file the build made of the vehicles' models is read", opened);
	if (!opened) {
		free(file);
		return;
	}
	static Fleet cut;
	check("fleet: a file cut short, one with another name and none at all are refused",
		!fleet_open(&cut, file, size_bytes - 1) && !fleet_open(&cut, file + 1, size_bytes - 1) &&
			!fleet_open(&cut, NULL, 0) && !fleet_open(&cut, file, FLEET_HEADER_BYTES));

	// Each model: a vehicle of its kind's size, its vertices within its own box, its wheels where wheels are.
	uint32_t of_class[TRAFFIC_CLASSES] = { 0 };
	uint32_t outside = 0;
	uint32_t odd_normals = 0;
	uint32_t off_picture = 0;
	uint32_t triangles = 0;
	uint32_t headlights = 0;
	bool sized = true;
	bool wheels_stand = true;
	bool parts_follow = true;
	bool pictures_right = true;
	uint32_t painted = 0;
	for (uint32_t m = 0; m < fleet.model_count; m++) {
		const FleetModel *const model = &fleet.models[m];
		of_class[model->kind]++;
		painted += model->painted;
		static const float least_m[TRAFFIC_CLASSES] = { 3.2f, 4.4f, 5.8f, 9.0f };
		static const float most_m[TRAFFIC_CLASSES] = { 5.4f, 6.2f, 12.5f, 15.0f };
		sized = sized && model->length_m >= least_m[model->kind] && model->length_m <= most_m[model->kind] &&
			model->width_m > 1.4f && model->width_m < 3.2f && model->height_m > 1.2f && model->height_m < 4.2f &&
			model->reach_m >= model->length_m * 0.5f + 0.8f && model->reach_m >= model->height_m;
		uint32_t model_heads = 0;
		for (uint32_t i = 0; i < model->vertex_count; i++) {
			uint32_t words[FLEET_VERTEX_WORDS];
			for (uint32_t word = 0; word < FLEET_VERTEX_WORDS; word++)
				words[word] = fleet_word(&fleet, model->first_vertex + i, word);
			float place[3];
			float normal[3];
			float coords[2];
			fleet_vertex_place(model, words, place, normal, coords);
			outside += fabsf(place[0]) > model->width_m * 0.5f + 0.02f || place[1] < -0.02f ||
				place[1] > model->height_m + 0.02f || fabsf(place[2]) > model->length_m * 0.5f + 0.02f;
			const float length = sqrtf(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
			odd_normals += !near(length, 1.0f, 0.06f);
			off_picture += coords[0] < 0.0f || coords[0] > 1.0f || coords[1] < 0.0f || coords[1] > 1.0f;
			// A headlight is at the vehicle's front, between a bumper's height and a bonnet's.
			if ((words[3] & 0xFFFFu) != 0) {
				model_heads++;
				outside += place[2] < model->length_m * 0.3f || place[1] < 0.3f || place[1] > 1.3f;
			}
		}
		headlights += model_heads > 0;
		uint32_t next_index = model->parts[FLEET_BODY].first_index;
		for (uint32_t part = 0; part < FLEET_PARTS; part++) {
			const FleetPart *const one = &model->parts[part];
			triangles += one->index_count / 3;
			// A part's indices follow the one before's, with a triangle of no size between at the most.
			parts_follow = parts_follow && one->first_index % 2 == 0 &&
				(one->first_index == next_index || one->first_index == next_index + 3);
			next_index = one->first_index + one->index_count;
			const FleetPicture *const picture = &fleet.pictures[one->picture];
			const FleetPicture *const marks = &fleet.pictures[one->marks];
			pictures_right = pictures_right && picture->width == picture->height && picture->width >= 256 &&
				picture->width <= 512 && picture->levels == 3 && marks->width == marks->height && marks->width >= 64 &&
				picture->word_count == image_dxt1_words(picture->width, picture->height, picture->levels) &&
				marks->word_count == image_dxt1_words(marks->width, marks->height, marks->levels);
		}
		const FleetPart *const front_left = &model->parts[FLEET_WHEEL_FRONT_LEFT];
		const FleetPart *const front_right = &model->parts[FLEET_WHEEL_FRONT_RIGHT];
		const FleetPart *const rear = &model->parts[FLEET_WHEELS_REAR];
		if (front_left->index_count + front_right->index_count + rear->index_count > 0)
			wheels_stand = wheels_stand && front_left->index_count > 0 && front_right->index_count > 0 &&
				rear->index_count > 0 && model->wheel_radius > 0.22f && model->wheel_radius < 0.7f &&
				near(front_left->middle[1], model->wheel_radius, 0.08f) &&
				near(front_right->middle[1], model->wheel_radius, 0.08f) && near(rear->middle[1], model->wheel_radius, 0.12f) &&
				front_left->middle[0] * front_right->middle[0] < -0.25f && near(rear->middle[0], 0.0f, 0.001f) &&
				front_left->middle[2] > 0.6f && rear->middle[2] < -0.6f &&
				near(front_left->middle[2], front_right->middle[2], 0.05f);
		printf("fleet: model %u is of kind %u, %.2f m long, %.2f wide and %.2f high, %u vertices, a wheel of %.2f m, "
			"%u vertices of headlights\n", (unsigned)m, (unsigned)model->kind, (double)model->length_m,
			(double)model->width_m, (double)model->height_m, (unsigned)model->vertex_count, (double)model->wheel_radius,
			(unsigned)model_heads);
	}
	printf("fleet: %u models of %u triangles and %u vertices, %u pictures; %u vertices outside their model's box, %u "
		"normals not a unit long, %u picture coordinates off the picture\n", (unsigned)fleet.model_count,
		(unsigned)triangles, (unsigned)fleet.vertex_count, (unsigned)fleet.picture_count, (unsigned)outside,
		(unsigned)odd_normals, (unsigned)off_picture);
	check("fleet: there are cars, a van, a truck and a bus, two of the cars or more, each the size its kind is",
		of_class[TRAFFIC_CAR] >= 2 && of_class[TRAFFIC_VAN] >= 1 && of_class[TRAFFIC_TRUCK] >= 1 &&
			of_class[TRAFFIC_BUS] >= 1 && sized);
	check("fleet: every vertex is within its model's box, its normal a unit long and its picture's place on the "
		"picture", outside == 0 && odd_normals == 0 && off_picture == 0);
	check("fleet: a model whose wheels are apart has them on the ground, one front one to either side and ahead of "
		"the rear ones, which turn about the vehicle's middle line", wheels_stand);
	check("fleet: a model's parts follow one another, so its wheels can be drawn as one, and each has a picture "
		"with its halvings and a picture of marks", parts_follow && pictures_right);
	check("fleet: every model has headlights, and some take the traffic's paints and some keep their own",
		headlights == fleet.model_count && painted > 0 && painted < fleet.model_count);

	// What the traffic is told of them.
	TrafficModel told[FLEET_MODELS_MAX];
	const uint32_t told_count = fleet_traffic_models(&fleet, told);
	bool told_right = told_count == fleet.model_count;
	float car_shares = 0.0f;
	for (uint32_t m = 0; m < told_count; m++) {
		told_right = told_right && told[m].type == fleet.models[m].kind && told[m].length_m == fleet.models[m].length_m &&
			told[m].width_m == fleet.models[m].width_m && told[m].painted == fleet.models[m].painted && told[m].share > 0.0f;
		car_shares += told[m].type == TRAFFIC_CAR ? told[m].share : 0.0f;
	}
	check("fleet: the traffic is told each model's kind, size and share, and the cars' shares come to 1",
		told_right && near(car_shares, 1.0f, 0.001f));

	// The shadow's sheet: past the vehicle's outline all round, dark under it and gone at its edge.
	const FleetModel *const first = &fleet.models[0];
	static uint32_t sheet[FLEET_SHADOW_VERTICES][FLEET_VERTEX_WORDS];
	static uint16_t sheet_indices[FLEET_SHADOW_INDICES];
	fleet_shadow(first, sheet, sheet_indices);
	float sheet_low[3] = { 1e9f, 1e9f, 1e9f };
	float sheet_high[3] = { -1e9f, -1e9f, -1e9f };
	float edge_dark = 0.0f;
	float middle_dark = 0.0f;
	for (uint32_t i = 0; i < FLEET_SHADOW_VERTICES; i++) {
		float place[3];
		float normal[3];
		float coords[2];
		fleet_vertex_place(first, sheet[i], place, normal, coords);
		for (int axis = 0; axis < 3; axis++) {
			sheet_low[axis] = fminf(sheet_low[axis], place[axis]);
			sheet_high[axis] = fmaxf(sheet_high[axis], place[axis]);
		}
		const float dark = (float)(int16_t)(sheet[i][3] >> 16) / 32767.0f;
		const uint32_t across = i % FLEET_SHADOW_ACROSS;
		const uint32_t along = i / FLEET_SHADOW_ACROSS;
		if (across == 0 || along == 0 || across == FLEET_SHADOW_ACROSS - 1 || along == FLEET_SHADOW_ALONG - 1)
			edge_dark = fmaxf(edge_dark, dark);
		if (across == FLEET_SHADOW_ACROSS / 2 && along == FLEET_SHADOW_ALONG / 2)
			middle_dark = dark;
	}
	bool sheet_indexed = true;
	for (uint32_t i = 0; i < FLEET_SHADOW_INDICES; i++)
		sheet_indexed = sheet_indexed && sheet_indices[i] < FLEET_SHADOW_VERTICES;
	check("fleet: a vehicle's shadow is a sheet just over the road that reaches past it all round, dark under its "
		"middle and gone at its edge",
		sheet_indexed && sheet_low[0] < -first->width_m * 0.5f - 0.4f && sheet_high[0] > first->width_m * 0.5f + 0.4f &&
			sheet_low[2] < -first->length_m * 0.5f - 0.4f && sheet_high[2] > first->length_m * 0.5f + 0.4f &&
			sheet_low[1] > 0.0f && sheet_high[1] < 0.2f && edge_dark == 0.0f && middle_dark > 0.4f);

	// A window of roads somewhere on the sphere, and a vehicle in it: the constants its body and a front wheel
	// are drawn with, against the same worked out here.
	const double lat = 0.61;
	const double lon = 2.53;
	const double radius_m = 6371000.0;
	const FleetGround ground = {
		.middle = { cos(lat) * sin(lon), sin(lat), cos(lat) * cos(lon) },
		.east = { cos(lon) / radius_m, 0.0, -sin(lon) / radius_m },
		.north = { -sin(lat) * sin(lon) / radius_m, cos(lat) / radius_m, -sin(lat) * cos(lon) / radius_m },
		.radius_m = radius_m,
	};
	const double east[3] = { cos(lon), 0.0, -sin(lon) };
	const double north[3] = { -sin(lat) * sin(lon), cos(lat), -sin(lat) * cos(lon) };
	double towards[3];
	fleet_towards(&ground, 120.0f, -80.0f, towards);
	double off_sphere = -1.0;
	double moved[2] = { 0.0, 0.0 };
	for (int axis = 0; axis < 3; axis++) {
		off_sphere += towards[axis] * towards[axis];
		moved[0] += (towards[axis] - ground.middle[axis]) * east[axis] * radius_m;
		moved[1] += (towards[axis] - ground.middle[axis]) * north[axis] * radius_m;
	}
	check("fleet: a place of a window is on the sphere, as far east and north of the window's middle as it says",
		fabs(off_sphere) < 1e-12 && fabs(moved[0] - 120.0) < 0.01 && fabs(moved[1] + 80.0) < 0.01);

	float left[3];
	float up[3];
	float ahead[3];
	const FleetStand north_bound = { .east = 0.0f, .north = 0.0f };
	fleet_axes(&ground, &north_bound, towards, left, up, ahead);
	double faces_north = 0.0;
	double left_west = 0.0;
	double up_out = 0.0;
	for (int axis = 0; axis < 3; axis++) {
		faces_north += (double)ahead[axis] * north[axis];
		left_west -= (double)left[axis] * east[axis];
		up_out += (double)up[axis] * ground.middle[axis];
	}
	const FleetStand east_bound = { .east = 0.0f, .north = 0.0f, .heading = 1.5707963f, .pitch = 0.1f };
	fleet_axes(&ground, &east_bound, towards, left, up, ahead);
	double faces_east = 0.0;
	double left_north = 0.0;
	double nose_up = 0.0;
	for (int axis = 0; axis < 3; axis++) {
		faces_east += (double)ahead[axis] * east[axis];
		left_north += (double)left[axis] * north[axis];
		nose_up += (double)ahead[axis] * ground.middle[axis];
	}
	printf("fleet: a vehicle that heads north faces north by %.5f, its left west by %.5f and its up out by %.5f; one "
		"that heads east, nose up by 0.1, faces east by %.5f, its left north by %.5f, its nose up by %.5f\n", faces_north,
		left_west, up_out, faces_east, left_north, nose_up);
	check("fleet: a vehicle's heading is clockwise from north, its left is to its left and its pitch lifts its nose",
		fabs(faces_north - 1.0) < 1e-5 && fabs(left_west - 1.0) < 1e-5 && fabs(up_out - 1.0) < 1e-5 &&
			fabs(faces_east - cos(0.1)) < 1e-5 && fabs(left_north - 1.0) < 1e-5 && fabs(nose_up - sin(0.1)) < 1e-5);

	// A model with wheels of its own.
	const FleetModel *wheeled = NULL;
	for (uint32_t m = 0; m < fleet.model_count && !wheeled; m++)
		if (fleet.models[m].parts[FLEET_WHEEL_FRONT_LEFT].index_count > 0)
			wheeled = &fleet.models[m];
	if (!wheeled) {
		check("fleet: a model has wheels of its own", false);
		free(file);
		return;
	}
	const FleetStand stand = { .east = 37.0f, .north = -12.0f, .height = 41.5f, .heading = 0.7f, .pitch = 0.05f,
		.steer = 0.3f, .rolled = (float)(0.25 * 2.0 * 3.14159265358979 * (double)wheeled->wheel_radius) };
	fleet_axes(&ground, &stand, towards, left, up, ahead);
	const double eye[3] = { towards[0] * 1.00001, towards[1] * 1.00001 + 2e-6, towards[2] * 1.00001 };
	float constants[FLEET_VERTEX_CONSTANTS];
	fleet_part_constants(&ground, wheeled, FLEET_BODY, &stand, true, eye, constants);
	// A place of the body, in metres of the vehicle's axes, where the shader puts it and where it is.
	const float body_place[3] = { 0.6f, 1.1f, -1.4f };
	double worst = 0.0;
	for (int axis = 0; axis < 3; axis++) {
		const double drawn = (double)constants[axis] + ((double)constants[4 + axis] * body_place[0] +
			(double)constants[8 + axis] * body_place[1] + (double)constants[12 + axis] * body_place[2]) / wheeled->reach_m;
		const double is = towards[axis] * (1.0 + (double)stand.height / radius_m) - eye[axis] +
			((double)left[axis] * body_place[0] + (double)up[axis] * body_place[1] + (double)ahead[axis] * body_place[2]) /
				radius_m;
		worst = fmax(worst, fabs(drawn - is) * radius_m);
	}
	const double axis_length = sqrt((double)constants[4] * constants[4] + (double)constants[5] * constants[5] +
		(double)constants[6] * constants[6]) * (double)constants[3];
	printf("fleet: a place of a vehicle's body is drawn %.4f m from where it is, and an axis by 1 over the reach is "
		"%.6f long\n", worst, axis_length);
	check("fleet: a body's constants put a place of it where the vehicle stands, at its height, by its axes, to "
		"a few millimetres, from a camera some tens of metres off", worst < 0.01 && fabs(axis_length - 1.0) < 1e-4);

	// A front wheel, rolled a quarter turn and steered to the right: its middle stays, its top has gone ahead
	// and, being steered right, to the right; a far vehicle's wheel is as the model has it.
	const FleetPart *const wheel = &wheeled->parts[FLEET_WHEEL_FRONT_LEFT];
	fleet_part_constants(&ground, wheeled, FLEET_WHEEL_FRONT_LEFT, &stand, true, eye, constants);
	const float radius = wheeled->wheel_radius;
	const float top[3] = { wheel->middle[0], wheel->middle[1] + radius, wheel->middle[2] };
	double middle_moved = 0.0;
	double top_ahead = 0.0;
	double top_left = 0.0;
	double top_up = 0.0;
	for (int axis = 0; axis < 3; axis++) {
		const double middle_drawn = (double)constants[axis] + ((double)constants[4 + axis] * wheel->middle[0] +
			(double)constants[8 + axis] * wheel->middle[1] + (double)constants[12 + axis] * wheel->middle[2]) /
				wheeled->reach_m;
		const double middle_is = towards[axis] * (1.0 + (double)stand.height / radius_m) - eye[axis] +
			((double)left[axis] * wheel->middle[0] + (double)up[axis] * wheel->middle[1] +
				(double)ahead[axis] * wheel->middle[2]) / radius_m;
		const double top_drawn = (double)constants[axis] + ((double)constants[4 + axis] * top[0] +
			(double)constants[8 + axis] * top[1] + (double)constants[12 + axis] * top[2]) / wheeled->reach_m;
		middle_moved = fmax(middle_moved, fabs(middle_drawn - middle_is) * radius_m);
		const double from_middle = (top_drawn - middle_drawn) * radius_m;
		top_ahead += from_middle * (double)ahead[axis];
		top_left += from_middle * (double)left[axis];
		top_up += from_middle * (double)up[axis];
	}
	printf("fleet: a front wheel rolled a quarter turn and steered 0.3 to the right keeps its middle to %.4f m; its "
		"top is %.3f m ahead of that, %.3f to the left and %.3f up, of a radius of %.3f\n", middle_moved, top_ahead,
		top_left, top_up, (double)radius);
	check("fleet: a wheel turns about its own middle: rolled a quarter turn forward its top is ahead, and steered "
		"to the right, to the right",
		middle_moved < 0.01 && fabs(top_ahead - (double)radius * cos(0.3)) < 0.01 &&
			fabs(top_left + (double)radius * sin(0.3)) < 0.01 && fabs(top_up) < 0.01);
	fleet_part_constants(&ground, wheeled, FLEET_WHEEL_FRONT_LEFT, &stand, false, eye, constants);
	float body_constants[FLEET_VERTEX_CONSTANTS];
	fleet_part_constants(&ground, wheeled, FLEET_BODY, &stand, false, eye, body_constants);
	check("fleet: a wheel that isn't turned is drawn with the body's constants, so all the wheels go in one draw",
		memcmp(constants, body_constants, sizeof constants) == 0);

	// What a vehicle is lit with: the car's light, and its own paint, how much of it shows, and its brake.
	const float sun[3] = { (float)ground.middle[0], (float)ground.middle[1], (float)ground.middle[2] };
	const float paint[3] = { 0.21f, 0.43f, 0.65f };
	float lit[FLEET_PIXEL_CONSTANTS];
	float braking[FLEET_PIXEL_CONSTANTS];
	float shadow[FLEET_PIXEL_CONSTANTS];
	fleet_pixel_constants(ground.middle, sun, paint, 0.75f, false, false, lit);
	fleet_pixel_constants(ground.middle, sun, paint, 0.75f, true, false, braking);
	fleet_pixel_constants(ground.middle, sun, paint, 0.75f, false, true, shadow);
	check("fleet: a vehicle's light has its paint and how much of it shows, and its brake and its shadow each "
		"change it", lit[24] == paint[0] && lit[25] == paint[1] && lit[26] == paint[2] && lit[27] == 0.75f &&
			memcmp(lit, braking, sizeof lit) != 0 && memcmp(lit, shadow, sizeof lit) != 0);

	// Somebody on foot: the poses of a stride, each the same mesh as it stands at a moment of it.
	const FleetWalker *const walker = &fleet.walker;
	check("fleet: the file has somebody on foot, in the poses of a stride",
		walker->pose_count >= 8 && walker->vertex_count > 500 && walker->index_count >= 3000);
	if (walker->pose_count < 8) {
		free(file);
		return;
	}
	enum { WALKER_VERTICES_MAX = 65536 };
	static float first_place[WALKER_VERTICES_MAX][3];
	static float last_place[WALKER_VERTICES_MAX][3];
	static float least_ahead[WALKER_VERTICES_MAX];
	static float most_ahead[WALKER_VERTICES_MAX];
	uint32_t walker_outside = 0;
	uint32_t walker_normals = 0;
	uint32_t walker_coords = 0;
	float off_ground = 0.0f;
	float step_most = 0.0f;
	// What the marks say each vertex of the first pose is of, and how many of each are as high up a person as a
	// shirt, hair and shorts are.
	const FleetPicture *const worn = &fleet.pictures[walker->marks];
	uint32_t of_kind[3] = { 0, 0, 0 };
	uint32_t in_place[3] = { 0, 0, 0 };
	// The model's shorts reach under the knee: standing, their hem is at a fifth of its height.
	static const float FROM[3] = { 0.45f, 0.84f, 0.15f };
	static const float UP_TO[3] = { 0.93f, 1.01f, 0.62f };
	float kind_lowest[3] = { 1e9f, 1e9f, 1e9f };
	float kind_highest[3] = { 0.0f, 0.0f, 0.0f };
	for (uint32_t pose = 0; pose < walker->pose_count; pose++) {
		float lowest = 1e9f;
		for (uint32_t v = 0; v < walker->vertex_count; v++) {
			uint32_t words[FLEET_VERTEX_WORDS];
			for (uint32_t word = 0; word < FLEET_VERTEX_WORDS; word++)
				words[word] = fleet_word(&fleet, walker->first_vertex[pose] + v, word);
			float place[3];
			float normal[3];
			float coords[2];
			fleet_walker_place(walker, words, place, normal, coords);
			walker_outside += fabsf(place[0]) > walker->width_m * 0.5f + 0.01f || place[1] < -0.01f ||
				place[1] > walker->height_m + 0.01f || fabsf(place[2]) > walker->reach_m;
			const float length = sqrtf(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
			walker_normals += !near(length, 1.0f, 0.06f);
			walker_coords += coords[0] < 0.0f || coords[0] > 1.0f || coords[1] < 0.0f || coords[1] > 1.0f;
			lowest = fminf(lowest, place[1]);
			if (pose == 0) {
				memcpy(first_place[v], place, sizeof place);
				least_ahead[v] = most_ahead[v] = place[2];
				const uint32_t x = (uint32_t)fminf(coords[0] * (float)worn->width, (float)(worn->width - 1));
				const uint32_t y = (uint32_t)fminf(coords[1] * (float)worn->height, (float)(worn->height - 1));
				uint16_t block[4];
				for (uint32_t k = 0; k < 4; k++)
					block[k] = fleet_picture_word(&fleet, worn->first_word + ((y / 4) * (worn->width / 4) + x / 4) * 4 + k);
				const uint32_t mark = image_dxt1_pixel(block, x % 4, y % 4);
				for (uint32_t kind = 0; kind < 3; kind++) {
					if (((mark >> (16 - kind * 8)) & 0xFFu) < 160)
						continue;
					of_kind[kind]++;
					kind_lowest[kind] = fminf(kind_lowest[kind], place[1] / walker->height_m);
					kind_highest[kind] = fmaxf(kind_highest[kind], place[1] / walker->height_m);
					in_place[kind] += place[1] >= FROM[kind] * walker->height_m && place[1] <= UP_TO[kind] * walker->height_m;
				}
			} else {
				step_most = fmaxf(step_most, hypotf(hypotf(place[0] - last_place[v][0], place[1] - last_place[v][1]),
					place[2] - last_place[v][2]));
				least_ahead[v] = fminf(least_ahead[v], place[2]);
				most_ahead[v] = fmaxf(most_ahead[v], place[2]);
			}
			memcpy(last_place[v], place, sizeof place);
		}
		off_ground = fmaxf(off_ground, fabsf(lowest));
	}
	float wrap_most = 0.0f;
	float swing_most = 0.0f;
	for (uint32_t v = 0; v < walker->vertex_count; v++) {
		wrap_most = fmaxf(wrap_most, hypotf(hypotf(first_place[v][0] - last_place[v][0],
			first_place[v][1] - last_place[v][1]), first_place[v][2] - last_place[v][2]));
		swing_most = fmaxf(swing_most, most_ahead[v] - least_ahead[v]);
	}
	printf("fleet: somebody on foot is %.2f m tall and %.2f wide, a stride takes them %.2f m, in %u poses of %u "
		"vertices and %u triangles; the lowest of a pose is %.4f m off the ground at the most; %u vertices outside "
		"their box, %u normals not a unit long, %u picture coordinates off the picture\n", (double)walker->height_m,
		(double)walker->width_m, (double)walker->stride_m, (unsigned)walker->pose_count, (unsigned)walker->vertex_count,
		(unsigned)(walker->index_count / 3), (double)off_ground, (unsigned)walker_outside, (unsigned)walker_normals,
		(unsigned)walker_coords);
	printf("fleet: from a pose to the next a vertex of theirs goes %.3f m at the most, from the last to the first "
		"%.3f, and through the stride one goes %.2f m ahead and back; %u vertices are of a shirt, %u of them as high "
		"as one is, %u of hair, %u as high, and %u of shorts, %u as high\n", (double)step_most, (double)wrap_most,
		(double)swing_most, (unsigned)of_kind[0], (unsigned)in_place[0], (unsigned)of_kind[1], (unsigned)in_place[1],
		(unsigned)of_kind[2], (unsigned)in_place[2]);
	check("fleet: somebody on foot is as tall as a person, narrower than that, with a stride of a person's length",
		walker->height_m > 1.5f && walker->height_m < 2.05f && walker->width_m > 0.3f && walker->width_m < 1.1f &&
			walker->reach_m >= walker->height_m && walker->stride_m > 0.9f && walker->stride_m < 2.2f);
	check("fleet: every pose stands on the ground, within the walker's box, its normals a unit long and its "
		"picture's places on the picture",
		off_ground < 0.005f && walker_outside == 0 && walker_normals == 0 && walker_coords == 0);
	check("fleet: from a pose to the next nothing of the walker jumps, nor from the last to the first, and through "
		"the stride their feet go half a metre and more", step_most < 0.30f && wrap_most < 0.30f && swing_most > 0.5f);
	check("fleet: the marks say what is a shirt, what hair and what shorts, each where on a person it is",
		of_kind[0] > 40 && of_kind[1] > 20 && of_kind[2] > 20 && in_place[0] * 100 >= of_kind[0] * 85 &&
			in_place[1] * 100 >= of_kind[1] * 85 && in_place[2] * 100 >= of_kind[2] * 85);
	bool in_turn = fleet_walker_pose(walker, 0.0f) == 0 && fleet_walker_pose(walker, 1.0f) == 0 &&
		fleet_walker_pose(walker, 0.9999f) == walker->pose_count - 1 &&
		fleet_walker_pose(walker, 2.5f) == walker->pose_count / 2;
	for (uint32_t i = 1; i < 400; i++) {
		const uint32_t before = fleet_walker_pose(walker, (float)(i - 1) / 400.0f);
		const uint32_t now = fleet_walker_pose(walker, (float)i / 400.0f);
		in_turn = in_turn && now >= before && now <= before + 1;
	}
	check("fleet: a stride goes through the poses in turn, each of them, and round again", in_turn);
	printf("fleet: of the walker's height, its shirt is from %.2f to %.2f, its hair from %.2f to %.2f and its shorts "
		"from %.2f to %.2f; the traffic takes a stride for %.2f m\n", (double)kind_lowest[0], (double)kind_highest[0],
		(double)kind_lowest[1], (double)kind_highest[1], (double)kind_lowest[2], (double)kind_highest[2],
		(double)TRAFFIC_STRIDE_M);
	check("fleet: the traffic takes a stride to be as long as the walker's is, or their feet would slide",
		fabsf(walker->stride_m - TRAFFIC_STRIDE_M) < 0.08f);

	// Their looks: many, each the same every time it is asked for, and none taller or shorter than people are.
	uint32_t shirts = 0;
	uint32_t heads = 0;
	uint32_t skins = 0;
	bool looks_right = true;
	static FleetLook looks[FLEET_WALKER_LOOKS];
	for (uint32_t i = 0; i < FLEET_WALKER_LOOKS; i++) {
		FleetLook again;
		fleet_walker_look(i, &looks[i]);
		fleet_walker_look(i, &again);
		looks_right = looks_right && memcmp(&again, &looks[i], sizeof again) == 0 && looks[i].scale >= 0.88f &&
			looks[i].scale <= 1.08f;
		bool new_shirt = true;
		bool new_head = true;
		bool new_skin = true;
		for (uint32_t k = 0; k < i; k++) {
			new_shirt = new_shirt && memcmp(looks[k].shirt, looks[i].shirt, sizeof looks[i].shirt) != 0;
			new_head = new_head && memcmp(looks[k].hair, looks[i].hair, sizeof looks[i].hair) != 0;
			new_skin = new_skin && memcmp(looks[k].skin, looks[i].skin, sizeof looks[i].skin) != 0;
		}
		shirts += new_shirt;
		heads += new_head;
		skins += new_skin;
	}
	printf("fleet: %u looks have %u shirts, %u heads of hair and %u skins among them\n", (unsigned)FLEET_WALKER_LOOKS,
		(unsigned)shirts, (unsigned)heads, (unsigned)skins);
	check("fleet: people on foot have many looks, each the same whenever it is asked for",
		looks_right && shirts >= 10 && heads >= 5 && skins >= 4);

	// A walker a little taller than the model: the top of their head is drawn that much higher, over where they
	// stand; and they are lit in their own colours, as somebody and not as a vehicle.
	const FleetStand walking = { .east = -20.0f, .north = 15.0f, .height = 12.0f, .heading = 2.1f };
	fleet_axes(&ground, &walking, towards, left, up, ahead);
	const double walker_eye[3] = { towards[0] * 1.000004, towards[1] * 1.000004 + 1e-6, towards[2] * 1.000004 };
	fleet_walker_constants(&ground, walker, &walking, 1.05f, walker_eye, constants);
	double head_off = 0.0;
	for (int axis = 0; axis < 3; axis++) {
		const double drawn = (double)constants[axis] + (double)constants[8 + axis] * (double)walker->height_m /
			(double)walker->reach_m;
		const double is = towards[axis] * (1.0 + (double)walking.height / radius_m) - walker_eye[axis] +
			(double)up[axis] * (double)walker->height_m * 1.05 / radius_m;
		head_off = fmax(head_off, fabs(drawn - is) * radius_m);
	}
	float person_lit[FLEET_PIXEL_CONSTANTS];
	fleet_walker_pixel_constants(ground.middle, sun, &looks[7], 0.5f, false, person_lit);
	printf("fleet: the top of a walker's head is drawn %.4f m from where it is\n", head_off);
	check("fleet: a walker's constants put the top of their head as high as they are tall, over where they stand",
		head_off < 0.01);
	check("fleet: a walker's light has their shirt, their shorts, their hair and their skin, and says they are "
		"somebody; a vehicle's says it is none, with its picture as it is",
		memcmp(person_lit + 24, looks[7].shirt, sizeof looks[7].shirt) == 0 && person_lit[27] == 0.5f &&
			memcmp(person_lit + 28, looks[7].shorts, sizeof looks[7].shorts) == 0 && person_lit[31] == 1.0f &&
			memcmp(person_lit + 32, looks[7].hair, sizeof looks[7].hair) == 0 &&
			memcmp(person_lit + 36, looks[7].skin, sizeof looks[7].skin) == 0 && lit[31] == 0.0f && lit[36] == 1.0f &&
			lit[37] == 1.0f && lit[38] == 1.0f);
	free(file);
}

// The car (src/car.h): the model the build made of Khronos's (tools/car.c), and its driving. The build says
// where the file is; without that there is nothing to check and the check fails saying so.
static void check_car(void)
{
	const char *const folder = getenv("APP_ATLAS");
	char path[512];
	(void)snprintf(path, sizeof path, "%s/car.bin", folder ? folder : ".");
	size_t size_bytes = 0;
	uint8_t *const file = read_file(path, &size_bytes);
	static CarModel model;
	const bool opened = file && car_model_open(&model, file, size_bytes);
	check("car: the file the build made of the car's model is read", opened);
	if (!opened) {
		free(file);
		return;
	}
	uint32_t triangles = 0;
	uint32_t group_parts[CAR_GROUPS] = { 0 };
	uint32_t outside = 0;
	uint32_t odd_normals = 0;
	for (uint32_t p = 0; p < model.part_count; p++) {
		const CarPart *const part = &model.parts[p];
		triangles += part->index_count / 3;
		group_parts[part->group]++;
		for (uint32_t i = 0; i < part->vertex_count; i++) {
			uint32_t words[CAR_VERTEX_WORDS];
			for (uint32_t word = 0; word < CAR_VERTEX_WORDS; word++)
				words[word] = car_model_word(&model, part->first_vertex + i, word);
			float place[3];
			float normal[3];
			car_vertex_place(words, place, normal);
			// A wheel's vertices are from its middle, and no further from its axle than a wheel reaches.
			if (part->group == CAR_GROUP_BODY)
				outside += place[0] < model.low[0] - 0.01f || place[0] > model.high[0] + 0.01f ||
					place[1] < model.low[1] - 0.01f || place[1] > model.high[1] + 0.01f ||
					place[2] < model.low[2] - 0.01f || place[2] > model.high[2] + 0.01f;
			else
				outside += hypotf(place[1], place[2]) > model.wheel_radius + 0.01f;
			const float length = sqrtf(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
			odd_normals += !near(length, 1.0f, 0.05f);
		}
	}
	float (*const wheels)[3] = model.wheels;
	bool stands = true;
	for (uint32_t wheel = 0; wheel < CAR_WHEELS; wheel++)
		stands = stands && near(wheels[wheel][1], model.wheel_radius, 0.05f) && group_parts[CAR_GROUP_WHEEL + wheel] > 0;
	printf("car: %u triangles and %u vertices in %u parts, %.2f m long and %.2f wide, on wheels of %.3f m; %u "
		"vertices outside its box and %u normals not a unit long\n", (unsigned)triangles, (unsigned)model.vertex_count,
		(unsigned)model.part_count, (double)(model.high[2] - model.low[2]), (double)(model.high[0] - model.low[0]),
		(double)model.wheel_radius, (unsigned)outside, (unsigned)odd_normals);
	check("car: the model is a car: a body on four wheels that touch the ground, the front left to the left and ahead",
		triangles > 50000 && group_parts[CAR_GROUP_BODY] > 0 && stands && wheels[0][0] > 0.5f && wheels[1][0] < -0.5f &&
			wheels[0][2] > wheels[2][2] + 2.0f && near(model.low[1], 0.1f, 0.2f));
	check("car: every vertex is inside what the file says the car and its wheels fill, its normal a unit long",
		outside == 0 && odd_normals * 100 < model.vertex_count);
	{
		CarModel other;
		uint8_t *const copy = malloc(size_bytes);
		bool refused = copy && !car_model_open(&other, file, size_bytes - 1000) && !car_model_open(&other, file, 16);
		if (copy) {
			memcpy(copy, file, size_bytes);
			copy[0] = 'X';
			refused = refused && !car_model_open(&other, copy, size_bytes);
			// An index past its part's vertices would have the GPU read what isn't the car's.
			memcpy(copy, file, size_bytes);
			const size_t first_index = (size_t)(model.indices - file);
			copy[first_index] = 0xFF;
			copy[first_index + 1] = 0xFF;
			refused = refused && !car_model_open(&other, copy, size_bytes);
		}
		check("car: a file cut short, one that isn't the car's and one with an index past its vertices are refused",
			refused);
		free(copy);
	}

	// The shadow's sheet: dark under the car, gone at its edge.
	{
		static uint32_t words[CAR_SHADOW_VERTICES][CAR_VERTEX_WORDS];
		static uint16_t indices[CAR_SHADOW_INDICES];
		car_shadow(&model, words, indices);
		bool whole = true;
		for (uint32_t i = 0; i < CAR_SHADOW_INDICES; i++)
			whole = whole && indices[i] < CAR_SHADOW_VERTICES;
		const uint32_t middle = (CAR_SHADOW_ALONG / 2) * CAR_SHADOW_ACROSS + CAR_SHADOW_ACROSS / 2;
		float place[3];
		float normal[3];
		car_vertex_place(words[middle], place, normal);
		check("car: the shadow is a sheet just over the ground, dark under the car's middle and gone at its edge",
			whole && words[middle][4] >> 24 > 100 && words[0][4] >> 24 == 0 &&
				words[CAR_SHADOW_VERTICES - 1][4] >> 24 == 0 && place[1] > 0.0f && place[1] < 0.1f && normal[1] > 0.9f);
	}

	const double lat = 0.6;
	const double lon = 0.3;
	CarTestGround ground = { .radius_m = EARTH_RADIUS_M, .kind = GROUND_LEVEL };
	const double up[3] = { cos(lat) * sin(lon), sin(lat), cos(lat) * cos(lon) };
	const double level = sqrt(up[0] * up[0] + up[2] * up[2]);
	const double east[3] = { up[2] / level, 0.0, -up[0] / level };
	const double north[3] = { up[1] * east[2] - up[2] * east[1], up[2] * east[0] - up[0] * east[2],
		up[0] * east[1] - up[1] * east[0] };
	memcpy(ground.start, up, sizeof up);
	memcpy(ground.north, north, sizeof north);
	const float frame = 1.0f / 60.0f;
	Car car;

	// Where the app's axes have ahead and left of a car that faces north.
	{
		car_place(&car, &model, up, 0.0f, ground.radius_m, car_test_ground, &ground);
		double ahead[3];
		double left[3];
		car_towards(&car, 0.0f, 10.0f, ahead);
		car_towards(&car, 5.0f, 0.0f, left);
		double east_m = 0.0;
		for (int axis = 0; axis < 3; axis++)
			east_m += (left[axis] - up[axis]) * east[axis] * ground.radius_m;
		check("car: ahead of a car that faces north is north, and its left is west",
			fabs(car_test_north(&ground, ahead) - 10.0) < 0.01 && fabs(east_m + 5.0) < 0.01 &&
				fabs(car_test_north(&ground, left)) < 0.01 && car.placed && near(car.height, 100.0f, 0.001f));
	}

	// On level ground: the pedal, the wheel and the brake.
	{
		car_place(&car, &model, up, 0.0f, ground.radius_m, car_test_ground, &ground);
		const CarControls go = { 1.0f, 0.0f };
		for (uint32_t i = 0; i < 20 * 60; i++)
			car_drive(&car, &model, frame, &go, car_test_ground, &ground);
		const double gone = car_test_north(&ground, car.towards);
		printf("car: 20 s of the pedal took it %.0f m, to %.0f km/h\n", car.driven, (double)car.speed * 3.6);
		check("car: with the pedal down it gathers speed, no more than its most, and goes straight on as far as it rolls",
			car.speed > 25.0f && car.speed <= CAR_SPEED_MOST && car.driven > 300.0 && fabs(gone - car.driven) < 1.0 &&
				near(car.heading, 0.0f, 1e-4f) && near(car.height, 100.0f, 0.01f) && near(car.pitch, 0.0f, 1e-3f) &&
				fabs(car.rolled - car.driven) < 1e-6);
		const CarControls brake = { -1.0f, 0.0f };
		car_drive(&car, &model, frame, &brake, car_test_ground, &ground);
		const bool lights = car.braking;
		uint32_t frames = 1;
		while (car.speed > 0.0f && frames < 20 * 60) {
			car_drive(&car, &model, frame, &brake, car_test_ground, &ground);
			frames++;
		}
		const float stopped_after = (float)frames * frame;
		for (uint32_t i = 0; i < 6 * 60; i++)
			car_drive(&car, &model, frame, &brake, car_test_ground, &ground);
		check("car: the brake stops it in a few seconds, its lights on, and held on it goes backwards, slowly",
			lights && stopped_after < 4.0f && car.speed < -3.0f && car.speed >= -CAR_SPEED_BACK_MOST && !car.braking);

		car_place(&car, &model, up, 0.0f, ground.radius_m, car_test_ground, &ground);
		const CarControls left = { 0.5f, -1.0f };
		for (uint32_t i = 0; i < 2 * 60; i++)
			car_drive(&car, &model, frame, &left, car_test_ground, &ground);
		const float turned_left = car.heading;
		const float steered_left = car.steer;
		car_place(&car, &model, up, 0.0f, ground.radius_m, car_test_ground, &ground);
		const CarControls right = { 0.5f, 1.0f };
		for (uint32_t i = 0; i < 2 * 60; i++)
			car_drive(&car, &model, frame, &right, car_test_ground, &ground);
		check("car: the wheel to the left turns it against the clock, and to the right with it, as much",
			turned_left < -0.3f && steered_left > 0.05f && near(car.heading, -turned_left, 1e-3f) && car.steer < -0.05f);
	}

	// A wall three metres high, 30 m on: the car stops at it.
	{
		ground.kind = GROUND_WALL;
		ground.line_m = 30.0;
		car_place(&car, &model, up, 0.0f, ground.radius_m, car_test_ground, &ground);
		const CarControls go = { 1.0f, 0.0f };
		double furthest = 0.0;
		uint32_t stops = 0;
		for (uint32_t i = 0; i < 15 * 60; i++) {
			const bool was = car.blocked;
			car_drive(&car, &model, frame, &go, car_test_ground, &ground);
			stops += car.blocked && !was;
			const double nose = car_test_north(&ground, car.towards) + (double)model.high[2];
			furthest = nose > furthest ? nose : furthest;
		}
		printf("car: a wall 30 m on stopped it %u times, its nose %.2f m on at the furthest\n", (unsigned)stops, furthest);
		check("car: a wall stops it, its nose at the wall and no further, and it stays on its own ground",
			stops > 0 && furthest > 29.0 && furthest < 30.3 && near(car.height, 100.0f, 0.05f));
	}

	// The same wall met at a slant: the car turns along it and goes on.
	{
		ground.kind = GROUND_WALL;
		ground.line_m = 30.0;
		car_place(&car, &model, up, 0.9f, ground.radius_m, car_test_ground, &ground);
		const CarControls go = { 0.5f, 0.0f };
		double furthest = 0.0;
		for (uint32_t i = 0; i < 20 * 60; i++) {
			car_drive(&car, &model, frame, &go, car_test_ground, &ground);
			const double north = car_test_north(&ground, car.towards);
			furthest = north > furthest ? north : furthest;
		}
		printf("car: met at a slant the wall turned it to %.2f rad, %.0f m on, %.1f m of them sliding, its middle "
			"%.2f m north at the furthest\n", (double)car.heading, car.driven, car.slid, furthest);
		check("car: a wall met at a slant doesn't stop it: it slides along, turns to go beside the wall and stays "
			"this side of it", car.driven > 150.0 && car.slid > 1.0 && car.slid < car.driven &&
			fabsf(car.heading - APP_PI / 2.0f) < 0.3f && furthest < 30.0 && furthest > 26.0);
	}

	// A slope of one in ten from 20 m on: the car climbs it, nose up.
	{
		ground.kind = GROUND_SLOPE;
		ground.line_m = 20.0;
		car_place(&car, &model, up, 0.0f, ground.radius_m, car_test_ground, &ground);
		const CarControls go = { 0.6f, 0.0f };
		for (uint32_t i = 0; i < 8 * 60; i++)
			car_drive(&car, &model, frame, &go, car_test_ground, &ground);
		float under = 0.0f;
		car_test_ground(&ground, car.towards, &under);
		printf("car: 8 s up a slope of one in ten it is %.1f m up it, %.2f m over its ground, its nose up %.3f\n",
			(double)under - 100.0, (double)(car.height - under), (double)car.pitch);
		check("car: it climbs a slope, on the ground all the way and its nose up as the slope is",
			under > 103.0f && near(car.height, under, 0.15f) && near(car.pitch, atanf(0.1f), 0.02f) && !car.blocked);
	}

	// A drop of five metres from 20 m on: the car falls to the ground below.
	{
		ground.kind = GROUND_DROP;
		ground.line_m = 20.0;
		car_place(&car, &model, up, 0.0f, ground.radius_m, car_test_ground, &ground);
		const CarControls go = { 0.6f, 0.0f };
		uint32_t in_the_air = 0;
		for (uint32_t i = 0; i < 8 * 60; i++) {
			car_drive(&car, &model, frame, &go, car_test_ground, &ground);
			in_the_air += car.falling > 0.0f && car.height > 95.2f && car.height < 99.8f;
		}
		printf("car: over a drop of 5 m it was %u frames in the air\n", (unsigned)in_the_air);
		check("car: over a drop it falls, for some frames and not at once, to the ground below",
			in_the_air > 10 && in_the_air < 120 && near(car.height, 95.0f, 0.05f) && car.falling == 0.0f &&
				car_test_north(&ground, car.towards) > 30.0);
	}

	// What the GPU is given: the axes of the body and of a wheel, and the light.
	{
		ground.kind = GROUND_LEVEL;
		car_place(&car, &model, up, 0.7f, ground.radius_m, car_test_ground, &ground);
		const double eye[3] = { up[0] * 1.00002, up[1] * 1.00002, up[2] * 1.00002 };
		float body[CAR_VERTEX_CONSTANTS];
		car_group_constants(&car, &model, CAR_GROUP_BODY, eye, body);
		const float reach = (float)(CAR_REACH_M / ground.radius_m);
		bool square = true;
		for (int a = 0; a < 3; a++) {
			for (int b = 0; b < 3; b++) {
				const float *const one = body + 4 + a * 4;
				const float *const other = body + 4 + b * 4;
				const float dot = (one[0] * other[0] + one[1] * other[1] + one[2] * other[2]) / (reach * reach);
				square = square && near(dot, a == b ? 1.0f : 0.0f, 1e-4f);
			}
		}
		// The body's middle is on the car's ground, which is 100 m up, and the eye 127.6 m up.
		const double below = (body[0] * up[0] + body[1] * up[1] + body[2] * up[2]) * ground.radius_m;
		check("car: the body's axes for the GPU are square, each as long as the car's reach, from its middle on its ground",
			square && near(body[3] * reach, 1.0f, 1e-4f) && fabs(below - (100.0 - 0.00002 * ground.radius_m)) < 0.01);

		float left[3];
		float over[3];
		float ahead[3];
		car_axes(&car, left, over, ahead);
		// A quarter turn of the wheels forwards, and the front ones steered to the left.
		car.rolled = (double)model.wheel_radius * 3.14159265358979 / 2.0;
		car.steer = 0.3f;
		float front[CAR_VERTEX_CONSTANTS];
		float rear[CAR_VERTEX_CONSTANTS];
		car_group_constants(&car, &model, CAR_GROUP_WHEEL, eye, front);
		car_group_constants(&car, &model, CAR_GROUP_WHEEL + 2, eye, rear);
		// The rear wheel's own up now points ahead; the front wheel's axle is turned back on the left.
		const float rear_up_ahead = (rear[8] * ahead[0] + rear[9] * ahead[1] + rear[10] * ahead[2]) / reach;
		const float rear_ahead_up = (rear[12] * over[0] + rear[13] * over[1] + rear[14] * over[2]) / reach;
		const float front_axle_ahead = (front[4] * ahead[0] + front[5] * ahead[1] + front[6] * ahead[2]) / reach;
		const float front_axle_left = (front[4] * left[0] + front[5] * left[1] + front[6] * left[2]) / reach;
		// And the wheel's middle is where the model has it: so far to the left of the body's and ahead of it.
		float apart[3];
		for (int axis = 0; axis < 3; axis++)
			apart[axis] = (front[axis] - body[axis]) * (float)ground.radius_m;
		const float apart_left = apart[0] * left[0] + apart[1] * left[1] + apart[2] * left[2];
		const float apart_ahead = apart[0] * ahead[0] + apart[1] * ahead[1] + apart[2] * ahead[2];
		check("car: a wheel's axes turn as it rolls, a front wheel's as it is steered too, about its own middle",
			near(rear_up_ahead, 1.0f, 1e-3f) && near(rear_ahead_up, -1.0f, 1e-3f) &&
				near(front_axle_ahead, -sinf(0.3f), 1e-3f) && near(front_axle_left, cosf(0.3f), 1e-3f) &&
				near(apart_left, model.wheels[0][0], 0.01f) && near(apart_ahead, model.wheels[0][2], 0.01f));

		const float noon[3] = { (float)up[0], (float)up[1], (float)up[2] };
		const float midnight[3] = { -(float)up[0], -(float)up[1], -(float)up[2] };
		float day[CAR_PIXEL_CONSTANTS];
		float night[CAR_PIXEL_CONSTANTS];
		float shadow[CAR_PIXEL_CONSTANTS];
		car_pixel_constants(&car, noon, false, day);
		car_pixel_constants(&car, noon, true, shadow);
		car.braking = true;
		car_pixel_constants(&car, midnight, false, night);
		check("car: by day the sun lights it, by night the moon and its lamps do, the rear ones bright under the brake",
			day[20] > 0.9f && night[20] < 0.1f && night[22] > night[20] && night[11] > day[11] + 0.5f &&
				night[15] == 1.0f && day[15] == 0.0f &&
				day[19] == 0.0f && shadow[19] == 1.0f && day[8] > night[8] * 5.0f);
	}
	free(file);
}

// A protocol buffer's number as it is written, for the meshes the checks make themselves.
static size_t street_test_varint(uint8_t *out, uint64_t value)
{
	size_t count = 0;
	do {
		out[count] = (uint8_t)((value & 0x7Fu) | (value > 0x7Fu ? 0x80u : 0u));
		count++;
		value >>= 7;
	} while (value);
	return count;
}

// A mesh's file of these places and corners, its numbers each by itself or packed together.
static size_t street_test_file(uint8_t *out, const float *places, uint32_t floats, const uint32_t *corners,
	uint32_t corner_count, bool packed)
{
	size_t at = 0;
	if (packed) {
		out[at++] = 0x0A;
		at += street_test_varint(out + at, (uint64_t)floats * 4);
	}
	for (uint32_t i = 0; i < floats; i++) {
		uint32_t bits;
		memcpy(&bits, &places[i], sizeof bits);
		if (!packed)
			out[at++] = 0x0D;
		for (int byte = 0; byte < 4; byte++)
			out[at++] = (uint8_t)(bits >> (8 * byte));
	}
	if (packed) {
		uint8_t body[256];
		size_t size = 0;
		for (uint32_t i = 0; i < corner_count; i++)
			size += street_test_varint(body + size, corners[i]);
		out[at++] = 0x12;
		at += street_test_varint(out + at, size);
		memcpy(out + at, body, size);
		at += size;
	} else {
		for (uint32_t i = 0; i < corner_count; i++) {
			out[at++] = 0x10;
			at += street_test_varint(out + at, corners[i]);
		}
	}
	return at;
}

// Has a photograph's camera look a way along the ground, degrees clockwise from north, level: the rows of
// its turn are its right, its down and its ahead, each as east, north and up, and the photograph has that
// turn as an angle about an axis.
static void street_test_looks(StreetPhoto *photo, double looks)
{
	const double c = cos(looks * 3.14159265358979323846 / 180.0);
	const double s = sin(looks * 3.14159265358979323846 / 180.0);
	const double angle = acos((c - 1.0) / 2.0);
	const double by = angle / (2.0 * sin(angle));
	photo->rotation[0] = (c + 1.0) * by;
	photo->rotation[1] = -s * by;
	photo->rotation[2] = s * by;
	photo->focal = 0.6f;
	photo->across = 1.0f;
	photo->down = 1.0f;
	photo->scale = 1.0f;
}

static bool sample_sequence(const StreetPhoto *a, const StreetPhoto *b)
{
	return a->sequence[0] && strcmp(a->sequence, b->sequence) == 0;
}

// Mapillary's street-level photographs (src/street.h): the answer of a real request, with its signed addresses
// taken out, and the mesh of one of its photographs, tests/street/.
static void check_street(void)
{
	const double pi = 3.14159265358979323846;
	const double radius_m = 6378137.0;
	char query[STREET_QUERY_MAX];
	street_query(query, 48.2 * pi / 180.0, 16.37 * pi / 180.0, 40.0);
	double box[4] = { 0 };
	const char *const from = strstr(query, "bbox=");
	const bool asked = from && sscanf(from, "bbox=%lf,%lf,%lf,%lf", &box[0], &box[1], &box[2], &box[3]) == 4 &&
		strncmp(query, "https://graph.mapillary.com/images?", 35) == 0 && strstr(query, "mesh") &&
		!strstr(query, "access_token");
	const double high_m = (box[3] - box[1]) * pi / 180.0 * radius_m;
	const double wide_m = (box[2] - box[0]) * pi / 180.0 * radius_m * cos(48.2 * pi / 180.0);
	check("street: a place's photographs are asked for in a box of 80 m about it, with no token in the address",
		asked && fabs(high_m - 80.0) < 0.5 && fabs(wide_m - 80.0) < 0.5 && fabs((box[0] + box[2]) / 2 - 16.37) < 1e-6);

	size_t json_bytes = 0;
	char *const json = (char *)read_file("tests/street_sample.json", &json_bytes);
	static StreetPhoto photos[64];
	const uint32_t count = json ? street_read(json, json_bytes, photos, 64) : 0;
	uint32_t sound = 0;
	uint32_t sample = count;
	for (uint32_t i = 0; i < count; i++) {
		const StreetPhoto *const photo = &photos[i];
		const double angle = sqrt(photo->rotation[0] * photo->rotation[0] + photo->rotation[1] * photo->rotation[1] +
			photo->rotation[2] * photo->rotation[2]);
		if (photo->id[0] && fabs(photo->lat * 180.0 / pi - 48.208) < 0.001 &&
			fabs(photo->lon * 180.0 / pi - 16.374) < 0.001 &&
			angle > 0.0 && photo->focal > 0.2f && photo->focal < 2.0f && photo->scale > 0.5f && photo->scale < 2.0f &&
			photo->taken > 1200000000 && photo->creator[0] && photo->across >= 1.0f && photo->down >= 1.0f)
			sound++;
		if (strcmp(photo->id, "1068009682756880") == 0)
			sample = i;
	}
	printf("street: the sample answer has %u photographs that can be shown, %u of them sound\n", (unsigned)count,
		(unsigned)sound);
	check("street: the sample answer's photographs are read, each with a place, a way it looked and a lens",
		count >= 25 && count <= 59 && sound == count && sample < count);
	check("street: an answer that is cut short or isn't one gives no photographs",
		json && street_read(json, json_bytes / 2, photos + 60, 4) <= 4 &&
		street_read("{\"error\":{}}", 12, photos + 60, 4) == 0 &&
		street_read("", 0, photos + 60, 4) == 0);
	// Where the files are comes in an answer of its own, asked for by the photographs' names.
	{
		static StreetAddresses addresses[64];
		const uint32_t addressed = json ? street_read_addresses(json, json_bytes, addresses, 64) : 0;
		bool sound_addresses = addressed > 0;
		bool has_sample = false;
		for (uint32_t i = 0; i < addressed; i++) {
			sound_addresses = sound_addresses && addresses[i].id[0] &&
				strncmp(addresses[i].picture_url, "https://", 8) == 0 && strncmp(addresses[i].mesh_url, "https://", 8) == 0;
			has_sample = has_sample || strcmp(addresses[i].id, "1068009682756880") == 0;
		}
		printf("street: the sample answer names a picture and a mesh for %u photographs\n", (unsigned)addressed);
		check("street: an answer's addresses are read, a picture's and a mesh's, for the photographs that have both",
			sound_addresses && addressed >= 50 && addressed <= 56 && has_sample);
		const char ids[3][STREET_ID_MAX] = { "1068009682756880", "12ab", "2185371035361404" };
		char asked_for[STREET_QUERY_MAX];
		street_addresses_query(asked_for, ids, 3);
		check("street: files' addresses are asked for by photographs' names, which are digits, with no token",
			strcmp(asked_for, "https://graph.mapillary.com/images?image_ids=1068009682756880,2185371035361404"
				"&fields=id,thumb_1024_url,thumb_2048_url,mesh") == 0);
	}
	// The list's cells.
	{
		const double lat = 48.2081 * pi / 180.0;
		const double lon = 16.3741 * pi / 180.0;
		int32_t row = 0;
		int32_t column = 0;
		street_cell_near(lat, lon, 0, 0, &row, &column);
		double box[4];
		street_cell_box(row, column, box);
		int32_t east_row = 0;
		int32_t east_column = 0;
		street_cell_near(lat, lon, 0, 1, &east_row, &east_column);
		double east_box[4];
		street_cell_box(east_row, east_column, east_box);
		int32_t north_row = 0;
		int32_t north_column = 0;
		street_cell_near(lat, lon, 1, 0, &north_row, &north_column);
		double north_box[4];
		street_cell_box(north_row, north_column, north_box);
		const double high_m = (box[2] - box[0]) * radius_m;
		const double wide_m = (box[3] - box[1]) * radius_m * cos(lat);
		check("street: a place is in its cell of the list, 100 m a side, and the cells beside and over it start where "
			"it ends",
			box[0] <= lat && lat < box[2] && box[1] <= lon && lon < box[3] && fabs(high_m - STREET_CELL_M) < 0.5 &&
			fabs(wide_m - STREET_CELL_M) < 1.0 && east_row == row && fabs(east_box[1] - box[3]) < 1e-12 &&
			north_row == row + 1 && fabs(north_box[0] - box[2]) < 1e-12 && north_box[1] <= lon && lon < north_box[3]);
		check("street: a place is no way from its own cell, and as far from another as that cell's nearest edge",
			street_cell_away(row, column, lat, lon) == 0.0 &&
			fabs(street_cell_away(east_row, east_column, lat, lon) - (box[3] - lon) * cos(lat) * radius_m) < 0.01 &&
			street_cell_away(row + 3, column, lat, lon) > 1.99 * STREET_CELL_M);
		char cell_query[STREET_QUERY_MAX];
		street_cell_query(cell_query, row, column);
		double asked_box[4] = { 0 };
		const char *const cell_from = strstr(cell_query, "bbox=");
		check("street: a cell is asked for by its box, the most the server gives, without files' addresses or a token",
			cell_from && sscanf(cell_from, "bbox=%lf,%lf,%lf,%lf", &asked_box[0], &asked_box[1], &asked_box[2],
				&asked_box[3]) == 4 && fabs(asked_box[0] - box[1] * 180.0 / pi) < 1e-6 &&
			fabs(asked_box[3] - box[2] * 180.0 / pi) < 1e-6 && strstr(cell_query, "limit=2000") &&
			strstr(cell_query, "sequence") && !strstr(cell_query, "thumb") && !strstr(cell_query, "mesh") &&
			!strstr(cell_query, "access_token"));
	}
	// What fills the view about a photograph: the nearest that looked other ways, or a panorama.
	{
		static const double east_north_looks[9][3] = { { 0.0, 0.0, 0.0 }, { 3.0, 0.0, 90.0 }, { 0.0, 5.0, 10.0 },
			{ 0.0, -6.0, 170.0 }, { -7.0, 0.0, 100.0 }, { 8.0, 8.0, 270.0 }, { 0.0, 20.0, 200.0 }, { 0.3, 0.0, 90.0 },
			{ -2.0, -2.0, 5.0 } };
		static StreetPhoto about[9];
		memset(about, 0, sizeof about);
		for (uint32_t i = 0; i < 9; i++) {
			snprintf(about[i].id, sizeof about[i].id, "%u", (unsigned)(i + 1));
			about[i].lon = east_north_looks[i][0] / radius_m;
			about[i].lat = east_north_looks[i][1] / radius_m;
			about[i].taken = i == 7 ? 1000 : 1000 + 100 * (int64_t)i;
			street_test_looks(&about[i], east_north_looks[i][2]);
		}
		check("street: a camera made to look a way looks that way",
			fabs(street_facing(&about[1]) * 180.0 / pi - 90.0) < 1e-6 &&
			fabs(street_facing(&about[5]) * 180.0 / pi + 90.0) < 1e-6 && fabs(street_facing(&about[0])) < 1e-6);
		uint32_t chosen[STREET_ABOUT_MAX];
		const uint32_t chosen_count = street_surround(about, 9, &about[0], radius_m, chosen, STREET_ABOUT_MAX);
		check("street: about a photograph are the nearest that looked other ways than it and than one another, "
			"none of them its mate, none further than a few metres",
			chosen_count == 3 && chosen[0] == 1 && chosen[1] == 3 && chosen[2] == 5);
		check("street: and no more of them than asked for",
			street_surround(about, 9, &about[0], radius_m, chosen, 2) == 2 && chosen[0] == 1 && chosen[1] == 3);
		about[3].spherical = true;
		const uint32_t with_panorama = street_surround(about, 9, &about[0], radius_m, chosen, STREET_ABOUT_MAX);
		check("street: a panorama about it shows every way, so nothing further off is taken with it",
			with_panorama == 2 && chosen[0] == 1 && chosen[1] == 3);
		about[0].spherical = true;
		check("street: a panorama has nothing about it, as it shows every way itself",
			street_surround(about, 9, &about[0], radius_m, chosen, STREET_ABOUT_MAX) == 0);
	}
	// What fills the view beside a photograph from behind it.
	{
		static const double east_north_looks[10][3] = { { 0.0, 0.0, 0.0 }, { 0.0, -4.0, 5.0 }, { 0.0, -9.0, 0.0 },
			{ 0.0, -13.0, 0.0 }, { 0.0, -21.0, 10.0 }, { 0.0, -40.0, 0.0 }, { 0.0, 6.0, 0.0 }, { -8.0, -8.0, 0.0 },
			{ 0.0, -10.0, 170.0 }, { 1.0, -30.0, 0.0 } };
		static StreetPhoto back[10];
		memset(back, 0, sizeof back);
		for (uint32_t i = 0; i < 10; i++) {
			snprintf(back[i].id, sizeof back[i].id, "%u", (unsigned)(i + 1));
			back[i].lon = east_north_looks[i][0] / radius_m;
			back[i].lat = east_north_looks[i][1] / radius_m;
			back[i].taken = 1000 + 100 * (int64_t)i;
			street_test_looks(&back[i], east_north_looks[i][2]);
		}
		double metres = 0.0;
		double score = 0.0;
		const bool is_behind = street_behind(&back[2], &back[0], radius_m, &metres, &score);
		check("street: a photograph taken behind another that looked the same way fills the view beside it; not one "
			"ahead of it, beside it, too far back, or that looked back",
			is_behind && fabs(metres - 9.0) < 0.01 && !street_behind(&back[6], &back[0], radius_m, &metres, &score) &&
			!street_behind(&back[7], &back[0], radius_m, &metres, &score) &&
			!street_behind(&back[5], &back[0], radius_m, &metres, &score) &&
			!street_behind(&back[8], &back[0], radius_m, &metres, &score) &&
			!street_behind(&back[0], &back[0], radius_m, &metres, &score));
		uint32_t chosen[STREET_BEHIND_MAX];
		const uint32_t chosen_count = street_behind_choose(back, 10, &back[0], radius_m, chosen);
		check("street: of those behind, the nearest is taken, and each next from some metres further back",
			chosen_count == 3 && chosen[0] == 1 && chosen[1] == 3 && chosen[2] == 4);
		snprintf(back[0].sequence, sizeof back[0].sequence, "drive");
		snprintf(back[2].sequence, sizeof back[2].sequence, "drive");
		const uint32_t of_drive = street_behind_choose(back, 10, &back[0], radius_m, chosen);
		check("street: and one of the same drive before a nearer stranger",
			of_drive == 3 && chosen[0] == 2 && chosen[1] == 4 && chosen[2] == 9);
		back[0].spherical = true;
		check("street: a panorama needs none behind it", street_behind_choose(back, 10, &back[0], radius_m, chosen) == 0);
	}
	// The floor under the photographs.
	{
		const double lat = 48.2 * pi / 180.0;
		const double lon = 16.37 * pi / 180.0;
		const double up[3] = { cos(lat) * sin(lon), sin(lat), cos(lat) * cos(lon) };
		static float floor_vertices[STREET_FLOOR_VERTICES * STREET_VERTEX_FLOATS];
		static uint16_t floor_indices[STREET_FLOOR_INDICES];
		double origin[3];
		street_floor_make(up, 171.0f, radius_m, floor_vertices, floor_indices, origin);
		const double lifted = sqrt(origin[0] * origin[0] + origin[1] * origin[1] + origin[2] * origin[2]);
		bool level = true;
		bool ringed = true;
		for (uint32_t i = 0; i < STREET_FLOOR_VERTICES; i++) {
			const float *const v = &floor_vertices[i * STREET_VERTEX_FLOATS];
			const double out_m = sqrt((double)v[0] * v[0] + (double)v[1] * v[1] + (double)v[2] * v[2]) * radius_m;
			const double risen_m = ((double)v[0] * up[0] + (double)v[1] * up[1] + (double)v[2] * up[2]) * radius_m;
			level = level && fabs(risen_m) < 0.01 && v[5] == 1.0f;
			ringed = ringed && fabs(out_m - (i == 0 ? 0.0 : i <= 16 ? 30.0 : 400.0)) < 0.05;
		}
		bool cornered = true;
		for (uint32_t i = 0; i < STREET_FLOOR_INDICES; i++)
			cornered = cornered && floor_indices[i] < STREET_FLOOR_VERTICES;
		float plain[STREET_PIXEL_CONSTANTS];
		street_floor_constants(0.5f, plain);
		check("street: the floor is a level disc about its place, at the height asked for, out to 400 m, painted plain",
			fabs((lifted - 1.0) * radius_m - 171.0) < 0.01 && level && ringed && cornered && plain[9] == 1.0f &&
			plain[8] == 1.0f && plain[5] == 0.5f && plain[10] > 0.05f && plain[10] < 0.5f);
	}
	if (sample >= count) {
		free(json);
		return;
	}
	const StreetPhoto photo = photos[sample];
	check("street: the sample photograph is as the server has it",
		fabs(photo.lat * 180.0 / pi - 48.2081) < 0.0003 && fabs(photo.focal - 0.5f) < 0.01f &&
		strcmp(photo.creator, "eliasgander") == 0 && !photo.spherical && photo.taken / 100 == 16024002 &&
		photo.across == 1.0f && photo.down == 1.0f);

	size_t file_bytes = 0;
	uint8_t *const file = read_file("tests/street/1068009682756880.mesh", &file_bytes);
	StreetMesh mesh;
	const float ground_m = 171.0f;
	const bool made = file && street_mesh_make(&mesh, &photo, file, file_bytes, ground_m, radius_m);
	check("street: the sample photograph's mesh is made", made && mesh.vertex_count > 500 && mesh.index_count > 1500 &&
		mesh.index_count % 3 == 0);
	if (made) {
		const double up[3] = { cos(photo.lat) * sin(photo.lon), sin(photo.lat), cos(photo.lat) * cos(photo.lon) };
		const double level = sqrt(up[0] * up[0] + up[2] * up[2]);
		const double east[3] = { up[2] / level, 0.0, -up[0] / level };
		const double north[3] = { up[1] * east[2] - up[2] * east[1], up[2] * east[0] - up[0] * east[2],
			up[0] * east[1] - up[1] * east[0] };
		// What the mesh says of the camera, with no use of the photograph's rotation: the vertices straight
		// ahead of the lens, as the app's sphere has them, lie the way the server's compass says the camera
		// looked, 212 degrees; those under the lens lie under it; and each is as far off as the lens saw it.
		double ahead[3] = { 0 };
		double worst_m = 0.0;
		double lowest_m = 0.0;
		uint32_t behind = 0;
		uint32_t far = 0;
		for (uint32_t i = 0; i < mesh.vertex_count; i++) {
			const float *const v = &mesh.vertices[i * STREET_VERTEX_FLOATS];
			const double world[3] = { (double)v[0] * radius_m, (double)v[1] * radius_m, (double)v[2] * radius_m };
			const double away = sqrt(world[0] * world[0] + world[1] * world[1] + world[2] * world[2]);
			const double seen = sqrt((double)v[3] * v[3] + (double)v[4] * v[4] + (double)v[5] * v[5]);
			if (seen == 0.0)
				continue;
			worst_m = fmax(worst_m, fabs(away - seen));
			behind += v[5] <= 0.0f;
			far += v[5] > 200.5f;
			const double up_m = world[0] * up[0] + world[1] * up[1] + world[2] * up[2];
			lowest_m = fmin(lowest_m, up_m);
			if (fabs((double)v[3]) < 0.2 * (double)v[5] && fabs((double)v[4]) < 0.2 * (double)v[5])
				for (int axis = 0; axis < 3; axis++)
					ahead[axis] += world[axis] / away;
		}
		double compass = atan2(ahead[0] * east[0] + ahead[1] * east[1] + ahead[2] * east[2],
			ahead[0] * north[0] + ahead[1] * north[1] + ahead[2] * north[2]) * 180.0 / pi;
		compass += compass < 0.0 ? 360.0 : 0.0;
		const double lift = sqrt(mesh.origin[0] * mesh.origin[0] + mesh.origin[1] * mesh.origin[1] +
			mesh.origin[2] * mesh.origin[2]);
		printf("street: the sample mesh: %u vertices, %u triangles, what is ahead of the lens lies %.1f degrees from "
			"north, the lowest of it %.1f m under the camera, the camera taken to be %.2f m over its ground\n",
			(unsigned)mesh.vertex_count, (unsigned)(mesh.index_count / 3), compass, -lowest_m, (double)mesh.camera_m);
		check("street: each vertex of the mesh is as far from the camera on the sphere as the lens saw it, none behind "
			"the lens and none past 200 m", worst_m < 0.01 && behind == 0 && far == 0);
		check("street: what is ahead of the lens lies the way the camera looked, 212 degrees from north",
			fabs(compass - 212.2) < 8.0);
		check("street: the camera stands over its ground by what its mesh says, a car's roof or so",
			mesh.camera_m >= 1.2f && mesh.camera_m <= 4.0f &&
			fabs((lift - 1.0) * radius_m - (double)ground_m - (double)mesh.camera_m) < 0.01 &&
			fabs(mesh.origin[0] / lift - up[0]) < 1e-9 && fabs(mesh.origin[1] / lift - up[1]) < 1e-9);
		const double eye[3] = { mesh.origin[0] + 1e-6, mesh.origin[1], mesh.origin[2] - 2e-6 };
		float constants[STREET_VERTEX_CONSTANTS];
		street_vertex_constants(mesh.origin, eye, STREET_DEPTH_OVER, constants);
		float lens[STREET_PIXEL_CONSTANTS];
		street_pixel_constants(&photo, 0.7f, 1.0f, 0.75f, 0.5f, lens);
		check("street: a mesh is drawn from where its camera stood, from the eye, with its photograph's lens",
			fabs((double)constants[0] + 1e-6) < 1e-10 && fabs((double)constants[2] - 2e-6) < 1e-10 &&
			lens[0] == photo.focal && lens[1] == photo.focal && lens[2] == photo.k1 && lens[4] == 0.0f &&
			lens[5] == 0.7f && lens[6] == 1.0f && lens[7] == 0.75f && lens[8] == 0.5f);
		street_mesh_free(&mesh);
	}
	check("street: half a mesh's file, or none, is no mesh",
		file && !street_mesh_make(&mesh, &photo, file, 7, ground_m, radius_m) &&
		!street_mesh_make(&mesh, &photo, file, 0, ground_m, radius_m) && mesh.vertices == NULL);
	free(file);

	// A mesh of the checks' own: a wall 10 m ahead of a camera that looks north, level, written both ways a
	// protocol buffer has; one corner far past the furthest drawn.
	{
		StreetPhoto north = photo;
		// East, north and up into right, down and ahead: a quarter turn about east.
		north.rotation[0] = pi / 2.0;
		north.rotation[1] = 0.0;
		north.rotation[2] = 0.0;
		north.scale = 2.0f;
		const float places[12] = { -8.0f, -6.0f, 20.0f, 8.0f, -6.0f, 20.0f, 8.0f, 4.0f, 20.0f, -8000.0f, 4000.0f,
			20000.0f };
		const uint32_t corners[6] = { 0, 1, 2, 0, 2, 3 };
		static uint8_t one[512];
		static uint8_t packed[512];
		const size_t one_bytes = street_test_file(one, places, 12, corners, 6, false);
		const size_t packed_bytes = street_test_file(packed, places, 12, corners, 6, true);
		StreetMesh a;
		StreetMesh b;
		const bool both = street_mesh_make(&a, &north, one, one_bytes, 0.0f, radius_m) &&
			street_mesh_make(&b, &north, packed, packed_bytes, 0.0f, radius_m);
		bool same = both && a.vertex_count == 4 && b.vertex_count == 4 && a.index_count == 6 && b.index_count == 6 &&
			memcmp(a.vertices, b.vertices, 4 * STREET_VERTEX_FLOATS * sizeof(float)) == 0 &&
			memcmp(a.indices, b.indices, 6 * sizeof(uint16_t)) == 0;
		check("street: a mesh's file reads the same with its numbers one by one or packed together", same);
		if (both) {
			const double up[3] = { cos(north.lat) * sin(north.lon), sin(north.lat), cos(north.lat) * cos(north.lon) };
			const double level = sqrt(up[0] * up[0] + up[2] * up[2]);
			const double east[3] = { up[2] / level, 0.0, -up[0] / level };
			const double n[3] = { up[1] * east[2] - up[2] * east[1], up[2] * east[0] - up[0] * east[2],
				up[0] * east[1] - up[1] * east[0] };
			// The first corner: 4 m to the left of the lens, 3 m over it and 10 m ahead, with a metre two units.
			const float *const v = a.vertices;
			const double world[3] = { (double)v[0] * radius_m, (double)v[1] * radius_m, (double)v[2] * radius_m };
			const double e_m = world[0] * east[0] + world[1] * east[1] + world[2] * east[2];
			const double n_m = world[0] * n[0] + world[1] * n[1] + world[2] * n[2];
			const double u_m = world[0] * up[0] + world[1] * up[1] + world[2] * up[2];
			printf("street: a corner 4 m left of a lens that looks north, 3 m over it and 10 m ahead is %.3f m east, "
				"%.3f m north and %.3f m up\n", e_m, n_m, u_m);
			check("street: a camera that looks north has what is left of its lens to the west, what is over it up "
				"and what is ahead to the north", fabs(e_m + 4.0) < 0.001 && fabs(n_m - 10.0) < 0.001 &&
				fabs(u_m - 3.0) < 0.001);
			const float *const last = &a.vertices[3 * STREET_VERTEX_FLOATS];
			check("street: a vertex past the furthest drawn is brought to 200 m along its own ray",
				fabsf(last[5] - 200.0f) < 0.01f && fabsf(last[3] + 80.0f) < 0.01f && fabsf(last[4] - 40.0f) < 0.01f);
		}
		// The same wall behind a panorama's camera, where the picture's left edge meets its right.
		StreetPhoto round = north;
		round.spherical = true;
		const float behind[9] = { -2.0f, -2.0f, -20.0f, 2.0f, -2.0f, -20.0f, 0.0f, 2.0f, -20.0f };
		const uint32_t three[3] = { 0, 1, 2 };
		const size_t round_bytes = street_test_file(one, behind, 9, three, 3, true);
		StreetMesh c;
		const bool rounded = street_mesh_make(&c, &round, one, round_bytes, 0.0f, radius_m);
		float least = 9.0f;
		float most = -9.0f;
		for (uint32_t i = 0; rounded && i < c.vertex_count; i++) {
			least = fminf(least, c.vertices[i * STREET_VERTEX_FLOATS + 6]);
			most = fmaxf(most, c.vertices[i * STREET_VERTEX_FLOATS + 6]);
		}
		check("street: a panorama's triangle over the picture's seam has its corners on one side of it",
			rounded && c.vertex_count == 3 && most - least < 0.1f && most - least > 0.02f &&
			fabsf(c.vertices[7] - (0.5f - atanf(0.1f) / (float)pi)) < 0.01f);
		if (both) {
			street_mesh_free(&a);
			street_mesh_free(&b);
		}
		if (rounded)
			street_mesh_free(&c);
	}

	// The way along the street: the sample's photographs are a camera car's, four at each spot it passed,
	// 2.6 m apart, as it drove 32 degrees east of north.
	{
		const char *const ids[] = { "2185371035361404", "1068009682756880", "1685678609168815", "1364188605861772" };
		const StreetPhoto *found[4] = { NULL, NULL, NULL, NULL };
		for (uint32_t i = 0; i < count; i++)
			for (uint32_t k = 0; k < 4; k++)
				if (strcmp(photos[i].id, ids[k]) == 0)
					found[k] = &photos[i];
		const bool all = found[0] && found[1] && found[2] && found[3];
		check("street: the sample has the photographs the way along it is checked with", all);
		if (all) {
			const double degrees = 180.0 / pi;
			const double ahead = street_facing(found[0]);
			double bearing = 0.0;
			double metres = 0.0;
			street_way(found[0], found[2], radius_m, &bearing, &metres);
			printf("street: the camera that looked ahead looked %.1f degrees from north; the next spot's lies %.1f "
				"degrees from north, %.1f m on\n", ahead * degrees, bearing * degrees, metres);
			check("street: a camera's facing and the way to the next spot are the server's compass and the car's way",
				fabs(ahead * degrees - 32.5) < 1.0 && fabs(bearing * degrees - 32.0) < 6.0 && metres > 4.0 && metres < 8.0);
			check("street: the cameras of one spot are mates, and those of two spots aren't",
				street_mates(found[0], found[1], radius_m) && !street_mates(found[0], found[2], radius_m) &&
				sample_sequence(found[0], found[2]));
			uint32_t next = count;
			double after = 0.0;
			const bool on = street_next(photos, count, found[0], ahead, STREET_AHEAD, radius_m, &next, &after);
			check("street: ahead of a photograph is the next along the car's way that looked the same way",
				on && &photos[next] == found[2] && fabs(after - street_facing(found[2])) < 1e-9);
			const bool back = street_next(photos, count, found[0], ahead, STREET_BACK, radius_m, &next, &after);
			check("street: behind it is the one before, of the camera that looked back",
				back && &photos[next] == found[3] && fabs(fabs(after - ahead) * degrees - 180.0) < 10.0);
			const bool left = street_next(photos, count, found[0], ahead, STREET_LEFT, radius_m, &next, &after);
			printf("street: to the left of it %s, that looked %.1f degrees from north\n",
				left ? "is a photograph" : "is none", left ? after * degrees : 0.0);
			const double left_turn = remainder(after - ahead, 2.0 * pi) * degrees;
			check("street: to the left is none, or one that looked 30 degrees or more left of the way travelled",
				!left || (left_turn <= -30.0 && left_turn > -160.0));
			const bool right = street_next(photos, count, found[0], ahead, STREET_RIGHT, radius_m, &next, &after);
			printf("street: to the right of it %s, that looked %.1f degrees from north\n",
				right ? "is a photograph" : "is none", right ? after * degrees : 0.0);
			const double right_turn = remainder(after - ahead, 2.0 * pi) * degrees;
			check("street: to the right is none, or one that looked 30 degrees or more right of the way travelled",
				!right || (right_turn >= 30.0 && right_turn < 160.0));
			// A crossroads of panoramas: a street north with one leaving it to the west, and a lone photograph to
			// the east of where they meet, which is no street.
			{
				static const double east_north[6][2] = { { 0.0, 0.0 }, { 0.0, 8.0 }, { 0.0, 16.0 }, { -8.0, 8.0 },
					{ -16.0, 8.0 }, { 5.0, 10.0 } };
				static StreetPhoto cross[6];
				memset(cross, 0, sizeof cross);
				for (uint32_t i = 0; i < 6; i++) {
					snprintf(cross[i].id, sizeof cross[i].id, "%u", (unsigned)(i + 1));
					cross[i].lon = east_north[i][0] / radius_m;
					cross[i].lat = east_north[i][1] / radius_m;
					cross[i].spherical = true;
				}
				uint32_t to = 6;
				double way = 0.0;
				const bool on_north = street_next(cross, 6, &cross[1], 0.0, STREET_AHEAD, radius_m, &to, &way);
				check("street: at a crossroads, ahead is the street's own next photograph",
					on_north && to == 2 && fabs(way) < 1e-6);
				const bool west = street_next(cross, 6, &cross[1], 0.0, STREET_LEFT, radius_m, &to, &way);
				check("street: to the left is the first photograph of the street that leaves that way, looking along it",
					west && to == 3 && fabs(way * degrees + 90.0) < 1e-6);
				check("street: a lone photograph to the right, with none past it, is no street to turn into",
					!street_next(cross, 6, &cross[1], 0.0, STREET_RIGHT, radius_m, &to, &way));
				check("street: before the crossroads there is no turn yet, only the way ahead",
					!street_next(cross, 6, &cross[0], 0.0, STREET_LEFT, radius_m, &to, &way) &&
					street_next(cross, 6, &cross[0], 0.0, STREET_AHEAD, radius_m, &to, &way) && to == 1);
				check("street: a car that goes fast passes the nearest photograph over for one further on",
					street_next_from(cross, 6, &cross[0], 0.0, STREET_AHEAD, radius_m, 10.0, &to, &way) && to == 2 &&
					!street_next_from(cross, 6, &cross[0], 0.0, STREET_AHEAD, radius_m, 20.0, &to, &way));
				const bool round = street_next(cross, 6, &cross[2], 0.0, STREET_BACK, radius_m, &to, &way);
				check("street: at the street's end there is nothing ahead, and the way back is the photograph before",
					!street_next(cross, 6, &cross[2], 0.0, STREET_AHEAD, radius_m, &to, &way) && round && to == 1);
				// A street of panoramas with a photograph that looked along it, north, between the first two: the
				// panoramas are taken before it, further off though they are, both to go on and to join at.
				static StreetPhoto mixed[4];
				memset(mixed, 0, sizeof mixed);
				for (uint32_t i = 0; i < 4; i++) {
					snprintf(mixed[i].id, sizeof mixed[i].id, "m%u", (unsigned)i);
					mixed[i].spherical = i != 1;
				}
				mixed[1].lat = 4.0 / radius_m;
				// A camera level and looking north: a quarter turn about the east.
				mixed[1].rotation[0] = pi / 2.0;
				mixed[2].lat = 12.0 / radius_m;
				mixed[3].lat = 20.0 / radius_m;
				const bool to_round = street_next(mixed, 4, &mixed[0], 0.0, STREET_AHEAD, radius_m, &to, &way) && to == 2;
				const double beside[3] = { 0.0, sin(5.0 / radius_m), cos(5.0 / radius_m) };
				uint32_t joined = 4;
				const bool join_round = street_enter(mixed, 4, beside, 0.0, radius_m, 25.0, &joined, &way) && joined == 0;
				// With no panorama on the way, the photograph that looked along it is the next as before.
				mixed[2].spherical = mixed[3].spherical = false;
				mixed[2].rotation[0] = mixed[3].rotation[0] = pi / 2.0;
				const bool to_plain = street_next(mixed, 4, &mixed[0], 0.0, STREET_AHEAD, radius_m, &to, &way) && to == 1;
				check("street: a panorama is taken before a nearer photograph that looked one way, to go on to and to "
					"join at, and without one the nearest is", fabs(street_facing(&mixed[1])) < 1e-9 && to_round &&
					join_round && to_plain);
			}
			check("street: with no photographs there is nowhere to go",
				!street_next(photos, 0, found[0], ahead, STREET_AHEAD, radius_m, &next, &after) &&
				!street_next(found[0], 1, found[0], ahead, STREET_AHEAD, radius_m, &next, &after));
			const double towards[3] = { cos(found[0]->lat) * sin(found[0]->lon), sin(found[0]->lat),
				cos(found[0]->lat) * cos(found[0]->lon) };
			uint32_t entry = count;
			const bool entered = street_enter(photos, count, towards, 30.0 / degrees, radius_m, 25.0, &entry, &after);
			check("street: a car that drives the way a spot's camera looked starts from that camera's photograph",
				entered && &photos[entry] == found[0]);
			const bool other = street_enter(photos, count, towards, 215.0 / degrees, radius_m, 25.0, &entry, &after);
			check("street: and one that drives the other way, from the camera that looked back",
				other && &photos[entry] == found[1]);
			const double nowhere[3] = { 0.0, 1.0, 0.0 };
			check("street: with no photograph within reach there is nowhere to start",
				!street_enter(photos, count, nowhere, 0.0, radius_m, 25.0, &entry, &after));
		}
	}
	// Which photographs a place shows: at the sample's own place, those of its visit, the nearest first.
	{
		const double towards[3] = { cos(photo.lat) * sin(photo.lon), sin(photo.lat), cos(photo.lat) * cos(photo.lon) };
		uint32_t chosen[12];
		const uint32_t chosen_count = street_choose(photos, count, towards, radius_m, 12.0, chosen, 12);
		bool ordered = chosen_count > 0;
		bool one_visit = true;
		bool once = true;
		double before = 0.0;
		for (uint32_t i = 0; i < chosen_count; i++) {
			const double away = street_away(&photos[chosen[i]], towards, radius_m);
			ordered = ordered && away >= before && away <= 12.0;
			before = away;
			const int64_t apart = photos[chosen[i]].taken - photo.taken;
			one_visit = one_visit && apart < 86400 && apart > -86400;
			for (uint32_t k = 0; k < i; k++)
				once = once && chosen[k] != chosen[i];
		}
		printf("street: at the sample photograph's place %u photographs are chosen of %u, the furthest %.1f m off\n",
			(unsigned)chosen_count, (unsigned)count, before);
		check("street: a place shows the photographs of one visit within reach, the nearest first, none twice",
			chosen_count >= 8 && chosen_count <= 12 && ordered && one_visit && once &&
			street_away(&photos[chosen[0]], towards, radius_m) < 0.5);
		const double elsewhere[3] = { towards[0], towards[1] + 1e-4, towards[2] };
		const double size = sqrt(elsewhere[0] * elsewhere[0] + elsewhere[1] * elsewhere[1] + elsewhere[2] * elsewhere[2]);
		const double far[3] = { elsewhere[0] / size, elsewhere[1] / size, elsewhere[2] / size };
		check("street: a place with no photograph within reach shows none",
			street_choose(photos, count, far, radius_m, 30.0, chosen, 12) == 0);
		// Twice the same photograph is shown once.
		static StreetPhoto twice[2];
		twice[0] = twice[1] = photo;
		check("street: two photographs from one spot that look the same way are shown as one",
			street_choose(twice, 2, towards, radius_m, 30.0, chosen, 12) == 1);
	}
	free(json);
}

// The guard against the app stopping without a word (src/guard.h): what a frame that stands calls for, which
// faults are the app's own, and what a run leaves the next.
static void check_guard(void)
{
	check("guard: a frame that has stood for under 3 s calls for nothing",
		guard_judge(GUARD_DRAW, 2.9, false, false) == GUARD_WAIT);
	check("guard: a frame that has stood for 3 s is said once, and at 10 s the app is started again",
		guard_judge(GUARD_DRAW, 3.0, false, false) == GUARD_SAY && guard_judge(GUARD_DRAW, 5.0, false, true) == GUARD_WAIT &&
		guard_judge(GUARD_DRAW, 9.9, false, true) == GUARD_WAIT &&
		guard_judge(GUARD_DRAW, 10.0, false, true) == GUARD_RESTART &&
		guard_judge(GUARD_PRESENT, 10.0, false, false) == GUARD_RESTART);
	check("guard: with the Guide open a frame that stands is said, and nothing is started again or ended",
		guard_judge(GUARD_DRAW, 60.0, true, false) == GUARD_SAY && guard_judge(GUARD_DRAW, 60.0, true, true) == GUARD_WAIT &&
		guard_judge(GUARD_LEAVING, 600.0, true, true) == GUARD_WAIT);
	check("guard: starting up is only ever said, and an app that has ended is left alone",
		guard_judge(GUARD_STARTING, 29.0, false, false) == GUARD_WAIT &&
		guard_judge(GUARD_STARTING, 31.0, false, false) == GUARD_SAY &&
		guard_judge(GUARD_STARTING, 3600.0, false, true) == GUARD_WAIT &&
		guard_judge(GUARD_ENDED, 3600.0, false, false) == GUARD_WAIT);
	check("guard: an app that doesn't finish ending is ended, not started again",
		guard_judge(GUARD_LEAVING, 14.0, false, false) == GUARD_WAIT &&
		guard_judge(GUARD_LEAVING, 16.0, false, false) == GUARD_SAY &&
		guard_judge(GUARD_LEAVING, 44.0, false, true) == GUARD_WAIT &&
		guard_judge(GUARD_LEAVING, 46.0, false, true) == GUARD_END);
	bool named = true;
	for (uint32_t i = 0; i < GUARD_STAGES; i++)
		named = named && guard_stage_name((GuardStage)i) && strcmp(guard_stage_name((GuardStage)i), "somewhere unknown") != 0;
	check("guard: every stage of a frame has a name, and no other number has",
		named && strcmp(guard_stage_name(GUARD_STAGES), "somewhere unknown") == 0);

	check("guard: a store to no address, a number at a wrong address and no instruction in the app's code end the run",
		guard_fault_fatal(0xC0000005u, 0x82012340u) && guard_fault_fatal(0x80000002u, 0x82400000u) &&
		guard_fault_fatal(0xC000001Du, 0x82001000u));
	check("guard: a fault in the kernel's code or XAM's is passed on, and so is what is no error",
		!guard_fault_fatal(0xC0000005u, 0x80071234u) && !guard_fault_fatal(0xC0000005u, 0x81A01234u) &&
		!guard_fault_fatal(0xC0000005u, 0x8C000000u) && !guard_fault_fatal(0x40010006u, 0x82012340u) &&
		!guard_fault_fatal(0x80000003u, 0x82012340u));

	check("guard: runs that stop soon after they start count up, and one that lasted starts the count again",
		guard_restarts_next(0, 15.0) == 1 && guard_restarts_next(1, 15.0) == 2 && guard_restarts_next(2, 119.0) == 3 &&
		guard_restarts_next(3, 30.0) > GUARD_RESTARTS_MAX && guard_restarts_next(3, 120.0) == 1);
	check("guard: the place is given up bit by bit as the app stops again and again",
		guard_place_trust(1) == 2 && guard_place_trust(2) == 1 && guard_place_trust(3) == 0);

	GuardCarry carry;
	memset(&carry, 0, sizeof carry);
	carry.restarts = 2;
	carry.ran_seconds = 73;
	carry.free_mb = 61;
	carry.lowest_mb = 44;
	carry.stage = GUARD_DRAW;
	carry.caller_count = 2;
	carry.callers[0] = 0x82012340u;
	carry.callers[1] = 0x82045678u;
	carry.place = (GuardPlace){ .lat = 0.84, .lon = 0.286, .clock_offset = 3600.0, .car_lat = 0.8401, .car_lon = 0.2861,
		.altitude = 0.0003f, .tilt = 1.2f, .heading = 2.5f, .car_heading = 0.7f, .field = 1, .hud = 1, .atlas_on = 1,
		.clouds_on = 0, .street_on = 1, .car = 1 };
	(void)snprintf(carry.reason, sizeof carry.reason, "a fault on a thread of the app's, C0000005");
	guard_carry_seal(&carry);
	static uint8_t bytes[GUARD_CARRY_MAX];
	memset(bytes, 0xA5, sizeof bytes);
	memcpy(bytes, &carry, sizeof carry);
	GuardCarry read;
	check("guard: what a run carries to the next arrives whole, in the 1020 bytes XAM gives",
		guard_carry_read(&read, bytes, sizeof bytes) && read.restarts == 2 && read.ran_seconds == 73 &&
		read.lowest_mb == 44 && read.stage == GUARD_DRAW && read.caller_count == 2 && read.callers[1] == 0x82045678u &&
		read.place.lat == 0.84 && read.place.car_lon == 0.2861 && read.place.altitude == 0.0003f &&
		read.place.field == 1 && read.place.car == 1 && read.place.clouds_on == 0 &&
		strcmp(read.reason, carry.reason) == 0);
	static char line[GUARD_LINE_MAX];
	const size_t carry_line = guard_carry_describe(line, sizeof line, &carry);
	const bool carry_said = carry_line == strlen(line) && strstr(line, "the 2nd in a row") && strstr(line, "73 s") &&
		strstr(line, "C0000005") && strstr(line, "drawing the ground") && strstr(line, "44 at the least");
	const size_t callers_line = guard_carry_callers(line, sizeof line, &carry);
	check("guard: a run the guard started says why, after how long and from where",
		carry_said && callers_line == strlen(line) && strcmp(line, "called from 82012340 82045678") == 0);
	// The longest there can be still fits a line of the log, which is 512 bytes with "guard: " before it.
	GuardCarry longest = carry;
	memset(longest.reason, 'x', sizeof longest.reason - 1);
	longest.reason[sizeof longest.reason - 1] = 0;
	longest.restarts = 3;
	longest.ran_seconds = longest.free_mb = longest.lowest_mb = 4000000000u;
	longest.stage = GUARD_CAR;
	longest.caller_count = GUARD_CALLERS_MAX;
	const size_t longest_line = guard_carry_describe(line, sizeof line, &longest);
	const size_t longest_callers = guard_carry_callers(line, sizeof line, &longest);
	check("guard: the longest of those lines fits a line of the log",
		longest_line < GUARD_LINE_MAX - 1 && longest_callers == 11 + GUARD_CALLERS_MAX * 9 && GUARD_LINE_MAX + 8 <= 512);
	carry.caller_count = 0;
	check("guard: a run that stopped with no fault has no line of return addresses",
		guard_carry_callers(line, sizeof line, &carry) == 0 && line[0] == 0);
	static uint8_t changed[GUARD_CARRY_MAX];
	memcpy(changed, bytes, sizeof changed);
	changed[offsetof(GuardCarry, place) + 3] ^= 1;
	static uint8_t nothing[GUARD_CARRY_MAX];
	check("guard: a carry with a bit changed, one cut short, and launch data that is another's aren't taken",
		!guard_carry_read(&read, changed, sizeof changed) && !guard_carry_read(&read, bytes, sizeof carry - 1) &&
		!guard_carry_read(&read, nothing, sizeof nothing) && !guard_carry_read(&read, bytes, 0));
	GuardCarry nowhere = carry;
	nowhere.place.lat = (double)NAN;
	guard_carry_seal(&nowhere);
	GuardCarry far = carry;
	far.place.lat = 2.0;
	guard_carry_seal(&far);
	check("guard: a carry whose place can't be isn't taken", !guard_carry_read(&read, &nowhere, sizeof nowhere) &&
		!guard_carry_read(&read, &far, sizeof far) && guard_place_sound(&carry.place));

	GuardBeat beat;
	memset(&beat, 0, sizeof beat);
	beat.seconds = 315;
	beat.frames = 18000;
	beat.stage = GUARD_PREPARE;
	beat.free_mb = 58;
	beat.lowest_mb = 31;
	beat.height_km = 12;
	beat.showing = GUARD_SHOWING_EARTH | GUARD_SHOWING_CAR;
	guard_beat_seal(&beat);
	GuardBeat beat_read;
	GuardBeat beat_changed = beat;
	beat_changed.seconds = 316;
	check("guard: a run's record reads back, and not with a number changed or cut short",
		guard_beat_read(&beat_read, &beat, sizeof beat) && beat_read.seconds == 315 && beat_read.lowest_mb == 31 &&
		!beat_read.ended && !guard_beat_read(&beat_read, &beat_changed, sizeof beat_changed) &&
		!guard_beat_read(&beat_read, &beat, sizeof beat - 1));
	const size_t coming = guard_beat_describe(line, sizeof line, &beat);
	const bool coming_said = coming == strlen(line) && strstr(line, "315 s in") && strstr(line, "frames still coming") &&
		strstr(line, "choosing what to draw") && strstr(line, "31 at the least") && strstr(line, "on Google's tiles") &&
		strstr(line, "with a car") && !strstr(line, "street");
	beat.stood_tenths = 47;
	(void)guard_beat_describe(line, sizeof line, &beat);
	const bool stood_said = strstr(line, "with a frame standing") && strstr(line, "4.7 s into frame 18000");
	beat.stood_tenths = 0;
	beat.guide_open = 1;
	(void)guard_beat_describe(line, sizeof line, &beat);
	check("guard: a record's line says whether a frame stood, the Guide was open or frames still came",
		coming_said && stood_said && strstr(line, "the Guide open") && coming < GUARD_LINE_MAX - 1);
}

// The skin the roadbed's checks are made of, about latitude 0, longitude 0, where east is x and north is y: a
// road that climbs 5 cm a metre eastward, a kerb 15 cm high 25 m north, a parked car, a tree 6 m across, a house
// 20 m square, and nothing known further west than 35 m.
static bool roadbed_test_top(void *context, const double towards[3], float *metres)
{
	uint32_t *const asked = context;
	(*asked)++;
	const double east = towards[0] * EARTH_RADIUS_M;
	const double north = towards[1] * EARTH_RADIUS_M;
	if (east < -35.0)
		return false;
	double height = 50.0 + 0.05 * east + (north > 25.0 ? 0.15 : 0.0);
	if (east > 3.0 && east < 5.0 && north > -2.0 && north < 2.5)
		height += 1.5;
	if ((east + 10.0) * (east + 10.0) + (north - 5.0) * (north - 5.0) < 9.0)
		height += 7.0;
	if (east > 10.0 && east < 30.0 && north > -30.0 && north < -10.0)
		height += 12.0;
	*metres = (float)height;
	return true;
}

static void roadbed_test_place(double east, double north, double towards[3])
{
	towards[0] = east / EARTH_RADIUS_M;
	towards[1] = north / EARTH_RADIUS_M;
	towards[2] = sqrt(1.0 - towards[0] * towards[0] - towards[1] * towards[1]);
}

static float roadbed_test_road(const Roadbed *bed, double east, double north)
{
	double towards[3];
	float metres = -1.0f;
	roadbed_test_place(east, north, towards);
	return roadbed_road(bed, towards, &metres) ? metres : -1.0f;
}

static float roadbed_test_skin(const Roadbed *bed, double east, double north)
{
	double towards[3];
	float metres = -1.0f;
	roadbed_test_place(east, north, towards);
	return roadbed_top(bed, towards, &metres) ? metres : -1.0f;
}

// The ground a car drives on where the ground is a photographed mesh (src/roadbed.h).
static void check_roadbed(void)
{
	static Roadbed bed;
	static Roadbed pieces;
	uint32_t asked = 0;
	const double middle[3] = { 0.0, 0.0, 1.0 };
	roadbed_clear(&bed);
	double towards[3];
	float metres = 0.0f;
	roadbed_test_place(0.0, 0.0, towards);
	check("roadbed: before a map is made nothing is known, and no place is near one",
		!roadbed_road(&bed, towards, &metres) && !roadbed_top(&bed, towards, &metres) &&
		roadbed_away(&bed, towards) > 1e6f && !roadbed_making(&bed, towards));
	roadbed_make(&bed, middle, EARTH_RADIUS_M, roadbed_test_top, &asked);
	printf("roadbed: a map asked for %u heights and knows %u cells; over the parked car the road is %.2f m and the "
		"skin %.2f, over the tree %.2f and %.2f, on the house %.2f and %.2f\n", (unsigned)asked, (unsigned)bed.known,
		(double)roadbed_test_road(&bed, 4.0, 0.0), (double)roadbed_test_skin(&bed, 4.0, 0.0),
		(double)roadbed_test_road(&bed, -10.0, 5.0), (double)roadbed_test_skin(&bed, -10.0, 5.0),
		(double)roadbed_test_road(&bed, 20.0, -20.0), (double)roadbed_test_skin(&bed, 20.0, -20.0));
	check("roadbed: a map is made of a height asked for each cell, and is in use once whole",
		asked == ROADBED_CELLS * ROADBED_CELLS && bed.ready && !bed.making && bed.made == 1 &&
		bed.known == ROADBED_CELLS * (ROADBED_CELLS - 5));
	check("roadbed: a parked car is in the skin and not in the road, which goes on under it as it slopes",
		near(roadbed_test_skin(&bed, 4.0, 0.0), 51.7f, 0.05f) && near(roadbed_test_road(&bed, 4.0, 0.0), 50.2f, 0.1f));
	check("roadbed: nor is a tree 6 m across, though the skin has it 7 m high",
		near(roadbed_test_skin(&bed, -10.0, 5.0), 56.5f, 0.1f) && near(roadbed_test_road(&bed, -10.0, 5.0), 49.5f, 0.15f));
	check("roadbed: a house stays, to its walls: its roof is the road in its middle and a metre and a half inside "
		"the wall, and the street is 2 m outside it",
		near(roadbed_test_road(&bed, 20.0, -20.0), 63.0f, 0.1f) &&
		near(roadbed_test_road(&bed, 11.5, -20.0), 62.575f, 0.1f) &&
		near(roadbed_test_road(&bed, 8.0, -20.0), 50.4f, 0.1f));
	check("roadbed: the road keeps its slope, 1 m in 20, and its kerb",
		near(roadbed_test_road(&bed, 0.0, 15.0) - roadbed_test_road(&bed, -20.0, 15.0), 1.0f, 0.05f) &&
		near(roadbed_test_road(&bed, 0.0, 28.0) - roadbed_test_road(&bed, 0.0, 22.0), 0.15f, 0.05f));
	roadbed_test_place(-37.0, 0.0, towards);
	const bool unknown = !roadbed_road(&bed, towards, &metres) && !roadbed_top(&bed, towards, &metres);
	roadbed_test_place(45.0, 0.0, towards);
	check("roadbed: where nobody knows the skin, and past the map's edge, there is no road, and a place's distance "
		"from the map's middle is known", unknown && !roadbed_road(&bed, towards, &metres) &&
		near(roadbed_away(&bed, towards), 45.0f, 0.01f));

	// Made a few rows a frame, about a place 6 m east: the first map stays in use until the second is whole, and
	// the second has the same road.
	asked = 0;
	roadbed_clear(&pieces);
	roadbed_make(&pieces, middle, EARTH_RADIUS_M, roadbed_test_top, &asked);
	roadbed_test_place(6.0, 0.0, towards);
	roadbed_begin(&pieces, towards, EARTH_RADIUS_M);
	double making[3] = { 0.0, 0.0, 0.0 };
	uint32_t turns = 0;
	uint32_t wholes = 0;
	bool old_in_use = roadbed_making(&pieces, making) && near((float)(making[0] * EARTH_RADIUS_M), 6.0f, 0.01f);
	while (pieces.making && turns < 100) {
		old_in_use = old_in_use && near(roadbed_away(&pieces, towards), 6.0f, 0.01f);
		wholes += roadbed_work(&pieces, 10, roadbed_test_top, &asked);
		turns++;
	}
	check("roadbed: made ten rows a frame a map takes eleven frames, the map before it in use until then",
		turns == ROADBED_CELLS / 10 + 3 && wholes == 1 && old_in_use && pieces.made == 2 &&
		near(roadbed_away(&pieces, towards), 0.0f, 0.01f));
	check("roadbed: and has the road the first had, at the same places",
		near(roadbed_test_road(&pieces, 4.0, 0.0), roadbed_test_road(&bed, 4.0, 0.0), 0.05f) &&
		near(roadbed_test_road(&pieces, 20.0, -20.0), 63.0f, 0.1f) &&
		near(roadbed_test_road(&pieces, -10.0, 5.0), 49.5f, 0.15f));
}

// A vector tile's bytes, written for the checks of the lines (the Mapbox Vector Tile specification, 2.1).
typedef struct {
	uint8_t bytes[1 << 16];
	size_t size;
} TileBytes;

static void put_varint(TileBytes *out, uint64_t value)
{
	do {
		out->bytes[out->size++] = (uint8_t)((value & 0x7F) | (value > 0x7F ? 0x80 : 0));
		value >>= 7;
	} while (value > 0);
}

static void put_number(TileBytes *out, uint32_t number, uint64_t value)
{
	put_varint(out, (uint64_t)number << 3);
	put_varint(out, value);
}

static void put_bytes(TileBytes *out, uint32_t number, const uint8_t *bytes, size_t size)
{
	put_varint(out, ((uint64_t)number << 3) | 2);
	put_varint(out, size);
	memcpy(out->bytes + out->size, bytes, size);
	out->size += size;
}

static uint64_t zig(int32_t value)
{
	return ((uint32_t)value << 1) ^ (uint32_t)(value >> 31);
}

// A feature of a layer: of a kind, tagged as of panoramas or not (the layer's first name, and its second value
// or its first), its geometry a move to the first point and a line to each of the others.
static void put_feature(TileBytes *layer, uint32_t kind, bool all_round, const int32_t (*points)[2],
	uint32_t count)
{
	static TileBytes geometry;
	static TileBytes feature;
	geometry.size = 0;
	put_varint(&geometry, (1u << 3) | 1);
	put_varint(&geometry, zig(points[0][0]));
	put_varint(&geometry, zig(points[0][1]));
	if (count > 1)
		put_varint(&geometry, ((count - 1) << 3) | 2);
	for (uint32_t i = 1; i < count; i++) {
		put_varint(&geometry, zig(points[i][0] - points[i - 1][0]));
		put_varint(&geometry, zig(points[i][1] - points[i - 1][1]));
	}
	feature.size = 0;
	put_number(&feature, 1, 7);
	const uint8_t tags[2] = { 0, all_round ? 1 : 0 };
	put_bytes(&feature, 2, tags, sizeof tags);
	put_number(&feature, 3, kind);
	put_bytes(&feature, 4, geometry.bytes, geometry.size);
	put_bytes(layer, 2, feature.bytes, feature.size);
}

static void put_layer(TileBytes *tile, TileBytes *layer, const char *name, uint32_t extent)
{
	put_bytes(layer, 1, (const uint8_t *)name, strlen(name));
	// The names and the values the features are tagged with, after the features as an encoder puts them.
	static const uint8_t NO[2] = { 7 << 3, 0 };
	static const uint8_t YES[2] = { 7 << 3, 1 };
	put_bytes(layer, 3, (const uint8_t *)"is_pano", 7);
	put_bytes(layer, 4, NO, sizeof NO);
	put_bytes(layer, 4, YES, sizeof YES);
	put_number(layer, 5, extent);
	put_number(layer, 15, 2);
	put_bytes(tile, 3, layer->bytes, layer->size);
	layer->size = 0;
}

// The lines of where the street's photographs are (src/roads.h).
static void check_roads(void)
{
	static RoadsLines lines;
	static RoadsScratch scratch;
	static TileBytes bytes;
	static TileBytes layer;
	const double degrees = 3.14159265358979323846 / 180.0;
	const double lat = 48.208 * degrees;
	const double lon = 16.37 * degrees;
	const RoadsTile tile = roads_tile(lat, lon);
	char path[ROADS_PATH_MAX];
	roads_path(tile, path);
	double middle_lat = 0.0;
	double middle_lon = 0.0;
	double north = 0.0;
	double west = 0.0;
	roads_place(tile, ROADS_EXTENT / 2, ROADS_EXTENT / 2, &middle_lat, &middle_lon);
	roads_place(tile, 0.0, 0.0, &north, &west);
	const RoadsTile back = roads_tile(middle_lat, middle_lon);
	check("roads: a place's tile is the one a map of the web has it in, 8,192 across, and the tile's middle is in it",
		tile.x == 4468 && tile.y == 2840 && strcmp(path, "13/4468/2840") == 0 && back.x == tile.x &&
		back.y == tile.y && north > middle_lat && west < middle_lon && fabs(middle_lat - lat) < 0.001);

	// The tiles held for a place: in a tile's middle its own; by its west and north sides those two as well and
	// not the one past the corner, for which there is no room; by its east side that one.
	RoadsTile about[ROADS_TILES];
	const uint32_t in_middle = roads_tiles_about(middle_lat, middle_lon, 1200.0, about);
	double corner_lat = 0.0;
	double corner_lon = 0.0;
	roads_place(tile, 60.0, 60.0, &corner_lat, &corner_lon);
	RoadsTile by_corner[ROADS_TILES];
	const uint32_t at_corner = roads_tiles_about(corner_lat, corner_lon, 1200.0, by_corner);
	const bool west_and_north = at_corner == 3 && by_corner[0].x == tile.x && by_corner[0].y == tile.y &&
		((by_corner[1].x == tile.x - 1 && by_corner[1].y == tile.y && by_corner[2].x == tile.x &&
			by_corner[2].y == tile.y - 1) ||
		(by_corner[2].x == tile.x - 1 && by_corner[2].y == tile.y && by_corner[1].x == tile.x &&
			by_corner[1].y == tile.y - 1));
	double side_lat = 0.0;
	double side_lon = 0.0;
	roads_place(tile, 4000.0, 2048.0, &side_lat, &side_lon);
	RoadsTile by_side[ROADS_TILES];
	const uint32_t at_side = roads_tiles_about(side_lat, side_lon, 1200.0, by_side);
	check("roads: the tiles held are a place's own and the nearest of those within reach of it, three at the most",
		in_middle == 1 && about[0].x == tile.x && about[0].y == tile.y && west_and_north && at_side == 2 &&
		by_side[0].x == tile.x && by_side[1].x == tile.x + 1 && by_side[1].y == tile.y);

	// A tile whose layer counts 8,192 units a side: a street from west to east, the same street driven again
	// two units beside it and with a camera that sees all round, a street across it that starts north of the
	// tile, a point, and a layer of another name. The street is 21 pieces, those of the panoramas though they
	// come second, and none of the other run; the cross street 7, its other two being the next tile's.
	bytes.size = layer.size = 0;
	const int32_t street[2][2] = { { 200, 200 }, { 2200, 200 } };
	const int32_t again[2][2] = { { 200, 204 }, { 2200, 204 } };
	const int32_t across[2][2] = { { 1200, -200 }, { 1200, 600 } };
	const int32_t point[1][2] = { { 900, 900 } };
	const int32_t other[2][2] = { { 3000, 3000 }, { 5000, 5000 } };
	put_feature(&layer, 2, false, other, 2);
	put_layer(&bytes, &layer, "image", 8192);
	put_feature(&layer, 2, false, street, 2);
	put_feature(&layer, 2, true, again, 2);
	put_feature(&layer, 1, true, point, 1);
	put_feature(&layer, 2, false, across, 2);
	put_layer(&bytes, &layer, "sequence", 8192);
	const bool read = roads_read(bytes.bytes, bytes.size, tile, &lines, &scratch);
	double along = 0.0;
	double down = 0.0;
	bool kinds = true;
	bool in_order = lines.square_first[0] == 0 && lines.square_first[ROADS_SQUARE_COUNT] == lines.count;
	for (uint32_t square = 0; square < ROADS_SQUARE_COUNT; square++) {
		in_order = in_order && lines.square_first[square] <= lines.square_first[square + 1];
		for (uint32_t i = lines.square_first[square]; in_order && i < lines.square_first[square + 1]; i++) {
			const RoadsPiece *const piece = &lines.pieces[i];
			const int32_t x = (piece->from[0] + piece->to[0]) / 2 * ROADS_SQUARES / ROADS_EXTENT;
			const int32_t y = (piece->from[1] + piece->to[1]) / 2 * ROADS_SQUARES / ROADS_EXTENT;
			in_order = in_order && (uint32_t)(y * ROADS_SQUARES + x) == square;
			// The street's pieces are the panoramas', which ran at 204 of the layer's units, 102 of the tile's.
			kinds = kinds && (piece->from[1] == piece->to[1] ? piece->round == 1 && piece->from[1] == 102 :
				piece->round == 0);
			if (piece->from[1] == piece->to[1])
				along += piece->to[0] - piece->from[0];
			else
				down += piece->to[1] - piece->from[1];
		}
	}
	printf("roads: a tile of a street driven twice and one across it: %u pieces kept of %u, by cells of %u units, the "
		"street %.0f units of them and the one across %.0f\n", (unsigned)lines.count, (unsigned)lines.pieces_read,
		(unsigned)lines.cell, along, down);
	check("roads: a tile's lines are cut into pieces, a piece left out where one of its direction has been, a street "
		"across another kept, and what is past the tile's edge left to the next tile",
		read && lines.count == 28 && lines.pieces_read == 49 && lines.cell == ROADS_CELL_LEAST && lines.no_room == 0 &&
		fabs(along - 1000.0) < 2.0 && fabs(down - 311.0) < 3.0 && lines.tile.x == tile.x);
	check("roads: where panoramas and other photographs run one street its line is the panoramas', and the tile "
		"says how many of its pieces are", read && kinds && lines.round_count == 21);
	check("roads: the pieces are in order of the square of the tile each is in", in_order);

	// Cut short, the same bytes are no tile; and no bytes at all are a tile of no lines.
	const bool short_read = roads_read(bytes.bytes, bytes.size - 3, tile, &lines, &scratch);
	const uint32_t short_count = lines.count;
	const bool empty_read = roads_read(NULL, 0, tile, &lines, &scratch);
	check("roads: a tile cut short isn't read, and one of no bytes has no lines",
		!short_read && short_count == 0 && empty_read && lines.count == 0 && lines.square_first[ROADS_SQUARE_COUNT] == 0);

	// More streets than there is room for: 157 from side to side, 26 units apart, are 13,502 pieces by the
	// finest cells, so they are read again by the next, 32 units, in which 128 of them are apart: 8,192 pieces.
	bytes.size = layer.size = 0;
	for (int32_t i = 1; i <= 157; i++) {
		const int32_t wide[2][2] = { { 0, 26 * i }, { 4095, 26 * i } };
		put_feature(&layer, 2, false, wide, 2);
	}
	put_layer(&bytes, &layer, "sequence", 4096);
	const bool many = roads_read(bytes.bytes, bytes.size, tile, &lines, &scratch);
	printf("roads: 157 streets side by side are %u pieces of %u, by cells of %u units, %u with no room\n",
		(unsigned)lines.count, (unsigned)lines.pieces_read, (unsigned)lines.cell, (unsigned)lines.no_room);
	check("roads: a tile with more pieces than there is room for is read by coarser cells until they fit",
		many && lines.cell == 32 && lines.no_room == 0 && lines.count == 8192 && lines.pieces_read == 157 * 64 &&
		lines.square_first[ROADS_SQUARE_COUNT] == lines.count);

	// Where a tile's places are on the sphere: between the grid's corners as at them, to 2 cm, on a map's sphere
	// and on the one under Google's tiles, and a little past the tile's edge too.
	static RoadsGrid grid;
	bool on_sphere = true;
	double worst = 0.0;
	for (int squashed = 0; squashed < 2; squashed++) {
		roads_grid(tile, squashed != 0, &grid);
		const int32_t places[4][2] = { { 1234, 3210 }, { 7, 4090 }, { 2048, 2048 }, { -40, 4200 } };
		for (uint32_t i = 0; i < 4; i++) {
			double towards[3];
			double place_lat = 0.0;
			double place_lon = 0.0;
			double exact_lat = 0.0;
			double exact_lon = 0.0;
			roads_towards(&grid, places[i][0], places[i][1], towards, &place_lat, &place_lon);
			roads_place(tile, places[i][0], places[i][1], &exact_lat, &exact_lon);
			const double sphere_lat = squashed ? earth_sphere_latitude(exact_lat) : exact_lat;
			const double exact[3] = { cos(sphere_lat) * sin(exact_lon), sin(sphere_lat), cos(sphere_lat) * cos(exact_lon) };
			for (int axis = 0; axis < 3; axis++)
				worst = fmax(worst, fabs(towards[axis] - exact[axis]));
			on_sphere = on_sphere && fabs(place_lat - exact_lat) < 5e-9 && fabs(place_lon - exact_lon) < 5e-9;
		}
	}
	printf("roads: a tile's places are on the sphere to %.1f mm\n", worst * 6371000.0 * 1000.0);
	roads_grid(tile, false, &grid);
	double square_middle[3];
	const float reach = roads_square(&grid, 5 * ROADS_SQUARES + 9, square_middle);
	double square_lat = 0.0;
	double square_lon = 0.0;
	double square_exact[3];
	roads_towards(&grid, 9 * 128 + 64, 5 * 128 + 64, square_exact, &square_lat, &square_lon);
	check("roads: a place of a tile is where the sphere has it, between the grid's corners as at them, and a square's "
		"reach holds its pieces' ends", on_sphere && worst < 3e-9 && reach * 6371000.0f > 100.0f &&
		reach * 6371000.0f < 300.0f && fabs(square_middle[0] - square_exact[0]) < 1e-12);

	// A ribbon: each corner has both ends, from the tile's middle, as high as the ground is there.
	double from[3];
	double to[3];
	roads_towards(&grid, 1000, 1000, from, &square_lat, &square_lon);
	roads_towards(&grid, 1040, 1010, to, &square_lat, &square_lon);
	float vertices[ROADS_RIBBON_VERTICES][ROADS_VERTEX_FLOATS];
	const float high = 200.0f / 6371000.0f;
	roads_ribbon(&grid, from, high, to, high * 2.0f, false, vertices);
	bool ribbon = vertices[0][6] == 1.0f && vertices[1][6] == -1.0f && vertices[2][6] == 2.0f && vertices[3][6] == -2.0f;
	for (uint32_t i = 0; i < ROADS_RIBBON_VERTICES; i++) {
		for (int axis = 0; axis < 3; axis++) {
			const double here = from[axis] * (1.0 + (double)high) - grid.middle[axis];
			const double there = to[axis] * (1.0 + (double)high * 2.0) - grid.middle[axis];
			ribbon = ribbon && fabs((double)vertices[i][axis] - here) < 1e-10 &&
				fabs((double)vertices[i][3 + axis] - there) < 1e-10;
		}
	}
	float round_vertices[ROADS_RIBBON_VERTICES][ROADS_VERTEX_FLOATS];
	roads_ribbon(&grid, from, high, to, high * 2.0f, true, round_vertices);
	ribbon = ribbon && round_vertices[0][6] == 3.0f && round_vertices[1][6] == -3.0f &&
		round_vertices[2][6] == 4.0f && round_vertices[3][6] == -4.0f && round_vertices[3][5] == vertices[3][5];
	uint16_t indices[2 * ROADS_RIBBON_INDICES];
	roads_ribbon_indices(indices, 2);
	check("roads: a ribbon's corners each have the piece's two ends from the tile's middle, at their heights",
		ribbon && indices[0] == 0 && indices[5] == 3 && indices[6] == 4 && indices[11] == 7);

	// What the shader is given: the camera's projection with its depths 3% nearer, the tile's middle from the
	// camera, the cut in front of the camera just past where those depths begin, and the frame.
	Camera camera = { .lat = lat, .lon = lon, .altitude = 12.0f / 6371000.0f, .tilt = 75.0f * APP_DEGREES,
		.heading = 0.3f, .ground = high, .under = high };
	camera_update(&camera, 1280.0f / 720.0f);
	float constants[ROADS_VERTEX_CONSTANTS];
	roads_vertex_constants(&camera, &grid, 1280.0f, 720.0f, 3.0f, 0.03f, constants);
	// The near plane is two fifths of the camera's height over the ground under it (src/camera.c).
	const float near_plane = camera.clear * 0.4f;
	bool given = near(constants[14], camera.ground_projection.m[14] * 1.03f, fabsf(constants[14]) * 1e-5f) &&
		constants[10] == camera.ground_projection.m[10] && constants[0] == camera.ground_projection.m[0] &&
		near(constants[19], near_plane * 1.03f * 1.02f, near_plane * 1e-3f) && constants[20] == 640.0f &&
		constants[21] == 360.0f && near(constants[22], 3.0f / 640.0f, 1e-7f) && near(constants[23], 3.0f / 360.0f, 1e-7f);
	for (int axis = 0; axis < 3; axis++)
		given = given && fabs((double)constants[16 + axis] - (grid.middle[axis] - camera.eye_exact[axis])) < 1e-10;
	float pixel[ROADS_PIXEL_CONSTANTS];
	roads_pixel_constants(0.5f, 3.0f, pixel);
	check("roads: the shader is given depths a little nearer than the ground's, the tile's middle from the camera, "
		"and a yellow line", given && pixel[0] > 0.9f && pixel[1] > 0.7f && pixel[2] < 0.3f && pixel[3] == 0.5f &&
		pixel[4] == 3.0f && pixel[5] > 0.5f && pixel[5] < 3.0f && pixel[10] > 0.9f && pixel[8] < 0.4f);
}

// The aircraft (src/aircraft.c): the two kinds of answer read, the list kept of them, where one has flown on
// to, and which show in a view. The answers here are made up, in the shapes OpenSky's and readsb's have.
static void check_aircraft(void)
{
	static const char world[] =
		"{\"time\":1800000100,\"states\":["
		"[\"7c6b2f\",\"JST501  \",\"Australia\",1800000090,1800000095,150.0,-30.0,10972.8,false,231.5,90.0,0.0,null,"
		"11277.6,\"1234\",false,0],"
		"[\"a1b2c3\",\"\",\"United States\",null,1800000095,null,null,null,false,null,null,null,null,null,null,false,0],"
		"[\"3c6444\",\"DLH400  \",\"Germany\",1800000080,1800000095,8.5,50.0,null,true,5.0,270.0,0.0,null,null,null,"
		"false,0],"
		"[\"000abc\",\"n123ab  \",\"United States\",1800000099,1800000099,-100.0,40.0,3048.0,false,60.0,360.0,-2.0,"
		"null,3100.0,null,false,0]"
		"]}";
	static Aircraft list[8];
	uint32_t count = aircraft_read_world(world, sizeof world - 1, list, 8);
	check("aircraft: OpenSky's answer gives every aircraft that has a place, and none that has none", count == 3);
	check("aircraft: one of OpenSky's has its address, its flight with the blanks off, its place and its way",
		count == 3 && list[0].id == 0x7C6B2F && strcmp(list[0].call, "JST501") == 0 && !list[0].ground &&
		near(list[0].lat, -30.0f * APP_DEGREES, 1e-6f) && near(list[0].lon, 150.0f * APP_DEGREES, 1e-6f) &&
		near(list[0].altitude_m, 10972.8f, 0.1f) && near(list[0].speed_ms, 231.5f, 0.01f) &&
		near(list[0].track, 90.0f * APP_DEGREES, 1e-5f) && list[0].seen == 1800000090.0 && !list[0].near);
	check("aircraft: one of OpenSky's on the ground is said to be, and a flight's letters are capitals",
		count == 3 && list[1].ground && list[1].id == 0x3C6444 && list[1].altitude_m == 0.0f &&
		strcmp(list[2].call, "N123AB") == 0 && list[2].id == 0xABC);
	check("aircraft: a text that isn't OpenSky's answer gives none",
		aircraft_read_world("{\"error\":\"too many requests\"}", 29, list, 8) == 0 &&
		aircraft_read_world("<html>", 6, list, 8) == 0 && aircraft_read_world(world, 40, list, 8) == 0);
	check("aircraft: no more are read than there is room for", aircraft_read_world(world, sizeof world - 1, list, 2) == 2);

	static const char place[] =
		"{\"ac\":["
		"{\"hex\":\"7c6b2f\",\"type\":\"adsb_icao\",\"flight\":\"JST501  \",\"r\":\"VH-VKA\",\"t\":\"B788\","
		"\"alt_baro\":36000,\"alt_geom\":37000,\"gs\":450.0,\"track\":92.5,\"nav_modes\":[\"althold\"],\"lat\":-30.01,"
		"\"lon\":150.5,\"seen_pos\":1.5,\"mlat\":[],\"seen\":0.2},"
		"{\"hex\":\"~2a0001\",\"type\":\"tisb_other\",\"alt_baro\":1200,\"lat\":-30.2,\"lon\":150.2,\"seen_pos\":0.5},"
		"{\"hex\":\"7c1abc\",\"flight\":\"RXA6123 \",\"alt_baro\":\"ground\",\"gs\":12.0,\"track\":10.0,\"lat\":-30.3,"
		"\"lon\":150.3,\"seen_pos\":0.0},"
		"{\"hex\":\"7c0def\",\"flight\":\"NOPLACE \",\"alt_baro\":5000,\"gs\":100.0}"
		"]\n,\"msg\": \"No error\"\n,\"now\": 1800000200500\n,\"total\": 4\n}";
	count = aircraft_read_near(place, sizeof place - 1, list, 8);
	check("aircraft: a place's answer gives those with a place and an address of their own", count == 2);
	check("aircraft: one of a place's has its type and registration, feet as metres, knots as metres a second, "
		"and the moment its place was heard",
		count == 2 && list[0].id == 0x7C6B2F && strcmp(list[0].call, "JST501") == 0 &&
		strcmp(list[0].type, "B788") == 0 && strcmp(list[0].mark, "VH-VKA") == 0 && list[0].near &&
		near(list[0].altitude_m, 36000.0f * 0.3048f, 0.5f) && near(list[0].speed_ms, 450.0f * 0.514444f, 0.01f) &&
		near(list[0].track, 92.5f * APP_DEGREES, 1e-5f) && fabs(list[0].seen - 1800000199.0) < 1e-6 &&
		!list[0].ground);
	check("aircraft: one of a place's whose height is the word \"ground\" is on the ground",
		count == 2 && list[1].ground && list[1].id == 0x7C1ABC);
	static const char other[] = "{\"now\": 1800000200.5,\"aircraft\":[{\"hex\":\"7c6b2f\",\"lat\":1.0,\"lon\":2.0,"
		"\"alt_geom\":1000,\"seen_pos\":0.5}],\"resultCount\": 1,\"ptime\": 0.005}";
	count = aircraft_read_near(other, sizeof other - 1, list, 8);
	check("aircraft: adsb.fi's answer, with its moment in seconds and its list under another name, reads the same",
		count == 1 && fabs(list[0].seen - 1800000200.0) < 1e-6 && near(list[0].altitude_m, 304.8f, 0.1f));
	check("aircraft: an answer for a place with nothing in the air is told from no answer at all",
		aircraft_near_answer("{\"ac\":[],\"now\":1}", 17) && aircraft_near_answer(other, sizeof other - 1) &&
		!aircraft_near_answer("{\"error\":\"rate\"}", 16) && !aircraft_near_answer("upstream timed out", 18) &&
		aircraft_read_near("{\"ac\":[],\"now\":1}", 17, list, 8) == 0);

	// The list kept: the world's, then a place's later word of one of them, then an earlier word of another.
	static AircraftTable table;
	static Aircraft scratch[AIRCRAFT_MAX];
	static Aircraft fresh[8];
	memset(&table, 0, sizeof table);
	count = aircraft_read_world(world, sizeof world - 1, fresh, 8);
	aircraft_merge(&table, fresh, count, 1800000100.0, scratch);
	bool ordered = table.count == 3;
	for (uint32_t i = 1; i < table.count; i++)
		ordered = ordered && table.list[i - 1].id < table.list[i].id;
	check("aircraft: the list keeps the world's in order of address", ordered);
	count = aircraft_read_near(place, sizeof place - 1, fresh, 8);
	aircraft_merge(&table, fresh, count, 1800000200.0, scratch);
	const Aircraft *jet = NULL;
	const Aircraft *prop = NULL;
	for (uint32_t i = 0; i < table.count; i++) {
		jet = table.list[i].id == 0x7C6B2F ? &table.list[i] : jet;
		prop = table.list[i].id == 0xABC ? &table.list[i] : prop;
	}
	check("aircraft: a later word of one replaces the earlier, and brings its type", table.count == 4 && jet &&
		jet->seen > 1800000198.0 && strcmp(jet->type, "B788") == 0 && near(jet->lon, 150.5f * APP_DEGREES, 1e-6f));
	check("aircraft: one the later answer hasn't is kept as it was", prop && prop->seen == 1800000099.0);
	Aircraft earlier = *jet;
	earlier.seen = 1800000150.0;
	earlier.lon = 0.0f;
	earlier.type[0] = 0;
	memcpy(earlier.call, "OTHER", 6);
	Aircraft twice[2] = { earlier, earlier };
	twice[1].seen = 1800000140.0;
	aircraft_merge(&table, twice, 2, 1800000201.0, scratch);
	jet = NULL;
	for (uint32_t i = 0; i < table.count; i++)
		jet = table.list[i].id == 0x7C6B2F ? &table.list[i] : jet;
	check("aircraft: an earlier word of one doesn't replace the later, though an answer has it twice",
		table.count == 4 && jet && jet->seen > 1800000198.0 && strcmp(jet->type, "B788") == 0 &&
		strcmp(jet->call, "JST501") == 0);
	aircraft_merge(&table, fresh, 0, 1800000099.0 + AIRCRAFT_BELIEVED_S + 1.0, scratch);
	prop = NULL;
	for (uint32_t i = 0; i < table.count; i++)
		prop = table.list[i].id == 0xABC ? &table.list[i] : prop;
	check("aircraft: one unheard for five minutes is forgotten, and the others kept", !prop && table.count == 2);

	// Where one has flown on to. On the equator going east at 250 m/s, 100 s later it is 25 km further east, as
	// high as it was; one going north from 60 north is 25 km further north.
	Aircraft one = { .lat = 0.0f, .lon = 10.0f * APP_DEGREES, .altitude_m = 10000.0f, .speed_ms = 250.0f,
		.track = 90.0f * APP_DEGREES, .seen = 5000.0 };
	float fix[AIRCRAFT_FIX_FLOATS];
	float at[3];
	aircraft_fix(&one, false, 4000.0, fix);
	aircraft_place(fix, 1100.0f, at);
	const double radius = EARTH_RADIUS_M;
	double lon = atan2((double)at[0], (double)at[2]);
	double lat = asin((double)at[1] / sqrt((double)(at[0] * at[0] + at[1] * at[1] + at[2] * at[2])));
	double up = sqrt((double)(at[0] * at[0] + at[1] * at[1] + at[2] * at[2])) - 1.0;
	check("aircraft: one going east is where it has flown on to, as high as it was",
		fabs((lon - 10.0 * (double)APP_DEGREES) * radius - 25000.0) < 30.0 && fabs(lat * radius) < 30.0 &&
		fabs(up * radius - 10000.0) < 30.0 && near(fix[7], 1000.0f, 1e-3f));
	one.lat = 60.0f * APP_DEGREES;
	one.track = 0.0f;
	aircraft_fix(&one, false, 4000.0, fix);
	aircraft_place(fix, 1100.0f, at);
	lon = atan2((double)at[0], (double)at[2]);
	lat = asin((double)at[1] / sqrt((double)(at[0] * at[0] + at[1] * at[1] + at[2] * at[2])));
	check("aircraft: one going north is further north by as much",
		fabs((lat - 60.0 * (double)APP_DEGREES) * radius - 25000.0) < 30.0 &&
		fabs((lon - 10.0 * (double)APP_DEGREES) * radius) < 30.0);
	float squashed[AIRCRAFT_FIX_FLOATS];
	aircraft_fix(&one, true, 4000.0, squashed);
	check("aircraft: under Google's tiles one is at the latitude that sphere has its place at",
		fabs(asin((double)squashed[1]) - earth_sphere_latitude(60.0 * (double)APP_DEGREES)) < 1e-6 &&
		fabs(asin((double)squashed[1]) - 60.0 * (double)APP_DEGREES) > 1e-4);
	Aircraft still = one;
	still.speed_ms = 0.0f;
	aircraft_fix(&still, false, 4000.0, fix);
	check("aircraft: one that stands still in the air still has a way it points",
		fix[3] * fix[3] + fix[4] * fix[4] + fix[5] * fix[5] > 0.0f);

	float corners[4 * AIRCRAFT_VERTEX_FLOATS];
	aircraft_vertices(fix, corners);
	bool four = true;
	for (uint32_t corner = 0; corner < 4; corner++) {
		const float *const vertex = corners + corner * AIRCRAFT_VERTEX_FLOATS;
		four = four && memcmp(vertex, fix, sizeof fix) == 0 && vertex[8] == (corner & 1 ? 1.0f : -1.0f) &&
			vertex[9] == (corner & 2 ? 1.0f : -1.0f);
	}
	uint16_t indices[12];
	aircraft_indices(indices, 2);
	check("aircraft: a picture is four corners of the same fix, and six indices that make two triangles of them",
		four && indices[0] == 0 && indices[1] == 1 && indices[2] == 2 && indices[3] == 2 && indices[4] == 1 &&
		indices[5] == 3 && indices[6] == 4 && indices[11] == 7);

	// What the Earth hides.
	const float far_eye[3] = { 0.0f, 0.0f, 1.5f };
	const float low_eye[3] = { 0.0f, 0.0f, 1.000002f };
	const float behind[3] = { 0.0f, 0.0f, -1.002f };
	const float under[3] = { 0.0f, 0.0f, 1.002f };
	const float limb[3] = { 0.644f, 0.0f, 0.768f };
	const float beside[3] = { 0.03f, 0.0f, 1.0015f };
	const float past[3] = { 0.2f, 0.0f, 0.981f };
	check("aircraft: the Earth hides one on its far side, and none on the near side or at its edge",
		aircraft_hidden(far_eye, behind) && !aircraft_hidden(far_eye, under) && !aircraft_hidden(far_eye, limb));
	check("aircraft: from the ground one overhead shows, and one near shows, and one past the horizon doesn't",
		!aircraft_hidden(low_eye, under) && !aircraft_hidden(low_eye, beside) && aircraft_hidden(low_eye, past));

	// Which show in a view, the nearest the frame's middle first.
	static AircraftShown shown;
	static AircraftTable sky;
	memset(&sky, 0, sizeof sky);
	const float lats[5] = { 20.0f, 20.0f, 23.0f, -20.0f, 20.0f };
	const float lons[5] = { -40.0f, -38.0f, -40.0f, 140.0f, -40.4f };
	for (uint32_t i = 0; i < 5; i++) {
		sky.list[i] = (Aircraft){ .id = i + 1, .lat = lats[i] * APP_DEGREES, .lon = lons[i] * APP_DEGREES,
			.altitude_m = 10000.0f, .speed_ms = 200.0f, .track = 0.5f, .seen = 1000.0, .ground = i == 4 };
		(void)snprintf(sky.list[i].call, sizeof sky.list[i].call, "TEST%u", (unsigned)i);
	}
	sky.count = 5;
	aircraft_show(&sky, false, 1000.0, &shown);
	const float width = 1280.0f;
	const float height = 720.0f;
	Camera camera = { .lat = 20.0f * APP_DEGREES, .lon = -40.0f * APP_DEGREES, .altitude = 0.5f };
	camera_update(&camera, width / height);
	AircraftSpot spots[AIRCRAFT_SPOTS_MAX];
	count = aircraft_spots(&shown, &camera, 0.0f, width, height, spots, AIRCRAFT_SPOTS_MAX);
	check("aircraft: those on the ground aren't shown, nor one on the Earth's far side",
		shown.count == 4 && count == 3);
	check("aircraft: the one the camera looks at is at the frame's middle, and first",
		count == 3 && shown.list[spots[0].index].id == 1 && spots[0].away < 1.0f &&
		near(spots[0].x, width / 2.0f, 1.0f) && near(spots[0].y, height / 2.0f, 1.0f));
	check("aircraft: one to the east is right of the middle, one to the north over it, the nearer first",
		count == 3 && shown.list[spots[1].index].id == 2 && spots[1].x > width / 2.0f + 20.0f &&
		near(spots[1].y, height / 2.0f, 3.0f) && shown.list[spots[2].index].id == 3 &&
		spots[2].y < height / 2.0f - 20.0f && spots[1].away < spots[2].away);
	check("aircraft: only as many are given as there is room for, the nearest",
		aircraft_spots(&shown, &camera, 0.0f, width, height, spots, 1) == 1 && shown.list[spots[0].index].id == 1);
	check("aircraft: one unheard for longer than it is believed isn't given",
		aircraft_spots(&shown, &camera, (float)AIRCRAFT_BELIEVED_S + 1.0f, width, height, spots, 4) == 0);

	check("aircraft: their pictures are small from far out and larger from near, and never grow with height",
		near(aircraft_least_px(2.0f), 4.0f, 0.01f) && near(aircraft_least_px(0.01f), 9.0f, 0.01f) &&
		aircraft_least_px(0.2f) > aircraft_least_px(0.6f) && aircraft_least_px(0.2f) < 9.0f);
	float constants[AIRCRAFT_VERTEX_CONSTANTS];
	aircraft_vertex_constants(&camera, 12.5f, width, height, 0.0f, constants);
	check("aircraft: the shader is told the moment, the frame's size and how long one is believed",
		constants[19] == 12.5f && constants[24] == 640.0f && constants[25] == 360.0f &&
		constants[23] == (float)AIRCRAFT_BELIEVED_S && constants[26] == aircraft_least_px(camera.height) &&
		memcmp(constants, camera.ground_projection.m, 16 * sizeof(float)) == 0);

	char text[AIRCRAFT_TEXT_MAX];
	Aircraft named = { .id = 0x7C6B2F, .altitude_m = 10972.8f, .speed_ms = 250.0f, .track = 90.0f * APP_DEGREES };
	aircraft_name(&named, text);
	const bool by_address = strcmp(text, "7C6B2F") == 0;
	memcpy(named.mark, "VH-VKA", 7);
	aircraft_name(&named, text);
	const bool by_mark = strcmp(text, "VH-VKA") == 0;
	memcpy(named.call, "JST501", 7);
	memcpy(named.type, "B788", 5);
	aircraft_name(&named, text);
	check("aircraft: one is named by its flight, else its registration, else its address",
		by_address && by_mark && strcmp(text, "JST501") == 0);
	aircraft_describe(&named, text);
	check("aircraft: what is written of one is its flight, type, registration, height, speed and way",
		strcmp(text, "JST501  B788  VH-VKA  36000 ft (11.0 km)  900 km/h  090\xC2\xB0") == 0);
}

// The cameras (src/cams.h): each server's list read from a text made up in its shape, the marks, which of them
// are near the frame's middle, and the sums that fit a picture into its box.
static void check_cams(void)
{
	Cams cams;
	check("cams: a table is made", cams_create(&cams, 64, 8192));
	static const char qld[] =
		"{\"type\":\"FeatureCollection\",\"features\":["
		"{\"type\":\"Feature\",\"geometry\":{\"type\":\"Point\",\"crs\":{\"type\":\"name\"},"
		"\"coordinates\":[153.01,-27.55]},\"properties\":{\"id\":1,\"description\":\"Testville - Main Rd - North\","
		"\"direction\":\"North\",\"image_url\":\"https://cameras.example.test/Metro/testville.jpg\","
		"\"image_sourced_from\":null}},"
		"{\"type\":\"Feature\",\"geometry\":{\"type\":\"Point\",\"coordinates\":[146.8,-19.3]},"
		"\"properties\":{\"id\":2,\"description\":\"A camera with no picture\",\"image_url\":null}},"
		"{\"type\":\"Feature\",\"geometry\":{\"type\":\"Point\",\"coordinates\":[0,0]},"
		"\"properties\":{\"id\":3,\"description\":\"A camera with no place\",\"image_url\":\"https://x.test/a.jpg\"}}"
		"],\"published\":\"2026-12-24\",\"rights\":{\"owner\":\"made up\"}}";
	uint32_t added = cams_read(&cams, CAMS_QLD, qld, sizeof qld - 1);
	check("cams: Queensland's list gives the camera that has a place and a picture, and not the two that lack one",
		added == 1 && cams.count == 1 && strcmp(cams_name(&cams, &cams.list[0]), "Testville - Main Rd - North") == 0 &&
		strcmp(cams_still(&cams, &cams.list[0]), "https://cameras.example.test/Metro/testville.jpg") == 0 &&
		cams_video(&cams, &cams.list[0])[0] == 0 && cams.list[0].source == CAMS_QLD &&
		near(cams.list[0].lat, -27.55f * APP_DEGREES, 1e-6f) && near(cams.list[0].lon, 153.01f * APP_DEGREES, 1e-6f));
	const Vec3 on_map = sphere_point(-27.55f * APP_DEGREES, 153.01f * APP_DEGREES);
	const float squashed_lat = (float)earth_sphere_latitude((double)(-27.55f * APP_DEGREES));
	const Vec3 on_tiles = sphere_point(squashed_lat, 153.01f * APP_DEGREES);
	check("cams: a camera is on a map's sphere at its place, and on the sphere under Google's tiles at that one's",
		added == 1 && near(cams.list[0].at[0], on_map.x, 1e-6f) && near(cams.list[0].at[1], on_map.y, 1e-6f) &&
		near(cams.list[0].at[2], on_map.z, 1e-6f) && near(cams.list[0].squashed[0], on_tiles.x, 1e-6f) &&
		near(cams.list[0].squashed[1], on_tiles.y, 1e-6f) && near(cams.list[0].squashed[2], on_tiles.z, 1e-6f) &&
		fabsf(cams.list[0].squashed[1] - cams.list[0].at[1]) > 1e-4f);

	static const char nsw[] =
		"{\"type\":\"FeatureCollection\",\"rights\":{\"copyright\":\"made up\"},\"features\":["
		"{\"type\":\"Feature\",\"id\":\"0-1\",\"geometry\":{\"type\":\"Point\",\"coordinates\":[151.1,-34.0]},"
		"\"properties\":{\"region\":\"SYD\",\"title\":\"5 Ways (Test)\",\"view\":\"Looking west.\",\"direction\":\"W\","
		"\"href\":\"https://webcams.example.test/cameras/5_ways.jpeg\"}},"
		"{\"type\":\"Feature\",\"id\":\"0-2\",\"geometry\":{\"type\":\"Point\",\"coordinates\":[150.2,-33.6]},"
		"\"properties\":{\"title\":\"A lookout's photograph\",\"href\":\"https://webcams.example.test/victoriapass_16.jpg\"}}"
		"]}";
	added = cams_read(&cams, CAMS_NSW, nsw, sizeof nsw - 1);
	check("cams: New South Wales's list gives its camera, and not the photograph it lists among them",
		added == 1 && cams.count == 2 && strcmp(cams_name(&cams, &cams.list[1]), "5 Ways (Test)") == 0 &&
		strcmp(cams_still(&cams, &cams.list[1]), "https://webcams.example.test/cameras/5_ways.jpeg") == 0);

	static const char maritime[] =
		"{ \"type\" : \"FeatureCollection\", \"name\" : \"Maritime_Web_Camera\", \"features\" : [ { \"type\" : \"Feature\","
		" \"geometry\" : { \"type\" : \"Point\", \"coordinates\" : [ 149.92, -36.89 ] }, \"properties\" : {"
		" \"LOCATION\" : \"Test Bay\", \"LINK\" : \"https://example.test/web-cameras/testbay.html\","
		" \"WEB_CAMERA_ID\" : 1, \"LIVE_FEED\" : \"https://widget.example.test/video/3d3a9ea9\" } } ] }";
	added = cams_read(&cams, CAMS_NSW_MARITIME, maritime, sizeof maritime - 1);
	check("cams: the waterways' list gives a camera whose stream is on a page, and no still",
		added == 1 && cams.count == 3 && cams.list[2].page == 1 && cams.list[2].still == 0 &&
		strcmp(cams_video(&cams, &cams.list[2]), "https://widget.example.test/video/3d3a9ea9") == 0 &&
		strcmp(cams_name(&cams, &cams.list[2]), "Test Bay") == 0);
	static const char page[] =
		"<html><body><video id=\"v\" controls><source type=\"application/x-mpegURL\" "
		"src=\"https://d1.example.test/cw/testbaycamera.stream/playlist.m3u8\"></video>"
		"<script>var other = 'not an address.m3u8';</script></body></html>";
	char address[CAMS_URL_MAX];
	check("cams: a page's stream is the first address in it that ends as a playlist's does",
		cams_page_stream(page, sizeof page - 1, address, sizeof address) &&
		strcmp(address, "https://d1.example.test/cw/testbaycamera.stream/playlist.m3u8") == 0 &&
		!cams_page_stream("<html>no stream here</html>", 27, address, sizeof address) && address[0] == 0 &&
		!cams_page_stream(page, sizeof page - 1, address, 20) && !cams_page_stream(page, 120, address, sizeof address));

	static const char iowa[] =
		"{\"type\":\"FeatureCollection\",\"features\":[{\"type\":\"Feature\",\"id\":1,\"geometry\":{\"type\":\"Point\","
		"\"coordinates\":[-96.42,42.49]},\"properties\":{\"Desc_\":\"TC - I-29 @ MM 1.0 (Test Blvd)\","
		"\"ImageURL\":\"https://snap.example.test/PUBLIC/tctv11hd.jpeg\","
		"\"VideoURL\":\"https://video.example.test/hls/tc/tctv11lb/playlist.m3u8\",\"latitude\":42.49}},"
		"{\"type\":\"Feature\",\"id\":2,\"geometry\":{\"type\":\"Point\",\"coordinates\":[-93.6,41.6]},"
		"\"properties\":{\"Desc_\":\"TC - A still only\",\"ImageURL\":\"https://snap.example.test/PUBLIC/b.jpeg\","
		"\"VideoURL\":null}}]}";
	added = cams_read(&cams, CAMS_IOWA, iowa, sizeof iowa - 1);
	check("cams: Iowa's list gives a camera with a still and a stream, and one with a still alone",
		added == 2 && cams.count == 5 && cams.list[3].page == 0 &&
		strcmp(cams_video(&cams, &cams.list[3]), "https://video.example.test/hls/tc/tctv11lb/playlist.m3u8") == 0 &&
		strcmp(cams_still(&cams, &cams.list[3]), "https://snap.example.test/PUBLIC/tctv11hd.jpeg") == 0 &&
		cams.list[4].video == 0 && cams.list[4].still != 0);

	static const char finland[] =
		"{ \"type\" : \"FeatureCollection\", \"features\" : [ { \"type\" : \"Feature\", \"id\" : \"C01503\","
		" \"geometry\" : { \"type\" : \"Point\", \"coordinates\" : [ 23.99, 60.05, 0.0 ] }, \"properties\" : {"
		" \"id\" : \"C01503\", \"name\" : \"kt51_Testi_Koe\", \"collectionStatus\" : \"GATHERING\", \"presets\" : ["
		" { \"id\" : \"C0150301\", \"inCollection\" : false }, { \"id\" : \"C0150302\", \"inCollection\" : true } ],"
		" \"state\" : null } }, { \"type\" : \"Feature\", \"id\" : \"C01504\", \"geometry\" : { \"type\" : \"Point\","
		" \"coordinates\" : [ 24.2, 60.5, 0.0 ] }, \"properties\" : { \"name\" : \"vt2_Ei\", \"presets\" : [ ] } },"
		" { \"type\" : \"Feature\", \"geometry\" : { \"type\" : \"Point\", \"coordinates\" : [ 25.0, 61.0, 0.0 ] },"
		" \"properties\" : { \"name\" : \"vt3_Paha\", \"presets\" : [ { \"id\" : \"C1/../x\","
		" \"inCollection\" : true } ] } } ] }";
	added = cams_read(&cams, CAMS_FINLAND, finland, sizeof finland - 1);
	check("cams: Finland's list gives a station by the first of its cameras in use, its name with spaces; none "
		"for a station with no camera, nor for an id that isn't letters and digits",
		added == 1 && cams.count == 6 && strcmp(cams_name(&cams, &cams.list[5]), "kt51 Testi Koe") == 0 &&
		strcmp(cams_still(&cams, &cams.list[5]), "https://weathercam.digitraffic.fi/C0150302.jpg") == 0);

	static const char london[] =
		"[{\"$type\":\"Place\",\"id\":\"JamCams_1\",\"commonName\":\"A1 Test Rd\",\"placeType\":\"JamCam\","
		"\"additionalProperties\":[{\"category\":\"payload\",\"key\":\"available\",\"value\":\"true\"},"
		"{\"category\":\"payload\",\"key\":\"imageUrl\",\"value\":\"https://s3.example.test/jamcams/00001.jpg\"},"
		"{\"category\":\"payload\",\"key\":\"videoUrl\",\"value\":\"https://s3.example.test/jamcams/00001.mp4\"}],"
		"\"children\":[],\"lat\":51.6,\"lon\":-0.016},"
		"{\"$type\":\"Place\",\"commonName\":\"One that is off\",\"additionalProperties\":["
		"{\"key\":\"available\",\"value\":\"false\"},{\"key\":\"imageUrl\",\"value\":\"https://s3.example.test/2.jpg\"}],"
		"\"lat\":51.5,\"lon\":-0.1}]";
	added = cams_read(&cams, CAMS_LONDON, london, sizeof london - 1);
	check("cams: London's list gives the camera that is available, its picture from among its properties",
		added == 1 && cams.count == 7 && strcmp(cams_name(&cams, &cams.list[6]), "A1 Test Rd") == 0 &&
		strcmp(cams_still(&cams, &cams.list[6]), "https://s3.example.test/jamcams/00001.jpg") == 0 &&
		cams.list[6].video == 0 && near(cams.list[6].lon, -0.016f * APP_DEGREES, 1e-6f));

	static const char caltrans[] =
		"{ \"data\": [ { \"cctv\": { \"index\": \"1\", \"location\": { \"district\": \"7\", \"locationName\": "
		"\"I-1 : (1) Test Off Ramp\", \"longitude\": \"-118.22\", \"latitude\": \"34.08\", \"direction\": \"South\" },"
		" \"inService\": \"true\", \"imageData\": { \"imageDescription\": \"\", \"streamingVideoURL\": "
		"\"https:\\/\\/wz.example.test\\/D7\\/CCTV-1.stream\\/playlist.m3u8\", \"static\": { "
		"\"currentImageUpdateFrequency\": \"2\", \"currentImageURL\": "
		"\"https:\\/\\/cw.example.test\\/data\\/d7\\/cctv\\/image\\/i1\\/i1.jpg\" } } } },"
		" { \"cctv\": { \"location\": { \"locationName\": \"One out of service\", \"longitude\": \"-118.3\","
		" \"latitude\": \"34.1\" }, \"inService\": \"false\", \"imageData\": { \"streamingVideoURL\": \"\", \"static\": {"
		" \"currentImageURL\": \"https:\\/\\/cw.example.test\\/b.jpg\" } } } },"
		" { \"cctv\": { \"location\": { \"locationName\": \"One with a still alone\", \"longitude\": \"-118.4\","
		" \"latitude\": \"34.2\" }, \"inService\": \"true\", \"imageData\": { \"streamingVideoURL\": \"\", \"static\": {"
		" \"currentImageURL\": \"https:\\/\\/cw.example.test\\/c.jpg\" } } } } ] }";
	added = cams_read(&cams, CAMS_CALTRANS, caltrans, sizeof caltrans - 1);
	check("cams: California's list gives the cameras in service, their numbers read from text and their "
		"addresses with the slashes as they are",
		added == 2 && cams.count == 9 && near(cams.list[7].lat, 34.08f * APP_DEGREES, 1e-6f) &&
		near(cams.list[7].lon, -118.22f * APP_DEGREES, 1e-6f) &&
		strcmp(cams_video(&cams, &cams.list[7]), "https://wz.example.test/D7/CCTV-1.stream/playlist.m3u8") == 0 &&
		strcmp(cams_still(&cams, &cams.list[7]), "https://cw.example.test/data/d7/cctv/image/i1/i1.jpg") == 0 &&
		cams.list[8].video == 0 && strcmp(cams_name(&cams, &cams.list[8]), "One with a still alone") == 0);

	static const char hong_kong[] =
		"<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<image-list>\n\t<image>\n\t\t<key>T001F</key>\n"
		"\t\t<region>Test Island</region>\n\t\t<description>Test Road near Fish &amp; Chip Market [T001F]</description>\n"
		"\t\t<easting>833549</easting>\n\t\t<latitude>22.24845</latitude>\n\t\t<longitude>114.1505</longitude>\n"
		"\t\t<url>https://cctv.example.test/T001F.JPG</url>\n\t</image>\n\t<image>\n\t\t<key>T002F</key>\n"
		"\t\t<description>One with no place</description>\n\t\t<url>https://cctv.example.test/T002F.JPG</url>\n"
		"\t</image>\n\t<image>\n\t\t<description>One cut off</description>\n\t\t<latitude>22.3</latit";
	added = cams_read(&cams, CAMS_HONG_KONG, hong_kong, sizeof hong_kong - 1);
	check("cams: Hong Kong's list, which is XML, gives the camera that is whole, an ampersand as one",
		added == 1 && cams.count == 10 &&
		strcmp(cams_name(&cams, &cams.list[9]), "Test Road near Fish & Chip Market [T001F]") == 0 &&
		strcmp(cams_still(&cams, &cams.list[9]), "https://cctv.example.test/T001F.JPG") == 0 &&
		near(cams.list[9].lat, 22.24845f * APP_DEGREES, 1e-6f) && near(cams.list[9].lon, 114.1505f * APP_DEGREES, 1e-6f));

	static const char bc[] =
		"\xEF\xBB\xBF\"id\",\"cam_group\",\"camName\",\"links_camDetailsPage\",\"links_imageURL\",\"highway_number\","
		"\"caption\",\"credit\",\"region_name\",\"orientation\",\"latitude\",\"longitude\",\"elevation\"\r\n"
		"\"999\",\"998\",\"Test Bypass - SE\",\"https://www.example.test/cameras/999\","
		"\"https://www.example.test/images/999.jpg\",\"7\",\"Highway 7, near \"\"River\"\" Road, looking southeast.\",\"\","
		"\"Lower Mainland\",\"SE\",\"49.211874\",\"-122.602518\",\"15\"\r\n"
		"\"1000\",\"998\",\"One with no place\",\"\",\"https://www.example.test/images/1000.jpg\",\"7\",\"\",\"\",\"\",\"\","
		"\"\",\"\",\"\"\r\n"
		"\"1001\",\"short row\"\r\n";
	added = cams_read(&cams, CAMS_BC, bc, sizeof bc - 1);
	check("cams: British Columbia's list, a table with its columns named, gives the camera that has a place, "
		"a comma and a quote inside a field read as they are meant",
		added == 1 && cams.count == 11 && strcmp(cams_name(&cams, &cams.list[10]), "Test Bypass - SE") == 0 &&
		strcmp(cams_still(&cams, &cams.list[10]), "https://www.example.test/images/999.jpg") == 0 &&
		near(cams.list[10].lat, 49.211874f * APP_DEGREES, 1e-6f) &&
		near(cams.list[10].lon, -122.602518f * APP_DEGREES, 1e-6f));
	check("cams: a text that is no list gives no camera, whoever's it is said to be",
		cams_read(&cams, CAMS_QLD, "<html>Service unavailable</html>", 32) == 0 &&
		cams_read(&cams, CAMS_LONDON, "{\"message\":\"no\"}", 16) == 0 && cams_read(&cams, CAMS_QLD, qld, 200) == 0 &&
		cams_read(&cams, CAMS_BC, "\"a\",\"b\"\r\n\"1\",\"2\"\r\n", 18) == 0 &&
		cams_read(&cams, CAMS_HONG_KONG, "<image-list></image-list>", 25) == 0 &&
		cams_read(&cams, CAMS_CALTRANS, "{\"data\":7}", 10) == 0 && cams.count == 11);

	// A table that fills takes no more, and loses nothing it had.
	Cams small;
	check("cams: a small table is made", cams_create(&small, 2, 200));
	check("cams: a table with room for two cameras takes two of another's, and one with no room for a name none",
		cams_append(&small, &cams) == 2 && small.count == 2 &&
		strcmp(cams_name(&small, &small.list[1]), "5 Ways (Test)") == 0 &&
		strcmp(cams_still(&small, &small.list[0]), cams_still(&cams, &cams.list[0])) == 0 &&
		cams_read(&small, CAMS_IOWA, iowa, sizeof iowa - 1) == 0 && small.count == 2);
	cams_free(&small);
	check("cams: a table with too little text for a camera's addresses takes none of it",
		cams_create(&small, 8, 40) && cams_read(&small, CAMS_QLD, qld, sizeof qld - 1) == 0 && small.count == 0 &&
		small.text_used == 1);
	cams_free(&small);

	// Every source has its lists' addresses, California twelve of them and Washington two.
	bool addresses = true;
	uint32_t lists = 0;
	for (uint32_t source = 0; source < CAMS_SOURCES; source++) {
		const CamsSourceInfo *const info = cams_source((CamsSource)source);
		addresses = addresses && info && info->name[0] && info->credit[0] && info->every_s >= 15;
		for (uint32_t list = 0; info && list < info->lists; list++, lists++)
			addresses = addresses && cams_list_address((CamsSource)source, list, address, sizeof address) &&
				strncmp(address, "https://", 8) == 0;
		addresses = addresses && info && !cams_list_address((CamsSource)source, info->lists, address, sizeof address);
	}
	check("cams: every source has a name, a line of credit and its lists' addresses, 28 lists in all",
		addresses && lists == 28 && cams_list_address(CAMS_CALTRANS, 6, address, sizeof address) &&
		strcmp(address, "https://cwwp2.dot.ca.gov/data/d7/cctv/cctvStatusD07.json") == 0 &&
		cams_list_address(CAMS_CALTRANS, 11, address, sizeof address) && strstr(address, "/d12/cctv/cctvStatusD12.json") &&
		!cams_list_address(CAMS_QLD, 0, address, 10) && !cams_source(CAMS_SOURCES));

	// The lists added later, each as its server sends it, in a table of their own.
	Cams more;
	check("cams: a table for the later lists is made", cams_create(&more, 32, 8192));
	static const char washington[] =
		"{\"type\":\"FeatureCollection\",\"features\":["
		"{\"type\":\"Feature\",\"id\":1,\"geometry\":{\"type\":\"Point\",\"coordinates\":[-122.33,47.61]},"
		"\"properties\":{\"CameraTitle\":\"Test Pass at MP 52: Summit\","
		"\"ImageURL\":\"https://images.example.test/090vc05200.jpg\"}},"
		"{\"type\":\"Feature\",\"id\":2,\"geometry\":{\"type\":\"Point\",\"coordinates\":[-122.67,45.62]},"
		"\"properties\":{\"CameraTitle\":\"One of Oregon's by the border\","
		"\"ImageURL\":\"https://tripcheck.com/RoadCams/cams/test_pid9.jpg\"}},"
		"{\"type\":\"Feature\",\"id\":3,\"geometry\":{\"type\":\"Point\",\"coordinates\":[-120.5,47.0]},"
		"\"properties\":{\"CameraTitle\":\"A camera with no picture\",\"ImageURL\":null}}"
		"],\"exceededTransferLimit\":true}";
	added = cams_read(&more, CAMS_WASHINGTON, washington, sizeof washington - 1);
	check("cams: Washington's list gives its own camera, and not the one of Oregon's nor the one with no picture",
		added == 1 && more.count == 1 && strcmp(cams_name(&more, &more.list[0]), "Test Pass at MP 52: Summit") == 0 &&
		strcmp(cams_still(&more, &more.list[0]), "https://images.example.test/090vc05200.jpg") == 0 &&
		more.list[0].source == CAMS_WASHINGTON && near(more.list[0].lat, 47.61f * APP_DEGREES, 1e-6f));
	static const char oregon[] =
		"{\"displayFieldName\":\"\",\"geometryType\":\"esriGeometryPoint\",\"features\":["
		"{\"attributes\":{\"cameraId\":1,\"title\":\"Test Summit\",\"latitude\":44.05,\"longitude\":-121.31,"
		"\"filename\":\"Test Summit_pid1.jpg\",\"updateTime\":\"2026-12-25T01:00:00\"},"
		"\"geometry\":{\"x\":-13504000,\"y\":5474000}},"
		"{\"attributes\":{\"cameraId\":2,\"title\":\"No file\",\"latitude\":45.0,\"longitude\":-122.0,\"filename\":\"\"}},"
		"{\"attributes\":{\"cameraId\":3,\"title\":\"No place\",\"filename\":\"a.jpg\"}}]}";
	added = cams_read(&more, CAMS_OREGON, oregon, sizeof oregon - 1);
	check("cams: Oregon's list gives the camera that has a place and a file, a blank in the file's name written as "
		"an address takes it",
		added == 1 && more.count == 2 && strcmp(cams_name(&more, &more.list[1]), "Test Summit") == 0 &&
		strcmp(cams_still(&more, &more.list[1]), "https://tripcheck.com/RoadCams/cams/Test%20Summit_pid1.jpg") == 0 &&
		near(more.list[1].lon, -121.31f * APP_DEGREES, 1e-6f));
	static const char usgs[] =
		"[{\"camId\":\"TEST_River_at_Testville\",\"camName\":\"Test R at Testville\","
		"\"camDesc\":\"Test River at Testville, looking upstream\",\"lat\":\"44.5\",\"lng\":\"-110.2\","
		"\"smallDir\":\"https://images.example.test/small/\",\"hideCam\":false,\"enabled\":true},"
		"{\"camId\":\"HIDDEN_cam\",\"camDesc\":\"Hidden\",\"lat\":\"40.0\",\"lng\":\"-100.0\","
		"\"smallDir\":\"https://images.example.test/small/\",\"hideCam\":true},"
		"{\"camId\":\"Other\",\"camDesc\":\"\",\"camName\":\"Named by its other name\",\"lat\":\"41.0\",\"lng\":\"-101.0\","
		"\"smallDir\":\"https://images.example.test/other/\",\"hideCam\":false},"
		"{\"camId\":\"bad\",\"camDesc\":\"Its folder is no address\",\"lat\":\"42.0\",\"lng\":\"-102.0\","
		"\"smallDir\":\"/small/\",\"hideCam\":false},"
		"{\"camId\":\"none\",\"camDesc\":\"It has no folder\",\"lat\":\"43.0\",\"lng\":\"-103.0\",\"hideCam\":false}]";
	added = cams_read(&more, CAMS_USGS, usgs, sizeof usgs - 1);
	check("cams: the rivers' list gives each camera that isn't hidden and has a folder, its newest picture named "
		"after it, numbers read out of quotes",
		added == 2 && more.count == 4 &&
		strcmp(cams_name(&more, &more.list[2]), "Test River at Testville, looking upstream") == 0 &&
		strcmp(cams_still(&more, &more.list[2]),
			"https://images.example.test/small/TEST_River_at_Testville_newest.jpg") == 0 &&
		near(more.list[2].lat, 44.5f * APP_DEGREES, 1e-6f) && near(more.list[2].lon, -110.2f * APP_DEGREES, 1e-6f) &&
		strcmp(cams_name(&more, &more.list[3]), "Named by its other name") == 0 &&
		strcmp(cams_still(&more, &more.list[3]), "https://images.example.test/other/Other_newest.jpg") == 0);
	static const char surrey[] =
		"{\"type\":\"FeatureCollection\",\"features\":["
		"{\"type\":\"Feature\",\"geometry\":{\"type\":\"Point\",\"coordinates\":[-122.85,49.19]},"
		"\"properties\":{\"LOCATION\":\"Test Blvd and 1 Ave\",\"IMAGE\":\"https://cameras.example.test/t1.jpg\"}},"
		"{\"type\":\"Feature\",\"geometry\":{\"type\":\"Point\",\"coordinates\":[-122.80,49.10]},"
		"\"properties\":{\"LOCATION\":\"No picture here\",\"IMAGE\":null}},"
		"{\"type\":\"Feature\",\"geometry\":null,"
		"\"properties\":{\"LOCATION\":\"No place\",\"IMAGE\":\"https://cameras.example.test/t2.jpg\"}}]}";
	added = cams_read(&more, CAMS_SURREY, surrey, sizeof surrey - 1);
	check("cams: Surrey's list gives the camera that has a place and a picture",
		added == 1 && more.count == 5 && strcmp(cams_name(&more, &more.list[4]), "Test Blvd and 1 Ave") == 0 &&
		strcmp(cams_still(&more, &more.list[4]), "https://cameras.example.test/t1.jpg") == 0);
	static const char iceland[] =
		"[{\"Maelist_nr\":12,\"Myndavel\":\"Testheidi 1\",\"Slod\":\"https://www.example.test/vefmyndavelar/t_1.jpg\","
		"\"Breidd\":64.1,\"Lengd\":-21.3},"
		"{\"Maelist_nr\":12,\"Myndavel\":\"Testheidi 2\",\"Slod\":\"https://www.example.test/vefmyndavelar/t_2.jpg\","
		"\"Breidd\":64.1,\"Lengd\":-21.3},"
		"{\"Maelist_nr\":12,\"Myndavel\":\"Testheidi 3\",\"Slod\":\"https://www.example.test/vefmyndavelar/t_3.jpg\","
		"\"Breidd\":64.1,\"Lengd\":-21.3},"
		"{\"Maelist_nr\":40,\"Myndavel\":\"Prufufjall 1\",\"Slod\":\"\",\"Breidd\":65.5,\"Lengd\":-18.0},"
		"{\"Maelist_nr\":40,\"Myndavel\":\"Prufufjall 2\",\"Slod\":\"https://www.example.test/vefmyndavelar/p_2.jpg\","
		"\"Breidd\":65.5,\"Lengd\":-18.0}]";
	added = cams_read(&more, CAMS_ICELAND, iceland, sizeof iceland - 1);
	check("cams: Iceland's list gives a station once, by the first of its views that has a picture",
		added == 2 && more.count == 7 && strcmp(cams_name(&more, &more.list[5]), "Testheidi 1") == 0 &&
		strcmp(cams_name(&more, &more.list[6]), "Prufufjall 2") == 0 &&
		strcmp(cams_still(&more, &more.list[6]), "https://www.example.test/vefmyndavelar/p_2.jpg") == 0 &&
		near(more.list[6].lat, 65.5f * APP_DEGREES, 1e-6f) && near(more.list[6].lon, -18.0f * APP_DEGREES, 1e-6f));
	static const char buoys[] =
		"[{\"id\":\"41001\",\"name\":\"Test Buoy East of the Cape\",\"lat\":34.7,\"lng\":-72.2,"
		"\"img\":\"W05A_2026_12_25_0110.jpg\",\"width\":2880,\"height\":300},"
		"{\"id\":\"42002\",\"name\":\"A buoy with no camera\",\"lat\":26.0,\"lng\":-93.6,\"img\":null},"
		"{\"id\":\"4 1003&x=1\",\"name\":\"An id that is no id\",\"lat\":30.0,\"lng\":-80.0,\"img\":\"x.jpg\"}]";
	added = cams_read(&more, CAMS_BUOYS, buoys, sizeof buoys - 1);
	check("cams: the buoys' list gives the buoy that has a camera, its picture asked for by its id, and none "
		"whose id is more than letters and digits",
		added == 1 && more.count == 8 && strcmp(cams_name(&more, &more.list[7]), "Test Buoy East of the Cape") == 0 &&
		strcmp(cams_still(&more, &more.list[7]), "https://www.ndbc.noaa.gov/buoycam.php?station=41001") == 0 &&
		more.list[7].source == CAMS_BUOYS);
	check("cams: a text that is none of the later lists gives no camera",
		cams_read(&more, CAMS_OREGON, "{\"error\":{\"code\":500}}", 22) == 0 &&
		cams_read(&more, CAMS_USGS, "{\"message\":\"Forbidden\"}", 23) == 0 &&
		cams_read(&more, CAMS_ICELAND, "<html></html>", 13) == 0 && cams_read(&more, CAMS_BUOYS, "[]", 2) == 0 &&
		cams_read(&more, CAMS_WASHINGTON, washington, 120) == 0 && more.count == 8);
	cams_free(&more);
	check("cams: Washington's second list starts after the first's thousand cameras",
		cams_list_address(CAMS_WASHINGTON, 0, address, sizeof address) && strstr(address, "resultOffset=0&") &&
		cams_list_address(CAMS_WASHINGTON, 1, address, sizeof address) && strstr(address, "resultOffset=1000&") &&
		!cams_list_address(CAMS_WASHINGTON, 2, address, sizeof address));
	// A buoy's picture is six views side by side, of which the first is shown; a camera's own picture is whole.
	check("cams: of a strip of views the first is kept, and a picture that is no strip is kept whole",
		cams_view_width(2880, 300) == 480 && cams_view_width(1280, 720) == 1280 && cams_view_width(1920, 1080) == 1920 &&
		cams_view_width(1000, 200) == 320 && cams_view_width(1199, 300) == 1199 && cams_view_width(640, 0) == 640 &&
		cams_view_width(1800, 400) == 640);

	static const uint8_t jpeg[4] = { 0xFF, 0xD8, 0xFF, 0xE0 };
	static const uint8_t png[4] = { 0x89, 'P', 'N', 'G' };
	check("cams: a JPEG and a PNG are pictures, and a page that says there is none isn't",
		cams_is_picture(jpeg, 4) && cams_is_picture(png, 4) && !cams_is_picture((const uint8_t *)"<html>", 6) &&
		!cams_is_picture(jpeg, 3));

	// The marks.
	check("cams: all of the cameras are drawn from near, a twentieth from an Earth's radius out, fewer the higher",
		cams_share(0.001f) == 1.0f && cams_share(0.078f) == 1.0f && near(cams_share(1.0f), 0.05f, 1e-5f) &&
		near(cams_share(5.0f), 0.05f, 1e-5f) && cams_share(0.3f) < cams_share(0.15f) && cams_share(0.3f) > 0.05f);
	check("cams: a mark is 9 pixels by half from near and 4 from far out",
		near(cams_least_px(0.001f), 9.0f, 1e-4f) && near(cams_least_px(2.0f), 4.0f, 1e-4f) &&
		cams_least_px(0.2f) < cams_least_px(0.1f));
	float vertices[4 * AIRCRAFT_VERTEX_FLOATS];
	cams_vertices(&cams.list[0], false, vertices);
	bool corners = true;
	for (uint32_t corner = 0; corner < 4; corner++) {
		const float *const vertex = vertices + corner * AIRCRAFT_VERTEX_FLOATS;
		corners = corners && vertex[0] == cams.list[0].at[0] && vertex[1] == cams.list[0].at[1] &&
			vertex[2] == cams.list[0].at[2] && vertex[6] > 0.0f && vertex[6] < 1e-5f &&
			vertex[7] == -(float)cams.list[0].rank / 65536.0f && vertex[7] <= 0.0f && vertex[7] > -1.0f &&
			vertex[8] == (corner & 1 ? 1.0f : -1.0f) && vertex[9] == (corner & 2 ? 1.0f : -1.0f);
	}
	// Its way is north there, and so slow that it stands still: a millimetre in a week.
	const float way = sqrtf(vertices[3] * vertices[3] + vertices[4] * vertices[4] + vertices[5] * vertices[5]);
	const float out = vertices[3] * vertices[0] + vertices[4] * vertices[1] + vertices[5] * vertices[2];
	check("cams: a mark's four corners are at its camera's place, a little over the ground, its time its rank, and "
		"it faces north and stands still", corners && way > 0.0f && way < 2e-9f && fabsf(out) < 1e-14f &&
		vertices[4] > 0.0f);
	cams_vertices(&cams.list[0], true, vertices);
	check("cams: under Google's tiles a mark is on that sphere", vertices[1] == cams.list[0].squashed[1]);

	// Which marks are near the frame's middle: a view from 300 km over the first camera.
	const float width = 1280.0f;
	const float height = 720.0f;
	Camera camera = { .lat = -27.55f * APP_DEGREES, .lon = 153.01f * APP_DEGREES, .altitude = 0.047f };
	camera_update(&camera, width / height);
	CamsSpot spots[CAMS_SPOTS_MAX];
	uint32_t found = cams_spots(&cams, cams.count, &camera, false, width, height, 300.0f, spots, CAMS_SPOTS_MAX);
	check("cams: the camera the view looks at is at the frame's middle, and none on the Earth's far side is found",
		found == 1 && spots[0].index == 0 && spots[0].away < 1.0f && near(spots[0].x, width / 2.0f, 1.0f) &&
		near(spots[0].y, height / 2.0f, 1.0f));
	check("cams: only the cameras that have arrived are looked among, and only within the distance asked",
		cams_spots(&cams, 0, &camera, false, width, height, 300.0f, spots, CAMS_SPOTS_MAX) == 0);
	// From 3,000 km a third of them are drawn: of thirty cameras about a place, those whose rank is under that.
	static char grid[8192];
	size_t grid_used = (size_t)snprintf(grid, sizeof grid, "{\"features\":[");
	for (uint32_t i = 0; i < 30; i++)
		grid_used += (size_t)snprintf(grid + grid_used, sizeof grid - grid_used,
			"%s{\"geometry\":{\"coordinates\":[%.3f,%.3f]},\"properties\":{\"description\":\"Grid %u\","
			"\"image_url\":\"https://x.test/%u.jpg\"}}", i ? "," : "", 153.01 + 0.1 * (double)(i % 6) - 0.25,
			-27.55 + 0.1 * (double)(i / 6) - 0.2, (unsigned)i, (unsigned)i);
	grid_used += (size_t)snprintf(grid + grid_used, sizeof grid - grid_used, "]}");
	Cams about;
	check("cams: thirty cameras about a place are read", cams_create(&about, 64, 8192) &&
		cams_read(&about, CAMS_QLD, grid, grid_used) == 30);
	CamsSpot many[32];
	found = cams_spots(&about, about.count, &camera, false, width, height, 300.0f, many, 32);
	bool all_ordered = found == 30;
	for (uint32_t i = 1; i < found; i++)
		all_ordered = all_ordered && many[i].away >= many[i - 1].away;
	check("cams: from near all of them are found, the nearest the frame's middle first, and no more than "
		"there is room for, which are then the nearest", all_ordered &&
		cams_spots(&about, about.count, &camera, false, width, height, 300.0f, spots, CAMS_SPOTS_MAX) ==
		CAMS_SPOTS_MAX && spots[0].index == many[0].index && spots[5].away == many[5].away &&
		cams_spots(&about, 10, &camera, false, width, height, 300.0f, many, 32) == 10);
	camera.altitude = 0.47f;
	camera_update(&camera, width / height);
	uint32_t in_share = 0;
	for (uint32_t i = 0; i < about.count; i++)
		in_share += (float)about.list[i].rank / 65536.0f <= cams_share(camera.height);
	found = cams_spots(&about, about.count, &camera, false, width, height, 300.0f, many, 32);
	bool ordered = found == in_share;
	for (uint32_t i = 0; i < found; i++)
		ordered = ordered && (float)about.list[many[i].index].rank / 65536.0f <= cams_share(camera.height) &&
			(i == 0 || many[i].away >= many[i - 1].away);
	check("cams: from higher up only the share of them that is drawn is found, a third or so from 3,000 km",
		ordered && in_share >= 4 && in_share <= 16 &&
		cams_spots(&about, about.count, &camera, false, width, height, 0.0f, many, 32) == 0);
	cams_free(&about);
	float constants[AIRCRAFT_VERTEX_CONSTANTS];
	cams_vertex_constants(&camera, width, height, constants);
	check("cams: the marks' shader is told the share drawn, their size, and that they have none of their own",
		constants[16 + 3] == 0.0f && constants[16 + 7] == cams_share(camera.height) &&
		constants[16 + 10] == cams_least_px(camera.height) && constants[16 + 11] == 0.0f && constants[16 + 12] > 1.2f &&
		constants[16 + 8] == width / 2.0f);
	float colours[CAMS_PIXEL_CONSTANTS];
	float live[CAMS_PIXEL_CONSTANTS];
	cams_pixel_constants(0.5f, false, colours);
	cams_pixel_constants(0.5f, true, live);
	check("cams: a mark's colours are times how much of it shows, blue for stills and red for video",
		near(colours[3], 0.5f, 1e-6f) && live[0] > live[2] * 2.0f && near(live[3], 0.5f, 1e-6f) &&
		near(colours[7], 0.5f, 1e-6f) && colours[11] < 0.5f && colours[2] > colours[0] && colours[4] > 0.4f);

	// A picture in its box.
	float fit_width = 0.0f;
	float fit_height = 0.0f;
	cams_fit(320, 256, 384.0f, 216.0f, &fit_width, &fit_height);
	const bool narrow = fit_width == 270.0f && fit_height == 216.0f;
	cams_fit(1280, 720, 384.0f, 216.0f, &fit_width, &fit_height);
	const bool same = fit_width == 384.0f && fit_height == 216.0f;
	cams_fit(0, 0, 384.0f, 216.0f, &fit_width, &fit_height);
	check("cams: a picture is fitted whole into its box, its shape kept, and no picture has no size",
		narrow && same && fit_width == 0.0f && fit_height == 0.0f);
	check("cams: a picture larger than is kept is halved until it fits",
		cams_halvings(1280, 720) == 0 && cams_halvings(320, 256) == 0 && cams_halvings(1920, 1080) == 1 &&
		cams_halvings(2560, 1440) == 1 && cams_halvings(5388, 3592) == 3 && cams_halvings(1281, 100) == 1);
	cams_free(&cams);
}

// The traffic (src/traffic.h) on roads made up by hand: a main road east and west through the middle, a street
// north and south across it, a street driven one way, to the east, 80 m north of the main road, and a lane
// that ends.
static void traffic_window(MinimapWindow *window, double lat, double lon)
{
	static const struct {
		float from[2];
		float to[2];
		uint8_t kind;
		uint8_t oneway;
	} roads[] = {
		{ { 100.0f, 0.0f }, { 100.0f, -60.0f }, MINIMAP_LANE, 0 },
		{ { 0.0f, -200.0f }, { 0.0f, 0.0f }, MINIMAP_STREET, 0 },
		{ { 0.0f, 0.0f }, { 0.0f, 80.0f }, MINIMAP_STREET, 0 },
		{ { 0.0f, 80.0f }, { 0.0f, 200.0f }, MINIMAP_STREET, 0 },
		{ { -200.0f, 80.0f }, { 0.0f, 80.0f }, MINIMAP_STREET, 1 },
		{ { 0.0f, 80.0f }, { 200.0f, 80.0f }, MINIMAP_STREET, 1 },
		{ { -200.0f, 0.0f }, { -100.0f, 0.0f }, MINIMAP_MAIN, 0 },
		{ { -100.0f, 0.0f }, { 0.0f, 0.0f }, MINIMAP_MAIN, 0 },
		{ { 0.0f, 0.0f }, { 100.0f, 0.0f }, MINIMAP_MAIN, 0 },
		{ { 100.0f, 0.0f }, { 200.0f, 0.0f }, MINIMAP_MAIN, 0 },
	};
	memset(window, 0, sizeof *window);
	window->known = true;
	window->lat = lat;
	window->lon = lon;
	window->road_count = sizeof roads / sizeof roads[0];
	for (uint32_t i = 0; i < window->road_count; i++)
		window->roads[i] = (MinimapShown){ .from = { roads[i].from[0], roads[i].from[1] },
			.to = { roads[i].to[0], roads[i].to[1] }, .kind = roads[i].kind, .name = 0xFF, .oneway = roads[i].oneway };
}

// Ground that rises a metre in a hundred to the east; with a context, ground nobody knows.
static bool traffic_slope(void *context, float east, float north, float *metres)
{
	(void)north;
	*metres = east * 0.01f;
	return context == NULL;
}

// What a run of the traffic came to.
typedef struct {
	// The least two vehicles going the same way in one lane were apart, and the least any was from the car.
	float least_apart;
	float least_from_car;
	// And the least any two were apart, whichever way they went.
	float least_any;
	// The furthest any vehicle and any person was from a road's middle line.
	float most_off_road;
	float most_walker_off;
	// Vehicles seen in the middle of a piece: on the left of its line, on its right; going west on the street
	// driven east; and the most a vehicle's height was off its ground's.
	uint32_t on_left;
	uint32_t on_right;
	uint32_t wrong_way;
	float most_height_off;
	// Whether one stood behind the car; the most of each on the roads; and the sum of their speeds and how many.
	bool queued;
	uint32_t most_vehicles;
	uint32_t most_walkers;
	double speeds;
	uint32_t speeds_count;
	// Climbing east and falling west, as the ground does.
	uint32_t pitched_right;
	uint32_t pitched_wrong;
} TrafficRun;

static void traffic_run(Traffic *traffic, const TrafficAbout *about, float seconds, void *context, TrafficRun *run)
{
	const float step = 1.0f / 60.0f;
	for (float at = 0.0f; at < seconds; at += step) {
		traffic_step(traffic, about, step, traffic_slope, context);
		const uint32_t vehicles = traffic_vehicles(traffic);
		const uint32_t walkers = traffic_walkers(traffic);
		run->most_vehicles = vehicles > run->most_vehicles ? vehicles : run->most_vehicles;
		run->most_walkers = walkers > run->most_walkers ? walkers : run->most_walkers;
		for (uint32_t i = 0; i < TRAFFIC_VEHICLES_MAX; i++) {
			const TrafficVehicle *const one = &traffic->vehicles[i];
			if (!one->alive)
				continue;
			uint32_t edge_index = TRAFFIC_NONE;
			const float off = traffic_road_away(traffic, one->at[0], one->at[1], 50.0f, &edge_index);
			run->most_off_road = fmaxf(run->most_off_road, off);
			run->speeds += one->speed;
			run->speeds_count++;
			const float way[2] = { sinf(one->heading), cosf(one->heading) };
			const TrafficStep *const on = &one->path.steps[0];
			const TrafficEdge *const edge = &traffic->edges[on->edge];
			const bool middle = !one->path.between && one->path.along > 12.0f && one->path.along < edge->length - 12.0f &&
				fabsf(one->slip[0]) + fabsf(one->slip[1]) < 0.01f;
			if (middle) {
				// Which side of its road's line it is on, by the way it faces.
				const float from = on->back ? edge->length - one->path.along : one->path.along;
				const float from_line[2] = { one->at[0] - (edge->from[0] + edge->way[0] * from),
					one->at[1] - (edge->from[1] + edge->way[1] * from) };
				const float right = from_line[0] * way[1] - from_line[1] * way[0];
				if (!edge->oneway) {
					run->on_left += right < -1.0f && right > -2.2f;
					run->on_right += right > 1.0f && right < 2.2f;
				} else {
					run->wrong_way += way[0] < 0.0f;
				}
				if (one->height_known) {
					run->most_height_off = fmaxf(run->most_height_off, fabsf(one->height - one->at[0] * 0.01f));
					if (edge->kind == MINIMAP_MAIN && one->stood == 0.0f && fabsf(one->pitch) > 0.004f) {
						run->pitched_right += (one->pitch > 0.0f) == (way[0] > 0.0f);
						run->pitched_wrong += (one->pitch > 0.0f) != (way[0] > 0.0f);
					}
				}
			}
			if (about->car) {
				const float from_car = sqrtf((one->at[0] - about->car_at[0]) * (one->at[0] - about->car_at[0]) +
					(one->at[1] - about->car_at[1]) * (one->at[1] - about->car_at[1]));
				run->least_from_car = fminf(run->least_from_car, from_car);
				run->queued = run->queued || (from_car < 14.0f && one->speed < 0.2f &&
					fabsf(one->at[1] - about->car_at[1]) < 1.0f);
			}
			for (uint32_t k = i + 1; k < TRAFFIC_VEHICLES_MAX; k++) {
				const TrafficVehicle *const other = &traffic->vehicles[k];
				if (!other->alive || one->shown < 0.3f || other->shown < 0.3f)
					continue;
				const float east = other->at[0] - one->at[0];
				const float north = other->at[1] - one->at[1];
				const float same = way[0] * sinf(other->heading) + way[1] * cosf(other->heading);
				if (one->shown > 0.6f && other->shown > 0.6f)
					run->least_any = fminf(run->least_any, sqrtf(east * east + north * north));
				if (same > 0.8f && fabsf(east * way[1] - north * way[0]) < 1.2f)
					run->least_apart = fminf(run->least_apart, sqrtf(east * east + north * north));
			}
		}
		for (uint32_t i = 0; i < TRAFFIC_WALKERS_MAX; i++) {
			const TrafficWalker *const walker = &traffic->walkers[i];
			uint32_t edge_index = TRAFFIC_NONE;
			if (walker->alive)
				run->most_walker_off = fmaxf(run->most_walker_off,
					traffic_road_away(traffic, walker->at[0], walker->at[1], 50.0f, &edge_index));
		}
	}
}

static void check_traffic(void)
{
	const double degrees = (double)APP_PI / 180.0;
	static const struct {
		const char *where;
		float lat;
		float lon;
		bool left;
	} places[] = {
		{ "Sydney", -33.87f, 151.21f, true }, { "Brisbane", -27.47f, 153.02f, true }, { "Perth", -31.95f, 115.86f, true },
		{ "Auckland", -36.85f, 174.76f, true }, { "London", 51.51f, -0.13f, true }, { "Dover", 51.13f, 1.31f, true },
		{ "Dublin", 53.35f, -6.26f, true }, { "Tokyo", 35.68f, 139.69f, true }, { "Hong Kong", 22.30f, 114.17f, true },
		{ "Singapore", 1.35f, 103.82f, true }, { "Bangkok", 13.75f, 100.50f, true }, { "Delhi", 28.61f, 77.21f, true },
		{ "Johannesburg", -26.20f, 28.05f, true }, { "Nairobi", -1.29f, 36.82f, true },
		{ "Paris", 48.85f, 2.35f, false }, { "Calais", 50.95f, 1.86f, false }, { "Boulogne", 50.73f, 1.61f, false },
		{ "Seoul", 37.57f, 126.98f, false }, { "Guangzhou", 23.13f, 113.26f, false }, { "Manila", 14.60f, 121.0f, false },
		{ "Vientiane", 17.97f, 102.60f, false }, { "Kabul", 34.53f, 69.17f, false }, { "Kigali", -1.95f, 30.06f, false },
		{ "Noumea", -22.27f, 166.45f, false }, { "New York", 40.71f, -74.0f, false }, { "Vienna", 48.21f, 16.37f, false },
		{ "Sao Paulo", -23.55f, -46.63f, false },
	};
	bool sides = true;
	for (uint32_t i = 0; i < sizeof places / sizeof places[0]; i++) {
		const bool left = traffic_drives_left((double)places[i].lat * degrees, (double)places[i].lon * degrees);
		if (left != places[i].left)
			app_log("traffic: %s is taken to drive on the %s", places[i].where, left ? "left" : "right");
		sides = sides && left == places[i].left;
	}
	check("traffic: Australia, Britain, Japan and the others that drive on the left are known, and their neighbours "
		"that don't", sides);
	check("traffic: an hour has its share of it: little at three at night, all of it at eight, by the sun's time there",
		near(traffic_hour_share(3.0 * 3600.0, 0.0), 0.12f, 1e-4f) && near(traffic_hour_share(8.0 * 3600.0, 0.0), 1.0f,
		1e-4f) && near(traffic_hour_share(12.0 * 3600.0, 0.0), 0.8f, 1e-4f) &&
		near(traffic_hour_share(22.0 * 3600.0, 150.0 * degrees), 1.0f, 1e-4f) &&
		near(traffic_hour_share(23.0 * 3600.0, -90.0 * degrees), 1.0f, 1e-4f) &&
		traffic_hour_share(23.5 * 3600.0, 0.0) < 0.3f);
	float rgb[3];
	traffic_colour(0, rgb);
	const bool white = rgb[0] > 0.85f && rgb[1] > 0.85f && rgb[2] > 0.85f;
	traffic_colour(8, rgb);
	check("traffic: its paints are the colours cars are", white && rgb[0] > 0.4f && rgb[1] < 0.1f);

	static const TrafficModel models[4] = {
		{ TRAFFIC_CAR, true, 4.5f, 1.8f, 1.0f }, { TRAFFIC_VAN, true, 5.3f, 2.0f, 1.0f },
		{ TRAFFIC_TRUCK, false, 8.5f, 2.5f, 1.0f }, { TRAFFIC_BUS, false, 12.0f, 2.55f, 1.0f },
	};
	static Traffic traffic;
	static MinimapWindow window;
	const double brisbane[2] = { -27.47 * degrees, 153.02 * degrees };
	traffic_create(&traffic, models, 4, 3, 1234);
	// Three looks, each with a stride of its own length.
	static const float strides[3] = { 1.0f, 1.2f, 0.9f };
	traffic_set_strides(&traffic, strides, 3);
	TrafficAbout about = { .at = { 0.0f, 0.0f }, .reach_m = 200.0f, .busy = 1.0f };
	traffic_step(&traffic, &about, 1.0f, traffic_slope, NULL);
	check("traffic: with no roads there is none", traffic_vehicles(&traffic) == 0 && traffic_walkers(&traffic) == 0);
	traffic_window(&window, brisbane[0], brisbane[1]);
	traffic_roads(&traffic, &window);
	check("traffic: a window's roads are a graph: its ten pieces, and the eleven places they meet or end at",
		traffic.known && traffic.left && traffic.edge_count == 10 && traffic.node_count == 11);
	uint32_t edge_index = TRAFFIC_NONE;
	check("traffic: a place's nearest road is found, and none where none is near",
		near(traffic_road_away(&traffic, 50.0f, 3.0f, 30.0f, &edge_index), 3.0f, 1e-3f) && edge_index != TRAFFIC_NONE &&
		traffic.edges[edge_index].kind == MINIMAP_MAIN &&
		traffic_road_away(&traffic, 150.0f, -150.0f, 30.0f, &edge_index) == 30.0f && edge_index == TRAFFIC_NONE);

	TrafficRun run = { .least_apart = 1000.0f, .least_any = 1000.0f, .least_from_car = 1000.0f };
	traffic_run(&traffic, &about, 90.0f, NULL, &run);
	{
		// A stride is as long as a look has it: each of them goes through theirs in that far, at a walk's pace.
		static float before[TRAFFIC_WALKERS_MAX];
		static bool walked[TRAFFIC_WALKERS_MAX];
		for (uint32_t i = 0; i < TRAFFIC_WALKERS_MAX; i++) {
			before[i] = traffic.walkers[i].stride;
			walked[i] = traffic.walkers[i].alive;
		}
		traffic_step(&traffic, &about, 0.1f, traffic_slope, NULL);
		uint32_t paced = 0;
		uint32_t out_of_step = 0;
		float slowest = 1e9f;
		float fastest = 0.0f;
		for (uint32_t i = 0; i < TRAFFIC_WALKERS_MAX; i++) {
			const TrafficWalker *const walker = &traffic.walkers[i];
			if (!walker->alive || !walked[i])
				continue;
			float through = walker->stride - before[i];
			through -= floorf(through);
			const float pace = walker->speed / strides[walker->look];
			paced++;
			slowest = fminf(slowest, walker->speed);
			fastest = fmaxf(fastest, walker->speed);
			out_of_step += !near(through, pace * 0.1f, 1e-3f) || pace < 0.84f || pace > 1.21f;
		}
		printf("traffic: %u people walk %.2f to %.2f m/s, %u of them out of step with their own stride\n",
			(unsigned)paced, (double)slowest, (double)fastest, (unsigned)out_of_step);
		check("traffic: somebody goes through a stride in as far as their look's stride is long, at a walk's pace",
			paced >= 3 && out_of_step == 0);
	}
	app_log("traffic: a crossroads for 90 s: %u vehicles and %u people at the most of %.1f and %.1f wanted, built up "
		"%.2f; %u appeared and %u left; the least two in a lane were apart %.1f m; the furthest off a road's line "
		"%.1f m, a person %.1f m; any two %.1f m; %u seen on the left and %u on the right, %u the wrong way; they "
		"went %.1f m/s; "
		"height off by %.2f m at the most; pitched %u right and %u wrong", (unsigned)run.most_vehicles,
		(unsigned)run.most_walkers, (double)traffic.wanted_vehicles, (double)traffic.wanted_walkers,
		(double)traffic.built, (unsigned)traffic.appeared, (unsigned)traffic.left_count, (double)run.least_apart,
		(double)run.most_off_road, (double)run.most_walker_off, (double)run.least_any, (unsigned)run.on_left,
		(unsigned)run.on_right,
		(unsigned)run.wrong_way, run.speeds_count ? run.speeds / run.speeds_count : 0.0, (double)run.most_height_off,
		(unsigned)run.pitched_right, (unsigned)run.pitched_wrong);
	check("traffic: vehicles and people appear on the roads, as many as the roads are good for and no more",
		run.most_vehicles >= 3 && (float)run.most_vehicles <= traffic.wanted_vehicles + 4.0f && run.most_walkers >= 3 &&
		(float)run.most_walkers <= traffic.wanted_walkers + 4.0f && traffic.built > 0.2f && traffic.built < 0.6f);
	check("traffic: in Australia they keep to the left of the road's line, every one", run.on_left > 1000 &&
		run.on_right == 0);
	check("traffic: nobody drives a one-way street the wrong way", run.wrong_way == 0);
	check("traffic: every vehicle keeps to a road, and every person beside one",
		run.most_off_road < 6.0f && run.most_walker_off < 14.0f && run.most_walker_off > 2.0f);
	check("traffic: two in a lane keep apart, none is inside another, and they get somewhere",
		run.least_apart > 4.0f && run.least_any > 1.2f && run.speeds_count > 0 &&
		run.speeds / run.speeds_count > 3.0);
	check("traffic: a vehicle is as high as the road under it, nose up on the way up",
		run.most_height_off < 0.25f && run.pitched_right > 100 && run.pitched_wrong == 0);

	// The driven car stands in the lane going east: what comes up behind it stops, and nothing drives into it.
	about.car = true;
	about.car_at[0] = 60.0f;
	about.car_at[1] = 1.75f;
	about.car_heading = 90.0f * APP_DEGREES;
	TrafficRun behind = { .least_apart = 1000.0f, .least_any = 1000.0f, .least_from_car = 1000.0f };
	traffic_run(&traffic, &about, 90.0f, NULL, &behind);
	app_log("traffic: with the car in the lane for 90 s: the nearest came to %.1f m of it, and one %s behind it",
		(double)behind.least_from_car, behind.queued ? "stood" : "never stood");
	check("traffic: the traffic stops behind the driven car, and none drives into it",
		behind.queued && behind.least_from_car > 3.2f);
	about.car = false;

	// A new window, its middle 30 m further east: everything stays where it is on the ground.
	static float before[TRAFFIC_VEHICLES_MAX][2];
	static bool alive_before[TRAFFIC_VEHICLES_MAX];
	for (uint32_t i = 0; i < TRAFFIC_VEHICLES_MAX; i++) {
		alive_before[i] = traffic.vehicles[i].alive;
		before[i][0] = traffic.vehicles[i].at[0];
		before[i][1] = traffic.vehicles[i].at[1];
	}
	const uint32_t vehicles_before = traffic_vehicles(&traffic);
	const uint32_t walkers_before = traffic_walkers(&traffic);
	static MinimapWindow moved;
	moved = window;
	minimap_unplace(&window, 30.0f, 0.0f, &moved.lat, &moved.lon);
	for (uint32_t i = 0; i < moved.road_count; i++) {
		moved.roads[i].from[0] -= 30.0f;
		moved.roads[i].to[0] -= 30.0f;
	}
	traffic_roads(&traffic, &moved);
	bool stayed = true;
	for (uint32_t i = 0; i < TRAFFIC_VEHICLES_MAX; i++)
		if (alive_before[i] && traffic.vehicles[i].alive)
			stayed = stayed && fabsf(traffic.vehicles[i].at[0] - (before[i][0] - 30.0f)) < 0.2f &&
				fabsf(traffic.vehicles[i].at[1] - before[i][1]) < 0.2f;
	check("traffic: a new window of the same roads keeps everything on them, where it was on the ground",
		stayed && vehicles_before > 0 && traffic_vehicles(&traffic) + 3 >= vehicles_before &&
		traffic_walkers(&traffic) + 3 >= walkers_before && traffic.edge_count == 10);
	about.at[0] = -30.0f;
	TrafficRun after = { .least_apart = 1000.0f, .least_any = 1000.0f, .least_from_car = 1000.0f };
	traffic_run(&traffic, &about, 20.0f, NULL, &after);
	check("traffic: and they go on along them", after.most_off_road < 6.0f && after.on_right == 0 && after.on_left > 100);

	traffic_clear(&traffic);
	check("traffic: cleared, none is left", traffic_vehicles(&traffic) == 0 && traffic_walkers(&traffic) == 0);
	// Ground nobody knows, on roads nobody has asked about: they are on them all the same, with no height to
	// be drawn at.
	traffic_create(&traffic, models, 4, 3, 4321);
	traffic_roads(&traffic, &moved);
	TrafficRun unknown = { .least_apart = 1000.0f, .least_any = 1000.0f, .least_from_car = 1000.0f };
	traffic_run(&traffic, &about, 5.0f, &traffic, &unknown);
	bool heights = false;
	for (uint32_t i = 0; i < TRAFFIC_VEHICLES_MAX; i++)
		heights = heights || (traffic.vehicles[i].alive && traffic.vehicles[i].height_known);
	check("traffic: where the ground isn't known a vehicle has no height", unknown.most_vehicles >= 3 && !heights);

	// The same roads in Vienna are driven on the right.
	traffic_window(&window, 48.21 * degrees, 16.37 * degrees);
	traffic_create(&traffic, models, 4, 3, 99);
	traffic_roads(&traffic, &window);
	about.at[0] = 0.0f;
	TrafficRun right = { .least_apart = 1000.0f, .least_any = 1000.0f, .least_from_car = 1000.0f };
	traffic_run(&traffic, &about, 60.0f, NULL, &right);
	check("traffic: in Austria they keep to the right", !traffic.left && right.on_right > 1000 && right.on_left == 0);
	about.busy = 0.12f;
	TrafficRun night = { .least_apart = 1000.0f, .least_any = 1000.0f, .least_from_car = 1000.0f };
	traffic_run(&traffic, &about, 60.0f, NULL, &night);
	check("traffic: by night there is little of it, and those there were have gone",
		traffic.wanted_vehicles < 1.5f && traffic_vehicles(&traffic) <= 5 && traffic_walkers(&traffic) <= 4);
	window.known = false;
	traffic_roads(&traffic, &window);
	check("traffic: with no window there are no roads and nothing on them",
		!traffic.known && traffic_vehicles(&traffic) == 0 && traffic.edge_count == 0);

	// A real city's middle: Vienna's, as the little map's test read it.
	if (!sample_window_made) {
		check("traffic: the middle of Vienna has its roads", false);
		return;
	}
	traffic_create(&traffic, models, 4, 3, 7);
	traffic_roads(&traffic, &sample_window);
	about.busy = 1.0f;
	uint32_t oneway = 0;
	uint32_t ends = 0;
	for (uint32_t i = 0; i < traffic.edge_count; i++)
		oneway += traffic.edges[i].oneway != 0;
	for (uint32_t i = 0; i < traffic.node_count; i++)
		ends += traffic.nodes[i].count == 1;
	TrafficRun city = { .least_apart = 1000.0f, .least_any = 1000.0f, .least_from_car = 1000.0f };
	const clock_t start = clock();
	traffic_run(&traffic, &about, 120.0f, NULL, &city);
	const double seconds = (double)(clock() - start) / CLOCKS_PER_SEC;
	app_log("traffic: Vienna's middle for 120 s: %u pieces, %u of them one-way, %u places they meet at, %u of those "
		"an end; %u vehicles and %u people at the most of %.1f and %.1f wanted, built up %.2f; %u appeared, %u left, "
		"%u lost; the least two in a lane were apart %.1f m, any two %.1f m; the furthest off a road's line %.1f m, a "
		"person %.1f m; "
		"they went %.1f m/s; %u heights kept; %.0f microseconds a step", (unsigned)traffic.edge_count,
		(unsigned)oneway, (unsigned)traffic.node_count, (unsigned)ends, (unsigned)city.most_vehicles,
		(unsigned)city.most_walkers, (double)traffic.wanted_vehicles, (double)traffic.wanted_walkers,
		(double)traffic.built, (unsigned)traffic.appeared, (unsigned)traffic.left_count, (unsigned)traffic.lost,
		(double)city.least_apart, (double)city.least_any, (double)city.most_off_road, (double)city.most_walker_off,
		city.speeds_count ? city.speeds / city.speeds_count : 0.0, (unsigned)traffic.heights_used,
		seconds * 1e6 / (120.0 * 60.0));
	check("traffic: a city's middle is built up, has its one-way streets, and traffic and people on its roads",
		traffic.built > 0.5f && oneway > 20 && oneway < traffic.edge_count && city.most_vehicles >= 3 &&
		city.most_walkers >= 8);
	check("traffic: there too every vehicle keeps to a road, and they get somewhere",
		city.most_off_road < 6.0f && city.speeds_count > 0 && city.speeds / city.speeds_count > 1.5);
}

// The aircraft as models (src/hangar.h): which model an aircraft takes, the file the build made of them, how
// one stands in the air and what the GPU is given to draw it.
static void check_hangar(void)
{
	// What an aircraft is: by its type, else by what it says it is, else by how it flies; and the model and
	// the length it is drawn at, decimetres, 0 for as long as the model is.
	static const struct {
		const char *type;
		const char *emitter;
		float altitude_m;
		float speed_ms;
		AircraftKind kind;
		HangarKind model;
		uint32_t decimetres;
	} WHICH[] = {
		{ "A20N", "A3", 11000.0f, 230.0f, AIRCRAFT_KIND_NARROW, HANGAR_A320, 376 },
		{ "B738", "", 11000.0f, 230.0f, AIRCRAFT_KIND_NARROW, HANGAR_B737, 395 },
		{ "B789", "A5", 11000.0f, 250.0f, AIRCRAFT_KIND_WIDE, HANGAR_B787, 628 },
		{ "A359", "", 11000.0f, 250.0f, AIRCRAFT_KIND_WIDE, HANGAR_A350, 668 },
		{ "B744", "A5", 10000.0f, 250.0f, AIRCRAFT_KIND_FOUR, HANGAR_B747, 707 },
		{ "A388", "", 10000.0f, 250.0f, AIRCRAFT_KIND_FOUR, HANGAR_A380, 727 },
		{ "CRJ9", "", 9000.0f, 220.0f, AIRCRAFT_KIND_REGIONAL, HANGAR_G650, 362 },
		{ "AT76", "", 5000.0f, 130.0f, AIRCRAFT_KIND_TURBOPROP, HANGAR_ATR72, 272 },
		{ "DH8D", "", 6000.0f, 150.0f, AIRCRAFT_KIND_TURBOPROP, HANGAR_ATR72, 328 },
		{ "C208", "", 3000.0f, 80.0f, AIRCRAFT_KIND_TURBOPROP, HANGAR_CARAVAN, 127 },
		{ "B350", "", 7000.0f, 140.0f, AIRCRAFT_KIND_TURBOPROP, HANGAR_KING_AIR, 142 },
		{ "GLF5", "", 12000.0f, 240.0f, AIRCRAFT_KIND_BUSINESS, HANGAR_G650, 294 },
		{ "C56X", "", 11000.0f, 210.0f, AIRCRAFT_KIND_BUSINESS, HANGAR_G650, 160 },
		{ "C172", "A1", 1000.0f, 50.0f, AIRCRAFT_KIND_LIGHT, HANGAR_LIGHT, 83 },
		{ "P28A", "", 1000.0f, 50.0f, AIRCRAFT_KIND_LIGHT, HANGAR_LIGHT, 73 },
		{ "EC35", "", 500.0f, 60.0f, AIRCRAFT_KIND_HELICOPTER, HANGAR_HELICOPTER, 122 },
		{ "F16", "", 8000.0f, 280.0f, AIRCRAFT_KIND_FIGHTER, HANGAR_F16, 150 },
		// With no type: what it says it is.
		{ "", "A7", 300.0f, 40.0f, AIRCRAFT_KIND_HELICOPTER, HANGAR_HELICOPTER, 0 },
		{ "", "A1", 900.0f, 50.0f, AIRCRAFT_KIND_LIGHT, HANGAR_LIGHT, 0 },
		{ "", "A2", 9000.0f, 200.0f, AIRCRAFT_KIND_BUSINESS, HANGAR_G650, 180 },
		{ "", "A2", 5000.0f, 110.0f, AIRCRAFT_KIND_TURBOPROP, HANGAR_KING_AIR, 0 },
		{ "", "A3", 11000.0f, 230.0f, AIRCRAFT_KIND_NARROW, HANGAR_A320, 0 },
		{ "", "A5", 11000.0f, 250.0f, AIRCRAFT_KIND_WIDE, HANGAR_A350, 0 },
		{ "", "A6", 9000.0f, 300.0f, AIRCRAFT_KIND_FIGHTER, HANGAR_F16, 0 },
		{ "", "B1", 1200.0f, 30.0f, AIRCRAFT_KIND_LIGHT, HANGAR_LIGHT, 0 },
		// With neither: how high and fast it flies.
		{ "", "", 11000.0f, 230.0f, AIRCRAFT_KIND_NARROW, HANGAR_A320, 0 },
		{ "", "", 900.0f, 50.0f, AIRCRAFT_KIND_LIGHT, HANGAR_LIGHT, 0 },
		{ "", "", 4000.0f, 100.0f, AIRCRAFT_KIND_TURBOPROP, HANGAR_ATR72, 0 },
		// A type no list has, of a maker whose types are numbered alike.
		{ "A21X", "", 11000.0f, 230.0f, AIRCRAFT_KIND_NARROW, HANGAR_A320, 0 },
	};
	bool kinds = true;
	bool models = true;
	for (size_t i = 0; i < sizeof WHICH / sizeof WHICH[0]; i++) {
		Aircraft one = { .altitude_m = WHICH[i].altitude_m, .speed_ms = WHICH[i].speed_ms };
		(void)snprintf(one.type, sizeof one.type, "%s", WHICH[i].type);
		(void)snprintf(one.emitter, sizeof one.emitter, "%s", WHICH[i].emitter);
		float length_m = -1.0f;
		const AircraftKind kind = aircraft_kind(&one);
		const HangarKind model = hangar_model_for(&one, &length_m);
		if (kind != WHICH[i].kind || model != WHICH[i].model || !near(length_m, (float)WHICH[i].decimetres * 0.1f, 0.01f))
			app_log("hangar: \"%s\" \"%s\" is taken for %s, drawn as %s, %.1f m long", WHICH[i].type,
				WHICH[i].emitter, aircraft_kind_name(kind), hangar_model_name(model), (double)length_m);
		kinds = kinds && kind == WHICH[i].kind && aircraft_kind_name(kind)[0];
		models = models && model == WHICH[i].model && near(length_m, (float)WHICH[i].decimetres * 0.1f, 0.01f) &&
			hangar_model_name(model)[0];
	}
	check("aircraft: what one is goes by its type, else by what it says it is, else by how high and fast it flies",
		kinds);
	check("hangar: an aircraft takes the model of its type, at its type's own length where that is known", models);
	check("hangar: a model that isn't one has no name", hangar_model_name(HANGAR_MODELS)[0] == 0);

	// What a place's server says of how one leans and climbs.
	static const char place[] =
		"{\"ac\":[{\"hex\":\"7c6b2f\",\"flight\":\"JST501  \",\"t\":\"A20N\",\"category\":\"A3\",\"alt_baro\":9000,"
		"\"gs\":300.0,\"track\":92.5,\"roll\":-17.4,\"baro_rate\":1920,\"lat\":-30.01,\"lon\":150.5,\"seen_pos\":1.0},"
		"{\"hex\":\"7c1abc\",\"category\":\"A7\",\"alt_baro\":900,\"gs\":70.0,\"track\":10.0,\"roll\":170.0,"
		"\"geom_rate\":-640,\"lat\":-30.3,\"lon\":150.3,\"seen_pos\":0.0}],\"now\":1800000200500}";
	static Aircraft heard[4];
	const uint32_t count = aircraft_read_near(place, sizeof place - 1, heard, 4);
	check("aircraft: a place's answer says what kind of thing one is, how far it leans and how fast it climbs, "
		"and a lean no aircraft has is taken as none",
		count == 2 && strcmp(heard[0].emitter, "A3") == 0 && near(heard[0].roll, -17.4f * APP_DEGREES, 1e-5f) &&
		near(heard[0].climb_ms, 1920.0f * 0.3048f / 60.0f, 1e-3f) && strcmp(heard[1].emitter, "A7") == 0 &&
		heard[1].roll == 0.0f && near(heard[1].climb_ms, -640.0f * 0.3048f / 60.0f, 1e-3f) &&
		aircraft_kind(&heard[1]) == AIRCRAFT_KIND_HELICOPTER);

	// The slices of the frame's depth: each within 0 to 1, none over another, the nearer aircraft's the nearer.
	bool slices = true;
	for (uint32_t of = 1; of <= HANGAR_SHOWN_MAX; of++) {
		float before = 1.0f;
		for (uint32_t rank = 0; rank < of; rank++) {
			float nearest = 0.0f;
			float furthest = 0.0f;
			hangar_slice(rank, of, &nearest, &furthest);
			slices = slices && nearest > 0.0f && furthest < before && nearest < furthest &&
				furthest - nearest > 0.03f / (float)of;
			before = nearest;
		}
	}
	check("hangar: each model has a slice of the frame's depth to itself, the nearer aircraft's the nearer", slices);

	const char *const folder = getenv("APP_ATLAS");
	char path[512];
	(void)snprintf(path, sizeof path, "%s/hangar.bin", folder ? folder : ".");
	size_t size_bytes = 0;
	uint8_t *const file = read_file(path, &size_bytes);
	static Hangar hangar;
	const bool opened = file && hangar_open(&hangar, file, size_bytes);
	check("hangar: the file the build made of the aircraft's models is read", opened);
	if (!opened) {
		free(file);
		return;
	}
	static Hangar cut;
	check("hangar: a file cut short, one with another name and none at all are refused",
		!hangar_open(&cut, file, size_bytes - 1) && !hangar_open(&cut, file + 1, size_bytes - 1) &&
			!hangar_open(&cut, NULL, 0) && !hangar_open(&cut, file, HANGAR_HEADER_BYTES));

	// Each model: as long as its kind is, its nose along z, its wings even to either side, its fin at its tail.
	static const float long_m[HANGAR_MODELS] = { [HANGAR_A320] = 37.57f, [HANGAR_B737] = 39.5f, [HANGAR_B787] = 56.7f,
		[HANGAR_A350] = 66.8f, [HANGAR_A380] = 72.7f, [HANGAR_B747] = 70.7f, [HANGAR_ATR72] = 27.17f,
		[HANGAR_KING_AIR] = 14.2f, [HANGAR_CARAVAN] = 12.67f, [HANGAR_G650] = 30.4f, [HANGAR_LIGHT] = 8.3f,
		[HANGAR_HELICOPTER] = 12.2f, [HANGAR_F16] = 15.0f };
	bool sized = true;
	bool shaped = true;
	bool whole = true;
	uint32_t outside = 0;
	uint32_t odd_normals = 0;
	uint32_t triangles = 0;
	for (uint32_t m = 0; m < HANGAR_MODELS; m++) {
		const HangarModel *const model = &hangar.models[m];
		float low[3] = { 1e9f, 1e9f, 1e9f };
		float high[3] = { -1e9f, -1e9f, -1e9f };
		float top_along = 0.0f;
		float top_across = 0.0f;
		for (uint32_t i = 0; i < model->vertex_count; i++) {
			uint32_t words[HANGAR_VERTEX_WORDS];
			for (uint32_t word = 0; word < HANGAR_VERTEX_WORDS; word++)
				words[word] = hangar_word(&hangar, model->first_vertex + i, word);
			float at[3];
			float normal[3];
			hangar_vertex_place(model, words, at, normal);
			if (at[1] > high[1]) {
				top_along = at[2];
				top_across = at[0];
			}
			for (int axis = 0; axis < 3; axis++) {
				low[axis] = fminf(low[axis], at[axis]);
				high[axis] = fmaxf(high[axis], at[axis]);
			}
			outside += sqrtf(at[0] * at[0] + at[1] * at[1] + at[2] * at[2]) > model->reach_m * 1.0001f;
			const float long_as = sqrtf(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
			odd_normals += long_as < 0.9f || long_as > 1.1f;
		}
		for (uint32_t i = 0; i < model->index_count; i++)
			whole = whole && hangar_index(&hangar, model->first_index + i) < model->vertex_count;
		triangles += model->index_count / 3;
		const bool fin = m != HANGAR_LIGHT && m != HANGAR_HELICOPTER;
		const bool this_sized = near(model->length_m, long_m[m], long_m[m] * 0.005f) &&
			near(high[2] - low[2], model->length_m, model->length_m * 0.01f) &&
			near(high[0] - low[0], model->span_m, model->span_m * 0.01f) &&
			near(high[1] - low[1], model->height_m, model->height_m * 0.01f) &&
			model->reach_m >= model->length_m * 0.5f && model->reach_m < model->length_m * 1.1f;
		const bool this_shaped = model->span_m > model->length_m * 0.1f && model->span_m < model->length_m * 1.5f &&
			model->height_m < model->length_m * 0.62f && (!fin || fabsf(top_across) < model->span_m * 0.06f) &&
			(!fin || top_along < -0.2f * model->length_m) && model->index_count >= 200 * 3 &&
			model->picture < hangar.picture_count && model->marks < hangar.picture_count;
		if (!this_sized || !this_shaped)
			app_log("hangar: the %s is %.2f m long, %.2f wide and %.2f high, its vertices %.2f by %.2f by %.2f, "
				"its top %.2f m along, %u triangles", hangar_model_name((HangarKind)m), (double)model->length_m,
				(double)model->span_m, (double)model->height_m, (double)(high[2] - low[2]),
				(double)(high[0] - low[0]), (double)(high[1] - low[1]), (double)top_along,
				(unsigned)(model->index_count / 3));
		sized = sized && this_sized;
		shaped = shaped && this_shaped;
	}
	app_log("hangar: %u models of %u triangles and %u vertices in all, %u pictures; %u vertices past their model's "
		"reach, %u normals that aren't a unit long", (unsigned)HANGAR_MODELS, (unsigned)triangles,
		(unsigned)hangar.vertex_count, (unsigned)hangar.picture_count, (unsigned)outside, (unsigned)odd_normals);
	check("hangar: each model is as long as its kind of aircraft is, and its vertices are as large as it says", sized);
	check("hangar: each model is as wide and as high as an aircraft of its length, its fin at its tail and over "
		"its middle line", shaped);
	check("hangar: no vertex is past its model's reach, a normal is a unit long, and an index is of a vertex",
		outside == 0 && odd_normals * 200 <= hangar.vertex_count && whole);
	bool pictures = hangar.picture_count >= 2;
	for (uint32_t i = 0; i < hangar.picture_count; i++) {
		const HangarPicture *const picture = &hangar.pictures[i];
		uint32_t words = 0;
		for (uint32_t level = 0; level < picture->levels; level++)
			words += (picture->width >> level) / 4 * ((picture->height >> level) / 4) * 4;
		pictures = pictures && words == picture->word_count && picture->width % 4 == 0 && picture->height % 4 == 0 &&
			(picture->width >> (picture->levels - 1)) >= 4 && (picture->height >> (picture->levels - 1)) >= 4;
	}
	check("hangar: a picture has as many words as its levels are of blocks", pictures);

	// How one stands in the air: over a place on the equator, going east, climbing, its right wing down.
	const float width = 1280.0f;
	const float height = 720.0f;
	// The camera 640 m from the place it looks at, and the aircraft 590 m from it: near enough to be drawn as long
	// as its type is, which from further off it is drawn longer than.
	Camera camera = { .lat = 0.0, .lon = 0.0, .altitude = 0.0001f, .tilt = 50.0f * APP_DEGREES };
	camera_update(&camera, width / height);
	Aircraft one = { .lat = 0.0f, .lon = 0.0f, .altitude_m = 150.0f, .speed_ms = 200.0f,
		.track = 90.0f * APP_DEGREES, .roll = 0.3f, .climb_ms = 5.0f, .seen = 5000.0 };
	(void)snprintf(one.type, sizeof one.type, "A20N");
	float fix[AIRCRAFT_FIX_FLOATS];
	aircraft_fix(&one, false, 5000.0, fix);
	const float seconds = 1.0f;
	float length_m = 0.0f;
	const HangarKind which = hangar_model_for(&one, &length_m);
	const HangarModel *const model = &hangar.models[which];
	HangarStand stand;
	hangar_stand(model, &one, fix, seconds, &camera, length_m, height, &stand);
	double moved[3];
	double far = 0.0;
	for (int axis = 0; axis < 3; axis++) {
		moved[axis] = (double)fix[axis] + (double)fix[3 + axis] * ((double)seconds - (double)fix[7]);
		far += moved[axis] * moved[axis];
	}
	far = sqrt(far);
	double off = 0.0;
	double away = 0.0;
	for (int axis = 0; axis < 3; axis++) {
		const double from = moved[axis] * (1.0 + (double)fix[6]) / far - camera.eye_exact[axis];
		off = fmax(off, fabs(from - (double)stand.from_eye[axis]));
		away += from * from;
	}
	away = sqrt(away);
	const Vec3 left = { stand.left[0], stand.left[1], stand.left[2] };
	const Vec3 roof = { stand.up[0], stand.up[1], stand.up[2] };
	const Vec3 nose = { stand.nose[0], stand.nose[1], stand.nose[2] };
	const Vec3 sky = { 0.0f, 0.0f, 1.0f };
	const Vec3 east = { 1.0f, 0.0f, 0.0f };
	const Vec3 north = { 0.0f, 1.0f, 0.0f };
	const Vec3 crossed = vec3_cross(roof, nose);
	check("hangar: an aircraft's middle is where it has flown on to, from the camera, to a centimetre",
		off * EARTH_RADIUS_M < 0.01 && fabs(away - (double)stand.away) * EARTH_RADIUS_M < 0.01);
	check("hangar: its axes are a unit long and square to one another, its left to the left of its nose",
		near(vec3_dot(left, left), 1.0f, 1e-4f) && near(vec3_dot(roof, roof), 1.0f, 1e-4f) &&
		near(vec3_dot(nose, nose), 1.0f, 1e-4f) && fabsf(vec3_dot(left, roof)) < 1e-4f &&
		fabsf(vec3_dot(left, nose)) < 1e-4f && fabsf(vec3_dot(roof, nose)) < 1e-4f &&
		near(vec3_dot(crossed, left), 1.0f, 1e-4f));
	const float climb = atan2f(5.0f, 200.0f) + 0.035f;
	check("hangar: one going east has its nose east and up as it climbs, north to its left, and leaning to the "
		"right its left wing is up",
		near(vec3_dot(nose, east), cosf(climb), 1e-3f) && near(vec3_dot(nose, sky), sinf(climb), 1e-3f) &&
		vec3_dot(left, north) > 0.9f && near(vec3_dot(left, sky), sinf(0.3f) * cosf(climb), 2e-3f));
	check("hangar: from near, a model is as long as its type is", near(stand.scale, 37.6f / model->length_m, 1e-4f));
	Aircraft still = one;
	still.speed_ms = 0.0f;
	still.roll = 0.0f;
	still.climb_ms = 0.0f;
	still.track = 0.0f;
	float still_fix[AIRCRAFT_FIX_FLOATS];
	aircraft_fix(&still, false, 5000.0, still_fix);
	HangarStand stood;
	hangar_stand(model, &still, still_fix, seconds, &camera, 0.0f, height, &stood);
	check("hangar: one that goes no way has its nose north and its roof up",
		vec3_dot((Vec3){ stood.nose[0], stood.nose[1], stood.nose[2] }, north) > 0.99f &&
		vec3_dot((Vec3){ stood.up[0], stood.up[1], stood.up[2] }, sky) > 0.99f && near(stood.scale, 1.0f, 1e-5f));

	// What the GPU is given: fleet.vert's own sums, with the constants made for it, put every vertex where the
	// aircraft's place and axes have it, at a depth within its slice; and the sheet behind covers all of it.
	float nearest = 0.0f;
	float furthest = 0.0f;
	hangar_slice(3, 10, &nearest, &furthest);
	bool stands = hangar_in_view(model, &stand, &camera);
	for (int pass = 0; pass < 2; pass++) {
		// The second time with the camera inside the model's reach, where the sheet is the whole frame's.
		HangarStand here = stand;
		const float reach = (float)((double)model->reach_m / EARTH_RADIUS_M) * here.scale;
		if (pass == 1) {
			here.from_eye[0] = camera.forward.x * reach * 0.5f;
			here.from_eye[1] = camera.forward.y * reach * 0.5f;
			here.from_eye[2] = camera.forward.z * reach * 0.5f;
			here.away = reach * 0.5f;
		}
		float matrix[HANGAR_MATRIX_FLOATS];
		float constants[HANGAR_VERTEX_CONSTANTS];
		float sheet[HANGAR_VERTEX_CONSTANTS];
		hangar_constants(model, &here, &camera, width / height, nearest, furthest, matrix, constants);
		hangar_cover(model, &here, &camera, sheet);
		double worst_m = 0.0;
		float depth_low = 2.0f;
		float depth_high = -1.0f;
		float box[4] = { 2.0f, 2.0f, -2.0f, -2.0f };
		uint32_t ahead = 0;
		for (uint32_t i = 0; i < model->vertex_count; i++) {
			uint32_t words[HANGAR_VERTEX_WORDS];
			for (uint32_t word = 0; word < HANGAR_VERTEX_WORDS; word++)
				words[word] = hangar_word(&hangar, model->first_vertex + i, word);
			const float share[3] = { (float)(int16_t)(words[0] & 0xFFFFu) / 32767.0f,
				(float)(int16_t)(words[0] >> 16) / 32767.0f, (float)(int16_t)(words[1] & 0xFFFFu) / 32767.0f };
			float at[3];
			float normal[3];
			hangar_vertex_place(model, words, at, normal);
			float from[3];
			for (int axis = 0; axis < 3; axis++) {
				from[axis] = constants[axis] + constants[4 + axis] * share[0] + constants[8 + axis] * share[1] +
					constants[12 + axis] * share[2];
				const double own = (double)here.from_eye[axis] + ((double)here.left[axis] * (double)at[0] +
					(double)here.up[axis] * (double)at[1] + (double)here.nose[axis] * (double)at[2]) *
					(double)here.scale / EARTH_RADIUS_M;
				worst_m = fmax(worst_m, fabs((double)from[axis] - own) * EARTH_RADIUS_M);
			}
			const float w = matrix[3] * from[0] + matrix[7] * from[1] + matrix[11] * from[2] + matrix[15];
			if (w <= 1e-12f)
				continue;
			ahead++;
			const float depth = (matrix[2] * from[0] + matrix[6] * from[1] + matrix[10] * from[2] + matrix[14]) / w;
			const float x = (matrix[0] * from[0] + matrix[4] * from[1] + matrix[8] * from[2] + matrix[12]) / w;
			const float y = (matrix[1] * from[0] + matrix[5] * from[1] + matrix[9] * from[2] + matrix[13]) / w;
			if (depth < 0.0f)
				continue;
			depth_low = fminf(depth_low, depth);
			depth_high = fmaxf(depth_high, depth);
			box[0] = fminf(box[0], fmaxf(x, -1.0f));
			box[1] = fminf(box[1], fmaxf(y, -1.0f));
			box[2] = fmaxf(box[2], fminf(x, 1.0f));
			box[3] = fmaxf(box[3], fminf(y, 1.0f));
		}
		float sheet_box[4] = { 2.0f, 2.0f, -2.0f, -2.0f };
		float sheet_low = 2.0f;
		float sheet_high = -1.0f;
		for (uint32_t corner = 0; corner < 4; corner++) {
			const float across = corner & 1 ? 1.0f : -1.0f;
			const float upward = corner & 2 ? 1.0f : -1.0f;
			float from[3];
			for (int axis = 0; axis < 3; axis++)
				from[axis] = sheet[axis] + sheet[4 + axis] * across + sheet[8 + axis] * upward;
			const float w = matrix[3] * from[0] + matrix[7] * from[1] + matrix[11] * from[2] + matrix[15];
			const float depth = (matrix[2] * from[0] + matrix[6] * from[1] + matrix[10] * from[2] + matrix[14]) / w;
			const float x = (matrix[0] * from[0] + matrix[4] * from[1] + matrix[8] * from[2] + matrix[12]) / w;
			const float y = (matrix[1] * from[0] + matrix[5] * from[1] + matrix[9] * from[2] + matrix[13]) / w;
			stands = stands && w > 0.0f;
			sheet_low = fminf(sheet_low, depth);
			sheet_high = fmaxf(sheet_high, depth);
			sheet_box[0] = fminf(sheet_box[0], x);
			sheet_box[1] = fminf(sheet_box[1], y);
			sheet_box[2] = fmaxf(sheet_box[2], x);
			sheet_box[3] = fmaxf(sheet_box[3], y);
		}
		const bool placed = worst_m < 0.02 * (double)here.scale && ahead > model->vertex_count / 3 &&
			depth_low >= (pass == 0 ? nearest : 0.0f) - 1e-5f && depth_high <= furthest + 1e-5f &&
			depth_high > depth_low;
		const bool covered = sheet_low > depth_high && sheet_high <= furthest + 1e-5f &&
			sheet_box[0] <= box[0] && sheet_box[1] <= box[1] && sheet_box[2] >= box[2] && sheet_box[3] >= box[3];
		if (!placed || !covered)
			app_log("hangar: pass %d: the worst vertex is %.4f m off, %u ahead, depths %.5f to %.5f in a slice of "
				"%.5f to %.5f, the sheet's %.5f to %.5f, its box %.3f %.3f %.3f %.3f about %.3f %.3f %.3f %.3f",
				pass, worst_m, (unsigned)ahead, (double)depth_low, (double)depth_high, (double)nearest,
				(double)furthest, (double)sheet_low, (double)sheet_high, (double)sheet_box[0], (double)sheet_box[1],
				(double)sheet_box[2], (double)sheet_box[3], (double)box[0], (double)box[1], (double)box[2],
				(double)box[3]);
		check(pass == 0 ? "hangar: the GPU's sums put a model's vertices where its place and axes have them, each at "
			"a depth within its slice" : "hangar: with the camera within a model's reach, what of it is ahead "
			"still has a depth no further than its slice", placed);
		check(pass == 0 ? "hangar: the sheet behind a model is past all of it, within its slice, and covers what "
			"of the frame the model does" : "hangar: with the camera within a model's reach the sheet covers the "
			"frame", covered && (pass == 0 || (sheet_box[0] <= -1.0f && sheet_box[1] <= -1.0f &&
			sheet_box[2] >= 1.0f && sheet_box[3] >= 1.0f)));
	}
	check("hangar: an aircraft before the camera is in its view", stands);

	// From far off a model is no shorter on the screen than the least it is drawn at: one seen from straight
	// above, 190 km up, its nose and its tail through the same sums.
	Camera high_up = { .lat = 0.0, .lon = 0.0, .altitude = 0.03f };
	camera_update(&high_up, width / height);
	Aircraft level = one;
	level.roll = 0.0f;
	level.climb_ms = 0.0f;
	level.altitude_m = 10000.0f;
	aircraft_fix(&level, false, 5000.0, fix);
	hangar_stand(model, &level, fix, 5000.0f - 5000.0f, &high_up, length_m, height, &stand);
	{
		float matrix[HANGAR_MATRIX_FLOATS];
		float constants[HANGAR_VERTEX_CONSTANTS];
		hangar_slice(0, 1, &nearest, &furthest);
		hangar_constants(model, &stand, &high_up, width / height, nearest, furthest, matrix, constants);
		float ends[2][2];
		for (int end = 0; end < 2; end++) {
			const float share = (end ? 0.5f : -0.5f) * model->length_m / model->reach_m;
			float from[3];
			for (int axis = 0; axis < 3; axis++)
				from[axis] = constants[axis] + constants[12 + axis] * share;
			const float w = matrix[3] * from[0] + matrix[7] * from[1] + matrix[11] * from[2] + matrix[15];
			ends[end][0] = (matrix[0] * from[0] + matrix[4] * from[1] + matrix[8] * from[2] + matrix[12]) / w *
				width * 0.5f;
			ends[end][1] = (matrix[1] * from[0] + matrix[5] * from[1] + matrix[9] * from[2] + matrix[13]) / w *
				height * 0.5f;
		}
		const float on_screen = hypotf(ends[1][0] - ends[0][0], ends[1][1] - ends[0][1]);
		const float least = hangar_least_px(stand.away);
		check("hangar: from 180 km a model is as long on the screen as the least it is drawn at, 22 to 40 pixels",
			least > 22.0f && least < 40.0f && near(on_screen, least, least * 0.01f) && stand.scale > 50.0f);
	}
	check("hangar: the least a model is drawn at is 40 pixels from near and 22 from the furthest it is drawn from",
		near(hangar_least_px(0.001f), 40.0f, 1e-3f) && near(hangar_least_px(HANGAR_WITHIN), 22.0f, 1e-3f) &&
		near(hangar_least_px(1.0f), 22.0f, 1e-3f) && hangar_least_px(0.02f) < 40.0f && hangar_least_px(0.02f) > 22.0f);

	// Which of a sky are drawn as models: forty over a place, each 400 m higher than the last and so nearer a
	// camera 127 km up, then one past the Earth, one too far off and one near but out of the view.
	static AircraftShown shown;
	memset(&shown, 0, sizeof shown);
	shown.base = 1800000000.0;
	Camera above = { .lat = 0.2, .lon = 0.3, .altitude = 0.02f };
	camera_update(&above, width / height);
	const double metre = 1.0 / EARTH_RADIUS_M;
	uint32_t made = 0;
	for (uint32_t i = 0; i < 43; i++) {
		double north_m = ((double)(i / 8) - 2.0) * 1500.0;
		double east_m = ((double)(i % 8) - 3.5) * 1500.0;
		double lon = 0.3;
		double lat = 0.2;
		if (i == 40) {
			lat = -0.2;
			lon = 0.3 - 3.14159265358979;
		} else if (i == 41) {
			east_m = 400000.0;
			north_m = 0.0;
		} else if (i == 42) {
			east_m = 0.0;
			north_m = 150000.0;
		}
		Aircraft *const each = &shown.list[made];
		*each = (Aircraft){ .id = 0x100 + i, .lat = (float)(lat + north_m * metre),
			.lon = (float)(lon + east_m * metre / cos(lat)), .altitude_m = 2000.0f + 400.0f * (float)(i < 40 ? i : 5),
			.speed_ms = 200.0f, .track = 0.5f * (float)i, .seen = shown.base };
		aircraft_fix(each, false, shown.base, shown.fix[made]);
		made++;
	}
	shown.count = made;
	static HangarChosen chosen[HANGAR_SHOWN_MAX];
	float within = -1.0f;
	uint32_t picked = hangar_choose(&hangar, &shown, &above, 10.0f, height, chosen, &within);
	bool ordered = picked == HANGAR_SHOWN_MAX;
	bool nearer = true;
	bool agree = true;
	bool is_chosen[43] = { false };
	for (uint32_t i = 0; i < picked; i++) {
		ordered = ordered && (i == 0 || chosen[i].stand.away <= chosen[i - 1].stand.away) && chosen[i].index < 40;
		if (chosen[i].index < 43)
			is_chosen[chosen[i].index] = true;
	}
	const float eye[3] = { above.eye.x, above.eye.y, above.eye.z };
	for (uint32_t i = 0; i < 40; i++) {
		float at[3];
		aircraft_place(shown.fix[i], 10.0f, at);
		const float off_by = sqrtf((at[0] - eye[0]) * (at[0] - eye[0]) + (at[1] - eye[1]) * (at[1] - eye[1]) +
			(at[2] - eye[2]) * (at[2] - eye[2]));
		// The pictures are drawn of those no nearer than `within` (plane.vert): each is a model or a picture.
		agree = agree && (off_by < within) == is_chosen[i];
		nearer = nearer && is_chosen[i] == (i >= 16);
	}
	check("hangar: of forty in the view the 24 nearest are drawn as models, the furthest first", ordered && nearer &&
		picked > 0 && chosen[0].index == 16 && chosen[picked - 1].index == 39);
	check("hangar: the distance the pictures are drawn from has every one of them a model or a picture, none both",
		agree && within > 0.0f && within < HANGAR_WITHIN);
	float plane_constants[AIRCRAFT_VERTEX_CONSTANTS];
	aircraft_vertex_constants(&above, 10.0f, width, height, within, plane_constants);
	check("hangar: plane.vert is told that distance", plane_constants[16 + 13] == within);
	shown.count = 5;
	picked = hangar_choose(&hangar, &shown, &above, 10.0f, height, chosen, &within);
	check("hangar: with five in the view all five are models, and the pictures are drawn from past them all",
		picked == 5 && within > chosen[0].stand.away && within <= HANGAR_WITHIN);
	shown.count = made;
	picked = hangar_choose(&hangar, &shown, &above, 10.0f + (float)AIRCRAFT_BELIEVED_S + 1.0f, height, chosen, &within);
	check("hangar: one unheard for five minutes is no model", picked == 0 && within == 0.0f);
	above.altitude = 0.06f;
	camera_update(&above, width / height);
	check("hangar: from over 300 km up none is drawn as a model, and none with no models or no sky",
		hangar_choose(&hangar, &shown, &above, 10.0f, height, chosen, &within) == 0 && within == 0.0f &&
		hangar_choose(NULL, &shown, &camera, 10.0f, height, chosen, &within) == 0 &&
		hangar_choose(&hangar, NULL, &camera, 10.0f, height, chosen, &within) == 0);
	free(file);
}

// The car's engine and gearbox (src/motor.h).
static void check_motor(void)
{
	const float step = 1.0f / 60.0f;
	Motor motor;
	motor_start(&motor);
	check("motor: an engine just started is at rest in first gear",
		motor.running && motor.rpm == MOTOR_IDLE_RPM && motor.gear == 1 && motor.throttle == 0.0f);
	bool rests = true;
	for (uint32_t i = 0; i < 180; i++) {
		motor_step(&motor, step, 0.0f, 0.0f, false);
		rests = rests && near(motor.rpm, MOTOR_IDLE_RPM, 1.0f) && motor.gear == 1;
	}
	check("motor: at a stand with no foot on the pedal it stays at rest",
		rests && motor.changes == 0 && fabsf(motor.load) < 0.01f);
	for (uint32_t i = 0; i < 120; i++)
		motor_step(&motor, step, 0.0f, 1.0f, false);
	check("motor: with the pedal down in a car that doesn't move it comes up to where it pulls, and no further",
		near(motor.rpm, MOTOR_STALL_RPM, 5.0f) && motor.gear == 1 && near(motor.throttle, 1.0f, 1e-3f) &&
		motor.load > 0.95f && motor.changes == 0);

	// From rest to 50 m/s in 20 s with the pedal down: up through the gears, the engine's turns falling at
	// each change, and never past the most it turns.
	motor_start(&motor);
	bool within = true;
	bool upward = true;
	uint32_t falls = 0;
	uint32_t changed_at = 0;
	float rpm_at_change = 0.0f;
	bool watching = false;
	for (uint32_t i = 0; i < 1200; i++) {
		const int32_t gear = motor.gear;
		const float rpm = motor.rpm;
		motor_step(&motor, step, 50.0f * (float)(i + 1) / 1200.0f, 1.0f, false);
		within = within && motor.rpm >= MOTOR_IDLE_RPM * 0.9f && motor.rpm <= MOTOR_MOST_RPM;
		upward = upward && (motor.gear == gear || motor.gear == gear + 1);
		if (motor.gear != gear) {
			changed_at = i;
			rpm_at_change = rpm;
			watching = true;
			upward = upward && rpm > 5800.0f && motor.throttle < 0.9f;
		}
		if (watching && i == changed_at + 24) {
			falls += motor.rpm < rpm_at_change - 1200.0f;
			watching = false;
		}
	}
	check("motor: with the pedal down it goes up through the gears near the most it turns, to fourth at 50 m/s",
		upward && motor.gear == 4 && motor.changes == 3 && near(motor.rpm, motor_wheels_rpm(4, 50.0f), 60.0f));
	check("motor: the engine's turns fall at each change up, and are never past the most nor under its rest",
		falls == 3 && within);
	for (uint32_t i = 0; i < 90; i++)
		motor_step(&motor, step, 50.0f, 0.0f, false);
	check("motor: with the foot off at speed it changes up, the throttle shuts and the wheels turn the engine",
		motor.gear == 5 && motor.throttle < 0.01f && motor.load < -0.8f &&
		near(motor.rpm, motor_wheels_rpm(5, 50.0f), 60.0f));
	bool downward = true;
	for (uint32_t i = 0; i < 600; i++) {
		const int32_t gear = motor.gear;
		motor_step(&motor, step, 50.0f * (1.0f - (float)(i + 1) / 600.0f), 0.0f, true);
		downward = downward && (motor.gear == gear || motor.gear == gear - 1) && motor.rpm >= MOTOR_IDLE_RPM * 0.9f;
	}
	check("motor: braking to a stand it comes down through the gears to first, the engine at rest",
		downward && motor.gear == 1 && near(motor.rpm, MOTOR_IDLE_RPM, 30.0f) && motor.changes == 8);
	for (uint32_t i = 0; i < 120; i++)
		motor_step(&motor, step, -2.0f, -1.0f, false);
	check("motor: backwards it is in the one gear it has for that, and the pedal opens the throttle",
		motor.gear == -1 && near(motor.throttle, 1.0f, 1e-3f) && near(motor.rpm, MOTOR_STALL_RPM, 5.0f));
	motor_step(&motor, step, 3.0f, 1.0f, false);
	check("motor: forwards again it is in first", motor.gear == 1);
	check("motor: the wheels' turns in a gear are the speed's, either way, a gear it hasn't being the nearest it has",
		near(motor_wheels_rpm(1, 10.0f), 4330.0f, 0.5f) && near(motor_wheels_rpm(5, -10.0f), 900.0f, 0.5f) &&
		near(motor_wheels_rpm(9, 10.0f), 900.0f, 0.5f) && near(motor_wheels_rpm(0, 10.0f), 4330.0f, 0.5f) &&
		near(motor_wheels_rpm(-1, -5.0f), 2350.0f, 0.5f));
	Motor off = { 0 };
	motor_step(&off, step, 20.0f, 1.0f, false);
	check("motor: an engine that was never started turns at nothing", off.rpm == 0.0f && off.gear == 0);
}

static void sound_put(uint8_t *at, uint32_t value)
{
	at[0] = (uint8_t)(value >> 24);
	at[1] = (uint8_t)(value >> 16);
	at[2] = (uint8_t)(value >> 8);
	at[3] = (uint8_t)value;
}

// How loud a channel of some frames is, the root of the mean of its squares, and how often it goes from under
// nothing to over it.
static float sound_loud(const float *frames, uint32_t count, uint32_t channel, uint32_t *rises)
{
	double sum = 0.0;
	float before = 0.0f;
	*rises = 0;
	for (uint32_t f = 0; f < count; f++) {
		const float *const samples = frames + (size_t)f * SOUND_FRAME_FLOATS + (size_t)channel * SOUND_FRAME_SAMPLES;
		for (uint32_t s = 0; s < SOUND_FRAME_SAMPLES; s++) {
			sum += (double)samples[s] * (double)samples[s];
			*rises += before < 0.0f && samples[s] >= 0.0f;
			before = samples[s] != 0.0f ? samples[s] : before;
		}
	}
	return (float)sqrt(sum / ((double)count * SOUND_FRAME_SAMPLES));
}

// The car's sound (src/sound.h): the bank of recordings and the mixer.
static void check_sound(void)
{
	// A bank made here: the engine at 1,000 turns a minute, a wave of 40 Hz, and at 3,000, one of 120 Hz, each a
	// whole number of waves long; a tyre's slide; and a thump.
	enum { CLIPS = 4, SAMPLES = 4800, TABLE = SOUND_HEADER_BYTES + CLIPS * SOUND_CLIP_BYTES };
	static uint8_t made[TABLE + CLIPS * SAMPLES * 2];
	static const uint32_t uses[CLIPS] = { SOUND_USE_ENGINE_ON, SOUND_USE_ENGINE_ON, SOUND_USE_SKID, SOUND_USE_THUMP };
	static const uint32_t rpms[CLIPS] = { 3000, 1000, 0, 0 };
	static const double waves[CLIPS] = { 12.0, 4.0, 150.0, 9.0 };
	memcpy(made, SOUND_MAGIC, 4);
	sound_put(made + 4, CLIPS);
	for (uint32_t clip = 0; clip < CLIPS; clip++) {
		uint8_t *const at = made + SOUND_HEADER_BYTES + clip * SOUND_CLIP_BYTES;
		const uint32_t start = TABLE + clip * SAMPLES * 2;
		sound_put(at, uses[clip]);
		sound_put(at + 4, rpms[clip]);
		sound_put(at + 8, 48000);
		sound_put(at + 12, SAMPLES);
		sound_put(at + 16, start);
		sound_put(at + 20, clip == 2 ? 480 : 0);
		for (uint32_t s = 0; s < SAMPLES; s++) {
			const double fades = clip == 3 ? exp(-(double)s / 900.0) : 1.0;
			const int32_t value = (int32_t)lrint(sin(6.283185307179586 * waves[clip] * (double)s / SAMPLES) * 9000.0 * fades);
			made[start + s * 2] = (uint8_t)((uint32_t)value >> 8);
			made[start + s * 2 + 1] = (uint8_t)value;
		}
	}
	static SoundBank bank;
	const bool opened = sound_bank_open(&bank, made, sizeof made);
	check("sound: a bank's clips are read, each with what it is for, its speed, its rate and where it loops from",
		opened && bank.clip_count == CLIPS && bank.clips[0].use == SOUND_USE_ENGINE_ON && bank.clips[0].rpm == 3000.0f &&
		bank.clips[1].rpm == 1000.0f && bank.clips[1].rate_hz == 48000.0f && bank.clips[1].count == SAMPLES &&
		bank.clips[2].use == SOUND_USE_SKID && bank.clips[2].loop_from == 480 &&
		bank.clips[3].samples == made + TABLE + 3 * SAMPLES * 2);
	static SoundBank other;
	static uint8_t spoilt[sizeof made];
	bool refused = !sound_bank_open(&other, made, sizeof made - 2) && !sound_bank_open(&other, made, TABLE - 1) &&
		!sound_bank_open(&other, made + 1, sizeof made - 1) && !sound_bank_open(&other, made, 7);
	memcpy(spoilt, made, sizeof made);
	sound_put(spoilt + SOUND_HEADER_BYTES, SOUND_USES);
	refused = refused && !sound_bank_open(&other, spoilt, sizeof spoilt);
	memcpy(spoilt, made, sizeof made);
	sound_put(spoilt + SOUND_HEADER_BYTES + 20, SAMPLES - 4);
	refused = refused && !sound_bank_open(&other, spoilt, sizeof spoilt);
	memcpy(spoilt, made, sizeof made);
	sound_put(spoilt + SOUND_HEADER_BYTES + 16, (uint32_t)sizeof made - 100);
	refused = refused && !sound_bank_open(&other, spoilt, sizeof spoilt);
	memcpy(spoilt, made, sizeof made);
	sound_put(spoilt + 4, SOUND_CLIPS_MAX + 1);
	refused = refused && !sound_bank_open(&other, spoilt, sizeof spoilt) && other.clip_count == 0;
	check("sound: a bank cut short, one with another name, and one whose clip is for nothing, loops from past its "
		"end or reaches past the file are refused", refused);
	check("sound: no file at all is a bank with no clips", sound_bank_open(&other, NULL, 0) && other.clip_count == 0);
	if (!opened)
		return;

	enum { FRAMES = 188 };
	static float frames[FRAMES * SOUND_FRAME_FLOATS];
	Sound *const sound = sound_create(&bank);
	check("sound: a mixer is made", sound != NULL);
	if (!sound)
		return;
	SoundScene scene = { 0 };
	bool silent = true;
	for (uint32_t f = 0; f < 20; f++) {
		sound_mix(sound, &scene, frames);
		for (uint32_t i = 0; i < SOUND_FRAME_FLOATS; i++)
			silent = silent && frames[i] == 0.0f;
	}
	check("sound: with no car there is silence, and the mixer counts what it makes",
		silent && sound_made(sound) == 20 * SOUND_FRAME_SAMPLES && sound_peak(sound) == 0.0f);

	// A car at a stand, the engine at each recording's own speed: that recording as it is, 40 waves a second
	// and 120. The first second is the engine starting; the next is listened to.
	uint32_t rises = 0;
	scene.car = true;
	scene.starts = 1;
	scene.throttle = 0.5f;
	scene.load = 0.5f;
	bool bounded = true;
	bool centre = true;
	float loud[3] = { 0.0f, 0.0f, 0.0f };
	uint32_t waves_heard[3] = { 0, 0, 0 };
	static const float speeds[3] = { 1000.0f, 3000.0f, 2000.0f };
	for (uint32_t which = 0; which < 3; which++) {
		scene.rpm = speeds[which];
		for (uint32_t pass = 0; pass < 2; pass++)
			for (uint32_t f = 0; f < FRAMES; f++)
				sound_mix(sound, &scene, frames + (size_t)f * SOUND_FRAME_FLOATS);
		for (size_t i = 0; i < (size_t)FRAMES * SOUND_FRAME_FLOATS; i++)
			bounded = bounded && isfinite(frames[i]) && fabsf(frames[i]) <= 1.0f;
		loud[which] = sound_loud(frames, FRAMES, 0, &waves_heard[which]);
		centre = centre && sound_loud(frames, FRAMES, 2, &rises) == 0.0f && sound_loud(frames, FRAMES, 3, &rises) == 0.0f &&
			near(sound_loud(frames, FRAMES, 1, &rises), loud[which], 1e-6f) &&
			near(sound_loud(frames, FRAMES, 4, &rises), loud[which] * 0.22f, loud[which] * 0.01f);
	}
	app_log("sound: the made-up engine at 1,000, 3,000 and 2,000 turns a minute is %.3f, %.3f and %.3f loud and "
		"goes up through nothing %u, %u and %u times a second", (double)loud[0], (double)loud[1], (double)loud[2],
		(unsigned)waves_heard[0], (unsigned)waves_heard[1], (unsigned)waves_heard[2]);
	// 188 frames are 1.0027 s.
	check("sound: the engine at a recording's own speed is that recording as it was made, 40 waves a second at "
		"1,000 turns a minute and 120 at 3,000", waves_heard[0] >= 39 && waves_heard[0] <= 41 &&
		waves_heard[1] >= 119 && waves_heard[1] <= 122 && loud[0] > 0.03f && loud[1] > 0.03f);
	check("sound: between two recordings the engine is both, each played at the speed between, and as loud",
		waves_heard[2] > waves_heard[0] + 15 && waves_heard[2] < waves_heard[1] - 15 && loud[2] > loud[0] * 0.6f &&
		loud[2] < loud[0] * 1.7f);
	check("sound: every sample is a number from -1 to 1, the engine is in front and a little behind, and nothing "
		"is in the middle or the low channel", bounded && centre);

	// A slide, a scrape and a thump each add to the engine at a stand, and are gone again after; at speed the
	// road and the wind are heard with it.
	scene.rpm = 3000.0f;
	for (uint32_t pass = 0; pass < 2; pass++)
		for (uint32_t f = 0; f < FRAMES; f++)
			sound_mix(sound, &scene, frames + (size_t)f * SOUND_FRAME_FLOATS);
	const float standing = sound_loud(frames, FRAMES, 0, &rises);
	scene.squeal = 1.0f;
	for (uint32_t f = 0; f < FRAMES; f++)
		sound_mix(sound, &scene, frames + (size_t)f * SOUND_FRAME_FLOATS);
	const float sliding = sound_loud(frames, FRAMES, 0, &rises);
	scene.squeal = 0.0f;
	scene.scrape = 1.0f;
	for (uint32_t pass = 0; pass < 2; pass++)
		for (uint32_t f = 0; f < FRAMES; f++)
			sound_mix(sound, &scene, frames + (size_t)f * SOUND_FRAME_FLOATS);
	const float scraping = sound_loud(frames, FRAMES, 0, &rises);
	scene.scrape = 0.0f;
	for (uint32_t pass = 0; pass < 3; pass++)
		for (uint32_t f = 0; f < FRAMES; f++)
			sound_mix(sound, &scene, frames + (size_t)f * SOUND_FRAME_FLOATS);
	const float after = sound_loud(frames, FRAMES, 0, &rises);
	scene.thumps++;
	scene.thump = 1.0f;
	for (uint32_t f = 0; f < 24; f++)
		sound_mix(sound, &scene, frames + (size_t)f * SOUND_FRAME_FLOATS);
	const float thumped = sound_loud(frames, 24, 0, &rises);
	const float low = sound_loud(frames, 24, 3, &rises);
	scene.speed_ms = 30.0f;
	for (uint32_t pass = 0; pass < 2; pass++)
		for (uint32_t f = 0; f < FRAMES; f++)
			sound_mix(sound, &scene, frames + (size_t)f * SOUND_FRAME_FLOATS);
	const float at_speed = sound_loud(frames, FRAMES, 0, &rises);
	bool at_speed_bounded = true;
	for (size_t i = 0; i < (size_t)FRAMES * SOUND_FRAME_FLOATS; i++)
		at_speed_bounded = at_speed_bounded && isfinite(frames[i]) && fabsf(frames[i]) <= 1.0f;
	app_log("sound: at a stand the front left channel is %.3f loud, %.3f sliding, %.3f scraping, %.3f after, and %.3f "
		"over a thump's eighth of a second, the low channel %.3f; at 30 m/s it is %.3f", (double)standing,
		(double)sliding, (double)scraping, (double)after, (double)thumped, (double)low, (double)at_speed);
	check("sound: a tyre that slides and a wall scraped along are each heard, and are gone again after",
		sliding > standing * 1.1f && scraping > standing * 1.1f && near(after, standing, standing * 0.03f));
	check("sound: a thump is heard, and in the low channel too", thumped > after * 1.1f && low > 0.01f);
	check("sound: at speed the road and the wind are heard with the engine, and no louder than three of it",
		at_speed > after * 1.05f && at_speed < after * 3.0f && at_speed_bounded);

	// A truck passing on the right is heard on the right, and is gone when it has gone.
	scene.passers[0] = (SoundPasser){ .id = 7, .away_m = 6.0f, .side = 1.0f, .ahead = 0.0f, .speed_ms = 20.0f,
		.nearing_ms = 0.0f, .heavy = 1.0f };
	scene.passer_count = 1;
	scene.speed_ms = 0.0f;
	scene.rpm = 1000.0f;
	for (uint32_t pass = 0; pass < 2; pass++)
		for (uint32_t f = 0; f < FRAMES; f++)
			sound_mix(sound, &scene, frames + (size_t)f * SOUND_FRAME_FLOATS);
	const float left = sound_loud(frames, FRAMES, 0, &rises);
	const float right = sound_loud(frames, FRAMES, 1, &rises);
	scene.passer_count = 0;
	for (uint32_t pass = 0; pass < 3; pass++)
		for (uint32_t f = 0; f < FRAMES; f++)
			sound_mix(sound, &scene, frames + (size_t)f * SOUND_FRAME_FLOATS);
	const float gone_left = sound_loud(frames, FRAMES, 0, &rises);
	const float gone_right = sound_loud(frames, FRAMES, 1, &rises);
	app_log("sound: with a truck 6 m to the right the left channel is %.3f loud and the right %.3f; with it gone "
		"%.3f and %.3f", (double)left, (double)right, (double)gone_left, (double)gone_right);
	check("sound: a truck that passes on the right is heard on the right, and no more when it has gone",
		right > left * 1.05f && near(gone_right, gone_left, gone_left * 0.01f) && gone_right < right);

	// Out of the car again, it dies away to silence.
	scene.car = false;
	for (uint32_t pass = 0; pass < 3; pass++)
		for (uint32_t f = 0; f < FRAMES; f++)
			sound_mix(sound, &scene, frames + (size_t)f * SOUND_FRAME_FLOATS);
	bool quiet = true;
	for (size_t i = (size_t)(FRAMES - 1) * SOUND_FRAME_FLOATS; i < (size_t)FRAMES * SOUND_FRAME_FLOATS; i++)
		quiet = quiet && frames[i] == 0.0f;
	check("sound: out of the car it dies away to silence, and the loudest it was made is known",
		quiet && sound_peak(sound) > 0.05f && sound_peak(sound) < 3.5f);
	sound_free(sound);

	// With no recordings the engine is made of sums, and is still heard.
	Sound *const sums = sound_create(&other);
	bool summed = sums != NULL;
	if (sums) {
		scene = (SoundScene){ .car = true, .rpm = 2500.0f, .throttle = 0.6f, .load = 0.6f, .starts = 1 };
		for (uint32_t f = 0; f < FRAMES; f++)
			sound_mix(sums, &scene, frames + (size_t)f * SOUND_FRAME_FLOATS);
		for (size_t i = 0; i < (size_t)FRAMES * SOUND_FRAME_FLOATS; i++)
			summed = summed && isfinite(frames[i]) && fabsf(frames[i]) <= 1.0f;
		summed = summed && sound_loud(frames, FRAMES, 0, &rises) > 0.01f;
		sound_free(sums);
	}
	check("sound: with no recordings the engine is made of sums, and is heard", summed);

	// The bank the build made of the recordings (tools/sounds.c).
	const char *const folder = getenv("APP_ATLAS");
	char path[512];
	(void)snprintf(path, sizeof path, "%s/sounds.bin", folder ? folder : ".");
	size_t size_bytes = 0;
	uint8_t *const file = read_file(path, &size_bytes);
	static SoundBank built;
	const bool read = file && sound_bank_open(&built, file, size_bytes) && built.clip_count > 0;
	check("sound: the bank the build made of the recordings is read", read);
	if (!read) {
		free(file);
		return;
	}
	uint32_t engines = 0;
	uint32_t others[SOUND_USES] = { 0 };
	bool rising = true;
	bool meet = true;
	float rpm_before = 0.0f;
	for (uint32_t i = 0; i < built.clip_count; i++) {
		const SoundClip *const clip = &built.clips[i];
		others[clip->use]++;
		const bool loops = clip->use == SOUND_USE_ENGINE_ON || clip->use == SOUND_USE_SKID;
		if (clip->use == SOUND_USE_ENGINE_ON) {
			engines++;
			rising = rising && clip->rpm > rpm_before && clip->rpm >= 800.0f && clip->rpm <= 8000.0f &&
				clip->count > (uint32_t)clip->rate_hz;
			rpm_before = clip->rpm;
		}
		if (!loops)
			continue;
		// Where a loop's end meets its start, the step is no more than the greatest step within it.
		float greatest = 0.0f;
		float before = 0.0f;
		for (uint32_t s = clip->loop_from; s < clip->count; s++) {
			const uint8_t *const at = clip->samples + (size_t)s * 2;
			const float value = (float)(int16_t)((uint16_t)at[0] << 8 | at[1]);
			if (s > clip->loop_from)
				greatest = fmaxf(greatest, fabsf(value - before));
			before = value;
		}
		const uint8_t *const first = clip->samples + (size_t)clip->loop_from * 2;
		const float seam = fabsf((float)(int16_t)((uint16_t)first[0] << 8 | first[1]) - before);
		meet = meet && seam <= greatest && greatest > 0.0f;
	}
	check("sound: the engine's recordings are in order of the speed each is of, a second or more each, with one "
		"of a slide, one of the engine started and one of a thump",
		engines >= 5 && rising && others[SOUND_USE_SKID] == 1 && others[SOUND_USE_START] == 1 &&
		others[SOUND_USE_THUMP] >= 1);
	check("sound: a loop's end meets its start with no more of a step than there is within it", meet);
	Sound *const real = sound_create(&built);
	bool heard = real != NULL;
	if (real) {
		// Through the gears: the engine from its rest to near the most it turns in six seconds, at speed.
		scene = (SoundScene){ .car = true, .throttle = 1.0f, .load = 1.0f, .starts = 1 };
		double sum = 0.0;
		bool numbers = true;
		for (uint32_t f = 0; f < FRAMES * 6; f++) {
			scene.rpm = 900.0f + 5600.0f * (float)f / (float)(FRAMES * 6);
			scene.speed_ms = 40.0f * (float)f / (float)(FRAMES * 6);
			sound_mix(real, &scene, frames);
			for (uint32_t s = 0; s < SOUND_FRAME_SAMPLES; s++) {
				numbers = numbers && isfinite(frames[s]) && fabsf(frames[s]) <= 1.0f;
				sum += (double)frames[s] * (double)frames[s];
			}
		}
		const double level = sqrt(sum / ((double)FRAMES * 6.0 * SOUND_FRAME_SAMPLES));
		app_log("sound: the car's own engine through six seconds from its rest to 6,500 turns a minute is %.3f loud, "
			"the loudest sample made %.2f", level, (double)sound_peak(real));
		heard = numbers && level > 0.05 && level < 0.6 && sound_peak(real) < 3.0f;
		sound_free(real);
	}
	check("sound: the car's own engine through the gears is heard, neither faint nor past what a speaker takes",
		heard);
	free(file);
}

int main(void)
{
	check_axes();
	check_camera();
	check_sun();
	check_stars();
	check_tile_keys();
	check_tile_patches();
	check_tile_views();
	check_tile_cache();
	check_tile_plan();
	check_pictures();
	check_forecast();
	check_cloudcast();
	check_clouds();
	check_city();
	check_terrain();
	check_city_near();
	check_city_view();
	check_city_sample();
	check_files();
	check_json();
	check_earth_tree();
	check_earth_view();
	check_earth_map();
	check_earth_foliage();
	check_earth_lumps();
	check_earth_adrift();
	check_earth_prune();
	check_earth_mesh();
	check_dxt();
	check_atlas();
	check_earth_grid();
	check_car();
	check_street();
	check_guard();
	check_roadbed();
	check_roads();
	check_minimap();
	check_roadway();
	check_leaves();
	check_aircraft();
	check_cams();
	check_traffic();
	check_fleet();
	check_hangar();
	check_motor();
	check_sound();
	app_log_checks();
	return failed ? 1 : 0;
}
