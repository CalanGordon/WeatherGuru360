// WeatherGuru 360: the Earth as it is now, on an Xbox 360. A globe with the sun, the night's city lights, the stars
// and the air where they really are, the live clouds once they have arrived over the network, and the ground in
// satellite tiles that sharpen as the camera comes down, to 10 m a pixel.
//
// The left stick flies over the globe and the triggers change height; the right stick tips the view up toward the
// horizon and turns it, and a click of it brings the view back level. A stops and starts the globe's slow turn, X
// hides the text, Y takes a screenshot, the D-pad moves the clock (left and right) and puts it back (up). Back ends
// the app, as does the Guide's Xbox Home.
//
// Started from xsdk's samples/template and samples/cube (MIT licence, copyright (c) 2026 Mena; LICENSES/xsdk-MIT.txt).

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "app_log.h"
#include "camera.h"
#include "globe.h"
#include "http.h"
#include "net.h"
#include "shot.h"
#include "sun.h"
#include "threads.h"
#include "tile_loader.h"
#include "xsdk/gpu.h"
#include "xsdk/kernel.h"
#include "xsdk/present.h"
#include "xsdk/splash.h"
#include "xsdk/text.h"
#include "xsdk/texture.h"
#include "xsdk/xam.h"

enum {
	BUFFERS = 2,
	SWAP_INTERVAL = 1,
	// The Guide's first opening held a frame up 2.7 s (xsdk:docs/HARDWARE.md, "The Guide, milestone 37").
	BEGIN_TIMEOUT_MS = 5000,
	FENCE_TIMEOUT_MS = 1000,
	MAX_WIDTH = 1280,
	CONTROLLERS = 4,
	EXIT_BUTTONS = INPUT_GAMEPAD_BACK,
	// The first frames show the day map alone, as it is, and the check reads the second of them.
	CHECK_FRAME = 1,
	// The check averages a square of pixels this wide, about a degree of the globe, as the map's small copy does.
	CHECK_BLOCK = 9,
	CHECK_TOLERANCE = 40,
	CHECK_DISTINCT = 60,
	TEXT_LINE_MAX = 128,
	EARTH_RADIUS_KM = 6371,
	EARTH_AROUND_M = 40075017,
	// The heights below which a screenshot is taken by itself, the first time the ground there is sharp.
	LOW_SHOTS = 2,
};

// Colours stay out of the enum (xsdk:docs/PITFALLS.md, "Colours in an enum").
static const uint32_t SPACE_ARGB = 0xFF000000;
static const uint32_t TITLE_ARGB = 0xFFFFFFFF;
static const uint32_t TEXT_ARGB = 0xFFD8E4F0;
static const uint32_t DIM_ARGB = 0xFF8098B0;

// Sticks at rest read a little off centre, so smaller readings count as none.
static const float STICK_DEAD_ZONE = 8000.0f;
static const float STICK_FULL = 32767.0f;
// Radians a second at full stick from high up; lower down the ground passes at the same speed on screen.
static const float FLY_RATE = 0.6f;
static const float FLY_HEIGHT_FULL = 1.5f;
// The height halves in under half a second at a full trigger.
static const float ZOOM_RATE = 1.6f;
// Radians a second the right stick turns the view and tips it, and how the view comes back level when it is clicked.
static const float LOOK_TURN_RATE = 1.3f;
static const float LOOK_TIP_RATE = 0.9f;
static const float LEVEL_SECONDS = 0.35f;
static const float LEVEL_DONE = 0.002f;
// How long the speeds take to follow the sticks, so starts and stops are smooth.
static const float FOLLOW_SECONDS = 0.18f;
// The globe's own slow turn when nobody is flying, and how long after the last touch it starts again.
static const float TURN_RATE = 0.035f;
static const float TURN_AFTER_SECONDS = 6.0f;
// The D-pad moves the clock an hour a second at first, and faster the longer it's held.
static const float CLOCK_RATE = 3600.0f;
static const float CLOCK_SPEED_UP = 1.5f;
// When the screenshots that need no button are taken, in seconds: after the start, and after the clouds arrive.
static const float SHOT_AT_SECONDS = 4.0f;
static const float SHOT_AFTER_CLOUDS_SECONDS = 5.0f;
static const float FRAME_SECONDS_MAX = 0.1f;
// About 300 km and 25 km up.
static const float low_shot_altitudes[LOW_SHOTS] = { 0.05f, 0.004f };

