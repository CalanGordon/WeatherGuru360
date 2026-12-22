// Checks of the code that needs no console: the camera, the sun, the meshes and the pictures. The build workflow
// compiles and runs this on GitHub's machine before it builds the app, so a globe drawn mirrored, a sun on the wrong
// side or a map that doesn't decode stops the build and never reaches the console.
//
//   cc -std=gnu17 -isystem third_party/stb tests/host_test.c src/app_log.c src/camera.c src/image.c src/mesh.c
//     src/sun.c stb_impl.o -lm -pthread
// It reads the maps from assets/ and tests/, so it runs from the repository's root.

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../src/app_log.h"
#include "../src/camera.h"
#include "../src/image.h"
#include "../src/mesh.h"
#include "../src/sun.h"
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

	// Depth runs from 0 at the near plane to 1 at the far one, and the whole globe lies between, at every height.
	bool depths = true;
	for (float altitude = CAMERA_ALTITUDE_MIN; altitude <= CAMERA_ALTITUDE_MAX; altitude *= 1.5f) {
		camera.altitude = altitude;
		camera_update(&camera, width / height);
		const float *const m = camera.view_projection.m;
		const Vec3 points[2] = { sphere_point(camera.lat, camera.lon), vec3_scale(camera.forward, 1.0f) };
		for (int i = 0; i < 2; i++) {
			const Vec3 p = points[i];
			const float z = m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14];
			const float w = m[3] * p.x + m[7] * p.y + m[11] * p.z + m[15];
			depths = depths && w > 0.0f && z / w > 0.0f && z / w < 1.0f;
		}
	}
	check("camera: the globe's nearest and furthest points lie between the near and far planes", depths);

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

static void check_meshes(void)
{
	float (*const sphere)[SPHERE_VERTEX_FLOATS] = malloc(sizeof(float[SPHERE_VERTICES][SPHERE_VERTEX_FLOATS]));
	uint16_t *const indices = malloc(sizeof(uint16_t[SPHERE_INDICES]));
	float (*const stars)[STAR_VERTEX_FLOATS] = malloc(sizeof(float[STARS][STAR_VERTEX_FLOATS]));
	if (!sphere || !indices || !stars) {
		check("meshes: memory", false);
		return;
	}
	mesh_sphere(sphere, indices);
	bool on_sphere = true;
	bool placed = true;
	for (uint32_t i = 0; i < SPHERE_VERTICES; i++) {
		const float *const v = sphere[i];
		on_sphere = on_sphere && near(v[0] * v[0] + v[1] * v[1] + v[2] * v[2], 1.0f, 1e-5f);
		// Each vertex is where its place in the maps says: u is the longitude and v the latitude.
		const Vec3 point = sphere_point(APP_PI / 2.0f - v[4] * APP_PI, v[3] * 2.0f * APP_PI - APP_PI);
		placed = placed && near(point.x, v[0], 1e-5f) && near(point.y, v[1], 1e-5f) && near(point.z, v[2], 1e-5f);
	}
	check("sphere: every vertex is on the unit sphere", on_sphere);
	check("sphere: every vertex is where its map coordinates say", placed);
	const float *const first = sphere[0];
	const float *const last = sphere[SPHERE_VERTICES - 1];
	check("sphere: the maps' corners are the poles at the 180th meridian",
		first[3] == 0.0f && first[4] == 0.0f && near(first[1], 1.0f, 1e-6f) && last[3] == 1.0f && last[4] == 1.0f &&
			near(last[1], -1.0f, 1e-6f));

	bool in_range = true;
	bool outward = true;
	for (uint32_t i = 0; i < SPHERE_INDICES; i += 3) {
		in_range = in_range && indices[i] < SPHERE_VERTICES && indices[i + 1] < SPHERE_VERTICES &&
			indices[i + 2] < SPHERE_VERTICES;
		if (!in_range)
			break;
		const Vec3 a = { sphere[indices[i]][0], sphere[indices[i]][1], sphere[indices[i]][2] };
		const Vec3 b = { sphere[indices[i + 1]][0], sphere[indices[i + 1]][1], sphere[indices[i + 1]][2] };
		const Vec3 c = { sphere[indices[i + 2]][0], sphere[indices[i + 2]][1], sphere[indices[i + 2]][2] };
		const Vec3 normal = vec3_cross(vec3_sub(b, a), vec3_sub(c, a));
		// A triangle at a pole has two corners in one place and no area; the others all face out.
		outward = outward && vec3_dot(normal, vec3_add(a, vec3_add(b, c))) >= -1e-9f;
	}
	check("sphere: every index names a vertex", in_range);
	check("sphere: every triangle is counter-clockwise seen from outside", in_range && outward);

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
	free(indices);
	free(sphere);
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

int main(void)
{
	check_axes();
	check_camera();
	check_sun();
	check_meshes();
	check_pictures();
	app_log_checks();
	return failed ? 1 : 0;
}