// Where the app starts: a third of the way round from the sun, so the day, the terminator and the night all show.
static const float START_LAT = 18.0f * APP_DEGREES;
static const float START_FROM_SUN = -55.0f * APP_DEGREES;
static const float START_ALTITUDE = 2.3f;

// The check's view, and four places in it whose colours in the day map differ, so a globe drawn mirrored, upside down
// or turned shows the wrong one somewhere.
static const float CHECK_LAT = 5.0f * APP_DEGREES;
static const float CHECK_LON = -30.0f * APP_DEGREES;
static const float CHECK_ALTITUDE = 2.2f;
typedef struct {
	float lat_degrees;
	float lon_degrees;
	const char *name;
} CheckPlace;
static const CheckPlace check_places[] = {
	{ 5.0f, -30.0f, "the Atlantic" },
	{ -5.0f, -62.0f, "the Amazon" },
	{ 23.0f, -2.0f, "the Sahara" },
	{ -20.0f, -18.0f, "the South Atlantic" },
};
enum { CHECK_PLACES = sizeof check_places / sizeof check_places[0] };

typedef struct {
	Globe globe;
	Camera camera;
	uint32_t width;
	uint32_t height;
	// Speeds that follow the sticks and triggers.
	float fly_across;
	float fly_ahead;
	float turn;
	float tip;
	float zoom;
	// The view is on its way back to straight down with north up.
	bool levelling;
	bool turning;
	float idle_seconds;
	// Seconds the D-pad has moved the clock from now, and how long it has been held.
	double clock_offset;
	float clock_held_seconds;
	bool hud;
	uint16_t buttons_before;
	float frame_seconds;
	double seconds;
	// When the clouds arrived, or negative; and which of the screenshots that need no button are taken.
	double clouds_at;
	bool shot_first;
	bool shot_clouds;
	bool shot_low[LOW_SHOTS];
	// Of the ground's tiles: the frames in which every patch showed its own tile, the finest level shown, and the
	// most patches a frame drew.
	uint32_t sharp_frames;
	uint32_t finest_shown;
	uint32_t patches_most;
} App;

static double seconds_now(void)
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (double)now.tv_sec + (double)now.tv_nsec / 1e9;
}

// The pad that steers: the first controller connected. The buttons down on any of the four go in *buttons.
static INPUT_GAMEPAD read_pads(uint16_t *buttons)
{
	INPUT_GAMEPAD first = { 0 };
	bool found = false;
	*buttons = 0;
	for (uint32_t i = 0; i < CONTROLLERS; i++) {
		INPUT_STATE state = { 0 };
		if (XamInputGetState(i, 0, &state) != ERROR_SUCCESS)
			continue;
		*buttons |= state.gamepad.buttons;
		if (!found)
			first = state.gamepad;
		found = true;
	}
	return first;
}

// Whether Back was pressed to end the app. It counts only once it has been seen up with the Guide closed, so the
// press that closes the Guide, or one held as the app starts, doesn't end it: a title that ends while the Guide is
// open hangs (xsdk:docs/PITFALLS.md, "Ending under the Guide").
static bool exit_pressed(uint16_t buttons)
{
	static bool armed;
	const bool guide_open = xsdk_system_ui_open();
	const bool down = buttons & EXIT_BUTTONS;
	if (guide_open || !down) {
		armed = !guide_open;
		return false;
	}
	return armed;
}

// A stick's reading from -1 to 1, 0 inside the dead zone and rising smoothly from its edge.
static float stick(int16_t value)
{
	const float reading = (float)value;
	const float size = fabsf(reading);
	if (size < STICK_DEAD_ZONE)
		return 0.0f;
	const float scaled = (size - STICK_DEAD_ZONE) / (STICK_FULL - STICK_DEAD_ZONE);
	return copysignf(scaled > 1.0f ? 1.0f : scaled, reading);
}

// Moves the camera and the clock by what the pad says, over `seconds`.
static void steer(App *app, const INPUT_GAMEPAD *pad, uint16_t buttons, float seconds)
{
	const uint16_t pressed = buttons & (uint16_t)~app->buttons_before;
	app->buttons_before = buttons;
	if (pressed & INPUT_GAMEPAD_A)
		app->turning = !app->turning;
	if (pressed & INPUT_GAMEPAD_X)
		app->hud = !app->hud;

	const float across = stick(pad->thumb_lx);
	const float ahead = stick(pad->thumb_ly);
	const float turn = stick(pad->thumb_rx);
	const float tip = stick(pad->thumb_ry);
	const float closer = ((float)pad->right_trigger - (float)pad->left_trigger) / 255.0f;
	const bool touched = across != 0.0f || ahead != 0.0f || turn != 0.0f || tip != 0.0f || closer != 0.0f;
	app->idle_seconds = touched ? 0.0f : app->idle_seconds + seconds;

	const float follow = 1.0f - expf(-seconds / FOLLOW_SECONDS);
	app->fly_across += (across * FLY_RATE - app->fly_across) * follow;
	app->fly_ahead += (ahead * FLY_RATE - app->fly_ahead) * follow;
	app->turn += (turn * LOOK_TURN_RATE - app->turn) * follow;
	app->tip += (tip * LOOK_TIP_RATE - app->tip) * follow;
	app->zoom += (closer * ZOOM_RATE - app->zoom) * follow;

	Camera *const camera = &app->camera;
	// A click of the right stick brings the view back to straight down with north up; the stick itself stops that.
	if (pressed & INPUT_GAMEPAD_RIGHT_THUMB)
		app->levelling = true;
	if (turn != 0.0f || tip != 0.0f)
		app->levelling = false;
	if (app->levelling) {
		const float left = expf(-seconds / LEVEL_SECONDS);
		camera->tilt *= left;
		camera->heading *= left;
		app->levelling = camera->tilt > LEVEL_DONE || fabsf(camera->heading) > LEVEL_DONE;
	}
	camera->heading += app->turn * seconds;
	if (camera->heading > APP_PI)
		camera->heading -= 2.0f * APP_PI;
	if (camera->heading < -APP_PI)
		camera->heading += 2.0f * APP_PI;
	camera->tilt = fminf(fmaxf(camera->tilt + app->tip * seconds, 0.0f), CAMERA_TILT_MAX);

	// The left stick flies along the ground as the frame shows it: up the frame is the way the camera faces.
	const float reach = camera->altitude < FLY_HEIGHT_FULL ? camera->altitude : FLY_HEIGHT_FULL;
	const float sin_heading = sinf(camera->heading);
	const float cos_heading = cosf(camera->heading);
	const float north = app->fly_ahead * cos_heading - app->fly_across * sin_heading;
	const float east = app->fly_ahead * sin_heading + app->fly_across * cos_heading;
	// A degree of longitude is shorter the nearer the pole, and the ground should pass at the same speed.
	camera->lon += east * reach * seconds / fmaxf(cosf(camera->lat), 0.1f);
	camera->lat += north * reach * seconds;
	if (app->turning && app->idle_seconds > TURN_AFTER_SECONDS)
		camera->lon += TURN_RATE * seconds;
	camera->altitude *= expf(-app->zoom * seconds);
	if (camera->lon > APP_PI)
		camera->lon -= 2.0f * APP_PI;
	if (camera->lon < -APP_PI)
		camera->lon += 2.0f * APP_PI;
	camera->lat = fminf(fmaxf(camera->lat, -CAMERA_LAT_MAX), CAMERA_LAT_MAX);
	camera->altitude = fminf(fmaxf(camera->altitude, CAMERA_ALTITUDE_MIN), CAMERA_ALTITUDE_MAX);

	const bool later = buttons & INPUT_GAMEPAD_DPAD_RIGHT;
	const bool earlier = buttons & INPUT_GAMEPAD_DPAD_LEFT;
	if (later != earlier) {
		app->clock_held_seconds += seconds;
		const double rate = CLOCK_RATE * (1.0 + CLOCK_SPEED_UP * app->clock_held_seconds * app->clock_held_seconds);
		app->clock_offset += (later ? rate : -rate) * seconds;
	} else {
		app->clock_held_seconds = 0.0f;
	}
	if (pressed & INPUT_GAMEPAD_DPAD_UP)
		app->clock_offset = 0.0;
}

// The moment the globe shows: the console's clock, put right by the network's if that has been heard, and moved by the
// D-pad.
static time_t shown_time(const App *app)
{
	return time(NULL) + (time_t)net_clock_correction() + (time_t)app->clock_offset;
}

static void draw_hud(const App *app, time_t utc)
{
	// Inside the part of the picture every television shows.
	const int32_t left = (int32_t)(app->width / 20);
	const int32_t top = (int32_t)(app->height / 18);
	const uint32_t big = app->width >= MAX_WIDTH ? 2 : 1;
	const int32_t big_line = (int32_t)(XSDK_TEXT_CELL_HEIGHT * big);
	const int32_t line = (int32_t)XSDK_TEXT_CELL_HEIGHT;
	char text[TEXT_LINE_MAX];

	xsdk_text_draw(left, top, big, TITLE_ARGB, "WeatherGuru 360");

	const Camera *const camera = &app->camera;
	const float lat = camera->lat / APP_DEGREES;
	const float lon = camera->lon / APP_DEGREES;
	(void)snprintf(text, sizeof text, "%.2f\xC2\xB0%c  %.2f\xC2\xB0%c   %.0f km up", fabsf(lat), lat < 0.0f ? 'S' : 'N',
		fabsf(lon), lon < 0.0f ? 'W' : 'E', camera->height * EARTH_RADIUS_KM);
	xsdk_text_draw(left, top + big_line + line / 2, 1, TEXT_ARGB, text);

	struct tm tm;
	gmtime_r(&utc, &tm);
	char when[48];
	(void)strftime(when, sizeof when, "%a %d %b %Y  %H:%M UTC", &tm);
	const double hours = app->clock_offset / 3600.0;
	if (fabs(hours) >= 0.05)
		(void)snprintf(text, sizeof text, "%s  (%+.1f h from now)", when, hours);
	else
		(void)snprintf(text, sizeof text, "%s", when);
	xsdk_text_draw(left, top + big_line + line * 2, 1, TEXT_ARGB, text);

	net_status(text, sizeof text);
	xsdk_text_draw(left, top + big_line + line * 7 / 2, 1, DIM_ARGB, text);

	const Globe *const globe = &app->globe;
	if (globe->finest_shown == 0) {
		(void)snprintf(text, sizeof text, "Ground: NASA Blue Marble, satellite tiles on the way");
	} else {
		// A level's tiles are 256 pixels each, twice as many round the equator a level.
		const float metres = (float)EARTH_AROUND_M / (float)(512u << globe->finest_shown);
		const uint32_t to_come = globe->patch_count - globe->patches_sharp;
		char sharpening[40] = "";
		if (to_come > 0)
			(void)snprintf(sharpening, sizeof sharpening, ", sharpening (%u to come)", (unsigned)to_come);
		if (metres >= 1000.0f)
			(void)snprintf(text, sizeof text, "Ground: Sentinel-2, %.1f km a pixel%s", metres / 1000.0f, sharpening);
		else
			(void)snprintf(text, sizeof text, "Ground: Sentinel-2, %.0f m a pixel%s", metres, sharpening);
	}
	xsdk_text_draw(left, top + big_line + line * 5, 1, DIM_ARGB, text);

	uint32_t text_width = 0;
	uint32_t text_height = 0;
	(void)snprintf(text, sizeof text, "%.0f fps", app->frame_seconds > 0.0f ? 1.0f / app->frame_seconds : 0.0f);
	xsdk_text_measure(text, 1, &text_width, &text_height);
	xsdk_text_draw((int32_t)(app->width - text_width) - left, top, 1, DIM_ARGB, text);

	const int32_t bottom = (int32_t)app->height - top - line;
	xsdk_text_draw(left, bottom - line * 3, 1, DIM_ARGB,
		"Left stick: fly   Right stick: look (click: level)   Triggers: height   A: spin   D-pad: clock   X: text"
		"   Y: screenshot   Back: exit");
	// EOX's licence asks for these words.
	xsdk_text_draw(left, bottom - line * 3 / 2, 1, DIM_ARGB,
		"Ground: EOxCloudless https://cloudless.eox.at by EOX IT Services GmbH"
		" (Contains modified Copernicus Sentinel data 2016)");
	xsdk_text_draw(left, bottom, 1, DIM_ARGB,
		"Maps: NASA Blue Marble and Black Marble, through GIBS.   Clouds: NOAA nowCOAST.   Time: Open-Meteo.");
}

// The average colour of the CHECK_BLOCK pixels square about (x, y) of a frame the GPU has resolved, as 0x00RRGGBB.
// The frame lies in memory as a tiled texture does, so a download untiles it, and its words hold blue, green, red,
// then alpha (xsdk:docs/HARDWARE.md, "A title's buffer on screen").
static bool frame_block(const App *app, uint32_t address, int32_t x, int32_t y, uint32_t *rgb)
{
	const int32_t reach = CHECK_BLOCK / 2;
	XsdkTexture frame;
	if (app->width > MAX_WIDTH || x < reach || y < reach || x + reach >= (int32_t)app->width ||
		y + reach >= (int32_t)app->height ||
		!NT_SUCCESS(xsdk_texture_init(&frame, XSDK_FORMAT_A8R8G8B8, app->width, app->height, 1, true)))
		return false;
	xsdk_texture_attach(&frame, xsdk_present_pixels(address));
	static uint32_t rows[CHECK_BLOCK][MAX_WIDTH];
	xsdk_texture_download_rows(&frame, 0, (uint32_t)(y - reach), CHECK_BLOCK, rows, sizeof rows[0]);
	uint32_t sums[3] = { 0, 0, 0 };
	for (int32_t row = 0; row < CHECK_BLOCK; row++) {
		for (int32_t column = x - reach; column <= x + reach; column++) {
			const uint32_t word = rows[row][column];
			sums[0] += word >> 8 & 0xFF;
			sums[1] += word >> 16 & 0xFF;
			sums[2] += word >> 24;
		}
	}
	const uint32_t count = CHECK_BLOCK * CHECK_BLOCK;
	*rgb = sums[0] / count << 16 | sums[1] / count << 8 | sums[2] / count;
	return true;
}

// The largest difference between two colours' red, green or blue.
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

// Once the GPU has finished the check's frame: each of the check's places shows the day map's colour for that place,
// and the frame's corner shows space.
static void check_frame(const App *app, uint32_t address)
{
	const NTSTATUS status = xsdk_gpu_wait(xsdk_gpu_fence(), FENCE_TIMEOUT_MS);
	if (!NT_SUCCESS(status))
		app_log("app: xsdk_gpu_wait failed: 0x%08X", (unsigned)status);
	bool all = NT_SUCCESS(status);
	uint32_t wanted[CHECK_PLACES] = { 0 };
	for (uint32_t i = 0; i < CHECK_PLACES; i++) {
		const float lat = check_places[i].lat_degrees * APP_DEGREES;
		const float lon = check_places[i].lon_degrees * APP_DEGREES;
		wanted[i] = image_at(&app->globe.day_small, lat, lon);
		float x = 0.0f;
		float y = 0.0f;
		uint32_t drawn = 0;
		const bool got = NT_SUCCESS(status) &&
			camera_project(&app->camera, sphere_point(lat, lon), (float)app->width, (float)app->height, &x, &y) &&
			frame_block(app, address, (int32_t)x, (int32_t)y, &drawn);
		const bool matches = got && colour_distance(drawn, wanted[i]) <= CHECK_TOLERANCE;
		app_log("app: %s, at pixel (%d, %d), is %06X in the day map and %06X in the frame%s", check_places[i].name,
			(int)x, (int)y, (unsigned)wanted[i], (unsigned)drawn, matches ? "" : ": not a match");
		all = all && matches;
	}
	// The places must differ in the map, or matching them would say nothing of where each was drawn.
	const bool distinct = colour_distance(wanted[1], wanted[2]) > CHECK_DISTINCT &&
		colour_distance(wanted[0], wanted[1]) > CHECK_DISTINCT / 2 &&
		colour_distance(wanted[0], wanted[2]) > CHECK_DISTINCT;
	app_check("app: the day map's sea, forest and desert differ enough to tell apart", distinct);
	app_check("app: the globe shows each of four places where the camera's view puts it", all);

	uint32_t corner = 0xFFFFFF;
	const bool got = NT_SUCCESS(status) && frame_block(app, address, CHECK_BLOCK, CHECK_BLOCK, &corner);
	if (got && corner != 0)
		app_log("app: the frame's corner held %06X", (unsigned)corner);
	app_check("app: the frame's corner, off the globe, is black space", got && corner == 0);
}

// Each frame: read the pads, move the camera, draw the globe and the text into eDRAM, then resolve eDRAM into the next
// front buffer and show it. A resolve undoes the target and the draws' state, so everything is set again every frame.
static void run(App *app)
{
	const float aspect = (float)app->width / (float)app->height;
	double before = seconds_now();
	for (uint32_t frame = 0;; frame++) {
		uint16_t buttons = 0;
		const INPUT_GAMEPAD pad = read_pads(&buttons);
		if (exit_pressed(buttons)) {
			app_log("app: Back pressed after %u frames", (unsigned)frame);
			return;
		}
		const double now = seconds_now();
		// A frame held up, by the Guide or a map arriving, moves the camera no further than a slow one would.
		const float seconds = fminf((float)(now - before), FRAME_SECONDS_MAX);
		before = now;
		app->seconds += seconds;
		// Smoothed over about half a second, for the frame rate on screen.
		app->frame_seconds += (seconds - app->frame_seconds) * 0.05f;

		const bool checking = frame <= CHECK_FRAME;
		const bool shot_button = buttons & (uint16_t)~app->buttons_before & INPUT_GAMEPAD_Y;
		if (!checking) {
			if (frame == CHECK_FRAME + 1) {
				// From the check's view to the start's.
				float sun_lat = 0.0f;
				float sun_lon = 0.0f;
				sun_subsolar_point(shown_time(app), &sun_lat, &sun_lon);
				app->camera.lat = START_LAT;
				app->camera.lon = sun_lon + START_FROM_SUN;
				app->camera.altitude = START_ALTITUDE;
				app->buttons_before = buttons;
			}
			steer(app, &pad, buttons, seconds);
			globe_advance(&app->globe, seconds);
		}
		Gray clouds;
		if (net_take_clouds(&clouds)) {
			const double start = seconds_now();
			if (globe_set_clouds(&app->globe, &clouds)) {
				app->clouds_at = app->seconds;
				app_log("app: the clouds map is on the globe, %ux%u, after %.2f s of this frame", (unsigned)clouds.width,
					(unsigned)clouds.height, seconds_now() - start);
			}
			gray_free(&clouds);
		}
		camera_update(&app->camera, aspect);
		const time_t utc = shown_time(app);
		const GlobeFrame globe_frame = {
			.utc = utc,
			.plain = checking,
			.number = frame,
			.seconds = (float)app->seconds,
			.height = (float)app->height,
		};
		globe_prepare(&app->globe, &app->camera, &globe_frame);
		const bool sharp = !checking && app->globe.patches_sharp == app->globe.patch_count;
		app->sharp_frames += sharp;
		if (app->globe.finest_shown > app->finest_shown)
			app->finest_shown = app->globe.finest_shown;
		if (app->globe.patch_count > app->patches_most)
			app->patches_most = app->globe.patch_count;

		uint32_t address;
		const NTSTATUS status = xsdk_present_begin(&address, BEGIN_TIMEOUT_MS);
		if (!NT_SUCCESS(status)) {
			app_log("app: xsdk_present_begin failed at frame %u: 0x%08X", (unsigned)frame, (unsigned)status);
			return;
		}
		if (frame == 0) {
			// eDRAM holds whatever was drawn last, depth too, until the first resolve clears it; this one's copy is
			// drawn over by the frame's own, below.
			xsdk_gpu_set_target(app->width, app->height);
			xsdk_gpu_resolve(address, app->width, app->height, SPACE_ARGB);
		}
		xsdk_gpu_set_target(app->width, app->height);
		globe_draw(&app->globe, &app->camera, &globe_frame);
		if (app->hud && !checking)
			draw_hud(app, utc);
		// The resolve copies eDRAM into the front buffer, then clears eDRAM for the next frame.
		xsdk_gpu_resolve(address, app->width, app->height, SPACE_ARGB);
		if (frame == CHECK_FRAME)
			check_frame(app, address);

		const char *why = NULL;
		if (shot_button && !checking) {
			why = "the Y button";
		} else if (!app->shot_first && app->seconds >= SHOT_AT_SECONDS) {
			app->shot_first = true;
			why = "a few seconds after the start";
		} else if (!app->shot_clouds && app->clouds_at >= 0.0 &&
			app->seconds >= app->clouds_at + SHOT_AFTER_CLOUDS_SECONDS) {
			app->shot_clouds = true;
			why = "a few seconds after the clouds arrived";
		} else if (sharp) {
			static const char *const low_shot_names[LOW_SHOTS] = {
				"the ground first sharp from under 300 km",
				"the ground first sharp from under 25 km",
			};
			for (uint32_t i = 0; i < LOW_SHOTS && !why; i++) {
				if (!app->shot_low[i] && app->camera.altitude < low_shot_altitudes[i]) {
					app->shot_low[i] = true;
					why = low_shot_names[i];
				}
			}
		}
		if (why)
			(void)shot_take(address, app->width, app->height, why);
		xsdk_present_end();
	}
}

// Ends the network's threads, and libcurl with them unless one is still busy, which the title's exit then ends.
static void stop_network(void)
{
	http_stop();
	const bool net_ended = net_stop();
	const bool tiles_ended = tile_loader_stop();
	if (net_ended && tiles_ended)
		http_finish();
}

int main(void)
{
	app_log("app: WeatherGuru 360; press Back to end");
	NTSTATUS status = xsdk_gpu_open();
	if (!NT_SUCCESS(status)) {
		app_log("app: xsdk_gpu_open failed: 0x%08X", (unsigned)status);
		return 1;
	}
	// From here the title's exit gives back whatever is still open. The logo stays up while the maps load.
	const NTSTATUS splash = xsdk_splash_begin();
	if (!NT_SUCCESS(splash))
		app_log("app: xsdk_splash_begin failed: 0x%08X", (unsigned)splash);
	status = xsdk_text_open();
	if (!NT_SUCCESS(status)) {
		app_log("app: xsdk_text_open failed: 0x%08X", (unsigned)status);
		return 1;
	}
	threads_init();
	// The network's threads start now, so the clouds and the first tiles are on their way while the maps load.
	const bool http = http_start();
	if (http) {
		net_start();
		tile_loader_start();
	}
	static App app;
	app.hud = true;
	app.turning = true;
	// Turning from the start, not after a wait as it does once the sticks have been touched.
	app.idle_seconds = TURN_AFTER_SECONDS * 2.0f;
	app.clouds_at = -1.0;
	app.frame_seconds = 1.0f / 60.0f;
	app.camera = (Camera){ .lat = CHECK_LAT, .lon = CHECK_LON, .altitude = CHECK_ALTITUDE };
	const double start = seconds_now();
	if (!globe_create(&app.globe)) {
		stop_network();
		return 1;
	}
	app_log("app: the globe was ready in %.2f s", seconds_now() - start);

	status = xsdk_present_open(XSDK_DISPLAY_720P, BUFFERS, SWAP_INTERVAL, &app.width, &app.height);
	if (!NT_SUCCESS(status)) {
		app_log("app: xsdk_present_open failed: 0x%08X", (unsigned)status);
		stop_network();
		return 1;
	}
	app_log("app: the display is %ux%u", (unsigned)app.width, (unsigned)app.height);
	run(&app);
	// The clouds come over HTTPS, so this is also the whole of the network working: an address, a name looked up, a
	// certificate checked, a picture decoded. It fails when the app is left before they arrive, about ten seconds.
	app_check("app: the live clouds map reached the globe", app.clouds_at >= 0.0);
	// The same for the ground: tiles fetched or read from the cache, decoded, made into textures and drawn, until
	// every patch in view had its own. It fails without a network the first time, and when the app is left at once.
	TileLoaderCounts tiles;
	tile_loader_counts(&tiles);
	app_log("app: %u tiles from the cache, %u from the network in %u KB, %u failed; %u made into textures in %.2f ms each",
		(unsigned)tiles.from_cache, (unsigned)tiles.from_network, (unsigned)(tiles.network_bytes / 1024),
		(unsigned)tiles.failed, (unsigned)app.globe.tiles_taken,
		app.globe.tiles_taken ? app.globe.take_seconds * 1000.0 / app.globe.tiles_taken : 0.0);
	app_log("app: the finest tiles shown were level %u; at most %u patches a frame; %u frames with every patch sharp",
		(unsigned)app.finest_shown, (unsigned)app.patches_most, (unsigned)app.sharp_frames);
	app_check("app: satellite tiles reached the globe as textures", app.globe.tiles_taken > 0);
	app_check("app: every patch of ground in view came to show its own tile", app.sharp_frames > 0);

	XsdkPresentStats stats;
	xsdk_present_stats(&stats);
	app_log("app: %u frames shown in %.1f s, %u vblanks missed", (unsigned)stats.flips, app.seconds,
		(unsigned)stats.missed);
	stop_network();
	shot_finish();
	xsdk_present_close();
	globe_destroy(&app.globe);
	xsdk_text_close();
	status = xsdk_gpu_close();
	if (!NT_SUCCESS(status))
		app_log("app: xsdk_gpu_close failed: 0x%08X", (unsigned)status);
	app_log("app: done");
	app_log_checks();
	return 0;
}
