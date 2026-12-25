// WeatherGuru 360: the Earth as it is now, on an Xbox 360. A globe with the sun, the night's city lights, the stars
// and the air where they really are, the live clouds once they have arrived over the network, and the ground in
// satellite tiles that sharpen as the camera comes down, to 10 m a pixel.
//
// The left stick flies over the globe and the triggers change height; the right stick tips the view up toward the
// horizon and turns it, and a click of it brings the view back level. A stops and starts the globe's slow turn, X
// hides the text, Y takes a screenshot, the D-pad moves the clock (left and right) and puts it back (up), and
// D-pad down hides the borders and the names of places, and shows them again. Back ends
// the app, as does the Guide's Xbox Home.
//
// Started from xsdk's samples/template and samples/cube (MIT licence, copyright (c) 2026 Mena; LICENSES/xsdk-MIT.txt).

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "aircraft_loader.h"
#include "app_log.h"
#include "assets.h"
#include "cams_loader.h"
#include "camera.h"
#include "car.h"
#include "earth.h"
#include "earth_loader.h"
#include "forecast.h"
#include "globe.h"
#include "guard.h"
#include "guard_watch.h"
#include "http.h"
#include "map_loader.h"
#include "motor.h"
#include "net.h"
#include "leaves.h"
#include "roadbed.h"
#include "shot.h"
#include "sound_out.h"
#include "street_loader.h"
#include "sun.h"
#include "terrain_loader.h"
#include "threads.h"
#include "city_loader.h"
#include "tile_loader.h"
#include "video.h"
#include "weather.h"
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
	TEXT_LINE_MAX = 160,
	CREDITS_MAX = 10,
	// The room for the names of whose pictures Google's tiles in view are: a line of the screen.
	OWNERS_MAX = 100,
	// How long the network is silent, with requests waiting, before the screen says so.
	SILENCE_SHOWN_S = 5,
	// How long the screen says that the app stopped and started itself again.
	RESUMED_SHOWN_S = 40,
	// The map of the car's ground (roadbed.h): how many meshes answer for one, how many of its rows are made a
	// frame, and how many frames a map stands before another is made for new meshes.
	BED_NEAR_MAX = 48,
	BED_ROWS_A_FRAME = 10,
	BED_FRAMES_LEAST = 20,
	// The lines of where the street's photographs are: how many meshes give a square of them its heights, how
	// many pieces have their ribbons written a frame, and how often the nearest photograph to the car is looked
	// for, in frames.
	LINES_NEAR_MAX = 48,
	// The meshes of Google's near a place the traffic asks the height of.
	TRAFFIC_NEAR_MAX = 48,
	LINES_PIECES_A_FRAME = 320,
	HINT_EVERY_FRAMES = 12,
	EARTH_RADIUS_KM = 6371,
	EARTH_AROUND_M = 40075017,
	// The heights below which a screenshot is taken by itself, the first time the ground there is sharp.
	LOW_SHOTS = 2,
	// The forecast's bar of colours, in pixels.
	LEGEND_WIDTH = 360,
	LEGEND_HEIGHT = 14,
	// The card at the top left: how wide its lines may be, and how far its panel reaches past them, pixels.
	HUD_CARD_WIDTH = 440,
	HUD_PAD = 12,
	// The lines of what the buttons do, and the most a line names.
	HINT_ROWS = 2,
	HINTS_MAX = 9,
	// The cross in the frame's middle: how far each arm reaches from it, and how thick it is, pixels.
	CROSS_REACH = 7,
	CROSS_THICK = 2,
	// An aircraft is the one under the cross when the cross is within this many pixels of it, and the ring
	// drawn about it then is this many across by half.
	AIRCRAFT_PICK_PX = 26,
	AIRCRAFT_RING_PX = 15,
	// A camera's mark is the one under the cross within this many pixels of it, the ring drawn about it
	// then is this many across by half, and the marks within this many of the frame's middle are named,
	// from close by, in this many letters at the most; the one under the cross in more.
	CAM_PICK_PX = 22,
	CAM_RING_PX = 13,
	CAM_NAMES_WITHIN_PX = 300,
	CAM_NAME_LETTERS = 60,
	CAM_NAME_SHORT_LETTERS = 28,
	// The picture of the camera watched, in its box at the bottom right: the box's width at the most, the
	// room about it in its panel, and the lines of words under it.
	FEED_WIDTH = 384,
	FEED_PAD = 8,
	FEED_LINES = 2,
	// The clouds' check wants at least this many places of each kind, thick with cloud and clear, to judge by, and
	// this many in a hundred of each drawn as the map has them.
	CLOUD_PLACES_MIN = 3,
	// One place thick with cloud is enough to tell a map drawn off its place by: fair weather has few.
	CLOUD_THICK_MIN = 1,
	CLOUD_PLACES_RIGHT = 85,
};

// Colours stay out of the enum (xsdk:docs/PITFALLS.md, "Colours in an enum").
static const uint32_t SPACE_ARGB = 0xFF000000;
static const uint32_t TITLE_ARGB = 0xFFFFFFFF;
static const uint32_t TEXT_ARGB = 0xFFD8E4F0;
static const uint32_t DIM_ARGB = 0xFF8098B0;
// Whose the app is, as it says of itself under its name.
static const char DEVELOPER[] = "Calan Gordon Technologies";
// The panels under the app's text: dark, the picture showing through, with a faint light edge. The developer's
// line and the lit things are the accent's blue; a key's name is near white; and the pad's four buttons have
// the colours they have on the pad.
static const uint32_t PANEL_ARGB = 0xB8081018;
static const uint32_t PANEL_EDGE_ARGB = 0x5090B8E0;
static const uint32_t ACCENT_ARGB = 0xFF58C0FF;
static const uint32_t KEY_ARGB = 0xFFF4F8FC;
static const uint32_t PAD_A_ARGB = 0xFF6CC644;
static const uint32_t PAD_B_ARGB = 0xFFE8503C;
static const uint32_t PAD_X_ARGB = 0xFF4090F0;
static const uint32_t PAD_Y_ARGB = 0xFFF0C030;
// The cross in the frame's middle, and the dark about it that keeps it in sight over snow.
static const uint32_t CROSS_ARGB = 0xE0FFFFFF;
static const uint32_t CROSS_SHADE_ARGB = 0x70000000;
// The aircraft's names are their pictures' yellow. They are of now, so show for no other hour, and come and
// go in this long. A name is written beside one only from under this height, in Earth radii, 3,000 km: from
// further out only the one under the cross is named.
static const uint32_t PLANE_ARGB = 0xFFFFE27A;
static const float AIRCRAFT_FADE_S = 0.6f;
static const double AIRCRAFT_NOW_WITHIN_S = 300.0;
static const float AIRCRAFT_NAMES_UNDER = 0.47f;
// The cameras' names are their marks' blue, written beside them from under this height, in Earth radii,
// 300 km; a stream of video is said to be one in red; and the panel under a picture is nearly black.
static const uint32_t CAM_ARGB = 0xFF7FD4FF;
static const uint32_t LIVE_ARGB = 0xFFFF6A5A;
static const uint32_t FEED_PANEL_ARGB = 0xE005090E;
static const float CAM_NAMES_UNDER = 0.047f;
// The cross rests on a mark this long before its picture is asked for; the picture stays this long after
// the cross has left; it comes and goes in this long, and grows to the whole frame in this long.
static const float FEED_REST_S = 0.3f;
static const float FEED_LEFT_S = 1.2f;
static const float FEED_FADE_S = 0.2f;
static const float FEED_GROW_S = 0.25f;
// What is said of the yellow lines is as yellow.
static const uint32_t YELLOW_ARGB = 0xFFFFD840;
// The blue of a line of panoramas (src/roads.c), for the words about them.
static const uint32_t ROUND_ARGB = 0xFF40B4FF;
// A place's name stands over a shadow of itself; and how far the app's text at the top left and the logos at
// the top right reach across the frame, in pixels, where no name goes.
// A status line with fewer frames a second than this counts as slow: the display takes 60, and 30 when a frame
// takes two of its turns.
static const double SLOW_FRAMES_A_SECOND = 25.0;
static const uint32_t NAME_SHADOW_ARGB = 0xE0000000;
// The little map (minimap.h): its side in pixels, how far it shows from the car to its edge, metres, how near
// a named road has to be for the car to be said to be on it, and how long the car has been driven when the
// run checks the map.
static const float MAP_SIDE_PX = 216.0f;
static const float MAP_HALF_M = 150.0f;
static const float MAP_STREET_REACH_M = 30.0f;
static const float MAP_CHECK_AFTER_S = 20.0f;
// The traffic shows about a driven car, and about the place looked at while the camera is within this of the
// land under it, in Earth radii, more of it the lower: from higher a car is a few pixels. It is within so
// many metres of that place, which a window of roads reaches.
static const float TRAFFIC_UNDER = 600.0f / 6371000.0f;
static const float TRAFFIC_FADE = 0.35f;
static const float TRAFFIC_REACH_M = 210.0f;
// A metre east and a metre north on the sphere are worked out from places this far from a window's middle.
static const float TRAFFIC_AXIS_M = 100.0f;
// On Google's meshes a road's height is a mesh's whose grid has cells this wide at the most, metres; the
// meshes near a place are those that reach within so far of it, and are found again for one this far off.
static const double TRAFFIC_CELL_M = 3.5;
static const double TRAFFIC_NEAR_REACH_M = 60.0;
static const float TRAFFIC_NEAR_MOVE_M = 40.0f;
static const float TRAFFIC_CHECK_AFTER_S = 20.0f;
enum { MINIMAP_NO_STREET = 0xFF };
static const float NAMES_CLEAR_RIGHT = 620.0f;
static const float NAMES_CLEAR_LOGOS = 300.0f;

// Sticks at rest read a little off centre, so smaller readings count as none.
static const float STICK_DEAD_ZONE = 8000.0f;
static const float STICK_FULL = 32767.0f;
// Radians a second at full stick from high up; lower down the ground passes at the same speed on screen.
static const float FLY_RATE = 0.6f;
static const float FLY_HEIGHT_FULL = 1.5f;
// The height halves in under half a second at a full trigger.
static const float ZOOM_RATE = 1.6f;
// A whole turn in radians, for the camera's longitude, which is a double.
static const double WHOLE_TURN = 6.283185307179586;
// Radians a second the right stick turns the view and tips it, and how the view comes back level when it is clicked.
static const float LOOK_TURN_RATE = 1.3f;
static const float LOOK_TIP_RATE = 0.9f;
static const float LEVEL_SECONDS = 0.35f;
static const float LEVEL_DONE = 0.002f;
// How long the speeds take to follow the sticks, so starts and stops are smooth.
static const float FOLLOW_SECONDS = 0.18f;
// The views of a car, which a click of the right stick goes through: from above first.
enum { CHASE_ABOVE, CHASE_NEAR, CHASE_FAR, CHASE_VIEWS };
// The camera behind the car: how far back it stands, near and far, in metres; how high over the car's ground
// the point it looks at is; how far from straight down it looks, at first and at the least; how far the
// right stick turns it about the car; how fast it comes round behind the car and closes on it, a second;
// and how far over the ground under it it keeps.
static const float CHASE_NEAR_M = 7.0f;
static const float CHASE_FAR_M = 20.0f;
// From above, as an old game shows its cars: so far from the car, so far from straight down at first, at the
// most and at the least the right stick tips it, how gently it comes round behind the car, and how far
// ahead of the car it looks, metres and then seconds of the car's speed, and at the most.
static const float CHASE_ABOVE_M = 48.0f;
static const float CHASE_ABOVE_TILT = 28.0f * APP_DEGREES;
static const float CHASE_ABOVE_TILT_MOST = 58.0f * APP_DEGREES;
static const float CHASE_ABOVE_TILT_LEAST = 4.0f * APP_DEGREES;
static const float CHASE_ABOVE_TURN_RATE = 1.6f;
static const float CHASE_LEAD_M = 4.0f;
static const float CHASE_LEAD_SECONDS = 0.5f;
static const float CHASE_LEAD_MOST_M = 14.0f;
static const float CHASE_LOOK_M = 1.1f;
static const float CHASE_TILT = 78.0f * APP_DEGREES;
static const float CHASE_TILT_LEAST = 30.0f * APP_DEGREES;
static const float CHASE_TILT_STEP = 6.0f * APP_DEGREES;
static const float CHASE_LOOK_MOST = 2.8f;
static const float CHASE_TURN_RATE = 3.5f;
static const float CHASE_CLOSE_RATE = 2.2f;
static const float CHASE_CLEAR_M = 1.6f;
// And how it finds its room (chase_room): the line to it is looked under from so far behind the car's middle,
// every so far, and so far to either side; a way with this share of the distance wanted clear will do; it
// stands no nearer than the least; and it keeps this far over what is under it, all metres but the share.
static const float CHASE_FROM_M = 2.5f;
static const float CHASE_STEP_M = 0.75f;
static const float CHASE_WIDE_M = 0.8f;
static const float CHASE_ROOM_ENOUGH = 0.7f;
static const float CHASE_LEAST_M = 3.5f;
static const float CHASE_OVER_M = 0.8f;
// The map of the car's ground (roadbed.h): the meshes within so far of its middle answer for it, metres; a
// new one is begun when the car is this far from the last one's middle, about where the car will be in so
// many seconds.
static const double BED_REACH_M = 60.0;
static const float BED_MOVE_M = 10.0f;
static const float BED_AHEAD_SECONDS = 0.5f;
// The lines of where the street's photographs are show from under this height over the ground, in Earth radii,
// 6 km, and whole from under this share of it less.
static const float LINES_UNDER = 6000.0f / 6371000.0f;
static const float LINES_FADE = 0.3f;
// The first picture of the car is taken once it has been driven for this long.
// Photographs that never came, which the car's way along the street then leaves out.
enum { RAIL_BAD_MAX = 8, RAIL_ROUTE_MAX = 14, RAIL_ROUTE_FIRST = 5 };
static const float SHOT_AFTER_CAR_SECONDS = 6.0f;
// The D-pad moves the clock an hour a second at first, and faster the longer it's held.
static const float CLOCK_RATE = 3600.0f;
static const float CLOCK_SPEED_UP = 1.5f;
// When the screenshots that need no button are taken, in seconds: after the start, and after the clouds arrive.
static const float SHOT_AT_SECONDS = 4.0f;
// How long the buttons that try the guard are held, and how long a car waits for its ground after the
// guard has started the app again.
static const float GUARD_TRY_SECONDS = 1.0f;
static const double RESUME_CAR_SECONDS = 25.0;
// How long the camera has to have been low enough for Google's tiles before a run is asked whether they came.
static const float EARTH_NEAR_CHECKED_SECONDS = 20.0f;
static const float SHOT_AFTER_CLOUDS_SECONDS = 5.0f;
// And once a field of the forecast has shown in full this long, once for each field.
static const float SHOT_AFTER_FIELD_SECONDS = 1.5f;
// Start plays the timeline's hours: three of them a second, so its 60 take 20 seconds.
static const float PLAY_RATE = 3.0f * 3600.0f;
// The clouds are the satellites' picture while the clock stands within this of now, in seconds, as the picture
// is of the last hour; for any other hour, and while the clock runs, they are the forecast model's, or none.
static const double CLOUDS_SEEN_SECONDS = 1.5 * 3600.0;
// The timeline's bar, in pixels: its width at the most, a whole number of pixels to each of its hours, and
// its height.
enum { TIMELINE_WIDTH_MOST = 480, TIMELINE_HEIGHT = 18 };
// The globe's map of the forecast model's clouds is made again once the moment shown is this far, in seconds,
// from the one the map is of, and no sooner than this many frames after the last: with the clock run at three
// hours a second that is a dozen maps a second, a few milliseconds each.
static const double CAST_AGAIN_SECONDS = 900.0;
enum { CAST_FRAMES_APART = 4, CAST_LOGGED_EVERY = 240 };
// The model's clouds are checked, and a picture of them taken, once they have shown this long; and a map of
// them has cloud over this share of the sky at the least and the most, in hundredths.
static const float CAST_CHECKED_SECONDS = 1.5f;
enum { CAST_CLOUDY_LEAST = 20, CAST_CLOUDY_MOST = 97, CAST_CLOUDY_OVER = 8 };
// A picture of the timeline is taken once the clock has run this long.
static const float SHOT_AFTER_PLAY_SECONDS = 2.5f;
// A field of the forecast fades in and out over this long, and so do the clouds when B turns them off and on.
static const float FIELD_FADE_SECONDS = 0.3f;
static const float FRAME_SECONDS_MAX = 0.1f;
// The camera stays this far above the land under it, in Earth radii, 40 m, and follows the land's height at
// this rate a second, so heights that arrive, or a ridge flown over, lift it smoothly.
static const float LAND_CLEAR = 6.3e-6f;
static const float LAND_FOLLOW_RATE = 6.0f;
// How often the log says how the app is doing.
static const double STATUS_SECONDS = 15.0;
// The first frame whose passes the GPU is timed over is this long after the start, seconds: by then the
// maps are decoded and the checks of the first frames done.
static const double TIMED_FIRST_S = 20.0;
// About 300 km and 25 km up.
static const float low_shot_altitudes[LOW_SHOTS] = { 0.05f, 0.004f };
// And for Google's tiles, which go on sharpening far lower: from under 300 km and from under 2 km.
static const float earth_shot_altitudes[LOW_SHOTS] = { 0.05f, 0.0003f };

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

// The picture of a camera (src/cams.h): none; that of the camera under the cross, in a box at the right over
// the buttons' lines; and one that A has had fill the frame.
typedef enum { FEED_NONE, FEED_PEEK, FEED_FULL } FeedMode;

// The lines at the frame's bottom left of whose what is shown is, from the top one down. Some stay when X hides
// the app's text: Google's and Mapillary's terms ask for theirs wherever their pictures show. Those are the last.
typedef struct {
	char text[CREDITS_MAX][TEXT_LINE_MAX];
	bool stays[CREDITS_MAX];
	uint32_t count;
} Credits;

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
	// The car: where it stands and how it goes; whether the pad drives it, the camera behind it; how far the
	// right stick has the camera turned about it and tipped, which of its views it has (CHASE_*), and how
	// far ahead of the car the view from above looks, metres.
	Car car;
	bool driving;
	float chase_turn;
	float chase_tilt;
	uint32_t chase_view;
	float chase_lead;
	// The little map of the roads about the car (minimap.h): the window of them the loader last made and its
	// number; whether the frame shows the map, where, and how the window lies in it; the road the car is on,
	// which of the window's names, or MINIMAP_NO_STREET; the names written on the map; and how long it has
	// shown, with whether the run has checked it.
	// The leaves that lie on the road about the car (leaves.h), whether the frame shows them, and the most
	// that have been in the air at once.
	Leaves fallen;
	// For asking where a leaf may lie: east and north at the car, the car's place in the window of roads,
	// and the roads that come near it.
	double fallen_east[3];
	double fallen_north[3];
	float fallen_at[2];
	MinimapNear fallen_near;
	bool fallen_shown;
	uint32_t fallen_most;
	// The traffic on the roads of the little map's window (traffic.h): whether it has been made of the fleet's
	// models, whether a frame shows it, the window its roads are of, what the frame is told of it, and the
	// meshes of Google's near the place it last asked the height of.
	Traffic traffic;
	TrafficFrame traffic_frame;
	bool traffic_made;
	bool traffic_on;
	bool traffic_has_roads;
	uint32_t traffic_roads_number;
	uint16_t traffic_near[TRAFFIC_NEAR_MAX];
	uint32_t traffic_near_count;
	float traffic_near_at[2];
	bool traffic_near_known;
	float traffic_seconds;
	bool traffic_checked;
	// The check of the video's decoder that the cameras' loader makes has been logged.
	bool video_checked;
	uint32_t traffic_vehicles_most;
	uint32_t traffic_walkers_most;
	// Where the car is in the traffic's window, metres east and north, while the traffic is on.
	float traffic_car_at[2];
	bool traffic_car_known;
	// The car's sound (sound.h): whether the console gives any, the engine the sound has (motor.h), what is
	// heard, and the car as it was a frame ago, by which its turning and its slowing are known.
	bool sound_on;
	Motor motor;
	SoundScene sound_scene;
	bool sound_before_known;
	float sound_heading;
	float sound_speed;
	double sound_slid;
	float sound_seconds;
	bool sound_checked;
	MinimapWindow map_window;
	uint32_t map_number;
	bool map_shown;
	MinimapFrame map_frame;
	MinimapView map_view;
	uint32_t map_street;
	MinimapLabel map_labels[MINIMAP_LABELS_MAX];
	uint32_t map_label_count;
	float map_seconds;
	bool map_checked;
	// When the GPU was last timed over a frame's passes, seconds since the start.
	double timed_at;
	// Counts of the car: times placed, seconds and the fastest driven, times something stopped it, and of the
	// heights asked for it and its camera, how many Google's meshes gave from their grids.
	uint32_t cars_placed;
	float car_seconds;
	float car_fastest;
	uint32_t car_stopped;
	uint32_t car_asked;
	uint32_t car_on_meshes;
	// The map of the car's ground on Google's meshes, the meshes that answer for it and a number that changes
	// when they do, and the frames since a map was begun; and how often the camera behind the car found no
	// way clear, and was brought nearer at once.
	Roadbed roadbed;
	uint16_t bed_near[BED_NEAR_MAX];
	uint32_t bed_near_count;
	uint32_t bed_mark;
	uint32_t bed_frames;
	uint32_t chase_shut;
	uint32_t chase_pulled;
	// The lines of where the street's photographs are: how much of them shows; the meshes that give the square
	// being written its heights, and the height where none does; the frames they were wanted in and the most
	// ribbons a frame drew. And the nearest photograph to a car that is on none: whether one is known, how far
	// it is and which way from the car's own, whether the list has all there is, and whether the car is joining.
	float lines_shown;
	uint16_t lines_near[LINES_NEAR_MAX];
	uint32_t lines_near_count;
	float lines_fallback;
	uint32_t lines_frames;
	uint32_t lines_drawn_most;
	bool hint_known;
	float hint_m;
	float hint_turn;
	// The same of the nearest panorama, if the list has one.
	bool hint_round;
	float hint_round_m;
	float hint_round_turn;
	bool hint_settled;
	bool hint_joining;
	uint32_t hint_frames;
	bool shot_car;
	// The street: whether a Mapillary token is here, whether the user has its photographs on, whether they
	// are what is drawn now, for how long they have been, whose the nearest is, and counts.
	bool with_street;
	bool street_on;
	bool street_view;
	float street_seconds;
	char street_creator[STREET_NAME_MAX];
	uint32_t street_entered;
	// The car's way along the photographs: the one the camera is at and the way travelled there; the one it is
	// on its way to, how far that is and how much of the way it has come; its speed; the height of the road,
	// which is taken to be level; what the driver asks; and the photographs that never came.
	StreetPhoto rail_at;
	StreetPhoto rail_to;
	double rail_heading;
	double rail_heading_to;
	bool rail_moving;
	float rail_hop_m;
	float rail_share;
	float rail_speed;
	float rail_ground;
	float rail_pedal;
	float rail_wheel;
	float rail_waited;
	char rail_bad[RAIL_BAD_MAX][STREET_ID_MAX];
	uint32_t rail_bad_count;
	uint32_t street_list_number;
	uint32_t rail_hops;
	uint32_t rail_turns;
	uint32_t rail_ends;
	uint32_t rail_waits;
	// Whether the way on is worked out for where the car is, how often it was, how far ahead the photographs
	// are held, metres, how long the pedal was down on them and how long that waited for one, the fastest the
	// car went on them, and the view Google's tiles are chosen by meanwhile.
	bool rail_planned;
	uint32_t rail_plans;
	float rail_ready_m;
	float rail_drive_seconds;
	float rail_wait_seconds;
	float rail_fastest;
	Camera rail_above;
	bool shot_street;
	// Seconds the D-pad has moved the clock from now, and how long it has been held.
	double clock_offset;
	float clock_held_seconds;
	// Whether the app's text shows, and with it the lines of how its sources stand: X goes from the text alone
	// to those too, to none, and round. The panels under the text, made each frame.
	bool hud;
	bool details;
	Credits credits;
	// The aircraft (aircraft.h): whether they, and whatever else is marked on the globe, show, which D-pad down
	// turns off before the borders; how much of them shows; the true time less the run's own seconds, by
	// which a moment between two of the clock's seconds is told; those nearest the frame's middle, and whether
	// the first is under the cross; and what the run saw of them.
	bool markers_on;
	float aircraft_shown;
	double air_anchor;
	AircraftSpot spots[AIRCRAFT_SPOTS_MAX];
	uint32_t spot_count;
	bool spot_picked;
	uint32_t aircraft_frames;
	uint32_t aircraft_picked_frames;
	// The cameras: how much of their marks shows; the marks nearest the frame's middle, and whether the
	// first of them is under the cross; the picture's state and whose it is, -1 for none; the camera the
	// cross is on, how long it has rested there, and how long since it left the one watched; how much of
	// the picture shows and how far it has grown to fill the frame, 0 to 1; what the loader holds of it;
	// the panel under the words that lie over it; and, for the log, the frames with a mark near the
	// middle, with a picture drawn and with one over the whole frame.
	float cams_shown;
	CamsSpot cam_spots[CAMS_SPOTS_MAX];
	uint32_t cam_spot_count;
	bool cam_picked;
	FeedMode feed_mode;
	int32_t feed_cam;
	int32_t feed_under;
	float feed_rest;
	float feed_left;
	float feed_shown;
	float feed_full;
	CamsFeed feed;
	GlobePanel feed_over;
	uint32_t cam_frames;
	uint32_t feed_frames;
	uint32_t feed_full_frames;
	uint32_t feed_full_times;
	GlobePanel panels[GLOBE_PANELS_MAX];
	uint32_t panel_count;
	// Whether the borders and the names of places show, which D-pad down changes; the frames the borders were
	// drawn in; and the most names that stood in a frame.
	bool atlas_on;
	uint32_t border_frames;
	uint32_t labels_most;
	// The status lines logged once the first frames were checked, and how many of them had fewer than 25 frames
	// a second.
	uint32_t status_lines;
	uint32_t status_slow;
	uint16_t buttons_before;
	float frame_seconds;
	// The most buildings that stood in view at once, and the most triangles a frame drew of them.
	uint32_t city_buildings_most;
	uint32_t city_triangles_most;
	double seconds;
	// When the clouds arrived, or negative; and which of the screenshots that need no button are taken.
	double clouds_at;
	bool shot_first;
	bool shot_clouds;
	bool shot_low[LOW_SHOTS];
	bool shot_city;
	bool shot_field[FORECAST_FIELDS];
	// Whether the clouds are to show, which B changes, and how much of them does, 0 to 1.
	bool clouds_on;
	float clouds_amount;
	// The forecast's field chosen, or -1 for none; the one drawn, which follows it once it has faded out; how much
	// of that shows, 0 to 1; and how long it has shown in full.
	int32_t field;
	int32_t field_drawn;
	float field_amount;
	float field_full_seconds;
	// The clock is running through the timeline's hours, from 12 before now to this many seconds after it, then
	// from the first again; how long it has run; and whether the picture of that has been taken.
	bool playing;
	double play_seconds;
	float played_seconds;
	bool shot_played;
	// Whose the clouds drawn are, the forecast model's or the satellites'; how much of them shows while one
	// gives way to the other, 0 to 1; and whether the model's are held for the moment shown.
	bool clouds_model;
	float clouds_source_amount;
	bool clouds_model_held;
	// The forecast model's clouds (cloudcast.h): the maps as they arrived; what wraps one onto a cube, the cube,
	// and whether there is room for those; whether the globe has a map of them, the moment it is of and the
	// frame it was made in; how many were made and how long they took; and how long the model's clouds have
	// shown, with whether they have been checked and their picture taken.
	Cloudcast cast;
	CloudcastWrap cast_wrap;
	CloudcastCube cast_cube;
	bool cast_room;
	bool cast_made;
	double cast_moment;
	uint32_t cast_frame;
	uint32_t cast_count;
	double cast_seconds;
	double cast_slowest;
	float cast_shown_seconds;
	bool cast_checked;
	bool shot_cast;
	// Every field of the forecast has been on the globe as textures.
	bool forecast_whole;
	// Of the ground's tiles: the frames in which every patch showed its own tile, the finest level shown, and the
	// most patches a frame drew.
	uint32_t sharp_frames;
	uint32_t finest_shown;
	uint32_t patches_most;
	// Google's tiles: whether the console has the token for them; whether the last frame drew them, in which
	// the camera's latitude is the sphere's and not a map's (earth.h); the frames that drew them, and those
	// that drew them with none still to arrive; and which of their screenshots are taken.
	bool with_earth;
	bool earth_view;
	uint32_t earth_frames;
	uint32_t earth_sharp_frames;
	bool shot_earth;
	bool shot_earth_low[LOW_SHOTS];
	// How long the camera has been low enough for Google's tiles; and the frames from higher than that,
	// and those of them that drew the tiles all the same, which should be none.
	float earth_near_seconds;
	uint32_t far_frames;
	uint32_t far_earth_frames;
	// The guard: how long the buttons that try it have been held; until when the screen says that the app
	// stopped and started itself again; and the car the run before had, to be put back, by when and where.
	float guard_held;
	double resumed_until;
	bool resume_car;
	double resume_car_by;
	double resume_car_lat;
	double resume_car_lon;
	float resume_car_heading;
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
// Whether the Guide was open when the pad was last read, for the guard.
static bool guide_open_now;

static bool exit_pressed(uint16_t buttons)
{
	static bool armed;
	const bool guide_open = xsdk_system_ui_open();
	guide_open_now = guide_open;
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

// The buttons that choose the forecast's field and play its hours, over `seconds`: the shoulder buttons go through
// the fields and none, and Start runs the clock through the timeline's hours, from 12 before now to 48 after it,
// again and again, till it or the D-pad stops it.
static void steer_forecast(App *app, uint16_t pressed, uint16_t buttons, float seconds)
{
	if (pressed & INPUT_GAMEPAD_RIGHT_SHOULDER)
		app->field = app->field + 1 < FORECAST_FIELDS ? app->field + 1 : -1;
	if (pressed & INPUT_GAMEPAD_LEFT_SHOULDER)
		app->field = app->field >= 0 ? app->field - 1 : FORECAST_FIELDS - 1;
	if (pressed & INPUT_GAMEPAD_START) {
		app->playing = !app->playing;
		// From where the clock stands, or from the first hour once it has come to the last.
		if (app->playing && app->clock_offset >= app->play_seconds - 60.0)
			app->clock_offset = -(double)FORECAST_PAST_SECONDS;
	}
	if (buttons & (INPUT_GAMEPAD_DPAD_LEFT | INPUT_GAMEPAD_DPAD_RIGHT | INPUT_GAMEPAD_DPAD_UP))
		app->playing = false;
	if (app->playing) {
		app->clock_offset += (double)PLAY_RATE * seconds;
		if (app->clock_offset >= app->play_seconds)
			app->clock_offset = -(double)FORECAST_PAST_SECONDS;
		app->played_seconds += seconds;
	}

	// The field drawn fades out before the one chosen fades in, once all its steps are on the globe.
	const float change = seconds / FIELD_FADE_SECONDS;
	if (app->field_drawn != app->field) {
		app->field_amount -= change;
		if (app->field_amount <= 0.0f) {
			app->field_amount = 0.0f;
			app->field_drawn = app->field;
		}
	} else if (app->field >= 0 && globe_field_ready(&app->globe, (ForecastField)app->field)) {
		app->field_amount = fminf(app->field_amount + change, 1.0f);
	} else {
		app->field_amount = 0.0f;
	}
	const bool full = app->field_drawn >= 0 && app->field_amount >= 1.0f;
	app->field_full_seconds = full ? app->field_full_seconds + seconds : 0.0f;
}

// How many metres an Earth radius of the sphere drawn is: Google's Earth is as wide as the equator, and the
// app's own as the land's heights have it.
static double sphere_radius_m(const App *app)
{
	return app->earth_view ? EARTH_RADIUS_M : (double)TERRAIN_EARTH_RADIUS_M;
}

// The map of the car's ground on Google's meshes (roadbed.h): the skin's height at a place, by the finest of the
// meshes held that were found near the map's middle.
static bool bed_top(void *context, const double towards[3], float *metres)
{
	App *const app = context;
	float height = 0.0f;
	if (!earth_draw_top(&app->globe.earth, app->bed_near, app->bed_near_count, towards, &height))
		return false;
	*metres = height * (float)EARTH_RADIUS_M;
	return true;
}

// Finds the meshes near a place, and gives a number that changes when they do.
static uint32_t bed_find(App *app, const double towards[3])
{
	const EarthDraw *const earth = &app->globe.earth;
	app->bed_near_count =
		earth_draw_near(earth, towards, (float)(BED_REACH_M / EARTH_RADIUS_M), app->bed_near, BED_NEAR_MAX);
	uint32_t mark = app->bed_near_count;
	for (uint32_t i = 0; i < app->bed_near_count; i++)
		mark = mark * 31u + earth->held[app->bed_near[i]].node;
	return mark;
}

// Makes the map about a place at once: a car is about to be stood there.
static void bed_put(App *app, const double towards[3])
{
	if (!app->earth_view)
		return;
	app->bed_mark = bed_find(app, towards);
	app->bed_frames = 0;
	roadbed_make(&app->roadbed, towards, sphere_radius_m(app), bed_top, app);
}

// Keeps the map about the car: a few rows of one being made each frame, and a new one begun, a little ahead of
// the car, when the car has left the middle of the last or the meshes about it are others than it was made of.
static void bed_frame(App *app)
{
	if (!app->earth_view)
		return;
	Roadbed *const bed = &app->roadbed;
	double middle[3];
	if (roadbed_making(bed, middle)) {
		(void)bed_find(app, middle);
		(void)roadbed_work(bed, BED_ROWS_A_FRAME, bed_top, app);
		return;
	}
	app->bed_frames++;
	car_towards(&app->car, 0.0f, app->car.speed * BED_AHEAD_SECONDS, middle);
	const uint32_t mark = bed_find(app, middle);
	if (roadbed_away(bed, middle) > BED_MOVE_M || (mark != app->bed_mark && app->bed_frames >= BED_FRAMES_LEAST)) {
		app->bed_mark = mark;
		app->bed_frames = 0;
		roadbed_begin(bed, middle, app->car.radius_m);
	}
}

// How high the ground stands at a place, for the car: on Google's meshes the road of the map about the car, which
// has the parked cars and the trees taken off it; where that doesn't reach, a mesh's average; else the land's own
// heights.
static bool car_ground(void *context, const double towards[3], float *metres)
{
	App *const app = context;
	// On the street's photographs the road is taken to be level.
	if (app->street_view) {
		*metres = app->rail_ground;
		return true;
	}
	app->car_asked++;
	if (app->earth_view) {
		float height = 0.0f;
		float highest = 0.0f;
		if (roadbed_road(&app->roadbed, towards, metres)) {
			app->car_on_meshes++;
			return true;
		}
		if (earth_draw_ground(&app->globe.earth, towards, &height, &highest)) {
			*metres = height * (float)EARTH_RADIUS_M;
			return true;
		}
	}
	const double lat = asin(fmin(fmax(towards[1], -1.0), 1.0));
	*metres = terrain_loader_height(app->earth_view ? earth_latitude(lat) : lat, atan2(towards[0], towards[2]));
	return true;
}

// How high whatever stands at a place is, for the camera, which keeps over roofs and trees as the car does not.
static bool camera_top(App *app, const double towards[3], float *metres)
{
	if (app->earth_view && !app->street_view && roadbed_top(&app->roadbed, towards, metres))
		return true;
	return car_ground(app, towards, metres);
}

// The ground the lines of where the street's photographs are lie on (roads_draw.h). Before a square of them is
// asked about: the meshes of Google's that have its heights, and the height where none has.
static void lines_about(void *context, const double towards[3], float reach)
{
	App *const app = context;
	app->lines_near_count = 0;
	app->lines_fallback = app->camera.ground;
	if (!app->earth_view)
		return;
	const EarthDraw *const earth = &app->globe.earth;
	app->lines_near_count = earth_draw_near(earth, towards, reach, app->lines_near, LINES_NEAR_MAX);
	float height = 0.0f;
	float highest = 0.0f;
	if (earth_draw_ground(earth, towards, &height, &highest))
		app->lines_fallback = height;
}

// The height at a place: the road of the map about the car where that reaches, as the car is on it; else the
// finest mesh's skin; else what the square's coarse mesh has; or, on the app's own ground, the land's height.
static float lines_height(void *context, const double towards[3], double lat, double lon)
{
	App *const app = context;
	if (!app->earth_view)
		return terrain_loader_height(lat, lon) / (float)TERRAIN_EARTH_RADIUS_M;
	float metres = 0.0f;
	if (app->driving && roadbed_road(&app->roadbed, towards, &metres))
		return metres / (float)EARTH_RADIUS_M;
	float height = 0.0f;
	if (earth_draw_top(&app->globe.earth, app->lines_near, app->lines_near_count, towards, &height))
		return height;
	return app->lines_fallback;
}

// The lines of where the street's photographs are: wanted about the place looked at while the camera is low
// enough to tell a street, and not from the photographs themselves; and their ribbons kept at the ground's height.
static void lines_frame(App *app, bool checking)
{
	if (!app->with_street)
		return;
	const Camera *const camera = &app->camera;
	const bool on = app->street_on && !app->street_view && !checking;
	app->lines_shown = on ? fminf(fmaxf((LINES_UNDER - camera->clear) / (LINES_UNDER * LINES_FADE), 0.0f), 1.0f) : 0.0f;
	const bool wanted = app->lines_shown > 0.0f;
	street_loader_want_lines(wanted, app->earth_view ? earth_latitude(camera->lat) : camera->lat, camera->lon);
	static const RoadsGround ground = { lines_about, lines_height };
	roads_draw_prepare(&app->globe.roads, app->earth_view, &ground, app, wanted ? LINES_PIECES_A_FRAME : 0);
	app->lines_frames += wanted;
}

// A puts the car on the ground where the camera looks, facing the way the camera does, and the driver in it;
// A again lets the camera fly, and leaves the car where it stands.
// The street (street.h): where somebody has photographed it for Mapillary, the car is on rails along the
// photographs. The view is from where each was taken, the car on the road ahead; going on glides to the next,
// which fades in over the one left as the camera moves between them; and holding the stick left or right takes
// the first street that leaves that way, if one was photographed. The photographs of the way ahead, and of
// the turns off it, are made ready before the car is there, and it slows where they aren't yet rather than
// stops. Where the photographs end, or where there are none, the car is driven freely over the ground as before.
static const float SHOT_AFTER_STREET_SECONDS = 5.0f;
// The car joins the photographs from within this of one, metres.
static const double RAIL_JOIN_M = 25.0;
// Every camera is taken to have stood this far over the road, metres; the car is this far ahead of a camera a
// car's roof high, and further ahead of a lower one, which sees it from behind and not from above.
static const float RAIL_EYE_M = 2.2f;
static const float RAIL_CAR_AHEAD_M = 7.0f;
static const float RAIL_CAR_AHEAD_MORE = 1.5f;
static const float RAIL_CAMERA_HIGH_M = 2.5f;
// The fastest it goes, metres a second, how quickly it gets there and stops, and how gently it slows toward
// the last photograph that is held.
static const float RAIL_SPEED_MOST = 11.0f;
static const float RAIL_PULL = 5.0f;
static const float RAIL_BRAKE = 12.0f;
static const float RAIL_EASE = 4.0f;
static const float RAIL_SPEED_LEAST = 0.6f;
// How far over the stick is a turn asked for; how long a photograph is waited for before another is taken;
// and how long the way on is looked for before the photographs are taken to have ended.
static const float RAIL_TURN_STICK = 0.4f;
static const float RAIL_WAIT_SECONDS = 5.0f;
static const float RAIL_END_SECONDS = 2.5f;
// The view is level, as a photograph's own camera was, and the stick tips it down as far as this.
static const float RAIL_TILT_LEVEL = 90.0f * APP_DEGREES;
static const float RAIL_TILT_LEAST = 68.0f * APP_DEGREES;
// A car that goes this fast, metres a second, goes on to a photograph no nearer than that, metres.
static const float RAIL_FAST = 7.0f;
static const float RAIL_BRISK = 3.5f;
static const double RAIL_FAST_STRIDE_M = 6.0;
static const double RAIL_BRISK_STRIDE_M = 4.0;
static const double RAIL_STRIDE_M = 2.0;
// Google's tiles are chosen from this far over the car while it is on the photographs, in metres.
static const double RAIL_ABOVE_M = 150.0;
// The photographs end where the way on has none and the list has every one within this of the car, metres.
static const double RAIL_LIST_M = 60.0;

// The list of the photographs about the car (street_loader_list), less those found wanting.
static StreetPhoto street_list[STREET_KNOWN_MAX];
static uint32_t street_list_count;
// The way on from where the car is or is going, straight ahead: each photograph, how far it is from the one
// before, and the way travelled once there. And the photographs wanted held, the first first.
static StreetPhoto rail_route[RAIL_ROUTE_MAX];
static float rail_route_m[RAIL_ROUTE_MAX];
static double rail_route_heading[RAIL_ROUTE_MAX];
static uint32_t rail_route_count;
static StreetPhoto rail_wanted[STREET_SHOWN_MAX];
static uint32_t rail_wanted_count;

static bool rail_bad(const App *app, const char *id)
{
	for (uint32_t i = 0; i < app->rail_bad_count && i < RAIL_BAD_MAX; i++)
		if (strcmp(app->rail_bad[i], id) == 0)
			return true;
	return street_loader_failed(id);
}

// The photograph to go on to, no nearer than `least_m`, if there is one that can be had. One that can't is
// taken off the list, and the next best looked for.
static bool rail_next(const App *app, const StreetPhoto *from, double heading, int turn, double least_m,
	uint32_t *next, double *after)
{
	for (uint32_t tries = 0; tries < 6; tries++) {
		if (!street_next_from(street_list, street_list_count, from, heading, turn, sphere_radius_m(app), least_m, next,
			after))
			return false;
		if (!rail_bad(app, street_list[*next].id))
			return true;
		street_list[*next] = street_list[--street_list_count];
	}
	return false;
}

// Adds a photograph to those wanted held, and its mates of the same spot, while there is room.
static void rail_want(const StreetPhoto *photo, bool mates, double radius_m)
{
	for (uint32_t i = 0; i <= street_list_count; i++) {
		// The photograph itself first, then its mates.
		const StreetPhoto *const one = i == 0 ? photo : &street_list[i - 1];
		if (i > 0 && (!mates || !street_mates(one, photo, radius_m)))
			continue;
		bool named = false;
		for (uint32_t k = 0; k < rail_wanted_count && !named; k++)
			named = strcmp(rail_wanted[k].id, one->id) == 0;
		if (!named && rail_wanted_count < STREET_SHOWN_MAX)
			rail_wanted[rail_wanted_count++] = *one;
		if (!mates)
			break;
	}
}

// The first photograph of the street that leaves a place a way, added to those wanted.
static void rail_want_turn(const App *app, const StreetPhoto *from, double heading, int turn, double radius_m)
{
	uint32_t next = 0;
	double after = 0.0;
	if (rail_next(app, from, heading, turn, RAIL_STRIDE_M, &next, &after))
		rail_want(&street_list[next], false, radius_m);
}

// What fills the view about a spot, added to those wanted: the photographs that looked other ways, and those
// taken behind it.
static void rail_want_about(const App *app, const StreetPhoto *spot, double radius_m)
{
	uint32_t about[STREET_ABOUT_MAX];
	const uint32_t about_count = street_surround(street_list, street_list_count, spot, radius_m, about,
		STREET_ABOUT_MAX - STREET_BEHIND_MAX + 1);
	for (uint32_t k = 0; k < about_count; k++)
		if (!rail_bad(app, street_list[about[k]].id))
			rail_want(&street_list[about[k]], false, radius_m);
	uint32_t behind[STREET_BEHIND_MAX];
	const uint32_t behind_count = street_behind_choose(street_list, street_list_count, spot, radius_m, behind);
	for (uint32_t k = 0; k < behind_count; k++)
		if (!rail_bad(app, street_list[behind[k]].id))
			rail_want(&street_list[behind[k]], false, radius_m);
}

// Works out the way on and what is wanted held, from where the car is on the rail: the spot it is at and the
// one it is going to, with their mates; the way straight on, the nearest first; the turns off it; and what
// fills the view about the spot.
static void rail_plan(App *app)
{
	const double radius_m = sphere_radius_m(app);
	rail_wanted_count = 0;
	rail_route_count = 0;
	app->rail_planned = true;
	app->rail_plans++;
	const StreetPhoto base = app->rail_moving ? app->rail_to : app->rail_at;
	const double heading = app->rail_moving ? app->rail_heading_to : app->rail_heading;
	rail_want(&app->rail_at, true, radius_m);
	rail_want(&base, true, radius_m);
	const double stride = app->rail_speed > RAIL_FAST ? RAIL_FAST_STRIDE_M :
		app->rail_speed > RAIL_BRISK ? RAIL_BRISK_STRIDE_M : RAIL_STRIDE_M;
	StreetPhoto at = base;
	double way = heading;
	for (uint32_t i = 0; i < RAIL_ROUTE_MAX; i++) {
		uint32_t next = 0;
		double after = 0.0;
		if (!rail_next(app, &at, way, STREET_AHEAD, stride, &next, &after) &&
			!rail_next(app, &at, way, STREET_AHEAD, RAIL_STRIDE_M, &next, &after))
			break;
		double bearing = 0.0;
		double metres = 0.0;
		street_way(&at, &street_list[next], radius_m, &bearing, &metres);
		rail_route[i] = street_list[next];
		rail_route_m[i] = (float)metres;
		rail_route_heading[i] = after;
		rail_route_count++;
		at = street_list[next];
		way = after;
	}
	for (uint32_t i = 0; i < rail_route_count && i < RAIL_ROUTE_FIRST; i++)
		rail_want(&rail_route[i], false, radius_m);
	rail_want_turn(app, &base, heading, STREET_LEFT, radius_m);
	rail_want_turn(app, &base, heading, STREET_RIGHT, radius_m);
	rail_want_turn(app, &base, heading, STREET_BACK, radius_m);
	rail_want_about(app, &base, radius_m);
	for (uint32_t i = RAIL_ROUTE_FIRST; i < rail_route_count; i++)
		rail_want(&rail_route[i], false, radius_m);
	// What fills the view about the next spot, and the turns off the way on.
	if (rail_route_count > 0) {
		rail_want(&rail_route[0], true, radius_m);
		rail_want_about(app, &rail_route[0], radius_m);
	}
	for (uint32_t i = 0; i < rail_route_count && i < 2; i++) {
		rail_want_turn(app, &rail_route[i], rail_route_heading[i], STREET_LEFT, radius_m);
		rail_want_turn(app, &rail_route[i], rail_route_heading[i], STREET_RIGHT, radius_m);
	}
}

// How far ahead of the camera the photographs of the way on are held, metres.
static float rail_ready(const App *app)
{
	const StreetDraw *const street = &app->globe.street;
	float ready_m = app->rail_moving ? (1.0f - app->rail_share) * app->rail_hop_m : 0.0f;
	for (uint32_t i = 0; i < rail_route_count && street_draw_find(street, rail_route[i].id); i++)
		ready_m += rail_route_m[i];
	return ready_m;
}

// Leaves the photographs for the ground: the car stands where it was on them, and is driven as before.
static void rail_leave(App *app, bool ended)
{
	if (!app->street_view)
		return;
	app->street_view = false;
	const float speed = app->car.speed;
	const double towards[3] = { app->car.towards[0], app->car.towards[1], app->car.towards[2] };
	const double driven = app->car.driven;
	bed_put(app, towards);
	car_place(&app->car, &app->globe.car.model, towards, app->car.heading, sphere_radius_m(app), car_ground, app);
	app->car.speed = speed;
	app->car.driven = driven;
	// The camera as the car's view on the ground has it at first.
	app->chase_tilt = app->chase_view == CHASE_ABOVE ? CHASE_ABOVE_TILT : CHASE_TILT;
	if (ended) {
		app->rail_ends++;
		if (app->rail_ends <= 8)
			app_log("app: the street's photographs end here, after %u hops; the car is on the ground again",
				(unsigned)app->rail_hops);
	}
}

// An angle from -pi to pi.
static double rail_within(double angle)
{
	while (angle > 3.14159265358979323846)
		angle -= 2.0 * 3.14159265358979323846;
	while (angle < -3.14159265358979323846)
		angle += 2.0 * 3.14159265358979323846;
	return angle;
}

// How much of the photograph the camera is going to shows, for how much of the way it has come: the one left
// to itself for the first of the way, the one ahead by itself for the last, and one into the other between.
static float rail_arrived(const App *app)
{
	if (!app->rail_moving)
		return 0.0f;
	const float along = fminf(fmaxf((app->rail_share - 0.25f) * 2.0f, 0.0f), 1.0f);
	return along * along * (3.0f - 2.0f * along);
}

// Where the camera is on the rail, and the car ahead of it: between the photograph left and the one gone to.
static void rail_stand(App *app, float seconds, float aspect)
{
	const double radius_m = sphere_radius_m(app);
	const float share = app->rail_moving ? app->rail_share : 0.0f;
	const float eased = share * share * (3.0f - 2.0f * share);
	const StreetPhoto *const at = &app->rail_at;
	const StreetPhoto *const to = app->rail_moving ? &app->rail_to : &app->rail_at;
	const double lat = at->lat + (to->lat - at->lat) * (double)share;
	const double lon = at->lon + rail_within(to->lon - at->lon) * (double)share;
	const double turned = app->rail_moving ? rail_within(app->rail_heading_to - app->rail_heading) : 0.0;
	const double way = app->rail_heading + turned * (double)eased;
	const StreetHeld *const held_at = street_draw_find(&app->globe.street, at->id);
	const StreetHeld *const held_to = street_draw_find(&app->globe.street, to->id);
	const float camera_at = held_at ? held_at->camera_m : RAIL_EYE_M;
	const float camera_to = held_to ? held_to->camera_m : camera_at;
	const float over_road = camera_at + (camera_to - camera_at) * share;
	const float ahead_m = RAIL_CAR_AHEAD_M +
		RAIL_CAR_AHEAD_MORE * fminf(fmaxf(RAIL_CAMERA_HIGH_M - over_road, 0.0f), 1.3f);

	// The car, on the road ahead, as high under the camera as the photograph's own camera stood over it.
	Car *const car = &app->car;
	const double car_lat = lat + cos(way) * (double)ahead_m / radius_m;
	const double car_lon = lon + sin(way) * (double)ahead_m / (radius_m * fmax(cos(lat), 0.01));
	car->towards[0] = cos(car_lat) * sin(car_lon);
	car->towards[1] = sin(car_lat);
	car->towards[2] = cos(car_lat) * cos(car_lon);
	car->height = app->rail_ground + RAIL_EYE_M - over_road;
	car->heading = (float)rail_within(way);
	car->speed = app->rail_speed;
	car->falling = 0.0f;
	car->pitch = 0.0f;
	car->roll = 0.0f;
	car->blocked = false;
	car->braking = app->rail_pedal < -0.05f;
	car->rolled += (double)(app->rail_speed * seconds);
	car->driven += (double)(app->rail_speed * seconds);
	const float steer = app->rail_moving ? fminf(fmaxf((float)turned * -1.2f, -0.5f), 0.5f) : 0.0f;
	car->steer += (steer - car->steer) * fminf(seconds * 6.0f, 1.0f);

	// The camera, where the photograph's stood, level as it was, looking the way travelled and as far round
	// as the stick asks.
	Camera *const camera = &app->camera;
	const double look = way + (double)app->chase_turn;
	const float tilt = fminf(fmaxf(RAIL_TILT_LEVEL - (CAMERA_TILT_MAX - app->chase_tilt), RAIL_TILT_LEAST),
		RAIL_TILT_LEVEL);
	const double reach_m = (double)ahead_m;
	const double along_m = reach_m * sin((double)tilt);
	camera->lat = lat + cos(look) * along_m / radius_m;
	camera->lon = lon + sin(look) * along_m / (radius_m * fmax(cos(lat), 0.01));
	camera->heading = (float)rail_within(look);
	camera->tilt = tilt;
	camera->altitude = (float)(reach_m / radius_m);
	camera->ground = (float)(((double)app->rail_ground + (double)RAIL_EYE_M - reach_m * cos((double)tilt)) / radius_m);
	camera->under = (float)((double)app->rail_ground / radius_m);

	// Google's tiles aren't drawn here, and aren't asked for by this view, which would want a town's worth of
	// them: they are kept ready for the ground about the car as seen from above, for when it leaves.
	Camera *const above = &app->rail_above;
	memset(above, 0, sizeof *above);
	above->lat = car_lat;
	above->lon = car_lon;
	above->altitude = (float)(RAIL_ABOVE_M / radius_m);
	above->ground = camera->under;
	above->under = camera->under;
	camera_update(above, aspect);
	street_draw_floor(&app->globe.street, car->towards, car->height, radius_m);
}

// A frame of the street: what it asks the loader for, what it takes from it, and the car's way along it.
static void street_frame(App *app, float seconds)
{
	if (!app->with_street)
		return;
	StreetDraw *const street = &app->globe.street;
	const double radius_m = sphere_radius_m(app);
	if (!(street->ready && app->street_on && app->driving && app->car.placed)) {
		rail_leave(app, false);
		street_loader_want(false, 0.0, 0.0, 0.0, app->earth_view, radius_m, NULL, 0);
		return;
	}
	const uint32_t number = app->street_list_number;
	const uint32_t listed = street_loader_list(street_list, &app->street_list_number);
	if (number != app->street_list_number) {
		street_list_count = listed;
		app->rail_planned = false;
	}

	// On the rail: the car's way along it.
	if (app->street_view) {
		const float pedal = app->rail_pedal;
		if (app->rail_moving) {
			app->rail_share += app->rail_speed * seconds / fmaxf(app->rail_hop_m, 0.5f);
			if (app->rail_share >= 1.0f) {
				app->rail_at = app->rail_to;
				app->rail_heading = app->rail_heading_to;
				app->rail_moving = false;
				app->rail_share = 0.0f;
				app->rail_hops++;
				app->rail_planned = false;
			}
		}
		if (!app->rail_planned)
			rail_plan(app);
		const bool back = pedal < -0.5f && app->rail_speed < 0.3f && !app->rail_moving;
		const bool going = pedal > 0.05f;
		if (!app->rail_moving && (going || back)) {
			const int asked = back ? STREET_BACK : app->rail_wheel < -RAIL_TURN_STICK ? STREET_LEFT :
				app->rail_wheel > RAIL_TURN_STICK ? STREET_RIGHT : STREET_AHEAD;
			// A turn where a street leaves that way; else on ahead, and the turn is taken at the first that does.
			StreetPhoto target = { 0 };
			double after = 0.0;
			uint32_t next = 0;
			bool found = asked != STREET_AHEAD && rail_next(app, &app->rail_at, app->rail_heading, asked, RAIL_STRIDE_M,
				&next, &after);
			const bool turns = found && asked != STREET_BACK;
			if (found) {
				target = street_list[next];
			} else if (!back && rail_route_count > 0) {
				found = true;
				target = rail_route[0];
				after = rail_route_heading[0];
			}
			if (found && street_draw_find(street, target.id)) {
				double bearing = 0.0;
				double metres = 0.0;
				street_way(&app->rail_at, &target, radius_m, &bearing, &metres);
				app->rail_to = target;
				app->rail_heading_to = after;
				app->rail_hop_m = (float)metres;
				app->rail_share = 0.0f;
				app->rail_moving = true;
				app->rail_waited = 0.0f;
				app->rail_turns += turns;
				app->rail_planned = false;
				if (back)
					app->rail_speed = 3.0f;
			} else if (found) {
				// Its photograph is on its way: the car waits, and takes another if it never comes.
				app->rail_waited += seconds;
				app->rail_waits++;
				app->rail_wait_seconds += seconds;
				// One that couldn't be made is given up at once, and one that never comes after a while.
				if (rail_bad(app, target.id)) {
					app->rail_waited = 0.0f;
					app->rail_planned = false;
				} else if (app->rail_waited > RAIL_WAIT_SECONDS) {
					memcpy(app->rail_bad[app->rail_bad_count++ % RAIL_BAD_MAX], target.id, STREET_ID_MAX);
					app->rail_waited = 0.0f;
					app->rail_planned = false;
				}
			} else if (!back) {
				// Nowhere to go on to. Where the list has all there is about the car, the photographs end here;
				// where it hasn't yet, they may go on, and the car waits for it.
				const double at_lat = app->earth_view ? earth_latitude(app->rail_at.lat) : app->rail_at.lat;
				if (!street_loader_settled(at_lat, app->rail_at.lon, RAIL_LIST_M)) {
					app->rail_waits++;
					app->rail_wait_seconds += seconds;
					app->rail_waited = 0.0f;
				} else if ((app->rail_waited += seconds) > RAIL_END_SECONDS) {
					app->rail_waited = 0.0f;
					rail_leave(app, true);
				}
			}
		}
		// As fast as the pedal asks, and no faster than can stop at the last photograph that is held.
		const float ready_m = rail_ready(app);
		const float most = fmaxf(sqrtf(2.0f * RAIL_EASE * ready_m), app->rail_moving ? RAIL_SPEED_LEAST : 0.0f);
		const float target_speed = fminf(going ? pedal * RAIL_SPEED_MOST : 0.0f, most);
		const float rate = (target_speed > app->rail_speed ? RAIL_PULL : RAIL_BRAKE) * seconds;
		app->rail_speed += fminf(fmaxf(target_speed - app->rail_speed, -rate), rate);
		// A hop begun is finished, however little the pedal asks.
		if (app->rail_moving)
			app->rail_speed = fmaxf(app->rail_speed, RAIL_SPEED_LEAST);
		app->rail_drive_seconds += going ? seconds : 0.0f;
		app->rail_fastest = fmaxf(app->rail_fastest, app->rail_speed);
		app->rail_ready_m = ready_m;
	}

	// Off the rail: the photograph to join it at, and the one after it, are those wanted.
	double ask_lat = asin(fmin(fmax(app->car.towards[1], -1.0), 1.0));
	double ask_lon = atan2(app->car.towards[0], app->car.towards[2]);
	double ask_heading = (double)app->car.heading;
	uint32_t entry = 0;
	double entry_heading = 0.0;
	bool entering = false;
	if (app->street_view) {
		const StreetPhoto *const base = app->rail_moving ? &app->rail_to : &app->rail_at;
		ask_lat = base->lat;
		ask_lon = base->lon;
		ask_heading = app->rail_moving ? app->rail_heading_to : app->rail_heading;
	} else {
		// The nearest photograph to the car, for the words on screen: looked for every few frames.
		if (app->hint_frames++ % HINT_EVERY_FRAMES == 0) {
			const double cos_lat = cos(ask_lat);
			double nearest = -1.0;
			double north_m = 0.0;
			double east_m = 0.0;
			double nearest_round = -1.0;
			double round_north_m = 0.0;
			double round_east_m = 0.0;
			for (uint32_t i = 0; i < street_list_count; i++) {
				const double north = (street_list[i].lat - ask_lat) * radius_m;
				const double east = (street_list[i].lon - ask_lon) * cos_lat * radius_m;
				const double away = north * north + east * east;
				if (street_list[i].spherical && (nearest_round < 0.0 || away < nearest_round)) {
					nearest_round = away;
					round_north_m = north;
					round_east_m = east;
				}
				if (nearest < 0.0 || away < nearest) {
					nearest = away;
					north_m = north;
					east_m = east;
				}
			}
			app->hint_known = nearest >= 0.0;
			app->hint_m = app->hint_known ? (float)sqrt(nearest) : 0.0f;
			// Which way from the car's own: with the clock from straight ahead, within half a turn.
			double turn = atan2(east_m, north_m) - ask_heading;
			turn -= 2.0 * (double)APP_PI * floor((turn + (double)APP_PI) / (2.0 * (double)APP_PI));
			app->hint_turn = (float)turn;
			app->hint_round = nearest_round >= 0.0;
			app->hint_round_m = app->hint_round ? (float)sqrt(nearest_round) : 0.0f;
			double round_turn = atan2(round_east_m, round_north_m) - ask_heading;
			round_turn -= 2.0 * (double)APP_PI * floor((round_turn + (double)APP_PI) / (2.0 * (double)APP_PI));
			app->hint_round_turn = (float)round_turn;
			app->hint_settled = street_loader_settled(app->earth_view ? earth_latitude(ask_lat) : ask_lat, ask_lon,
				RAIL_LIST_M);
		}
		rail_wanted_count = 0;
		rail_route_count = 0;
		// Only a photograph that can be had and has somewhere to go on to is joined: the last of a street is no
		// rail. One that isn't such is taken off the list, and the next best looked for.
		for (uint32_t tries = 0; tries < 6 && !entering; tries++) {
			if (!street_enter(street_list, street_list_count, app->car.towards, (double)app->car.heading, radius_m,
				RAIL_JOIN_M, &entry, &entry_heading))
				break;
			const StreetPhoto first = street_list[entry];
			uint32_t next = 0;
			double after = 0.0;
			entering = !rail_bad(app, first.id) &&
				rail_next(app, &first, entry_heading, STREET_AHEAD, RAIL_STRIDE_M, &next, &after);
			if (entering) {
				rail_want(&first, true, radius_m);
				rail_want(&street_list[next], false, radius_m);
			}
			// The list may have lost a photograph to the search: the first is found again by its name.
			for (entry = 0; entry < street_list_count && strcmp(street_list[entry].id, first.id) != 0;)
				entry++;
			if (!entering && entry < street_list_count)
				street_list[entry] = street_list[--street_list_count];
			entering = entering && entry < street_list_count;
		}
	}
	static StreetPhoto fetch[STREET_SHOWN_MAX];
	uint32_t fetch_count = 0;
	for (uint32_t i = 0; i < rail_wanted_count; i++)
		if (!street_draw_find(street, rail_wanted[i].id))
			fetch[fetch_count++] = rail_wanted[i];
	app->hint_joining = entering && !app->street_view;
	street_loader_want(true, app->earth_view ? earth_latitude(ask_lat) : ask_lat, ask_lon, ask_heading,
		app->earth_view, radius_m, fetch, fetch_count);

	// One a frame: a photograph's picture is half a megabyte to copy.
	static StreetLoaded loaded;
	if (street_loader_take(&loaded)) {
		// One asked for on the other sphere has its place at another latitude than this one's.
		if (loaded.squashed == app->earth_view) {
			const float ground = app->street_view ? app->rail_ground : app->car.height;
			(void)street_draw_place(street, &loaded, ground + RAIL_EYE_M, radius_m, rail_wanted, rail_wanted_count,
				app->car.towards);
		}
		street_loaded_free(&loaded);
	}

	// Onto the rail, once the photograph to start from is held.
	if (!app->street_view && entering && street_draw_find(street, street_list[entry].id)) {
		app->street_view = true;
		app->rail_at = street_list[entry];
		app->rail_heading = entry_heading;
		app->rail_moving = false;
		app->rail_share = 0.0f;
		app->rail_waited = 0.0f;
		app->rail_speed = fminf(fmaxf(app->car.speed, 0.0f), RAIL_SPEED_MOST);
		app->rail_ground = app->car.height;
		app->rail_planned = false;
		street_draw_level(street, app->rail_ground + RAIL_EYE_M, radius_m);
		app->chase_turn = 0.0f;
		app->chase_tilt = CAMERA_TILT_MAX;
		if (app->street_entered++ < 8)
			app_log("app: the car is on the street's photographs, of %u known about it", (unsigned)street_list_count);
	}
	if (app->street_view) {
		app->street_seconds += seconds;
		app->car_seconds += seconds;
		(void)snprintf(app->street_creator, sizeof app->street_creator, "%s", app->rail_at.creator);
	}
}

static void toggle_car(App *app)
{
	if (app->driving) {
		app->driving = false;
		return;
	}
	if (!app->globe.car.ready)
		return;
	const Camera *const camera = &app->camera;
	const double cos_lat = cos(camera->lat);
	const double towards[3] = { cos_lat * sin(camera->lon), sin(camera->lat), cos_lat * cos(camera->lon) };
	bed_put(app, towards);
	car_place(&app->car, &app->globe.car.model, towards, camera->heading, sphere_radius_m(app), car_ground, app);
	app->driving = true;
	app->fly_across = app->fly_ahead = app->turn = app->tip = app->zoom = 0.0f;
	app->levelling = false;
	app->chase_turn = 0.0f;
	app->chase_tilt = CHASE_ABOVE_TILT;
	app->chase_view = CHASE_ABOVE;
	app->chase_lead = 0.0f;
	app->cars_placed++;
	motor_start(&app->motor);
	app->sound_scene.starts++;
	app->sound_before_known = false;
	app_log("app: a car was placed, from %.2f km up", (double)camera->height * EARTH_RADIUS_KM);
}

// Driving: the triggers are the pedal and the brake, the left stick the wheel. The right stick looks about the
// car, and comes back behind it when let go; up and down tip the view, which stays; a click goes on to the
// next of the car's views: from above, from close behind, from further behind.
static void drive_car(App *app, const INPUT_GAMEPAD *pad, uint16_t pressed, float seconds)
{
	const CarControls controls = {
		.pedal = ((float)pad->right_trigger - (float)pad->left_trigger) / 255.0f,
		.wheel = stick(pad->thumb_lx),
	};
	app->rail_pedal = controls.pedal;
	app->rail_wheel = controls.wheel;
	// On the street's photographs the car is on rails (street_frame).
	if (!app->street_view) {
		const bool was_blocked = app->car.blocked;
		const float speed_before = fabsf(app->car.speed);
		bed_frame(app);
		car_drive(&app->car, &app->globe.car.model, seconds, &controls, car_ground, app);
		app->car_stopped += app->car.blocked && !was_blocked;
		// Something met: heard as hard as the car was fast.
		if (app->car.blocked && !was_blocked && speed_before > 0.8f) {
			app->sound_scene.thumps++;
			app->sound_scene.thump = fminf(speed_before / 14.0f, 1.0f);
		}
		app->car_fastest = fmaxf(app->car_fastest, speed_before);
		app->car_seconds += seconds;
	}
	const float follow = 1.0f - expf(-seconds / FOLLOW_SECONDS);
	app->chase_turn += (stick(pad->thumb_rx) * CHASE_LOOK_MOST - app->chase_turn) * follow;
	// A click goes on to the next view, each tipped at first as suits it.
	if (pressed & INPUT_GAMEPAD_RIGHT_THUMB) {
		app->chase_view = (app->chase_view + 1) % CHASE_VIEWS;
		app->chase_tilt = app->chase_view == CHASE_ABOVE ? CHASE_ABOVE_TILT : CHASE_TILT;
	}
	// On the street's photographs the view is the rail's, tipped as the stick leaves it.
	const bool above = app->chase_view == CHASE_ABOVE && !app->street_view;
	app->chase_tilt = fminf(fmaxf(app->chase_tilt + stick(pad->thumb_ry) * LOOK_TIP_RATE * seconds,
		above ? CHASE_ABOVE_TILT_LEAST : CHASE_TILT_LEAST), above ? CHASE_ABOVE_TILT_MOST : CAMERA_TILT_MAX);
	// The street's photographs are a mode of their own, which this switches on and off.
	if (pressed & INPUT_GAMEPAD_LEFT_THUMB) {
		app->street_on = !app->street_on;
		app_log("app: the street's photographs were switched %s", app->street_on ? "on" : "off");
	}
}

static float turn_within(float angle)
{
	if (angle > APP_PI)
		angle -= 2.0f * APP_PI;
	if (angle < -APP_PI)
		angle += 2.0f * APP_PI;
	return angle;
}

// How far back from the car a camera tipped so far has nothing between it and the car, of the distance wanted:
// whatever stands under the line from the car to the camera, and a little to either side of it, is to be under
// the line by a margin that grows toward the camera.
static float chase_room(App *app, const Car *from, float tilt, float wanted_m)
{
	const float look_m = from->height + CHASE_LOOK_M;
	const float rise = cosf(tilt);
	const float back = sinf(tilt);
	// A long line is looked under in longer steps, forty of them or so.
	const float step_m = fmaxf(CHASE_STEP_M, wanted_m / 40.0f);
	// From past the car's own roof to a little past where the camera would stand.
	for (float along_m = CHASE_FROM_M; along_m < wanted_m + step_m; along_m += step_m) {
		const float margin_m = CHASE_CLEAR_M * fminf(along_m / CHASE_NEAR_M, 1.0f);
		for (int side = -1; side <= 1; side++) {
			double place[3];
			float top_m = from->height;
			car_towards(from, (float)side * CHASE_WIDE_M, -along_m * back, place);
			if (camera_top(app, place, &top_m) && look_m + along_m * rise < top_m + margin_m)
				return fmaxf(along_m - step_m * 1.5f, 0.0f);
		}
	}
	return wanted_m;
}

// The camera on the car: it looks at the car from as far back and as near level as is wanted, or from
// steeper and nearer where a wall, a roof or a tree stands between, and keeps over what is under itself. It
// comes nearer at once, so nothing is ever between, and goes back out gently.
// From above (CHASE_ABOVE) it is the view of an old game's cars: high over the car and a little behind it,
// tipped a bit from straight down, coming round behind the car gently and looking a little ahead of it, the
// further the faster the car goes. There it never comes nearer: it looks from steeper where a house stands
// between, and where a crown or a bridge is right over the car it stays as it is and the car goes under.
static void chase(App *app, float seconds)
{
	Camera *const camera = &app->camera;
	const Car *const car = &app->car;
	const float metre = (float)(1.0 / car->radius_m);
	const bool above = app->chase_view == CHASE_ABOVE;
	const float lead_m = above ? fminf(CHASE_LEAD_M + fabsf(car->speed) * CHASE_LEAD_SECONDS, CHASE_LEAD_MOST_M) : 0.0f;
	app->chase_lead += (lead_m - app->chase_lead) * fminf(seconds * 2.0f, 1.0f);
	double looked[3];
	car_towards(car, 0.0f, app->chase_lead, looked);
	camera->lat = asin(fmin(fmax(looked[1], -1.0), 1.0));
	camera->lon = atan2(looked[0], looked[2]);
	camera->ground = (car->height + CHASE_LOOK_M) * metre;
	const float behind = turn_within(turn_within(car->heading + app->chase_turn) - camera->heading);
	const float turn_rate = above ? CHASE_ABOVE_TURN_RATE : CHASE_TURN_RATE;
	camera->heading = turn_within(camera->heading + behind * fminf(seconds * turn_rate, 1.0f));

	const float wanted_m = above ? CHASE_ABOVE_M : app->chase_view == CHASE_FAR ? CHASE_FAR_M : CHASE_NEAR_M;
	const float tilt_least = above ? 0.0f : CHASE_TILT_LEAST;
	Car from = *car;
	from.heading = camera->heading;
	// As near level as is wanted if most of the distance is clear from there, else the first steeper way that
	// is; with none, the one with the most room, or, with no room at all, as wanted and close behind the car:
	// it is under a tree's crown or in a gateway, and from outside there is nothing of it to see.
	float tilt = app->chase_tilt;
	float away_m = 0.0f;
	float most_m = -1.0f;
	float most_tilt = app->chase_tilt;
	bool found = false;
	for (float tipped = app->chase_tilt; tipped > tilt_least - 0.01f && !found; tipped -= CHASE_TILT_STEP) {
		const float room_m = chase_room(app, &from, tipped, wanted_m);
		if (room_m >= wanted_m * CHASE_ROOM_ENOUGH) {
			found = true;
			tilt = tipped;
			away_m = room_m;
		} else if (room_m > most_m) {
			most_m = room_m;
			most_tilt = tipped;
		}
	}
	if (!found) {
		tilt = most_m >= CHASE_LEAST_M && !above ? most_tilt : app->chase_tilt;
		away_m = fmaxf(most_m, CHASE_LEAST_M);
		app->chase_shut++;
	}
	// Up and over what is in the way quickly, and back down gently.
	camera->tilt += (tilt - camera->tilt) * fminf(seconds * (tilt < camera->tilt ? 8.0f : 2.5f), 1.0f);
	// Tipped as it is this frame, no further back than is clear; from above, as far as is wanted whatever.
	const float room_m = above ? wanted_m : fmaxf(chase_room(app, &from, camera->tilt, wanted_m), CHASE_LEAST_M);
	const float away = (above ? wanted_m : fminf(away_m, room_m)) * metre;
	// From however far off the camera was: a share of the way each frame, of the distances' ratio, so it comes
	// down from over a continent as it closes the last metres.
	camera->altitude = away * powf(fmaxf(camera->altitude, away * 0.01f) / away, expf(-seconds * CHASE_CLOSE_RATE));
	if (camera->altitude < CHASE_FAR_M * 2.0f * metre && camera->altitude > room_m * metre) {
		camera->altitude = room_m * metre;
		app->chase_pulled++;
	}
	// What is under the camera: the roof or the crown it is over, or, under one, the road.
	double place[3];
	const float back_m = camera->altitude / metre * sinf(camera->tilt);
	const float eye_m = car->height + CHASE_LOOK_M + camera->altitude / metre * cosf(camera->tilt);
	float under_m = car->height;
	car_towards(&from, 0.0f, -back_m, place);
	if (camera_top(app, place, &under_m) && under_m > eye_m - CHASE_OVER_M)
		(void)car_ground(app, place, &under_m);
	camera->under = fminf(under_m, eye_m - CHASE_OVER_M) * metre;
}

// Flying: the left stick moves the place looked at along the ground, the right turns and tips the view, and
// the triggers bring the camera down and up.
static void fly(App *app, const INPUT_GAMEPAD *pad, uint16_t pressed, float seconds)
{
	const float across = stick(pad->thumb_lx);
	const float ahead = stick(pad->thumb_ly);
	const float turn = stick(pad->thumb_rx);
	const float tip = stick(pad->thumb_ry);
	const float closer = ((float)pad->right_trigger - (float)pad->left_trigger) / 255.0f;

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
	camera->altitude *= expf(-app->zoom * seconds);
	if (camera->lon > WHOLE_TURN / 2.0)
		camera->lon -= WHOLE_TURN;
	if (camera->lon < -WHOLE_TURN / 2.0)
		camera->lon += WHOLE_TURN;
	camera->lat = fmin(fmax(camera->lat, -(double)CAMERA_LAT_MAX), (double)CAMERA_LAT_MAX);
	const float lowest = app->with_earth ? CAMERA_ALTITUDE_MIN_EARTH : CAMERA_ALTITUDE_MIN;
	camera->altitude = fminf(fmaxf(camera->altitude, lowest), CAMERA_ALTITUDE_MAX);
}

// Moves the camera and the clock by what the pad says, over `seconds`.
// Whether the clouds of the moment shown are the forecast model's to draw: any hour the satellites' picture
// isn't of, and every hour while the clock runs, as a second of their picture among the model's would be a
// flash.
static bool clouds_want_model(const App *app)
{
	return app->playing || fabs(app->clock_offset) > CLOUDS_SEEN_SECONDS;
}

// Each frame, of the clouds: whose are drawn. Those that show fade out before the others fade in, and none
// show for an hour nobody has clouds of.
static void follow_clouds(App *app, float seconds)
{
	const bool model = clouds_want_model(app);
	const float change = seconds / FIELD_FADE_SECONDS;
	if (app->clouds_model != model || (model && !app->clouds_model_held)) {
		app->clouds_source_amount = fmaxf(app->clouds_source_amount - change, 0.0f);
		if (app->clouds_source_amount == 0.0f)
			app->clouds_model = model;
	} else {
		app->clouds_source_amount = fminf(app->clouds_source_amount + change, 1.0f);
	}
}

// Each frame, of the forecast model's clouds: takes newer ones from the forecast's thread, and while they are
// wanted keeps the globe's map of them to the moment shown.
static void follow_cast(App *app, time_t utc, uint32_t frame, float seconds)
{
	Cloudcast arrived;
	if (weather_take_clouds(&arrived)) {
		cloudcast_free(&app->cast);
		app->cast = arrived;
		app->cast_made = false;
		app_log("app: the forecast model's clouds are held, %u steps from %.0f", (unsigned)app->cast.steps,
			app->cast.times[0]);
	}
	const double moment = (double)utc;
	const bool held = app->cast_room && cloudcast_holds(&app->cast, moment);
	const bool wanted = clouds_want_model(app) || app->clouds_model;
	const bool stale = !app->cast_made || (fabs(moment - app->cast_moment) >= CAST_AGAIN_SECONDS &&
		frame - app->cast_frame >= CAST_FRAMES_APART);
	if (held && wanted && stale) {
		const double start = seconds_now();
		if (cloudcast_cube_fill(&app->cast, &app->cast_wrap, moment, &app->cast_cube)) {
			globe_set_cast(&app->globe, &app->cast_cube);
			const double took = seconds_now() - start;
			app->cast_made = true;
			app->cast_moment = moment;
			app->cast_frame = frame;
			app->cast_seconds += took;
			app->cast_slowest = fmax(app->cast_slowest, took);
			if (++app->cast_count % CAST_LOGGED_EVERY == 1)
				app_log("app: the forecast model's clouds have been mapped for the moment shown %u times, in %.1f ms "
					"each on average and %.1f at the most", (unsigned)app->cast_count,
					app->cast_seconds / app->cast_count * 1000.0, app->cast_slowest * 1000.0);
		}
	}
	// They are there to show once the globe's map of them is of about the moment.
	app->clouds_model_held = held && app->cast_made && fabs(moment - app->cast_moment) < FORECAST_STEP_SECONDS;
	if (app->clouds_model && app->clouds_model_held && app->clouds_on && app->clouds_source_amount >= 1.0f)
		app->cast_shown_seconds += seconds;
	if (app->cast_checked || app->cast_shown_seconds < CAST_CHECKED_SECONDS)
		return;
	app->cast_checked = true;
	// A map read the wrong way round, or of another thing than clouds, has cloud nowhere or everywhere.
	const uint8_t clear = cloudcast_value(0.0f, 0.0f, 0.0f);
	const uint32_t texels = CLOUDCAST_FACES * CLOUDCAST_FACE_SIZE * CLOUDCAST_FACE_SIZE;
	uint32_t cloudy = 0;
	for (uint32_t texel = 0; texel < texels; texel++)
		cloudy += app->cast_cube.levels[0][texel] > clear + CAST_CLOUDY_OVER;
	const uint32_t share = cloudy * 100 / texels;
	app_log("app: the forecast model's clouds show, %+.1f h from now: cloud over %u%% of the sky, their map made "
		"%u times so far, in %.1f ms each on average", app->clock_offset / 3600.0, (unsigned)share,
		(unsigned)app->cast_count, app->cast_seconds / app->cast_count * 1000.0);
	app_check("clouds: the forecast model's clouds show for an hour the satellites have no picture of",
		app->globe.has_cast && share >= CAST_CLOUDY_LEAST && share <= CAST_CLOUDY_MOST);
}

// Whether A is the camera's: the cross is on one whose picture is in the corner or on its way there. A camera
// with no picture to give leaves A to the car, as does a picture the cross has left.
static bool feed_opens(const App *app)
{
	const bool none = app->feed.index == app->feed_cam && app->feed.failed && app->feed.width == 0;
	return app->feed_mode == FEED_PEEK && app->feed_cam >= 0 && app->feed_under == app->feed_cam && !none;
}

static void steer(App *app, const INPUT_GAMEPAD *pad, uint16_t buttons, float seconds)
{
	const uint16_t pressed = buttons & (uint16_t)~app->buttons_before;
	app->buttons_before = buttons;
	// A picture that fills the frame has the pad to itself: B puts it back in its corner.
	if (app->feed_mode == FEED_FULL) {
		if (pressed & INPUT_GAMEPAD_B)
			app->feed_mode = FEED_PEEK;
		follow_clouds(app, seconds);
		return;
	}
	if (pressed & INPUT_GAMEPAD_A) {
		// With the cross on a camera whose picture is in the corner, A has it fill the frame. Anywhere else A is
		// the car's: build ae8c236 held a picture with one press and filled the frame with the next, and a camera
		// that had no picture to give kept A, and so the car, for the rest of a run.
		if (feed_opens(app)) {
			app->feed_mode = FEED_FULL;
			app->feed_full_times++;
		} else {
			toggle_car(app);
		}
	}
	if (pressed & INPUT_GAMEPAD_B)
		app->clouds_on = !app->clouds_on;
	const float clouds_step = seconds / FIELD_FADE_SECONDS;
	app->clouds_amount = app->clouds_on ? fminf(app->clouds_amount + clouds_step, 1.0f)
		: fmaxf(app->clouds_amount - clouds_step, 0.0f);
	if (pressed & INPUT_GAMEPAD_DPAD_DOWN) {
		// Everything; the borders and the names without the aircraft; none of them.
		if (app->atlas_on && app->markers_on) {
			app->markers_on = false;
		} else if (app->atlas_on) {
			app->atlas_on = false;
		} else {
			app->atlas_on = true;
			app->markers_on = true;
		}
	}
	if (pressed & INPUT_GAMEPAD_X) {
		// The text; the text with how the sources stand; neither.
		if (app->hud && !app->details) {
			app->details = true;
		} else {
			app->hud = !app->hud;
			app->details = false;
		}
	}
	steer_forecast(app, pressed, buttons, seconds);

	if (app->driving)
		drive_car(app, pad, pressed, seconds);
	else
		fly(app, pad, pressed, seconds);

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
	// The clock keeps to the timeline's hours.
	app->clock_offset = fmin(fmax(app->clock_offset, -(double)FORECAST_PAST_SECONDS), app->play_seconds);
	follow_clouds(app, seconds);
}

// The moment the globe shows: the console's clock, put right by the network's if that has been heard, and moved by the
// D-pad.
static time_t shown_time(const App *app)
{
	return time(NULL) + (time_t)net_clock_correction() + (time_t)app->clock_offset;
}

// The latitude a map has the place looked at at.
static double map_latitude(const App *app)
{
	return app->earth_view ? earth_latitude(app->camera.lat) : app->camera.lat;
}

// How far down the frame the lines of the card at the top left are, in pixels: the app's name, whose it is, the
// place looked at and the moment shown, what the forecast says for the place, and, while a field of the forecast
// shows, its name, its bar of colours and the numbers under that. Then the card's lower edge, and under it the
// first of the lines of how the app's sources stand.
typedef struct {
	int32_t title;
	int32_t developer;
	int32_t place;
	int32_t when;
	int32_t here;
	int32_t field;
	int32_t legend;
	int32_t ticks;
	int32_t end;
	int32_t details;
} HudRows;

static void hud_rows(const App *app, HudRows *rows)
{
	const int32_t line = (int32_t)XSDK_TEXT_CELL_HEIGHT;
	const int32_t big = app->width >= MAX_WIDTH ? 2 : 1;
	rows->title = (int32_t)(app->height / 18);
	rows->developer = rows->title + line * big + 2;
	rows->place = rows->developer + line + 10;
	rows->when = rows->place + line + 2;
	rows->here = rows->when + line + 8;
	rows->field = rows->here + line + 8;
	rows->legend = rows->field + line + 4;
	rows->ticks = rows->legend + LEGEND_HEIGHT + 2;
	const bool field = app->field_drawn >= 0 && app->field_amount > 0.0f;
	rows->end = (field ? rows->ticks : rows->here) + line + HUD_PAD;
	rows->details = rows->end + 8;
}

// Where the forecast's bar of colours goes, in pixels: x, y, width and height. On the card at the top left.
static void legend_place(const App *app, float place[4])
{
	HudRows rows;
	hud_rows(app, &rows);
	place[0] = (float)(app->width / 20);
	place[1] = (float)rows.legend;
	place[2] = (float)LEGEND_WIDTH;
	place[3] = (float)LEGEND_HEIGHT;
}

// What a button does, as the lines at the bottom left say it: the button's colour on the pad, or none for a
// key that has no colour of its own; its name; and what it does.
typedef struct {
	uint32_t argb;
	const char *key;
	const char *does;
} Hint;

// The buttons' lines for what the app is doing: the first is of moving, the second of the rest, which is the
// same whatever the app is doing. How many a line names.
static uint32_t hints_for(const App *app, uint32_t row, Hint hints[HINTS_MAX])
{
	uint32_t count = 0;
	if (row == 1) {
		hints[count++] = (Hint){ 0, "LB RB", "Forecast" };
		hints[count++] = (Hint){ 0, "Start", "Play hours" };
		hints[count++] = (Hint){ 0, "D-pad", "Clock (down: layers)" };
		hints[count++] = (Hint){ PAD_B_ARGB, "B", "Clouds" };
		hints[count++] = (Hint){ PAD_X_ARGB, "X", "Display" };
		hints[count++] = (Hint){ PAD_Y_ARGB, "Y", "Photo" };
		hints[count++] = (Hint){ 0, "Back", "Exit" };
		return count;
	}
	if (app->driving && app->street_view) {
		hints[count++] = (Hint){ 0, "RT", "Go" };
		hints[count++] = (Hint){ 0, "L-stick", "Hold for the next turn" };
		hints[count++] = (Hint){ 0, "LT", "Turn back" };
		hints[count++] = (Hint){ 0, "R-stick", "Look round" };
		hints[count++] = (Hint){ 0, "L-click", "Leave the photographs" };
	} else if (app->driving) {
		hints[count++] = (Hint){ 0, "L-stick", "Steer" };
		hints[count++] = (Hint){ 0, "RT LT", "Go, brake" };
		hints[count++] = (Hint){ 0, "R-stick", "Look (click: view)" };
		if (app->with_street)
			hints[count++] = (Hint){ 0, "L-click", app->street_on ? "Street view off" : "Street view on" };
		hints[count++] = (Hint){ PAD_A_ARGB, "A", "Get out" };
	} else {
		hints[count++] = (Hint){ 0, "L-stick", "Fly" };
		hints[count++] = (Hint){ 0, "R-stick", "Look (click: level)" };
		hints[count++] = (Hint){ 0, "LT RT", "Height" };
		hints[count++] = (Hint){ PAD_A_ARGB, "A", feed_opens(app) ? "Camera full screen" : "Car" };
		// What the marks' two colours are, while they show.
		if (app->markers_on) {
			hints[count++] = (Hint){ CAM_ARGB, "Still", "camera" };
			hints[count++] = (Hint){ LIVE_ARGB, "Live", "video" };
		}
	}
	return count;
}

// How wide a line of them is written, in pixels: a button's dot, its name, what it does, and three letters'
// room before the next.
static int32_t hints_width(const Hint *hints, uint32_t count)
{
	size_t letters = 0;
	for (uint32_t i = 0; i < count; i++)
		letters += (hints[i].argb ? 1 : 0) + strlen(hints[i].key) + 1 + strlen(hints[i].does) + (i + 1 < count ? 3 : 0);
	return (int32_t)letters * (int32_t)XSDK_TEXT_CELL_WIDTH;
}

static void hints_draw(const Hint *hints, uint32_t count, int32_t x, int32_t y)
{
	const int32_t cell = (int32_t)XSDK_TEXT_CELL_WIDTH;
	for (uint32_t i = 0; i < count; i++) {
		if (hints[i].argb) {
			// A filled circle, as the pad's buttons are.
			xsdk_text_draw(x, y, 1, hints[i].argb, "\xE2\x97\x8F");
			x += cell;
		}
		xsdk_text_draw(x, y, 1, KEY_ARGB, hints[i].key);
		x += cell * ((int32_t)strlen(hints[i].key) + 1);
		xsdk_text_draw(x, y, 1, DIM_ARGB, hints[i].does);
		x += cell * ((int32_t)strlen(hints[i].does) + 3);
	}
}

// The top of the last line of text at the bottom left; how many of the lines of whose things are show, all
// of them or, with the app's text hidden, those that stay; and the top of the first of the buttons' lines,
// which stand over them.
static int32_t hud_bottom(const App *app)
{
	return (int32_t)app->height - (int32_t)(app->height / 18) - (int32_t)XSDK_TEXT_CELL_HEIGHT;
}

static uint32_t credits_shown(const App *app)
{
	uint32_t count = 0;
	for (uint32_t i = 0; i < app->credits.count; i++)
		count += app->hud || app->credits.stays[i];
	return count;
}

// The top of the first of the lines that show.
static int32_t credits_top(const App *app)
{
	const int32_t shown = (int32_t)credits_shown(app);
	return hud_bottom(app) - (shown > 0 ? shown - 1 : 0) * (int32_t)XSDK_TEXT_CELL_HEIGHT;
}

static int32_t hints_top(const App *app)
{
	const int32_t line = (int32_t)XSDK_TEXT_CELL_HEIGHT;
	return credits_top(app) - line * HINT_ROWS - 12;
}

// Whether a car that is on none of the street's photographs is told where the nearest are, a line over the
// buttons' lines.
static bool street_hinted(const App *app)
{
	return app->driving && app->with_street && app->street_on && !app->street_view;
}

// The aircraft's part of a frame: tells their loader what the view is of, has a part of a new list written to
// the GPU, works out the moment they are drawn at, and finds those nearest the frame's middle.
static void aircraft_frame(App *app, GlobeFrame *frame, float seconds, bool checking)
{
	aircraft_loader_look(app->markers_on, map_latitude(app), app->camera.lon, app->camera.height,
		app->globe.earth_drawn);
	aircraft_draw_update(&app->globe.aircraft);
	const bool wanted = app->markers_on && !checking && !app->playing &&
		fabs(app->clock_offset) < AIRCRAFT_NOW_WITHIN_S;
	const float step = seconds / AIRCRAFT_FADE_S;
	app->aircraft_shown = wanted ? fminf(app->aircraft_shown + step, 1.0f) : fmaxf(app->aircraft_shown - step, 0.0f);
	// The console's clock counts whole seconds, and an airliner goes 250 m in one: the run's own seconds are
	// laid over it, and laid again only if the two come apart.
	const double true_now = aircraft_loader_now();
	if (fabs(true_now - (app->air_anchor + app->seconds)) > 1.5)
		app->air_anchor = true_now - app->seconds;
	const double now = app->air_anchor + app->seconds;
	frame->aircraft = app->aircraft_shown;
	frame->aircraft_now = now;
	app->spot_count = 0;
	app->spot_picked = false;
	const AircraftShown *const shown = aircraft_draw_shown(&app->globe.aircraft);
	if (!shown || app->aircraft_shown <= 0.0f || app->street_view)
		return;
	app->spot_count = aircraft_spots(shown, &app->camera, (float)(now - shown->base), (float)app->width,
		(float)app->height, app->spots, AIRCRAFT_SPOTS_MAX);
	// From the car the road is looked at, and there is no cross.
	app->spot_picked = !app->driving && app->spot_count > 0 && app->spots[0].away <= (float)AIRCRAFT_PICK_PX;
	app->aircraft_frames += app->spot_count > 0;
	app->aircraft_picked_frames += app->spot_picked;
}

// Whether a camera's picture, in its corner with its panel, is where a name beside a mark would be written.
static bool feed_covers(const App *app, float x, float y);

// How many letters a text is written as: a letter past ASCII is two bytes or three of it.
static int32_t text_letters(const char *text)
{
	int32_t letters = 0;
	for (; *text; text++)
		letters += ((unsigned char)*text & 0xC0) != 0x80;
	return letters;
}

// What is written of the aircraft under the cross, and where: beside it, on the side that has the room. False
// if none is under it.
static bool picked_card(const App *app, char text[AIRCRAFT_TEXT_MAX], int32_t *x, int32_t *y, int32_t *width)
{
	const AircraftShown *const shown = aircraft_draw_shown(&app->globe.aircraft);
	if (!app->spot_picked || !shown || app->spots[0].index >= shown->count)
		return false;
	aircraft_describe(&shown->list[app->spots[0].index], text);
	// What kind of aircraft its type is, in words, where it said its type.
	const Aircraft *const picked = &shown->list[app->spots[0].index];
	const size_t written = strlen(text);
	if (picked->type[0] && written < AIRCRAFT_TEXT_MAX)
		(void)snprintf(text + written, AIRCRAFT_TEXT_MAX - written, "  %s",
			aircraft_kind_name(aircraft_kind(picked)));
	*width = text_letters(text) * (int32_t)XSDK_TEXT_CELL_WIDTH;
	const int32_t beside = AIRCRAFT_RING_PX + 12;
	const int32_t right = (int32_t)app->spots[0].x + beside;
	const int32_t edge = (int32_t)app->width - (int32_t)(app->width / 20);
	*x = right + *width + HUD_PAD <= edge ? right : (int32_t)app->spots[0].x - beside - *width;
	*y = (int32_t)app->spots[0].y - (int32_t)XSDK_TEXT_CELL_HEIGHT / 2;
	return true;
}

// The names of the aircraft nearest the frame's middle, and what is known of the one under the cross.
static void draw_aircraft_text(const App *app)
{
	const AircraftShown *const shown = aircraft_draw_shown(&app->globe.aircraft);
	if (!shown || app->spot_count == 0)
		return;
	char text[AIRCRAFT_TEXT_MAX];
	int32_t x = 0;
	int32_t y = 0;
	int32_t width = 0;
	if (picked_card(app, text, &x, &y, &width))
		xsdk_text_draw(x, y, 1, TITLE_ARGB, text);
	if (app->camera.height >= AIRCRAFT_NAMES_UNDER)
		return;
	const float line = (float)XSDK_TEXT_CELL_HEIGHT;
	for (uint32_t i = app->spot_picked ? 1 : 0; i < app->spot_count; i++) {
		const AircraftSpot *const spot = &app->spots[i];
		if (spot->index >= shown->count)
			continue;
		// None over the name of one nearer the middle.
		bool clear = true;
		for (uint32_t k = 0; k < i && clear; k++)
			clear = fabsf(app->spots[k].y - spot->y) > line || fabsf(app->spots[k].x - spot->x) > 110.0f;
		if (!clear)
			continue;
		if (feed_covers(app, spot->x, spot->y))
			continue;
		aircraft_name(&shown->list[spot->index], text);
		const int32_t at_x = (int32_t)spot->x + 14;
		const int32_t at_y = (int32_t)spot->y - (int32_t)XSDK_TEXT_CELL_HEIGHT / 2;
		xsdk_text_draw(at_x + 1, at_y + 1, 1, NAME_SHADOW_ARGB, text);
		xsdk_text_draw(at_x, at_y, 1, PLANE_ARGB, text);
	}
}

// Where the picture of the camera watched is in the frame: the panel under it and its words, the box the
// picture is fitted into, and the picture itself; and how far the way from the corner to the whole frame it is.
typedef struct {
	float panel[4];
	float box[4];
	float picture[4];
	float full;
} FeedPlace;

static float feed_between(float corner, float whole, float full)
{
	return corner + (whole - corner) * full;
}

static void feed_place(const App *app, FeedPlace *place)
{
	const float line = (float)XSDK_TEXT_CELL_HEIGHT;
	const float width = (float)app->width;
	const float height = (float)app->height;
	// Eased, so the picture sets off and arrives gently.
	const float full = app->feed_full * app->feed_full * (3.0f - 2.0f * app->feed_full);
	const float box_width = floorf(fminf((float)FEED_WIDTH, width * 0.3f));
	const float box_height = floorf(box_width * 9.0f / 16.0f);
	const float pad = (float)FEED_PAD;
	const float panel_width = box_width + pad * 2.0f;
	const float panel_height = box_height + pad * 2.0f + line * (float)FEED_LINES + 4.0f;
	const float right = width - floorf(width / 20.0f);
	// Over the buttons' lines, or over the lines of whose things are when the app's text is hidden: at the
	// frame's bottom, where build ae8c236 had it, it lay over both.
	const float bottom = (float)(app->hud ? hints_top(app) - HUD_PAD : credits_top(app)) - 10.0f;
	place->full = full;
	place->panel[0] = right - panel_width;
	place->panel[1] = bottom - panel_height;
	place->panel[2] = panel_width;
	place->panel[3] = panel_height;
	// In the corner, the box in its panel; the whole frame, when that is asked for.
	place->box[0] = feed_between(place->panel[0] + pad, 0.0f, full);
	place->box[1] = feed_between(place->panel[1] + pad, 0.0f, full);
	place->box[2] = feed_between(box_width, width, full);
	place->box[3] = feed_between(box_height, height, full);
	float picture_width = 0.0f;
	float picture_height = 0.0f;
	uint32_t texels_wide = 0;
	uint32_t texels_high = 0;
	if (cams_draw_picture(&app->globe.cams, &texels_wide, &texels_high))
		cams_fit(texels_wide, texels_high, place->box[2], place->box[3], &picture_width, &picture_height);
	place->picture[0] = floorf(place->box[0] + (place->box[2] - picture_width) / 2.0f);
	place->picture[1] = floorf(place->box[1] + (place->box[3] - picture_height) / 2.0f);
	place->picture[2] = picture_width;
	place->picture[3] = picture_height;
}

static bool feed_covers(const App *app, float x, float y)
{
	if (app->feed_shown <= 0.0f)
		return false;
	FeedPlace place;
	feed_place(app, &place);
	return x > place.panel[0] - 240.0f && y > place.panel[1] - 16.0f && y < place.panel[1] + place.panel[3] + 16.0f;
}

// The cameras' part of a frame: has their marks written to the GPU, finds the marks nearest the frame's
// middle, and keeps the state of the picture: none, the one of the camera under the cross, or one that fills
// the frame.
static void cams_frame(App *app, GlobeFrame *frame, float seconds, bool checking)
{
	if (!app->video_checked) {
		CamsVideoCheck video;
		cams_loader_video_check(&video);
		if (video.done) {
			app->video_checked = true;
			app_log("video: the two seconds of a camera's stream that are built in: %u pictures of %ux%u from %u units "
				"in %.2f s; %.1f ms a picture to decode, %.1f at the most, and %.1f to make into colours; their sum is "
				"%s the build's machine got", (unsigned)video.pictures, (unsigned)video.width, (unsigned)video.height,
				(unsigned)video.units, (double)video.seconds, (double)video.ms, (double)video.ms_slowest,
				(double)video.ms_colours, video.same ? "the one" : "not the one");
			app_check("video: the stream that is built in decodes to its 33 pictures of 480 by 270, the same to the last "
				"bit as on the build's machine", video.opened && video.units == 33 && video.pictures == 33 &&
				video.width == 480 && video.height == 270 && video.same);
		}
	}
	cams_draw_update(&app->globe.cams, app->globe.earth_drawn);
	const bool wanted = app->markers_on && !checking && !app->street_view;
	const float step = seconds / AIRCRAFT_FADE_S;
	app->cams_shown = wanted ? fminf(app->cams_shown + step, 1.0f) : fmaxf(app->cams_shown - step, 0.0f);
	frame->cams = app->cams_shown;
	const Cams *const cams = cams_loader_table();
	app->cam_spot_count = 0;
	app->cam_picked = false;
	// From the car the road is looked at, and there is no cross.
	if (cams && app->cams_shown > 0.0f && !app->driving && !app->street_view) {
		app->cam_spot_count = cams_spots(cams, app->globe.cams.written, &app->camera, app->globe.cams.squashed,
			(float)app->width, (float)app->height, (float)CAM_NAMES_WITHIN_PX, app->cam_spots, CAMS_SPOTS_MAX);
		app->cam_picked = app->cam_spot_count > 0 && app->cam_spots[0].away <= (float)CAM_PICK_PX;
	}
	// The cross is on one thing: the nearer of an aircraft and a camera.
	if (app->cam_picked && app->spot_picked) {
		if (app->spots[0].away < app->cam_spots[0].away)
			app->cam_picked = false;
		else
			app->spot_picked = false;
	}
	app->cam_frames += app->cam_spot_count > 0;

	const int32_t under = app->cam_picked ? (int32_t)app->cam_spots[0].index : -1;
	if (app->feed_mode == FEED_NONE || app->feed_mode == FEED_PEEK) {
		// The cross rests on a mark for a moment before its picture is asked for, so that flying over a town
		// asks for none; and a picture stays a moment after the cross has left.
		app->feed_rest = under >= 0 && under == app->feed_under ? app->feed_rest + seconds : 0.0f;
		app->feed_under = under;
		if (under >= 0 && app->feed_rest >= FEED_REST_S) {
			app->feed_cam = under;
			app->feed_left = 0.0f;
		} else if (app->feed_cam >= 0 && under != app->feed_cam) {
			app->feed_left += seconds;
			if (app->feed_left >= FEED_LEFT_S)
				app->feed_cam = -1;
		}
		app->feed_mode = app->feed_cam >= 0 ? FEED_PEEK : FEED_NONE;
	}
	if (checking || !cams) {
		app->feed_cam = -1;
		app->feed_mode = FEED_NONE;
	}
	cams_loader_watch(app->feed_cam);
	cams_loader_large(app->feed_mode == FEED_FULL);
	cams_loader_feed(&app->feed);
	// A picture that fills the frame and is no more to be had goes back to its corner, which says so.
	if (app->feed_mode == FEED_FULL && app->feed.index == app->feed_cam && app->feed.failed && app->feed.width == 0)
		app->feed_mode = FEED_PEEK;
	const float fade = seconds / FEED_FADE_S;
	app->feed_shown = app->feed_cam >= 0 ? fminf(app->feed_shown + fade, 1.0f) : fmaxf(app->feed_shown - fade, 0.0f);
	const float grow = seconds / FEED_GROW_S;
	app->feed_full = app->feed_mode == FEED_FULL ? fminf(app->feed_full + grow, 1.0f)
		: fmaxf(app->feed_full - grow, 0.0f);
	if (app->feed_shown <= 0.0f)
		return;
	FeedPlace place;
	feed_place(app, &place);
	// Only a picture of the camera that is watched: the last one's is gone once the loader has turned.
	if (app->feed.index == app->feed_cam && app->feed.width > 0) {
		memcpy(frame->feed, place.picture, sizeof frame->feed);
		frame->feed_shown = app->feed_shown;
		app->feed_frames++;
		app->feed_full_frames += app->feed_mode == FEED_FULL;
	}
}

// A text's first letters, as many as `most`, into `cut`, which has room for TEXT_LINE_MAX.
static void text_cut(const char *text, int32_t most, char cut[TEXT_LINE_MAX])
{
	size_t bytes = 0;
	int32_t letters = 0;
	while (text[bytes] && bytes + 1 < TEXT_LINE_MAX) {
		const bool starts = ((unsigned char)text[bytes] & 0xC0) != 0x80;
		if (starts && letters == most)
			break;
		letters += starts;
		cut[bytes] = text[bytes];
		bytes++;
	}
	// Not through the middle of a letter, if the room ran out.
	while (bytes > 0 && text[bytes] && ((unsigned char)text[bytes] & 0xC0) == 0x80)
		bytes--;
	cut[bytes] = 0;
}

// The name of the camera under the cross, and where it is written: beside its mark, on the side with the room.
static bool cam_card(const App *app, char text[TEXT_LINE_MAX], int32_t *x, int32_t *y, int32_t *width)
{
	const Cams *const cams = cams_loader_table();
	// None beside the mark while its picture shows, which has the name under it.
	if (!app->cam_picked || !cams || app->feed_full > 0.0f ||
		(app->feed_shown > 0.0f && app->feed_cam == (int32_t)app->cam_spots[0].index))
		return false;
	text_cut(cams_name(cams, &cams->list[app->cam_spots[0].index]), CAM_NAME_LETTERS, text);
	*width = text_letters(text) * (int32_t)XSDK_TEXT_CELL_WIDTH;
	const int32_t beside = CAM_RING_PX + 12;
	const int32_t right = (int32_t)app->cam_spots[0].x + beside;
	const int32_t edge = (int32_t)app->width - (int32_t)(app->width / 20);
	*x = right + *width + HUD_PAD <= edge ? right : (int32_t)app->cam_spots[0].x - beside - *width;
	*y = (int32_t)app->cam_spots[0].y - (int32_t)XSDK_TEXT_CELL_HEIGHT / 2;
	return true;
}

// The names of the cameras nearest the frame's middle, from close by, and of the one under the cross.
static void draw_cams_text(const App *app)
{
	const Cams *const cams = cams_loader_table();
	if (!cams || app->cam_spot_count == 0 || app->feed_full > 0.0f)
		return;
	char text[TEXT_LINE_MAX];
	int32_t x = 0;
	int32_t y = 0;
	int32_t width = 0;
	if (cam_card(app, text, &x, &y, &width))
		xsdk_text_draw(x, y, 1, TITLE_ARGB, text);
	if (app->camera.height >= CAM_NAMES_UNDER)
		return;
	const float line = (float)XSDK_TEXT_CELL_HEIGHT;
	for (uint32_t i = app->cam_picked ? 1 : 0; i < app->cam_spot_count; i++) {
		const CamsSpot *const spot = &app->cam_spots[i];
		// None over the name of one nearer the middle.
		bool clear = true;
		for (uint32_t k = 0; k < i && clear; k++)
			clear = fabsf(app->cam_spots[k].y - spot->y) > line || fabsf(app->cam_spots[k].x - spot->x) > 230.0f;
		if (!clear)
			continue;
		if (feed_covers(app, spot->x, spot->y))
			continue;
		text_cut(cams_name(cams, &cams->list[spot->index]), CAM_NAME_SHORT_LETTERS, text);
		const int32_t at_x = (int32_t)spot->x + 14;
		const int32_t at_y = (int32_t)spot->y - (int32_t)XSDK_TEXT_CELL_HEIGHT / 2;
		xsdk_text_draw(at_x + 1, at_y + 1, 1, NAME_SHADOW_ARGB, text);
		xsdk_text_draw(at_x, at_y, 1, cams->list[spot->index].video != 0 ? LIVE_ARGB : CAM_ARGB, text);
	}
}

// What the picture is, in a few words: a stream, a still and how old, on its way, or not to be had.
static void feed_says(const App *app, char text[TEXT_LINE_MAX])
{
	const CamsFeed *const feed = &app->feed;
	const Cams *const cams = cams_loader_table();
	if (feed->index != app->feed_cam || (feed->width == 0 && !feed->failed))
		(void)snprintf(text, TEXT_LINE_MAX, "%s", cams && app->feed_cam >= 0 && cams->list[app->feed_cam].video != 0 ?
			"Fetching its live video..." : "Asking for its picture...");
	else if (feed->width == 0)
		(void)snprintf(text, TEXT_LINE_MAX, "No picture from this camera now");
	else if (feed->video)
		(void)snprintf(text, TEXT_LINE_MAX, "%s", feed->sparse ? "Live video, a picture a second or so" : "Live video");
	else if (feed->age < 90.0f)
		(void)snprintf(text, TEXT_LINE_MAX, "Still picture, fetched %.0f s ago", (double)feed->age);
	else
		(void)snprintf(text, TEXT_LINE_MAX, "Still picture, fetched %.0f min ago", (double)feed->age / 60.0);
}

// The words with the picture: in the corner, under it in its panel, the camera's name and what the picture
// is; over the whole frame, those and whose the camera is at the bottom left, and how to go back.
static void draw_feed_text(const App *app)
{
	const Cams *const cams = cams_loader_table();
	if (!cams || app->feed_cam < 0 || app->feed_shown < 0.5f)
		return;
	const Cam *const cam = &cams->list[app->feed_cam];
	const int32_t cell = (int32_t)XSDK_TEXT_CELL_WIDTH;
	const int32_t line = (int32_t)XSDK_TEXT_CELL_HEIGHT;
	FeedPlace place;
	feed_place(app, &place);
	char text[TEXT_LINE_MAX];
	char says[TEXT_LINE_MAX];
	feed_says(app, says);
	if (place.full < 0.5f) {
		const int32_t x = (int32_t)place.panel[0] + FEED_PAD;
		const int32_t y = (int32_t)(place.panel[1] + place.panel[3]) - FEED_PAD - line * FEED_LINES + 2;
		text_cut(cams_name(cams, cam), ((int32_t)place.panel[2] - FEED_PAD * 2) / cell, text);
		xsdk_text_draw(x, y, 1, TITLE_ARGB, text);
		xsdk_text_draw(x, y + line, 1, app->feed.width > 0 && app->feed.video ? LIVE_ARGB : DIM_ARGB, says);
		// While nothing is in the box yet, it says so.
		if (app->feed.index != app->feed_cam || app->feed.width == 0) {
			const char *const waits = app->feed.failed && app->feed.index == app->feed_cam ? "No picture" : "...";
			xsdk_text_draw((int32_t)(place.box[0] + place.box[2] / 2.0f) - (int32_t)strlen(waits) * cell / 2,
				(int32_t)(place.box[1] + place.box[3] / 2.0f) - line / 2, 1, DIM_ARGB, waits);
		}
		return;
	}
	const int32_t left = (int32_t)(app->width / 20);
	const int32_t bottom = (int32_t)app->height - (int32_t)(app->height / 18);
	text_cut(cams_name(cams, cam), 70, text);
	xsdk_text_draw(left, bottom - line * 2, 1, TITLE_ARGB, text);
	xsdk_text_draw(left + (text_letters(text) + 3) * cell, bottom - line * 2, 1,
		app->feed.width > 0 && app->feed.video ? LIVE_ARGB : DIM_ARGB, says);
	(void)snprintf(text, sizeof text, "Camera: %s", cams_source((CamsSource)cam->source)->credit);
	xsdk_text_draw(left, bottom - line, 1, DIM_ARGB, text);
	const Hint back[1] = { { PAD_B_ARGB, "B", "Back" } };
	hints_draw(back, 1, (int32_t)app->width - left - hints_width(back, 1), bottom - line);
}

// A colour with its own alpha times a share, 0 to 1.
static uint32_t faded(uint32_t argb, float share)
{
	const uint32_t alpha = (uint32_t)((float)(argb >> 24) * fminf(fmaxf(share, 0.0f), 1.0f));
	return (alpha << 24) | (argb & 0xFFFFFFu);
}

// The panels of the cameras: a ring about the mark under the cross and a panel under its name; the picture's
// own panel in the corner, lit while A would have it fill the frame; and, as it goes to fill it, the dark
// behind it and a panel under its words.
static uint32_t feed_panels(const App *app, GlobePanel *panels, uint32_t count)
{
	const float line = (float)XSDK_TEXT_CELL_HEIGHT;
	char text[TEXT_LINE_MAX];
	int32_t card_x = 0;
	int32_t card_y = 0;
	int32_t card_width = 0;
	const bool ringed = app->hud && app->cam_picked && app->feed_full <= 0.0f && cams_loader_table() != NULL;
	if (ringed && count + 2 <= GLOBE_PANELS_MAX) {
		const float ring = (float)CAM_RING_PX;
		panels[count++] = (GlobePanel){ .x = app->cam_spots[0].x - ring, .y = app->cam_spots[0].y - ring,
			.width = ring * 2.0f, .height = ring * 2.0f, .radius = ring, .edge = 2.0f,
			.edge_argb = cams_loader_table()->list[app->cam_spots[0].index].video != 0 ? LIVE_ARGB : CAM_ARGB };
		if (cam_card(app, text, &card_x, &card_y, &card_width))
			panels[count++] = (GlobePanel){ .x = (float)card_x - 8.0f, .y = (float)card_y - 5.0f,
				.width = (float)card_width + 16.0f, .height = line + 10.0f, .radius = 6.0f, .edge = 1.0f,
				.fill_argb = PANEL_ARGB, .edge_argb = PANEL_EDGE_ARGB };
	}
	if (app->feed_shown <= 0.0f || count + 3 > GLOBE_PANELS_MAX)
		return count;
	FeedPlace place;
	feed_place(app, &place);
	if (place.full < 1.0f) {
		// Lit while A would have it fill the frame.
		const bool held = feed_opens(app) || app->feed_mode == FEED_FULL;
		const float share = (1.0f - place.full) * app->feed_shown;
		panels[count++] = (GlobePanel){ .x = place.panel[0], .y = place.panel[1], .width = place.panel[2],
			.height = place.panel[3], .radius = 10.0f, .edge = held ? 2.0f : 1.0f,
			.fill_argb = faded(FEED_PANEL_ARGB, share),
			.edge_argb = faded(held ? ACCENT_ARGB : PANEL_EDGE_ARGB, share) };
	}
	if (place.full > 0.0f) {
		// The dark behind the picture, which grows with it; and under the words at the bottom.
		panels[count++] = (GlobePanel){ .x = 0.0f, .y = 0.0f, .width = (float)app->width, .height = (float)app->height,
			.fill_argb = faded(0xFF000000u, place.full * app->feed_shown) };
	}
	return count;
}

// The panel under the words that lie over a picture which fills the frame: drawn after the picture, so the
// globe is given it apart.
static bool feed_caption(const App *app, GlobePanel *panel)
{
	if (app->feed_full < 0.5f || app->feed_cam < 0)
		return false;
	const float line = (float)XSDK_TEXT_CELL_HEIGHT;
	const float left = (float)(app->width / 20);
	const float bottom = (float)app->height - (float)(app->height / 18);
	*panel = (GlobePanel){ .x = left - (float)HUD_PAD, .y = bottom - line * 2.0f - 8.0f,
		.width = (float)app->width - (left - (float)HUD_PAD) * 2.0f, .height = line * 2.0f + 14.0f, .radius = 8.0f,
		.edge = 1.0f, .fill_argb = PANEL_ARGB, .edge_argb = PANEL_EDGE_ARGB };
	return true;
}

// The panels under the app's text, for the globe to draw before the text is: the card at the top left, the
// buttons' lines, and the cross in the frame's middle, which is what a place is chosen with. How many.
static uint32_t hud_panels(const App *app, GlobePanel panels[GLOBE_PANELS_MAX])
{
	uint32_t count = 0;
	// With the app's text hidden, and under a picture that fills the frame, only the cameras' own.
	if (!app->hud || app->feed_full > 0.0f)
		return feed_panels(app, panels, 0);
	const float left = (float)(app->width / 20);
	const float pad = (float)HUD_PAD;
	const float line = (float)XSDK_TEXT_CELL_HEIGHT;
	HudRows rows;
	hud_rows(app, &rows);
	panels[count++] = (GlobePanel){
		.x = left - pad, .y = (float)rows.title - pad, .width = (float)HUD_CARD_WIDTH + pad * 2.0f,
		.height = (float)rows.end - ((float)rows.title - pad), .radius = 10.0f, .edge = 1.0f,
		.fill_argb = PANEL_ARGB, .edge_argb = PANEL_EDGE_ARGB,
	};
	Hint hints[HINTS_MAX];
	int32_t widest = 0;
	for (uint32_t row = 0; row < HINT_ROWS; row++) {
		const int32_t width = hints_width(hints, hints_for(app, row, hints));
		widest = width > widest ? width : widest;
	}
	const float over = street_hinted(app) ? line : 0.0f;
	panels[count++] = (GlobePanel){
		.x = left - pad, .y = (float)hints_top(app) - 6.0f - over, .width = (float)widest + pad * 2.0f,
		.height = line * (float)HINT_ROWS + 10.0f + over, .radius = 8.0f, .edge = 1.0f,
		.fill_argb = PANEL_ARGB, .edge_argb = PANEL_EDGE_ARGB,
	};
	// The aircraft under the cross: a ring about it, and a panel under what is written of it.
	char text[AIRCRAFT_TEXT_MAX];
	int32_t card_x = 0;
	int32_t card_y = 0;
	int32_t card_width = 0;
	if (picked_card(app, text, &card_x, &card_y, &card_width)) {
		const float ring = (float)AIRCRAFT_RING_PX;
		panels[count++] = (GlobePanel){ .x = app->spots[0].x - ring, .y = app->spots[0].y - ring,
			.width = ring * 2.0f, .height = ring * 2.0f, .radius = ring, .edge = 2.0f, .edge_argb = ACCENT_ARGB };
		panels[count++] = (GlobePanel){ .x = (float)card_x - 8.0f, .y = (float)card_y - 5.0f,
			.width = (float)card_width + 16.0f, .height = line + 10.0f, .radius = 6.0f, .edge = 1.0f,
			.fill_argb = PANEL_ARGB, .edge_argb = PANEL_EDGE_ARGB };
	}
	// The cross, over a dark one a pixel wider all round. Not from the car, where the road is looked at.
	if (!app->driving) {
		const float x = floorf((float)app->width / 2.0f);
		const float y = floorf((float)app->height / 2.0f);
		const float reach = (float)CROSS_REACH;
		const float thick = (float)CROSS_THICK;
		for (uint32_t shade = 2; shade-- > 0;) {
			const float more = (float)shade;
			const uint32_t argb = shade ? CROSS_SHADE_ARGB : CROSS_ARGB;
			panels[count++] = (GlobePanel){ .x = x - reach - more, .y = y - thick / 2.0f - more,
				.width = (reach + more) * 2.0f, .height = thick + more * 2.0f, .radius = 1.0f, .fill_argb = argb };
			panels[count++] = (GlobePanel){ .x = x - thick / 2.0f - more, .y = y - reach - more,
				.width = thick + more * 2.0f, .height = (reach + more) * 2.0f, .radius = 1.0f, .fill_argb = argb };
		}
	}
	return feed_panels(app, panels, count);
}

// Where the timeline's bar is, in pixels from the frame's top left: x, y, width and height, in the middle over
// the help at the bottom. False where there is none: with the app's text hidden, and from the car while the
// clock stands at now, where the road is what is looked at.
static bool timeline_place(const App *app, float place[4])
{
	if (!app->hud || app->feed_full > 0.0f || (app->driving && !app->playing && fabs(app->clock_offset) < 60.0))
		return false;
	const float line = (float)XSDK_TEXT_CELL_HEIGHT;
	const float hours = (float)(FORECAST_PAST_SECONDS + FORECAST_SPAN_SECONDS) / 3600.0f;
	const float width =
		floorf(fminf((float)TIMELINE_WIDTH_MOST, (float)app->width * 0.375f) / hours) * hours;
	place[0] = floorf(((float)app->width - width) / 2.0f);
	// A camera's picture at the bottom right has the bar move over, to the middle of what is left.
	if (app->feed_shown > 0.0f) {
		FeedPlace feed;
		feed_place(app, &feed);
		const float left = (float)(app->width / 20);
		const float moved = floorf(fmaxf(left, (feed.panel[0] - 60.0f + left - width) / 2.0f));
		place[0] = floorf(place[0] + (moved - place[0]) * app->feed_shown);
	}
	// Over the buttons' lines, the line the street's photographs have over those, and the bar's own two lines.
	place[1] = (float)hints_top(app) - 12.0f - (street_hinted(app) ? line : 0.0f) - line * 2.0f - 3.0f -
		(float)TIMELINE_HEIGHT;
	place[2] = width;
	place[3] = (float)TIMELINE_HEIGHT;
	return true;
}

// How far along the timeline's bar a moment is, 0 to 1, by its seconds from now.
static float timeline_along(double offset)
{
	const double along = (offset + FORECAST_PAST_SECONDS) / (double)(FORECAST_PAST_SECONDS + FORECAST_SPAN_SECONDS);
	return (float)fmin(fmax(along, 0.0), 1.0);
}

// The frame's timeline, for the globe to draw the bar of.
static void timeline_frame(const App *app, GlobeFrame *frame)
{
	if (!timeline_place(app, frame->timeline))
		return;
	frame->timeline_hours[0] = (float)(FORECAST_PAST_SECONDS + FORECAST_SPAN_SECONDS) / 3600.0f;
	frame->timeline_hours[1] = (float)FORECAST_STEP_SECONDS / 3600.0f;
	frame->timeline_marks[0] = timeline_along(0.0);
	frame->timeline_marks[1] = timeline_along(app->clock_offset);
	frame->timeline_marks[2] = timeline_along(CLOUDS_SEEN_SECONDS) - timeline_along(0.0);
	frame->timeline_marks[3] = app->cast_room && app->cast.values ? 1.0f : 0.0f;
}

// The words about the timeline's bar: the hours under its longer marks, over the moment's line how far from
// now it is, and under them all whose the clouds drawn are.
static void draw_timeline_text(const App *app)
{
	float place[4];
	if (!timeline_place(app, place))
		return;
	const int32_t line = (int32_t)XSDK_TEXT_CELL_HEIGHT;
	const int32_t under = (int32_t)(place[1] + place[3]) + 3;
	char text[TEXT_LINE_MAX];
	uint32_t text_width = 0;
	uint32_t text_height = 0;
	for (int32_t hours = -(FORECAST_PAST_SECONDS / 3600); hours <= FORECAST_SPAN_SECONDS / 3600; hours += 12) {
		if (hours == 0)
			(void)snprintf(text, sizeof text, "now");
		else
			(void)snprintf(text, sizeof text, "%+d h", (int)hours);
		xsdk_text_measure(text, 1, &text_width, &text_height);
		const float x = place[0] + timeline_along((double)hours * 3600.0) * place[2];
		xsdk_text_draw((int32_t)x - (int32_t)text_width / 2, under, 1, hours == 0 ? TEXT_ARGB : DIM_ARGB, text);
	}
	const double hours = app->clock_offset / 3600.0;
	if (app->playing || fabs(hours) >= 0.05) {
		(void)snprintf(text, sizeof text, "%s%+.1f h", app->playing ? "\xE2\x96\xB6 " : "", hours);
		xsdk_text_measure(text, 1, &text_width, &text_height);
		const float x = place[0] + timeline_along(app->clock_offset) * place[2];
		xsdk_text_draw((int32_t)x - (int32_t)text_width / 2, (int32_t)place[1] - line - 2, 1, YELLOW_ARGB, text);
	}
	const char *whose = "Clouds: the satellites' picture of the last hour";
	if (!app->clouds_on)
		whose = "Clouds: off";
	else if (clouds_want_model(app))
		whose = app->clouds_model_held ? "Clouds: the forecast model's (NOAA GFS, from UCAR Unidata)"
			: app->cast.values ? "No clouds for this hour"
			: "No clouds for this hour yet: the forecast model's haven't arrived";
	xsdk_text_measure(whose, 1, &text_width, &text_height);
	xsdk_text_draw((int32_t)(place[0] + place[2] / 2.0f) - (int32_t)text_width / 2, under + line, 1, DIM_ARGB, whose);
}

// The forecast's lines of the card at the top left: what it says for the place the camera looks at, and the
// name of the field that shows with the numbers along its bar.
static void draw_forecast_hud(const App *app, time_t utc, int32_t left, const HudRows *rows)
{
	char text[TEXT_LINE_MAX];

	// The place under the middle of the frame, at the moment shown.
	size_t length = 0;
	for (uint32_t field = 0; field < FORECAST_FIELDS; field++) {
		float shown = 0.0f;
		if (!weather_at((ForecastField)field, (double)utc, map_latitude(app), app->camera.lon, &shown))
			continue;
		char value[32];
		if (field == FORECAST_TEMPERATURE)
			(void)snprintf(value, sizeof value, "%.1f\xC2\xB0" "C", (double)shown);
		else if (field == FORECAST_HUMIDITY)
			(void)snprintf(value, sizeof value, "%.0f%% humidity", (double)shown);
		else
			(void)snprintf(value, sizeof value, "rain %.1f mm/h", (double)shown);
		const int more = snprintf(text + length, sizeof text - length, "%s%s", length ? "   " : "Here: ", value);
		if (more < 0 || (size_t)more >= sizeof text - length)
			break;
		length += (size_t)more;
	}
	if (length > 0)
		xsdk_text_draw(left, rows->here, 1, TEXT_ARGB, text);
	else
		xsdk_text_draw(left, rows->here, 1, DIM_ARGB, "Here: the forecast is on its way");

	if (app->field_drawn < 0 || app->field_amount <= 0.0f)
		return;
	const ForecastField field = (ForecastField)app->field_drawn;
	double first = 0.0;
	double last = 0.0;
	globe_field_span(&app->globe, field, &first, &last);
	// Outside its hours the field stays as it is at its first or its last.
	const char *outside = "";
	if ((double)utc < first)
		outside = "  (its first hour)";
	else if ((double)utc > last)
		outside = "  (its last hour)";
	(void)snprintf(text, sizeof text, "%s%s", forecast_name(field), outside);
	xsdk_text_draw(left, rows->field, 1, TITLE_ARGB, text);

	// The bar itself is the globe's to draw; its numbers go under it, each centred on its value's place.
	float place[4];
	legend_place(app, place);
	float ticks[FORECAST_TICKS_MAX];
	const uint32_t count = forecast_ticks(field, ticks);
	const int32_t under = rows->ticks;
	for (uint32_t i = 0; i < count; i++) {
		uint32_t width = 0;
		uint32_t height = 0;
		(void)snprintf(text, sizeof text, "%g", (double)ticks[i]);
		xsdk_text_measure(text, 1, &width, &height);
		const int32_t at = (int32_t)(place[0] + forecast_part(field, ticks[i]) * place[2]) - (int32_t)width / 2;
		xsdk_text_draw(at < left ? left : at, under, 1, TEXT_ARGB, text);
	}
	xsdk_text_draw((int32_t)(place[0] + place[2]) + XSDK_TEXT_CELL_WIDTH * 2, under, 1, TEXT_ARGB, forecast_unit(field));
}

// The car's place as a map has it.
static void car_on_map(const App *app, double *lat, double *lon)
{
	const double sphere_lat = asin(fmin(fmax(app->car.towards[1], -1.0), 1.0));
	*lat = app->earth_view ? earth_latitude(sphere_lat) : sphere_lat;
	*lon = atan2(app->car.towards[0], app->car.towards[2]);
}

// The little map's lower edge: over the text at the frame's bottom left, of which Google's lines stay when X
// hides the app's own.
static float map_bottom(const App *app)
{
	const float line = (float)XSDK_TEXT_CELL_HEIGHT;
	if (!app->hud)
		return (float)credits_top(app) - 10.0f;
	return (float)hints_top(app) - 6.0f - (street_hinted(app) ? line : 0.0f) - 10.0f;
}

// How far from a spot a road is looked for, for the leaves that lie on it, metres.
static const float FALLEN_ROAD_REACH_M = 12.0f;
// A leaf lies no higher than this over the middle of its road, metres.
static const float FALLEN_OVER_ROAD_M = 1.2f;

// The ground the leaves on the road lie on (leaves.h), and how far a place is from a road. Where Google's
// meshes are the ground only the road of the map about the car will do: anything else there may be a roof.
static bool fallen_ground(void *context, const double towards[3], float *metres, float *off_road, float *half_m)
{
	App *const app = context;
	if (app->earth_view) {
		if (!roadbed_road(&app->roadbed, towards, metres))
			return false;
	} else {
		const double lat = asin(fmin(fmax(towards[1], -1.0), 1.0));
		*metres = terrain_loader_height(lat, atan2(towards[0], towards[2]));
	}
	if (!off_road)
		return true;
	if (!app->map_window.known)
		return false;
	// Where the place is in the window of roads: the car's place there, and the metres from the car to it.
	double east = 0.0;
	double north = 0.0;
	for (uint32_t axis = 0; axis < 3; axis++) {
		const double step = towards[axis] - app->car.towards[axis];
		east += step * app->fallen_east[axis];
		north += step * app->fallen_north[axis];
	}
	const float at[2] = { app->fallen_at[0] + (float)(east * app->car.radius_m),
		app->fallen_at[1] + (float)(north * app->car.radius_m) };
	float nearest[2];
	*off_road = minimap_road_away(&app->map_window, &app->fallen_near, at[0], at[1], FALLEN_ROAD_REACH_M, half_m,
		nearest);
	// A map of roads has no widths, so a place within a road's may be a house beside a narrow one. A leaf
	// lies where the ground is about as high as it is at the road's middle, and not on a roof or a wall.
	if (app->earth_view && *off_road < FALLEN_ROAD_REACH_M) {
		double middle[3];
		double length_squared = 0.0;
		for (uint32_t axis = 0; axis < 3; axis++) {
			middle[axis] = towards[axis] + (app->fallen_east[axis] * (double)(nearest[0] - at[0]) +
				app->fallen_north[axis] * (double)(nearest[1] - at[1])) / app->car.radius_m;
			length_squared += middle[axis] * middle[axis];
		}
		const double length = sqrt(length_squared);
		for (uint32_t axis = 0; axis < 3; axis++)
			middle[axis] /= length;
		float middle_m = 0.0f;
		if (roadbed_road(&app->roadbed, middle, &middle_m) && *metres > middle_m + FALLEN_OVER_ROAD_M)
			return false;
	}
	return true;
}

// The leaves on the road about the car, through a frame's time: none with no car, on the street's
// photographs, where the road is a picture, or while the first frames are checked.
static void fallen_update(App *app, float seconds, bool checking)
{
	app->fallen_shown = app->car.placed && !app->street_view && !checking;
	if (!app->fallen_shown) {
		if (app->fallen.placed)
			leaves_clear(&app->fallen);
		return;
	}
	// East and north at the car, and the roads that come near the leaves' field about it.
	const double *const up = app->car.towards;
	const double level = sqrt(up[0] * up[0] + up[2] * up[2]);
	app->fallen_east[0] = level > 1e-9 ? up[2] / level : 1.0;
	app->fallen_east[1] = 0.0;
	app->fallen_east[2] = level > 1e-9 ? -up[0] / level : 0.0;
	app->fallen_north[0] = up[1] * app->fallen_east[2] - up[2] * app->fallen_east[1];
	app->fallen_north[1] = up[2] * app->fallen_east[0] - up[0] * app->fallen_east[2];
	app->fallen_north[2] = up[0] * app->fallen_east[1] - up[1] * app->fallen_east[0];
	app->fallen_near.count = 0;
	if (app->map_window.known) {
		const double sphere_lat = asin(fmin(fmax(up[1], -1.0), 1.0));
		minimap_place(&app->map_window, app->earth_view ? earth_latitude(sphere_lat) : sphere_lat,
			atan2(up[0], up[2]), &app->fallen_at[0], &app->fallen_at[1]);
		minimap_near(&app->map_window, app->fallen_at[0], app->fallen_at[1],
			LEAVES_FIELD_HALF_M * 1.5f + FALLEN_ROAD_REACH_M, &app->fallen_near);
	}
	const LeavesCar car = {
		.towards = { up[0], up[1], up[2] },
		.heading = app->car.heading,
		.speed = app->driving ? app->car.speed : 0.0f,
		.height = app->car.height,
		.radius_m = app->car.radius_m,
	};
	leaves_step(&app->fallen, &car, seconds, fallen_ground, app);
	app->fallen_most = app->fallen.flying > app->fallen_most ? app->fallen.flying : app->fallen_most;
}

// The traffic (traffic.h): how much of it shows. All of it about a driven car; about the place looked at
// from low down, more the lower; none on the street's photographs, which have their own, nor while the first
// frames are checked.
static float traffic_amount(const App *app, bool checking)
{
	if (!app->globe.traffic.ready || checking || app->street_view)
		return 0.0f;
	if (app->driving && app->car.placed)
		return 1.0f;
	return fminf(fmaxf((TRAFFIC_UNDER - app->camera.clear) / (TRAFFIC_UNDER * TRAFFIC_FADE), 0.0f), 1.0f);
}

// A place of the window of roads on the sphere that is drawn: a unit vector.
static void window_towards(const App *app, float east, float north, double towards[3])
{
	double lat = 0.0;
	double lon = 0.0;
	minimap_unplace(&app->map_window, east, north, &lat, &lon);
	if (app->earth_view)
		lat = earth_sphere_latitude(lat);
	towards[0] = cos(lat) * sin(lon);
	towards[1] = sin(lat);
	towards[2] = cos(lat) * cos(lon);
}

// How high the road is at a place of the window, for the traffic. On Google's meshes the road of the map
// about a driven car where that reaches, as the car is on it; else the skin of a mesh fine enough to tell a
// street from the houses beside it, of which the traffic takes the least about a place and takes off what is
// narrow, a parked car or a lamp post; and nothing where no such mesh is held yet, where a vehicle then
// doesn't show. On the app's own ground, the land's heights.
static bool traffic_ground(void *context, float east, float north, float *metres)
{
	App *const app = context;
	if (!app->earth_view) {
		double lat = 0.0;
		double lon = 0.0;
		minimap_unplace(&app->map_window, east, north, &lat, &lon);
		*metres = terrain_loader_height(lat, lon);
		return true;
	}
	double towards[3];
	fleet_towards(&app->traffic_frame.ground, east, north, towards);
	if (app->driving && roadbed_road(&app->roadbed, towards, metres))
		return true;
	// The meshes near the place, found again when a place far from the last is asked about: a piece of road
	// is asked about from one end to the other.
	const EarthDraw *const earth = &app->globe.earth;
	const float moved[2] = { east - app->traffic_near_at[0], north - app->traffic_near_at[1] };
	const float moved_squared = moved[0] * moved[0] + moved[1] * moved[1];
	if (!app->traffic_near_known || moved_squared > TRAFFIC_NEAR_MOVE_M * TRAFFIC_NEAR_MOVE_M) {
		app->traffic_near_count = earth_draw_near(earth, towards, (float)(TRAFFIC_NEAR_REACH_M / EARTH_RADIUS_M),
			app->traffic_near, TRAFFIC_NEAR_MAX);
		app->traffic_near_at[0] = east;
		app->traffic_near_at[1] = north;
		app->traffic_near_known = true;
	}
	// The finest are first, and a grid of cells wider than a lane has the roofs beside a street in its
	// street's cells.
	for (uint32_t i = 0; i < app->traffic_near_count; i++) {
		const EarthHeld *const held = &earth->held[app->traffic_near[i]];
		if (held->node == EARTH_NONE || held->dying || !held->grid)
			continue;
		if (held->grid->cells_per[0] < (float)(EARTH_RADIUS_M / TRAFFIC_CELL_M))
			break;
		float height = 0.0f;
		if (earth_grid_height(held->grid, towards, &height)) {
			*metres = height * (float)EARTH_RADIUS_M;
			return true;
		}
	}
	return false;
}

// The traffic through a frame's time: its roads are the little map's window, which map_update keeps about the
// car or the place looked at; its vehicles and people go on, and the frame is told where the window lies on
// the sphere drawn.
static void traffic_update(App *app, float seconds, bool checking)
{
	app->traffic_car_known = false;
	const float amount = traffic_amount(app, checking);
	const MinimapWindow *const window = &app->map_window;
	app->traffic_on = amount > 0.0f && window->known;
	if (!app->traffic_on) {
		if (app->traffic_made && traffic_vehicles(&app->traffic) + traffic_walkers(&app->traffic) > 0)
			traffic_clear(&app->traffic);
		return;
	}
	if (!app->traffic_made) {
		TrafficModel models[FLEET_MODELS_MAX];
		const uint32_t count = fleet_traffic_models(&app->globe.traffic.fleet, models);
		traffic_create(&app->traffic, models, count, FLEET_WALKER_LOOKS, (uint32_t)shown_time(app));
		// Each look is of a height of its own, and its stride as long as that makes the walker's.
		static float strides[FLEET_WALKER_LOOKS];
		for (uint32_t look = 0; look < FLEET_WALKER_LOOKS; look++) {
			FleetLook worn;
			fleet_walker_look(look, &worn);
			strides[look] = app->globe.traffic.fleet.walker.stride_m * worn.scale;
		}
		traffic_set_strides(&app->traffic, strides, FLEET_WALKER_LOOKS);
		app->traffic_made = true;
		app->traffic_has_roads = false;
	}
	if (!app->traffic_has_roads || app->traffic_roads_number != app->map_number) {
		traffic_roads(&app->traffic, window);
		app->traffic_has_roads = true;
		app->traffic_roads_number = app->map_number;
	}
	// Where the window's middle is on the sphere, and what a metre east and a metre north of it are there:
	// by the places a hundred metres off, so the traffic's roads are where everything else has them.
	FleetGround *const ground = &app->traffic_frame.ground;
	double east[3];
	double north[3];
	window_towards(app, 0.0f, 0.0f, ground->middle);
	window_towards(app, TRAFFIC_AXIS_M, 0.0f, east);
	window_towards(app, 0.0f, TRAFFIC_AXIS_M, north);
	for (uint32_t axis = 0; axis < 3; axis++) {
		ground->east[axis] = (east[axis] - ground->middle[axis]) / (double)TRAFFIC_AXIS_M;
		ground->north[axis] = (north[axis] - ground->middle[axis]) / (double)TRAFFIC_AXIS_M;
	}
	ground->radius_m = sphere_radius_m(app);

	const bool driven = app->driving && app->car.placed;
	double lat = map_latitude(app);
	double lon = app->camera.lon;
	TrafficAbout about = { .reach_m = TRAFFIC_REACH_M };
	if (app->car.placed) {
		double car_lat = 0.0;
		double car_lon = 0.0;
		car_on_map(app, &car_lat, &car_lon);
		about.car = true;
		minimap_place(window, car_lat, car_lon, &about.car_at[0], &about.car_at[1]);
		app->traffic_car_at[0] = about.car_at[0];
		app->traffic_car_at[1] = about.car_at[1];
		app->traffic_car_known = true;
		about.car_heading = app->car.heading;
		about.car_speed = app->driving ? app->car.speed : 0.0f;
		if (driven) {
			lat = car_lat;
			lon = car_lon;
		}
	}
	minimap_place(window, lat, lon, &about.at[0], &about.at[1]);
	const time_t utc = shown_time(app);
	about.busy = traffic_hour_share((double)(utc % 86400), lon);
	// The meshes held are others after every frame's choosing, so those near a place are found afresh.
	app->traffic_near_known = false;
	traffic_step(&app->traffic, &about, seconds, traffic_ground, app);
	app->traffic_frame.traffic = &app->traffic;
	app->traffic_frame.shown = amount;

	const uint32_t vehicles = traffic_vehicles(&app->traffic);
	const uint32_t walkers = traffic_walkers(&app->traffic);
	app->traffic_vehicles_most = vehicles > app->traffic_vehicles_most ? vehicles : app->traffic_vehicles_most;
	app->traffic_walkers_most = walkers > app->traffic_walkers_most ? walkers : app->traffic_walkers_most;
	app->traffic_seconds += seconds;
	if (!app->traffic_checked && app->traffic_seconds > TRAFFIC_CHECK_AFTER_S) {
		app->traffic_checked = true;
		uint32_t standing = 0;
		for (uint32_t i = 0; i < TRAFFIC_VEHICLES_MAX; i++)
			standing += app->traffic.vehicles[i].alive && app->traffic.vehicles[i].height_known;
		app_log("traffic: %.0f s of it in, %u vehicles and %u people on %u pieces of road, %u of the vehicles on "
			"ground whose height is known; %u and %u at the most; the place is %.2f built up and the hour's share "
			"is %.2f; they drive on the %s; %u vehicles and %u people were drawn a frame at the most, in %u frames",
			(double)app->traffic_seconds, (unsigned)vehicles, (unsigned)walkers, (unsigned)app->traffic.edge_count,
			(unsigned)standing, (unsigned)app->traffic_vehicles_most, (unsigned)app->traffic_walkers_most,
			(double)app->traffic.built, (double)about.busy, app->traffic.left ? "left" : "right",
			(unsigned)app->globe.traffic.vehicles_most, (unsigned)app->globe.traffic.walkers_most,
			(unsigned)app->globe.traffic.frames_drawn);
		app_check("traffic: vehicles are on the roads about the place (a place with no road, or at night far from "
			"a town, has none)", app->traffic_vehicles_most > 0);
		app_check("traffic: vehicles were drawn where the road's height is known (none where no fine mesh is held)",
			app->globe.traffic.vehicles_most > 0);
		app_check("traffic: where people walk, they were drawn too (none where no fine mesh is held)",
			app->traffic_walkers_most == 0 || app->globe.traffic.vehicles_most == 0 ||
				app->globe.traffic.walkers_most > 0);
	}
}

// What is heard (sound.h): the driven car's engine, as fast as one would turn in a car that goes so
// (motor.h), its tyres when it is turned or braked harder than they hold, what it scrapes along and knocks
// into, and the nearest of the traffic, from where each is. Silence without a car.
static void sound_frame(App *app, float seconds)
{
	SoundScene *const scene = &app->sound_scene;
	if (!app->sound_on)
		return;
	if (!app->driving || !app->car.placed) {
		if (scene->car) {
			scene->car = false;
			scene->passer_count = 0;
			sound_out_set(scene);
		}
		app->sound_before_known = false;
		return;
	}
	const bool rails = app->street_view;
	const float speed = rails ? app->rail_speed : app->car.speed;
	const bool braking = rails ? app->rail_pedal < -0.1f && speed > 0.3f : app->car.braking;
	motor_step(&app->motor, seconds, speed, app->rail_pedal, braking);

	// How hard it is turned and slowed, in the weights of the car: tyres squeal from three quarters of one
	// sideways, and under a brake that takes more than a road gives. And how fast it goes along a wall.
	float squeal = 0.0f;
	float scrape = 0.0f;
	if (app->sound_before_known && seconds > 1e-4f && !rails) {
		float turned = app->car.heading - app->sound_heading;
		turned -= 6.2831853f * floorf(turned / 6.2831853f + 0.5f);
		const float sideways = fabsf(speed * turned / seconds) / 9.81f;
		const float slowing = (app->sound_speed - fabsf(speed)) / seconds / 9.81f;
		squeal = fminf(fmaxf((sideways - 0.75f) / 0.5f, 0.0f), 1.0f);
		if (fabsf(speed) > 3.0f)
			squeal = fmaxf(squeal, 0.8f * fminf(fmaxf((slowing - 1.25f) / 0.35f, 0.0f), 1.0f));
		scrape = fminf(fmaxf((float)(app->car.slid - app->sound_slid) / seconds / 5.0f, 0.0f), 1.0f);
	}
	scene->car = true;
	// At rest an engine is never quite even.
	scene->rpm = app->motor.rpm + (app->motor.rpm < 1100.0f ? 16.0f * sinf(app->motor.wobble) : 0.0f);
	scene->throttle = app->motor.throttle;
	scene->load = app->motor.load;
	scene->speed_ms = speed;
	scene->squeal = squeal;
	scene->scrape = scrape;
	// The listener is where the camera is: over the car, far behind it, or close behind it.
	scene->far = rails ? 0.2f : app->chase_view == CHASE_ABOVE ? 0.7f : app->chase_view == CHASE_FAR ? 0.45f : 0.15f;

	// The four of the traffic's vehicles nearest the car, the nearest first.
	scene->passer_count = 0;
	if (app->traffic_on && app->traffic_made && app->traffic_car_known && !rails) {
		const float ahead[2] = { sinf(app->car.heading), cosf(app->car.heading) };
		const float right[2] = { ahead[1], -ahead[0] };
		for (uint32_t i = 0; i < TRAFFIC_VEHICLES_MAX; i++) {
			const TrafficVehicle *const vehicle = &app->traffic.vehicles[i];
			if (!vehicle->alive || vehicle->shown < 0.5f)
				continue;
			const float off[2] = { vehicle->at[0] - app->traffic_car_at[0], vehicle->at[1] - app->traffic_car_at[1] };
			const float away = sqrtf(off[0] * off[0] + off[1] * off[1]);
			if (away > 70.0f)
				continue;
			uint32_t at = scene->passer_count < SOUND_PASSERS_MAX ? scene->passer_count : SOUND_PASSERS_MAX;
			while (at > 0 && scene->passers[at - 1].away_m > away) {
				if (at < SOUND_PASSERS_MAX)
					scene->passers[at] = scene->passers[at - 1];
				at--;
			}
			if (at >= SOUND_PASSERS_MAX)
				continue;
			const float near = fmaxf(away, 1.0f);
			// How fast the two come together: by how each goes along the line between them.
			const float going[2] = { sinf(vehicle->heading) * vehicle->speed - ahead[0] * speed,
				cosf(vehicle->heading) * vehicle->speed - ahead[1] * speed };
			const uint8_t type = vehicle->model < app->traffic.model_count ? app->traffic.models[vehicle->model].type : 0;
			scene->passers[at] = (SoundPasser){
				.id = i + 1,
				.away_m = away,
				.side = (off[0] * right[0] + off[1] * right[1]) / near,
				.ahead = (off[0] * ahead[0] + off[1] * ahead[1]) / near,
				.speed_ms = vehicle->speed,
				.nearing_ms = -(off[0] * going[0] + off[1] * going[1]) / near,
				.heavy = type == TRAFFIC_TRUCK || type == TRAFFIC_BUS ? 1.0f : type == TRAFFIC_VAN ? 0.5f : 0.0f,
			};
			if (scene->passer_count < SOUND_PASSERS_MAX)
				scene->passer_count++;
		}
	}
	sound_out_set(scene);
	app->sound_heading = app->car.heading;
	app->sound_speed = fabsf(speed);
	app->sound_slid = app->car.slid;
	app->sound_before_known = true;
	app->sound_seconds += seconds;

	if (!app->sound_checked && app->sound_seconds > 6.0f) {
		app->sound_checked = true;
		SoundOutStats heard;
		sound_out_stats(&heard);
		app_log("sound: a car heard for %.0f s: the driver took %u frames and had none ready %u times, a frame's "
			"mixing took %u us at the most, the loudest sample was %.2f",
			(double)app->sound_seconds, (unsigned)heard.played, (unsigned)heard.silent,
			(unsigned)heard.longest_mix_us, (double)heard.peak);
		app_check("sound: the driver is fed as fast as it plays (a frame it had none ready for is a gap that is heard)",
			heard.played > 500 && heard.silent * 20 <= heard.played);
		app_check("sound: the car's engine is in what is mixed, and no louder than the mixer holds",
			heard.peak > 0.02f && heard.peak < 3.0f);
	}
}

// The little map while the car is driven (minimap.h): asks for the roads about the car, takes a new window of
// them when one has been made, and works out where the map is in the frame, which road the car is on and
// which names are written on the map.
static void map_update(App *app, float seconds, bool checking)
{
	// The window is the traffic's roads too, about the place looked at where no car is driven.
	const bool driven = app->driving && app->car.placed && !checking;
	const bool wanted = driven || traffic_amount(app, checking) > 0.0f;
	double lat = map_latitude(app);
	double lon = app->camera.lon;
	if (driven)
		car_on_map(app, &lat, &lon);
	map_loader_want(wanted, lat, lon);
	app->map_shown = driven;
	if (!driven) {
		app->map_label_count = 0;
		if (wanted && map_loader_window(&app->map_window, &app->map_number))
			globe_take_map(&app->globe, &app->map_window);
		return;
	}
	// A new window has its own middle and its own list of names: a name written stays with its road.
	MinimapLabel before[MINIMAP_LABELS_MAX];
	char written[MINIMAP_LABELS_MAX][MINIMAP_NAME_MAX];
	uint32_t before_count = app->map_label_count;
	for (uint32_t i = 0; i < before_count; i++) {
		before[i] = app->map_labels[i];
		memcpy(written[i], app->map_window.names[before[i].name], MINIMAP_NAME_MAX);
	}
	const double old_lat = app->map_window.lat;
	const double old_lon = app->map_window.lon;
	if (map_loader_window(&app->map_window, &app->map_number)) {
		globe_take_map(&app->globe, &app->map_window);
		float moved_east = 0.0f;
		float moved_north = 0.0f;
		minimap_place(&app->map_window, old_lat, old_lon, &moved_east, &moved_north);
		uint32_t kept = 0;
		for (uint32_t i = 0; i < before_count; i++) {
			for (uint32_t name = 0; name < app->map_window.name_count; name++) {
				if (strncmp(app->map_window.names[name], written[i], MINIMAP_NAME_MAX) != 0)
					continue;
				before[kept++] = (MinimapLabel){ (uint8_t)name, before[i].east + moved_east,
					before[i].north + moved_north };
				break;
			}
		}
		before_count = kept;
	}
	float east = 0.0f;
	float north = 0.0f;
	if (app->map_window.known)
		minimap_place(&app->map_window, lat, lon, &east, &north);
	app->map_view = (MinimapView){
		.east = east,
		.north = north,
		.heading = app->camera.heading,
		.half_m = MAP_HALF_M,
		.half_px = MAP_SIDE_PX / 2.0f,
		.letter_px = { (float)XSDK_TEXT_CELL_WIDTH, (float)XSDK_TEXT_CELL_HEIGHT },
	};
	app->map_street = app->map_window.known ? minimap_street(&app->map_window, east, north, MAP_STREET_REACH_M)
		: MINIMAP_NO_STREET;
	app->map_label_count = minimap_labels(&app->map_window, &app->map_view, app->map_street, before, before_count,
		app->map_labels);
	app->map_frame = (MinimapFrame){
		.x = floorf((float)app->width / 20.0f),
		.y = floorf(map_bottom(app) - MAP_SIDE_PX),
		.side = MAP_SIDE_PX,
		.width = (float)app->width,
		.height = (float)app->height,
		.east = east,
		.north = north,
		.heading = app->camera.heading,
		.half_m = MAP_HALF_M,
		.car_heading = app->car.heading,
	};
	app->map_seconds += seconds;
	if (!app->map_checked && app->map_seconds > MAP_CHECK_AFTER_S) {
		app->map_checked = true;
		MapLoaderCounts counts;
		map_loader_counts(&counts);
		const EarthDraw *const earth = &app->globe.earth;
		app_log("map: %.0f s of the car in, the little map has %u pieces of road and %u names, from %u tiles read, "
			"%u that failed and %u windows made; Google's tiles were its ground in %u frames, %u tiles and %u "
			"triangles at the most", (double)app->map_seconds, (unsigned)app->map_window.road_count,
			(unsigned)app->map_window.name_count, (unsigned)counts.read, (unsigned)counts.failed,
			(unsigned)counts.windows, (unsigned)earth->map_frames, (unsigned)earth->map_tiles_most,
			(unsigned)earth->map_triangles_most);
		app_check("map: the little map has the roads about the car (a place with no road within 240 m has none)",
			app->map_window.known && app->map_window.road_count > 0);
		if (app->with_earth) {
			app_check("map: over Google's tiles the map's ground is those tiles, from straight above",
				earth->map_frames > 0);
			app_log("earth: %u of the meshes taken so far have a tree in them, %u vertices that sway and %u triangles "
				"of crowns; leaves were drawn about them in %u frames, %u triangles of them a frame at the most",
				(unsigned)earth->leafy_meshes, (unsigned)earth->leafy_vertices, (unsigned)earth->crown_triangles,
				(unsigned)earth->leaf_frames, (unsigned)earth->leaf_triangles_most);
			app_check("earth: trees were found in the meshes about the car (a place with no tree has none)",
				earth->leafy_meshes > 0);
			app_check("earth: leaves were drawn about the crowns of the trees near the car (a place with no tree "
				"has none)", earth->leaf_frames > 0);
			app_log("earth: %u of the meshes taken so far have a lump on their ground, a parked car or the like, %u "
				"vertices; the roads were known to %u meshes a frame at the most, in %u frames, with %u vertices "
				"that may go down onto a road", (unsigned)earth->lump_meshes, (unsigned)earth->lump_vertices,
				(unsigned)earth->road_meshes_most, (unsigned)earth->road_frames, (unsigned)earth->road_lumps_most);
			app_log("earth: %u pieces that hung in the air touching nothing, %u triangles, were left out of %u of the "
				"%u meshes looked at; %u small pieces were kept as they touch something, %u at a mesh's edge and "
				"%u green; %u meshes would have lost over a tenth of themselves and were left whole; the looking "
				"took %.1f ms a mesh", (unsigned)earth->adrift_pieces,
				(unsigned)earth->adrift_triangles, (unsigned)earth->adrift_meshes, (unsigned)earth->adrift_looked,
				(unsigned)earth->adrift_touching, (unsigned)earth->adrift_at_edge, (unsigned)earth->adrift_green,
				(unsigned)earth->adrift_spared,
				earth->adrift_looked > 0 ? (double)earth->adrift_s * 1000.0 / (double)earth->adrift_looked : 0.0);
			app_check("earth: the meshes about the car were drawn with its roads known (a place with no road has "
				"none)", earth->road_frames > 0);
		}
		app_log("leaves: %u lie on the roads about the car and %u fly; the car has raised %u, %u in the air at "
			"once at the most; %u were drawn a frame at the most, in %u frames", (unsigned)app->fallen.lying,
			(unsigned)app->fallen.flying, (unsigned)app->fallen.raised, (unsigned)app->fallen_most,
			(unsigned)app->globe.fallen.most, (unsigned)app->globe.fallen.frames);
		if (app->fallen_shown)
			app_check("leaves: leaves lie on the roads about the car (a place with no road within 28 m has none)",
				app->fallen.lying + app->fallen.flying > 0 && app->globe.fallen.frames > 0);
	}
}

// What is written on and beside the little map: the names of the roads on it, which way north is, the road
// the car is on and the place it is in, and whose the roads and the names are, which OpenStreetMap's licence
// and OpenFreeMap ask for wherever they show, so X doesn't hide them.
static void draw_map_text(const App *app)
{
	if (!app->map_shown)
		return;
	const MinimapFrame *const map = &app->map_frame;
	const MinimapWindow *const window = &app->map_window;
	const int32_t line = (int32_t)XSDK_TEXT_CELL_HEIGHT;
	const float middle_x = map->x + map->side / 2.0f;
	const float middle_y = map->y + map->side / 2.0f;
	for (uint32_t i = 0; i < app->map_label_count; i++) {
		float box[4];
		if (!minimap_label_box(window, &app->map_view, &app->map_labels[i], box))
			continue;
		const char *const name = window->names[app->map_labels[i].name];
		const int32_t x = (int32_t)(middle_x + box[0]);
		const int32_t y = (int32_t)(middle_y + box[1]);
		xsdk_text_draw(x + 1, y + 1, 1, NAME_SHADOW_ARGB, name);
		xsdk_text_draw(x, y, 1, TITLE_ARGB, name);
	}
	const float reach = map->side / 2.0f - (float)XSDK_TEXT_CELL_HEIGHT * 0.7f;
	const int32_t north_x = (int32_t)(middle_x - sinf(map->heading) * reach) - (int32_t)XSDK_TEXT_CELL_WIDTH / 2;
	const int32_t north_y = (int32_t)(middle_y - cosf(map->heading) * reach) - line / 2;
	xsdk_text_draw(north_x + 1, north_y + 1, 1, NAME_SHADOW_ARGB, "N");
	xsdk_text_draw(north_x, north_y, 1, YELLOW_ARGB, "N");
	const int32_t beside = (int32_t)(map->x + map->side) + (int32_t)XSDK_TEXT_CELL_WIDTH * 2;
	const int32_t under = (int32_t)(map->y + map->side);
	if (app->map_street != MINIMAP_NO_STREET)
		xsdk_text_draw(beside, under - line * 3, 1, TITLE_ARGB, window->names[app->map_street]);
	if (window->place[0])
		xsdk_text_draw(beside, under - line * 2, 1, TEXT_ARGB, window->place);
	xsdk_text_draw(beside, under - line, 1, DIM_ARGB,
		"Map's roads and names: OpenFreeMap \xC2\xA9 OpenMapTiles Data from OpenStreetMap");
}

// Whose the car is, as its licence asks (CC BY 4.0).
static const char CAR_CREDIT[] =
	"Car: \"Car Concept\" by Eric Chadwick, Darmstadt Graphics Group GmbH, CC BY 4.0, from Khronos's glTF samples.";

// Whose the car's sounds are, as their licences ask: the engine and the thump CryHam's, of Stunt Rally 3, the
// thump made of Halleck's; the tyres' slide qubodup's; the starter looneybits', who asks nothing.
static const char SOUND_CREDIT[] =
	"Car's sounds: CryHam (Stunt Rally 3) after Halleck, CC BY 4.0; qubodup, CC BY 3.0; looneybits, CC0.";

// Whose the aircraft's models are, as their licences ask (src/hangar.h has which is whose).
static const char HANGAR_CREDIT[] =
	"Aircraft models, changed: amvlab (CC BY 4.0), Sofyan Kurniawan (CC BY 4.0), Zuujis (CC0), SkyDeck (CC0).";

// Whether the lines of where the street's photographs are show, and so are said to be Mapillary's.
static bool lines_drawn(const App *app)
{
	return app->lines_shown > 0.0f && roads_draw_built(&app->globe.roads) > 0;
}

// Whose what the frame shows is, a line each, as their licences ask. Google's and Cesium's words are asked for
// wherever the tiles show, with the logos at the top right, and Mapillary's with the photographs, so those stay
// when X hides the app's own text; what isn't Google's is named on lines apart from Google's.
static void credits_add(Credits *credits, bool stays, const char *text)
{
	if (credits->count >= CREDITS_MAX)
		return;
	(void)snprintf(credits->text[credits->count], TEXT_LINE_MAX, "%s", text);
	credits->stays[credits->count++] = stays;
}

// The traffic's vehicles are others' models, whose licences ask that they be named where they show; whoever
// walks beside them was given to everybody, and is named all the same.
static const char TRAFFIC_CREDIT[] = "Vehicles: Open Source Robotics Foundation (N. Koenig), CC BY 3.0; Open "
	"Robotics, CC BY 4.0. People: Open Robotics.";

static bool traffic_drawn(const App *app)
{
	return app->traffic_on && app->globe.traffic.vehicles_drawn + app->globe.traffic.walkers_drawn > 0;
}

static void credits_for(const App *app, Credits *credits)
{
	const Globe *const globe = &app->globe;
	char text[TEXT_LINE_MAX];
	credits->count = 0;
	if (globe->street_drawn) {
		credits_add(credits, true, CAR_CREDIT);
		if (app->sound_on)
			credits_add(credits, true, SOUND_CREDIT);
		(void)snprintf(text, sizeof text,
			"Street photographs: Mapillary (mapillary.com), CC BY-SA 4.0. The nearest is by %.31s.",
			app->street_creator[0] ? app->street_creator : "a Mapillary contributor");
		credits_add(credits, true, text);
		credits_add(credits, true, app->atlas_on ? "Time: Open-Meteo.   Names: Natural Earth." : "Time: Open-Meteo.");
		return;
	}
	// The aircraft are others' too, and are said so while any show.
	const Cams *const cams = cams_loader_table();
	if (cams && app->feed_cam >= 0 && app->feed_shown > 0.0f) {
		(void)snprintf(text, sizeof text, "Camera: %s",
			cams_source((CamsSource)cams->list[app->feed_cam].source)->credit);
		credits_add(credits, false, text);
	}
	const bool aircraft_shown = app->aircraft_shown > 0.0f && aircraft_draw_shown(&globe->aircraft);
	const bool cams_shown = app->cams_shown > 0.0f && globe->cams.written > 0;
	if (aircraft_shown && cams_shown)
		credits_add(credits, false, "Aircraft: The OpenSky Network, adsb.lol, adsb.fi.   "
			"Cameras: their owners' open data, each named with its picture.");
	else if (aircraft_shown)
		credits_add(credits, false, "Aircraft: The OpenSky Network (opensky-network.org), adsb.lol and adsb.fi.");
	else if (cams_shown)
		credits_add(credits, false, "Cameras: their owners' open data, each named with its picture.");
	// Their models are others' again, and show from under 300 km: said from there, whether one is in the view or
	// not, so that the lines don't come and go with each.
	if (aircraft_shown && globe->hangar.ready && app->camera.height < HANGAR_WITHIN)
		credits_add(credits, globe->earth_drawn, HANGAR_CREDIT);
	if (globe->earth_drawn) {
		// The car is somebody's too, and is said so wherever it shows.
		if (app->car.placed)
			credits_add(credits, true, CAR_CREDIT);
		if (app->car.placed && app->sound_on)
			credits_add(credits, true, SOUND_CREDIT);
		if (traffic_drawn(app))
			credits_add(credits, true, TRAFFIC_CREDIT);
		char owners[OWNERS_MAX];
		earth_draw_owners(&globe->earth, owners, sizeof owners);
		(void)snprintf(text, sizeof text, "Map data: %s", owners[0] ? owners : "Google");
		credits_add(credits, true, text);
		char credit[EARTH_CREDIT_MAX];
		earth_loader_credit(credit);
		(void)snprintf(text, sizeof text, "Google Photorealistic 3D Tiles, through Cesium ion. %.70s", credit);
		credits_add(credits, true, text);
		(void)snprintf(text, sizeof text, "Clouds: NOAA nowCOAST.  Time: Open-Meteo.%s%s",
			app->atlas_on ? "  Borders and names: Natural Earth." : "",
			lines_drawn(app) ? "  Yellow and blue lines: Mapillary, CC BY-SA." : "");
		credits_add(credits, true, text);
		return;
	}
	if (app->car.placed)
		credits_add(credits, false, CAR_CREDIT);
	if (app->car.placed && app->sound_on)
		credits_add(credits, false, SOUND_CREDIT);
	if (traffic_drawn(app))
		credits_add(credits, false, TRAFFIC_CREDIT);
	// OpenFreeMap asks for these words wherever its tiles show.
	if (globe->city.shown > 0.0f)
		credits_add(credits, false, "Buildings: OpenFreeMap \xC2\xA9 OpenMapTiles Data from OpenStreetMap");
	if (app->atlas_on)
		credits_add(credits, false, lines_drawn(app) ?
			"Borders and names: Natural Earth.   Yellow and blue lines: Mapillary (mapillary.com), CC BY-SA 4.0." :
			"Borders and names: Natural Earth.");
	else if (lines_drawn(app))
		credits_add(credits, false,
			"Yellow and blue lines: where Mapillary (mapillary.com) has street photographs. CC BY-SA 4.0.");
	// EOX's licence asks for these words; with Google's tiles on the way, none of EOX's are fetched or shown.
	if (!app->with_earth)
		credits_add(credits, false, "EOxCloudless https://cloudless.eox.at by EOX IT Services GmbH"
			" (Contains modified Copernicus Sentinel data 2016)");
	credits_add(credits, false, "Maps: NASA Blue Marble and Black Marble, through GIBS.   Clouds: NOAA nowCOAST."
		"   Time: Open-Meteo.   Heights: Mapzen, USGS and others.");
}

static void credits_draw(const App *app)
{
	const int32_t left = (int32_t)(app->width / 20);
	const int32_t line = (int32_t)XSDK_TEXT_CELL_HEIGHT;
	const Credits *const credits = &app->credits;
	for (uint32_t i = 0; i < credits->count; i++)
		if (app->hud || credits->stays[i])
			xsdk_text_draw(left, hud_bottom(app) - line * (int32_t)(credits->count - 1 - i), 1, DIM_ARGB,
				credits->text[i]);
}

// The names of the places in view (atlas.h), each over a shadow of itself so it reads over snow as over sea. None
// goes over the app's own text, nor over the logos and the names Google's terms ask for.
static void draw_names(App *app)
{
	const Globe *const globe = &app->globe;
	if (globe->atlas.place_count == 0)
		return;
	const float width = (float)app->width;
	const float height = (float)app->height;
	const float left = floorf(width / 20.0f);
	const float top = floorf(height / 18.0f);
	const float line = (float)XSDK_TEXT_CELL_HEIGHT;
	// The lines at the top left, longer down with the forecast's; the frame rate and the logos at the top right;
	// and the lines at the bottom, of which Google's stay when the others are hidden.
	HudRows rows;
	hud_rows(app, &rows);
	const AtlasBox text_taken[] = {
		{ 0.0f, 0.0f, left + (float)(HUD_CARD_WIDTH + HUD_PAD) + 8.0f, (float)rows.end + 8.0f },
		{ width - left - NAMES_CLEAR_LOGOS, 0.0f, width, top + line * 4.5f },
		{ 0.0f, (float)hints_top(app) - 10.0f - (street_hinted(app) ? line : 0.0f), width, height },
	};
	const AtlasBox owners_taken[] = {
		{ width - left - NAMES_CLEAR_LOGOS, 0.0f, width, top + line * 4.5f },
		{ 0.0f, (float)credits_top(app) - 10.0f, width, height },
	};
	// The little map and what is written beside it are the app's text too.
	AtlasBox taken[9];
	uint32_t taken_count = 0;
	if (app->hud) {
		memcpy(taken, text_taken, sizeof text_taken);
		taken_count = 3;
		// The lines of how the sources stand, under the card, reach most of the way across.
		if (app->details)
			taken[taken_count++] = (AtlasBox){ 0.0f, (float)rows.end, width - left, (float)rows.details + line * 4.0f };
	} else if (credits_shown(app) > 0) {
		memcpy(taken, owners_taken, sizeof owners_taken);
		taken_count = 2;
	}
	float bar[4];
	if (timeline_place(app, bar))
		taken[taken_count++] = (AtlasBox){ bar[0] - 30.0f, bar[1] - line - 4.0f, bar[0] + bar[2] + 30.0f,
			bar[1] + bar[3] + line * 2.0f + 4.0f };
	// And a camera's picture in its corner.
	if (app->feed_shown > 0.0f) {
		FeedPlace feed;
		feed_place(app, &feed);
		taken[taken_count++] = (AtlasBox){ feed.panel[0] - 8.0f, feed.panel[1] - 8.0f, width, height };
	}
	if (app->map_shown)
		taken[taken_count++] = (AtlasBox){ 0.0f, app->map_frame.y - line, app->map_frame.x + app->map_frame.side +
			NAMES_CLEAR_RIGHT, app->map_frame.y + app->map_frame.side + line };
	const AtlasView view = {
		.width = width,
		.height = height,
		.cell_width = (float)XSDK_TEXT_CELL_WIDTH,
		.cell_height = line,
		// Under Google's tiles the sphere has other latitudes than a map's.
		.squashed = globe->earth_drawn,
		.taken = taken,
		.taken_count = taken_count,
	};
	static AtlasLabel labels[ATLAS_LABELS_MAX];
	const uint32_t count = atlas_labels(&globe->atlas, &app->camera, &view, labels, ATLAS_LABELS_MAX);
	for (uint32_t i = 0; i < count; i++) {
		xsdk_text_draw(labels[i].x + 1, labels[i].y + 1, 1, NAME_SHADOW_ARGB, labels[i].text);
		xsdk_text_draw(labels[i].x, labels[i].y, 1, atlas_label_argb(labels[i].kind), labels[i].text);
	}
	if (count > app->labels_most)
		app->labels_most = count;
}

static void draw_hud(const App *app, time_t utc)
{
	// Inside the part of the picture every television shows.
	const int32_t left = (int32_t)(app->width / 20);
	const int32_t top = (int32_t)(app->height / 18);
	const uint32_t big = app->width >= MAX_WIDTH ? 2 : 1;
	HudRows rows;
	hud_rows(app, &rows);
	const int32_t line = (int32_t)XSDK_TEXT_CELL_HEIGHT;
	char text[TEXT_LINE_MAX];

	xsdk_text_draw(left, rows.title, big, TITLE_ARGB, "WeatherGuru 360");
	xsdk_text_draw(left, rows.developer, 1, ACCENT_ARGB, DEVELOPER);

	const Camera *const camera = &app->camera;
	const float lat = (float)map_latitude(app) / APP_DEGREES;
	const float lon = camera->lon / APP_DEGREES;
	// The height in metres once it is under ten kilometres.
	const float up_km = camera->height * EARTH_RADIUS_KM;
	const bool low = up_km < 10.0f;
	if (app->driving)
		(void)snprintf(text, sizeof text, "%.2f\xC2\xB0%c  %.2f\xC2\xB0%c   in the car, %.0f km/h", fabsf(lat),
			lat < 0.0f ? 'S' : 'N', fabsf(lon), lon < 0.0f ? 'W' : 'E', (double)fabsf(app->car.speed) * 3.6);
	else
		(void)snprintf(text, sizeof text, "%.2f\xC2\xB0%c  %.2f\xC2\xB0%c   %.0f %s up", fabsf(lat), lat < 0.0f ? 'S' : 'N',
			fabsf(lon), lon < 0.0f ? 'W' : 'E', low ? up_km * 1000.0f : up_km, low ? "m" : "km");
	xsdk_text_draw(left, rows.place, 1, TEXT_ARGB, text);

	struct tm tm;
	gmtime_r(&utc, &tm);
	char when[48];
	(void)strftime(when, sizeof when, "%a %d %b %Y  %H:%M UTC", &tm);
	const double hours = app->clock_offset / 3600.0;
	if (app->playing || fabs(hours) >= 0.05)
		(void)snprintf(text, sizeof text, "%s   %+.1f h", when, hours);
	else
		(void)snprintf(text, sizeof text, "%s", when);
	xsdk_text_draw(left, rows.when, 1, TEXT_ARGB, text);
	draw_forecast_hud(app, utc, left, &rows);

	// How the app's sources stand: three lines under the card, for whoever asks for them with X.

	net_status(text, sizeof text);
	if (app->details)
		xsdk_text_draw(left, rows.details, 1, DIM_ARGB, text);

	const Globe *const globe = &app->globe;
	// A silence of the network is said on screen, as nothing sharpens while it lasts and nothing else says why.
	HttpWatch network;
	http_watch(&network);
	const unsigned silent_s = network.quiet_seconds >= (float)SILENCE_SHOWN_S ? (unsigned)network.quiet_seconds : 0;
	if (globe->street_drawn) {
		(void)snprintf(text, sizeof text, "Ground: street photographs from Mapillary, %u about the car",
			(unsigned)globe->street.drawn);
	} else if (globe->earth_drawn) {
		char sharpening[64] = "";
		if (globe->earth.chosen.wanted > 0 && silent_s > 0)
			(void)snprintf(sharpening, sizeof sharpening, ", but the network has been silent for %u s", silent_s);
		else if (globe->earth.chosen.wanted > 0)
			(void)snprintf(sharpening, sizeof sharpening, ", sharpening (%u to come)",
				(unsigned)globe->earth.chosen.wanted);
		(void)snprintf(text, sizeof text, "Ground: Google Photorealistic 3D Tiles, %u in view%s",
			(unsigned)globe->earth.tiles_drawn, sharpening);
	} else if (app->with_earth) {
		EarthLoaderCounts counts;
		earth_loader_counts(&counts);
		if (app->field_drawn >= 0)
			(void)snprintf(text, sizeof text, "Ground: NASA Blue Marble, under the forecast");
		else if (!globe->earth_near)
			(void)snprintf(text, sizeof text, "Ground: NASA Blue Marble; Google's 3D tiles from under %u km",
				(unsigned)(GLOBE_EARTH_UNDER * EARTH_RADIUS_KM) / 100 * 100);
		else if (silent_s > 0)
			(void)snprintf(text, sizeof text, "Ground: NASA Blue Marble. Google's 3D tiles are asked for, but the "
				"network has been silent for %u s", silent_s);
		else if (counts.trouble[0])
			(void)snprintf(text, sizeof text, "Ground: NASA Blue Marble. Google's 3D tiles: %.80s", counts.trouble);
		else
			(void)snprintf(text, sizeof text, "Ground: NASA Blue Marble, Google's 3D tiles on the way");
	} else if (globe->finest_shown == 0) {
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
	if (globe->city.buildings_shown > 0) {
		const size_t length = strlen(text);
		(void)snprintf(text + length, sizeof text - length, "   Buildings: %u", (unsigned)globe->city.buildings_shown);
	}
	if (app->details) {
		xsdk_text_draw(left, rows.details + line * 5 / 4, 1, DIM_ARGB, text);
		weather_status(text, sizeof text);
		xsdk_text_draw(left, rows.details + line * 5 / 2, 1, DIM_ARGB, text);
	} else if (silent_s > 0) {
		// A silence of the network is said whatever else is hidden: nothing sharpens while it lasts.
		(void)snprintf(text, sizeof text, "The network has been silent for %u s", silent_s);
		xsdk_text_draw(left, rows.details, 1, YELLOW_ARGB, text);
	}
	draw_timeline_text(app);

	uint32_t text_width = 0;
	uint32_t text_height = 0;
	if (app->details) {
		(void)snprintf(text, sizeof text, "%.0f fps", app->frame_seconds > 0.0f ? 1.0f / app->frame_seconds : 0.0f);
		xsdk_text_measure(text, 1, &text_width, &text_height);
		xsdk_text_draw((int32_t)(app->width - text_width) - left, top, 1, DIM_ARGB, text);
	}
	if (app->seconds < app->resumed_until) {
		static const char notice[] = "The app stopped, and has started itself again";
		xsdk_text_measure(notice, 1, &text_width, &text_height);
		xsdk_text_draw((int32_t)(app->width - text_width) - left, top + line * 3 / 2, 1, TEXT_ARGB, notice);
	}

	// A car that the street's photographs are on for, and that is on none: where the nearest are.
	if (app->driving && app->with_street && app->street_on && !app->street_view) {
		// A panorama, which shows all the way round, is what is pointed to if the list has one.
		const float turn = app->hint_round ? app->hint_round_turn : app->hint_turn;
		const char *const way = fabsf(turn) < APP_PI / 4.0f ? "ahead" : fabsf(turn) > APP_PI * 3.0f / 4.0f ? "behind"
			: turn > 0.0f ? "to the right" : "to the left";
		if (app->hint_joining)
			(void)snprintf(text, sizeof text, "Street view: joining, its photographs are on their way");
		else if (app->hint_round && app->hint_round_m < (float)RAIL_JOIN_M)
			(void)snprintf(text, sizeof text, "360 street view: here. Drive along the blue line to join it");
		else if (app->hint_round)
			(void)snprintf(text, sizeof text, "360 street view: %.0f m %s. Drive onto a blue line and along it to join",
				(double)app->hint_round_m, way);
		else if (app->hint_known && app->hint_m < (float)RAIL_JOIN_M)
			(void)snprintf(text, sizeof text, "Street view: here, but none of it goes on the way the car faces. "
				"Turn along a yellow line");
		else if (app->hint_known)
			(void)snprintf(text, sizeof text, "No 360 photos within 300 m. Forward-only street view: %.0f m %s, "
				"along a yellow line",
				(double)app->hint_m, way);
		else if (app->hint_settled)
			(void)snprintf(text, sizeof text, "Street view: none within 300 m. Blue lines have 360 photos, yellow "
				"ones forward photos");
		else
			(void)snprintf(text, sizeof text, "Street view: looking for photographs about the car");
		xsdk_text_draw(left, hints_top(app) - line, 1, app->hint_round && !app->hint_joining ? ROUND_ARGB : YELLOW_ARGB,
			text);
	}
	Hint hints[HINTS_MAX];
	for (uint32_t row = 0; row < HINT_ROWS; row++) {
		const uint32_t count = hints_for(app, row, hints);
		hints_draw(hints, count, left, hints_top(app) + line * (int32_t)row);
	}
	credits_draw(app);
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

// When the clouds first arrive: has the globe draw them from far out and compare their frame with the map, and
// logs how long the GPU takes over a frame of them.
static void check_clouds(App *app, const CloudsCube *clouds)
{
	GlobeCloudsCheck found;
	const bool drawn = globe_check_clouds(&app->globe, clouds, shown_time(app), &found);
	if (drawn) {
		app_log("app: from over %.0f\xC2\xB0 north, %.0f\xC2\xB0 east, the clouds' frame covers %u of %u places the map has "
			"thick with cloud and leaves clear %u of %u it has clear; its corner, off the Earth, holds %u of 255",
			(double)(found.lat / APP_DEGREES), (double)(found.lon / APP_DEGREES), (unsigned)found.thick_covered,
			(unsigned)found.thick,
			(unsigned)found.clear_left, (unsigned)found.clear, (unsigned)found.corner);
		app_log("app: a frame's clouds take the GPU %.1f ms from far out and %.1f ms from inside them; their frame is "
			"left %ux%u, where they take %.1f ms at most",
			(double)found.far_ms, (double)found.near_ms, (unsigned)found.width, (unsigned)found.height,
			(double)found.fitted_ms);
	}
	// A cube turned or mirrored on the GPU, a layer drawn off its place or a frame not cleared fails one of these.
	const bool enough = found.thick >= CLOUD_THICK_MIN && found.clear >= CLOUD_PLACES_MIN;
	app_check("app: the clouds are drawn where the satellites' map has them",
		drawn && enough && found.thick_covered * 100 >= found.thick * CLOUD_PLACES_RIGHT);
	app_check("app: no cloud is drawn where the map is clear, nor off the Earth",
		drawn && enough && found.clear_left * 100 >= found.clear * CLOUD_PLACES_RIGHT && found.corner == 0);
}

// Each frame, of the forecast: how far from now its last hour is, for Start's run through its hours, and whether all
// of it has reached the globe.
static void follow_forecast(App *app)
{
	app->play_seconds = FORECAST_SPAN_SECONDS;
	bool whole = true;
	for (uint32_t field = 0; field < FORECAST_FIELDS; field++) {
		if (!globe_field_ready(&app->globe, (ForecastField)field)) {
			whole = false;
			continue;
		}
		double first = 0.0;
		double last = 0.0;
		globe_field_span(&app->globe, (ForecastField)field, &first, &last);
		const double left = last - ((double)time(NULL) + net_clock_correction());
		// No further than the field that ends the soonest.
		if (left < app->play_seconds)
			app->play_seconds = left > FORECAST_STEP_SECONDS ? left : FORECAST_STEP_SECONDS;
	}
	app->forecast_whole = app->forecast_whole || whole;
}

// Stands the camera on the land: the place it looks at is on the ground there, not under it at the level of the
// sea, and the camera itself stays above the ground under it. The check's frames are of a plain sphere.
static void stand_on_land(App *app, float seconds, bool checking)
{
	Camera *const camera = &app->camera;
	if (checking) {
		camera->ground = 0.0f;
		camera->under = 0.0f;
		return;
	}
	const float metre = 1.0f / (float)TERRAIN_EARTH_RADIUS_M;
	float looked_at = terrain_loader_height(map_latitude(app), camera->lon) * metre;
	// Under the camera, where the last frame had it.
	const double *const eye = camera->eye_exact;
	const double distance = sqrt(eye[0] * eye[0] + eye[1] * eye[1] + eye[2] * eye[2]);
	float under = looked_at;
	if (distance > 0.5) {
		const double eye_lat = asin(eye[1] / distance);
		under = terrain_loader_height(app->earth_view ? earth_latitude(eye_lat) : eye_lat, atan2(eye[0], eye[2])) * metre;
	}
	if (app->earth_view) {
		// Google's meshes are the ground then, buildings and trees with it: where one fine enough is held, the
		// camera looks at its height, and keeps clear of its highest.
		const double cos_lat = cos(camera->lat);
		const double place[3] = { cos_lat * sin(camera->lon), sin(camera->lat), cos_lat * cos(camera->lon) };
		float height = 0.0f;
		float highest = 0.0f;
		if (earth_draw_ground(&app->globe.earth, place, &height, &highest))
			looked_at = height;
		if (distance > 0.5) {
			const double below[3] = { eye[0] / distance, eye[1] / distance, eye[2] / distance };
			if (earth_draw_ground(&app->globe.earth, below, &height, &highest))
				under = highest;
		}
	}
	// How far above the place looked at the camera is: if that leaves it too near the land under it, or in it,
	// the place looked at is taken as higher.
	const float above = camera->altitude * cosf(camera->tilt);
	const float wanted = fmaxf(looked_at, under + LAND_CLEAR - above);
	camera->ground += (wanted - camera->ground) * fminf(seconds * LAND_FOLLOW_RATE, 1.0f);
	camera->under = under;
}

// Tells the guard where the view is and what is on, for the run that would follow this one if it stopped.
static void tell_guard(const App *app)
{
	GuardPlace place = {
		.lat = map_latitude(app),
		.lon = app->camera.lon,
		.clock_offset = app->playing ? 0.0 : app->clock_offset,
		.altitude = app->camera.altitude,
		.tilt = app->camera.tilt,
		.heading = app->camera.heading,
		.field = app->field,
		.hud = app->hud,
		.atlas_on = app->atlas_on,
		.clouds_on = app->clouds_on,
		.street_on = app->street_on,
		.car = app->car.placed && app->driving,
	};
	if (place.car) {
		const double lat = asin(fmin(fmax(app->car.towards[1], -1.0), 1.0));
		place.car_lat = app->earth_view ? earth_latitude(lat) : lat;
		place.car_lon = atan2(app->car.towards[0], app->car.towards[2]);
		place.car_heading = app->car.heading;
	}
	const uint32_t showing = (app->globe.earth_drawn ? GUARD_SHOWING_EARTH : 0) |
		(app->globe.street_drawn ? GUARD_SHOWING_STREET : 0) | (place.car ? GUARD_SHOWING_CAR : 0);
	guard_frame(guide_open_now, &place, (uint32_t)(app->camera.height * EARTH_RADIUS_KM), showing);
}

// The view a run starts with when the guard started it: where the run before was, and less of that the more
// often the app has stopped in a row, as the place may be what stops it.
static void resume(App *app)
{
	GuardCarry carry;
	if (!guard_resumed(&carry))
		return;
	app->resumed_until = app->seconds + RESUMED_SHOWN_S;
	const GuardPlace *const place = &carry.place;
	const uint32_t trust = guard_place_trust(carry.restarts);
	// A run that stopped before its first frames were checked had no place yet.
	if (trust == 0 || place->altitude <= 0.0f) {
		app_log("guard: the view starts where it always does");
		return;
	}
	app->camera.lat = place->lat;
	app->camera.lon = place->lon;
	app->hud = place->hud;
	app->atlas_on = place->atlas_on;
	app->clouds_on = place->clouds_on;
	app->street_on = place->street_on;
	if (trust == 1) {
		app_log("guard: the view is over the place it was at, from high up and with no car");
		return;
	}
	app->camera.altitude = place->altitude;
	app->camera.tilt = place->tilt;
	app->camera.heading = place->heading;
	app->field = place->field;
	app->clock_offset = place->clock_offset;
	// The car is put back once the ground it stood on has arrived, or after a while without it.
	app->resume_car = place->car;
	app->resume_car_by = app->seconds + RESUME_CAR_SECONDS;
	app->resume_car_lat = place->car_lat;
	app->resume_car_lon = place->car_lon;
	app->resume_car_heading = place->car_heading;
	app_log("guard: the view is back where it was, %.2f km from the place looked at%s",
		(double)place->altitude * EARTH_RADIUS_KM, place->car ? ", and the car comes back once its ground has" : "");
}

// Puts the car back where the run before had it.
static void resume_car(App *app)
{
	app->resume_car = false;
	if (!app->globe.car.ready)
		return;
	const double lat = app->earth_view ? earth_sphere_latitude(app->resume_car_lat) : app->resume_car_lat;
	const double cos_lat = cos(lat);
	const double towards[3] = { cos_lat * sin(app->resume_car_lon), sin(lat), cos_lat * cos(app->resume_car_lon) };
	bed_put(app, towards);
	car_place(&app->car, &app->globe.car.model, towards, app->resume_car_heading, sphere_radius_m(app), car_ground,
		app);
	app->driving = true;
	app->fly_across = app->fly_ahead = app->turn = app->tip = app->zoom = 0.0f;
	app->levelling = false;
	app->chase_turn = 0.0f;
	app->chase_tilt = CHASE_ABOVE_TILT;
	app->chase_view = CHASE_ABOVE;
	app->chase_lead = 0.0f;
	app->cars_placed++;
	motor_start(&app->motor);
	app->sound_scene.starts++;
	app->sound_before_known = false;
	app_log("guard: the car is back where it was");
}

// Trying the guard on the console: both shoulder buttons held with both sticks clicked, for a second, is a
// store to no address; with Start held too it is a frame that never ends. Either should bring the app back
// by itself, where it was.
static void try_guard(App *app, uint16_t buttons, float seconds)
{
	const uint16_t all = INPUT_GAMEPAD_LEFT_SHOULDER | INPUT_GAMEPAD_RIGHT_SHOULDER | INPUT_GAMEPAD_LEFT_THUMB |
		INPUT_GAMEPAD_RIGHT_THUMB;
	app->guard_held = (buttons & all) == all ? app->guard_held + seconds : 0.0f;
	if (app->guard_held < GUARD_TRY_SECONDS)
		return;
	if (buttons & INPUT_GAMEPAD_START)
		guard_try_stall();
	else
		guard_try_fault();
}

// Each frame: read the pads, move the camera, draw the globe and the text into eDRAM, then resolve eDRAM into the next
// front buffer and show it. A resolve undoes the target and the draws' state, so everything is set again every frame.
static void run(App *app)
{
	const float aspect = (float)app->width / (float)app->height;
	double before = seconds_now();
	const double started = before;
	double status_at = before;
	uint32_t status_frames = 0;
	// What the app itself spent on the frames since the last status line, up to handing each to the GPU, and how
	// much of that on the names of places; and what it waited for the display to take a frame, which is long
	// when the GPU is behind.
	double work_seconds = 0.0;
	double names_seconds = 0.0;
	double wait_seconds = 0.0;
	for (uint32_t frame = 0;; frame++) {
		guard_mark(GUARD_INPUT);
		uint16_t buttons = 0;
		const INPUT_GAMEPAD pad = read_pads(&buttons);
		if (exit_pressed(buttons)) {
			app_log("app: Back pressed after %u frames", (unsigned)frame);
			guard_mark(GUARD_LEAVING);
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
		guard_mark(GUARD_STEER);
		if (!checking)
			try_guard(app, buttons, seconds);
		if (!checking) {
			if (frame == CHECK_FRAME + 1) {
				// From the check's view to the start's.
				float sun_lat = 0.0f;
				float sun_lon = 0.0f;
				sun_subsolar_point(shown_time(app), &sun_lat, &sun_lon);
				app->camera.lat = START_LAT;
				app->camera.lon = sun_lon + START_FROM_SUN;
				app->camera.altitude = START_ALTITUDE;
				resume(app);
				app->buttons_before = buttons;
			}
			follow_forecast(app);
			steer(app, &pad, buttons, seconds);
			globe_advance(&app->globe, seconds);
		}
		guard_mark(GUARD_CLOUDS);
		CloudsCube clouds;
		if (net_take_clouds(&clouds)) {
			const double start = seconds_now();
			if (globe_set_clouds(&app->globe, &clouds)) {
				app_log("app: the clouds are on the globe as a cube, %u texels a side, after %.2f s of this frame",
					(unsigned)CLOUDS_FACE_SIZE, seconds_now() - start);
				// The first time, the globe draws them for the check, before the frame's own.
				if (app->clouds_at < 0.0)
					check_clouds(app, &clouds);
				app->clouds_at = app->seconds;
			}
			clouds_cube_free(&clouds);
		}
		// The sphere has a place at another latitude than a map has, where Google's tiles are drawn (earth.h): as
		// the view changes from one to the other, the camera stays over its place.
		if (app->globe.earth_drawn != app->earth_view) {
			app->camera.lat = app->globe.earth_drawn ? earth_sphere_latitude(app->camera.lat)
				: earth_latitude(app->camera.lat);
			app->earth_view = app->globe.earth_drawn;
			// The street's photographs were placed on the sphere left behind.
			street_draw_clear(&app->globe.street);
			// The car stays over its place too, and its metres are the new sphere's.
			if (app->car.placed) {
				const double lat = asin(fmin(fmax(app->car.towards[1], -1.0), 1.0));
				const double lon = atan2(app->car.towards[0], app->car.towards[2]);
				const double moved = app->earth_view ? earth_sphere_latitude(lat) : earth_latitude(lat);
				app->car.towards[0] = cos(moved) * sin(lon);
				app->car.towards[1] = sin(moved);
				app->car.towards[2] = cos(moved) * cos(lon);
				app->car.radius_m = sphere_radius_m(app);
			}
		}
		guard_mark(GUARD_CAR);
		if (!checking)
			street_frame(app, seconds);
		stand_on_land(app, seconds, checking);
		if (app->driving && !checking && app->street_view)
			rail_stand(app, seconds, aspect);
		else if (app->driving && !checking)
			chase(app, seconds);
		camera_update(&app->camera, aspect);
		lines_frame(app, checking);
		map_update(app, seconds, checking);
		fallen_update(app, seconds, checking);
		traffic_update(app, seconds, checking);
		if (!checking)
			sound_frame(app, seconds);
		if (!checking)
			tell_guard(app);
		const time_t utc = shown_time(app);
		follow_cast(app, utc, frame, seconds);
		GlobeFrame globe_frame = {
			.utc = utc,
			.plain = checking,
			// Every so often the GPU is waited for after each pass, for the log to say where a frame's time goes.
			.timed = !checking && app->seconds > TIMED_FIRST_S && app->seconds - app->timed_at >= STATUS_SECONDS,
			.street = app->street_view && !checking,
			.street_from = &app->rail_at,
			.street_to = app->rail_moving ? &app->rail_to : NULL,
			.street_arrived = rail_arrived(app),
			.earth_camera = app->street_view && !checking ? &app->rail_above : NULL,
			.number = frame,
			.seconds = (float)app->seconds,
			.width = (float)app->width,
			.height = (float)app->height,
			.field = checking ? -1 : app->field_drawn,
			.field_amount = app->field_amount,
			.clouds = app->clouds_amount * app->clouds_source_amount,
			.clouds_model = app->clouds_model,
			.borders = app->atlas_on && !checking ? 1.0f : 0.0f,
			.roads = app->lines_shown,
			.car = app->car.placed && !checking ? &app->car : NULL,
			.leaves = app->fallen_shown ? &app->fallen : NULL,
			.traffic = app->traffic_on ? &app->traffic_frame : NULL,
			.road_map = app->car.placed && !app->street_view && !checking && app->map_window.known ?
				&app->map_window : NULL,
			.road_map_number = app->map_number,
			.map = app->map_shown ? &app->map_frame : NULL,
		};
		aircraft_frame(app, &globe_frame, seconds, checking);
		cams_frame(app, &globe_frame, seconds, checking);
		if (app->hud && !checking && app->feed_full <= 0.0f)
			legend_place(app, globe_frame.legend);
		if (!checking) {
			credits_for(app, &app->credits);
			app->panel_count = hud_panels(app, app->panels);
			globe_frame.panels = app->panels;
			globe_frame.panel_count = app->panel_count;
			if (feed_caption(app, &app->feed_over)) {
				globe_frame.panels_over = &app->feed_over;
				globe_frame.panel_over_count = 1;
			}
		}
		if (!checking)
			timeline_frame(app, &globe_frame);
		guard_mark(GUARD_PREPARE);
		globe_prepare(&app->globe, &app->camera, &globe_frame);
		const EarthDraw *const earth = &app->globe.earth;
		const bool earth_drawn = app->globe.earth_drawn;
		const bool earth_sharp = earth_drawn && earth->chosen.wanted == 0 && earth->chosen.whole;
		app->earth_frames += earth_drawn;
		app->earth_sharp_frames += earth_sharp;
		// From far out the ground is the globe's own, with the sea's glint and the night's lights.
		if (!checking && app->with_earth && app->globe.earth_near)
			app->earth_near_seconds += seconds;
		if (!checking && app->with_earth && app->camera.height > GLOBE_EARTH_OVER) {
			app->far_frames++;
			app->far_earth_frames += earth_drawn;
		}
		const bool sharp =
			!checking && !app->with_earth && app->globe.patches_sharp == app->globe.patch_count;
		app->sharp_frames += sharp;
		if (app->resume_car && !checking && (earth_sharp || sharp || app->seconds >= app->resume_car_by))
			resume_car(app);
		if (app->globe.finest_shown > app->finest_shown)
			app->finest_shown = app->globe.finest_shown;
		if (app->globe.patch_count > app->patches_most)
			app->patches_most = app->globe.patch_count;

		guard_mark(GUARD_PRESENT);
		uint32_t address;
		const double waiting = seconds_now();
		work_seconds += waiting - now;
		const NTSTATUS status = xsdk_present_begin(&address, BEGIN_TIMEOUT_MS);
		const double drawing = seconds_now();
		wait_seconds += drawing - waiting;
		if (!NT_SUCCESS(status)) {
			app_log("app: xsdk_present_begin failed at frame %u: 0x%08X", (unsigned)frame, (unsigned)status);
			// The GPU has hung (xsdk:docs/PITFALLS.md): nothing draws again in this run, so the app starts
			// again, unless the Guide is open, under which it can only end.
			guard_restart("the GPU stopped answering");
			guard_mark(GUARD_LEAVING);
			return;
		}
		if (frame == 0) {
			// eDRAM holds whatever was drawn last, depth too, until the first resolve clears it; this one's copy is
			// drawn over by the frame's own, below.
			xsdk_gpu_set_target(app->width, app->height);
			xsdk_gpu_resolve(address, app->width, app->height, SPACE_ARGB);
		}
		// The clouds go into a frame of their own first, which the frame then lays over its ground.
		guard_mark(GUARD_DRAW_CLOUDS);
		globe_draw_clouds(&app->globe, &app->camera, &globe_frame);
		xsdk_gpu_set_target(app->width, app->height);
		guard_mark(GUARD_DRAW);
		globe_draw(&app->globe, &app->camera, &globe_frame);
		if (globe_frame.timed) {
			app->timed_at = app->seconds;
			const float *const ms = app->globe.pass_ms;
			float all = 0.0f;
			for (uint32_t pass = 0; pass < GLOBE_PASSES; pass++)
				all += ms[pass];
			app_log("gpu: a frame's passes, one after another: the clouds %.1f ms, the ground %.1f, the leaves %.1f "
				"(%u triangles about %u meshes), the car and the fallen leaves %.1f, the clouds laid over %.1f, "
				"the air and the vignette %.1f, the lines %.1f, the map %.1f: %.1f in all", (double)ms[GLOBE_PASS_CLOUDS],
				(double)ms[GLOBE_PASS_GROUND], (double)ms[GLOBE_PASS_LEAVES],
				(unsigned)app->globe.earth.leaf_triangles, (unsigned)app->globe.earth.leaf_meshes,
				(double)ms[GLOBE_PASS_CAR], (double)ms[GLOBE_PASS_OVER], (double)ms[GLOBE_PASS_AIR],
				(double)ms[GLOBE_PASS_LINES], (double)ms[GLOBE_PASS_MAP], (double)all);
		}
		guard_mark(GUARD_TEXT);
		const CityDraw *const city = &app->globe.city;
		if (city->triangles_drawn > app->city_triangles_most)
			app->city_triangles_most = city->triangles_drawn;
		if (city->buildings_shown > app->city_buildings_most)
			app->city_buildings_most = city->buildings_shown;
		// Every so often the log says how the app is doing, so a run that ends without a word still says how far it
		// got, and how fast it drew what.
		status_frames++;
		if (now - status_at >= STATUS_SECONDS) {
			GuardCounts guard;
			guard_counts(&guard);
			app_log("app: %u MB of memory are free, %u at the least; a frame has stood for %u s or more %u times, and %u "
				"faults outside the app's own code were passed on", (unsigned)guard.free_mb, (unsigned)guard.lowest_mb,
				(unsigned)GUARD_SAY_SECONDS, (unsigned)guard.said, (unsigned)guard.passed_on);
		}
		if (now - status_at >= STATUS_SECONDS) {
			AircraftLoaderCounts air;
			aircraft_loader_counts(&air);
			if (air.world + air.world_failed + air.near + air.near_failed > 0)
				app_log("aircraft: %u in the air of %u held; the world's heard %u times and failed %u, %u of them "
					"the last time, %.0f s ago; the place looked at heard %u times and failed %u, %u the last time; "
					"%u show about the frame's middle", (unsigned)air.flying, (unsigned)air.held, (unsigned)air.world,
					(unsigned)air.world_failed, (unsigned)air.world_last,
					air.world_at > 0.0 ? aircraft_loader_now() - air.world_at : 0.0, (unsigned)air.near,
					(unsigned)air.near_failed, (unsigned)air.near_last, (unsigned)app->spot_count);
			if (app->globe.hangar.frames_drawn > 0)
				app_log("aircraft: %u drawn as models last frame, of %u triangles, those within %.0f km; %u at the "
					"most, in %u frames; the models drawn so far, a bit each: 0x%04X",
					(unsigned)app->globe.hangar.drawn, (unsigned)app->globe.hangar.triangles_drawn,
					(double)app->globe.hangar.within * EARTH_RADIUS_KM, (unsigned)app->globe.hangar.most,
					(unsigned)app->globe.hangar.frames_drawn, (unsigned)app->globe.hangar.models_seen);
		}
		if (now - status_at >= STATUS_SECONDS) {
			CamsLoaderCounts cams;
			cams_loader_counts(&cams);
			if (cams.lists + cams.lists_failed > 0)
				app_log("cams: %u cameras of %u lists, %u not had; %u marks on the GPU, %u near the frame's middle; "
					"%u watched, %u pictures arrived, %u requests failed; %u pictures of video shown from %u segments, "
					"%u streams given up; the picture is %s", (unsigned)cams.cameras,
					(unsigned)cams.lists, (unsigned)cams.lists_failed, (unsigned)app->globe.cams.written,
					(unsigned)app->cam_spot_count, (unsigned)cams.watched, (unsigned)cams.pictures,
					(unsigned)cams.pictures_failed, (unsigned)cams.frames, (unsigned)cams.segments,
					(unsigned)cams.streams_failed, app->feed_mode == FEED_FULL ? "over the whole frame" :
					app->feed_mode == FEED_PEEK ? "in its corner" : "not shown");
		}
		if (now - status_at >= STATUS_SECONDS && app->driving && app->sound_on) {
			SoundOutStats heard;
			sound_out_stats(&heard);
			app_log("sound: the engine at %.0f turns a minute in gear %d, the throttle %.0f%% open, after %u changes "
				"of gear; the driver took %u frames and had none ready %u times; a frame's mixing took %u us at the "
				"most, of the 5333 there are; the loudest sample was %.2f; the console's sound is %s",
				(double)app->motor.rpm, (int)app->motor.gear, (double)app->motor.throttle * 100.0,
				(unsigned)app->motor.changes, (unsigned)heard.played, (unsigned)heard.silent,
				(unsigned)heard.longest_mix_us, (double)heard.peak, heard.surround ? "surround" : "stereo");
		}
		if (now - status_at >= STATUS_SECONDS && app->driving)
			app_log("app: the car is %.0f m on at %.0f km/h, its ground %.0f m up; something stopped it %u times and "
				"it slid %.0f m along what was in its way; of %u heights asked for it and its camera, the map of its "
				"road on Google's meshes gave %u: %u maps made, %u of the last one's %u cells known, from %u meshes; "
				"the camera, %s, had no way clear in %u frames and was brought nearer at once in %u", app->car.driven,
				(double)app->car.speed * 3.6, (double)app->car.height, (unsigned)app->car_stopped, app->car.slid,
				(unsigned)app->car_asked, (unsigned)app->car_on_meshes, (unsigned)app->roadbed.made,
				(unsigned)app->roadbed.known, (unsigned)(ROADBED_CELLS * ROADBED_CELLS),
				(unsigned)app->bed_near_count,
				app->chase_view == CHASE_ABOVE ? "over the car" : app->chase_view == CHASE_FAR ? "far behind it" :
				"close behind it", (unsigned)app->chase_shut, (unsigned)app->chase_pulled);
		if (app->globe.roads.drawn > app->lines_drawn_most)
			app->lines_drawn_most = app->globe.roads.drawn;
		if (now - status_at >= STATUS_SECONDS && app->lines_shown > 0.0f) {
			StreetLoaderCounts lines;
			street_loader_counts(&lines);
			app_log("app: the lines of where photographs are: %u tiles asked for and %u answered, %u pieces held, %u "
				"of them of panoramas; %u tiles taken, %u ribbons made of them, %u drawn last frame, %u written so far",
				(unsigned)lines.lines_asked, (unsigned)lines.lines_answered, (unsigned)lines.lines_pieces,
				(unsigned)lines.lines_round,
				(unsigned)app->globe.roads.taken, (unsigned)roads_draw_built(&app->globe.roads),
				(unsigned)app->globe.roads.drawn, (unsigned)app->globe.roads.written);
		}
		if (now - status_at >= STATUS_SECONDS && app->with_street && app->driving) {
			StreetLoaderCounts photos;
			street_loader_counts(&photos);
			const StreetDraw *const street = &app->globe.street;
			app_log("app: the street: %s; %u of the list's cells asked for and %u answered, %u photographs known; %u "
				"made ready, %u failed, %u with no mesh, %u placed; %u drawn last frame in %u triangles, %u of them about "
				"the view's own; shown for %.0f s, %u hops, %u turns, %.0f m of the way on held, %u wanted",
				!app->street_on ? "put away" : app->street_view ? "the car is on its photographs" : "none to join yet",
				(unsigned)photos.asked, (unsigned)photos.answered, (unsigned)photos.listed, (unsigned)photos.made,
				(unsigned)photos.failed, (unsigned)photos.without, (unsigned)street->placed, (unsigned)street->drawn,
				(unsigned)street->triangles, (unsigned)street->about, (double)app->street_seconds,
				(unsigned)app->rail_hops, (unsigned)app->rail_turns, (double)app->rail_ready_m,
				(unsigned)rail_wanted_count);
		}
		if (now - status_at >= STATUS_SECONDS && app->with_earth) {
			EarthLoaderCounts loads;
			earth_loader_counts(&loads);
			app_log("app: %.0f s in, %.1f frames a second from %.1f km up over land %.0f m high, with %u of Google's "
				"tiles drawn in %u triangles, the finest of level %u, %u more wanted, %u held in %u MB of %u, a tile "
				"wrong by %.0f pixels at most; %u fetched, %u failed, %u being fetched; %u patches of the globe's own; "
				"%.1f ms a frame the app's own work, %.2f of them the names, and %.1f waiting; %u ribbons of borders",
				now - started, (double)status_frames / (now - status_at), (double)app->camera.height * EARTH_RADIUS_KM,
				(double)app->camera.under * TERRAIN_EARTH_RADIUS_M, (unsigned)earth->tiles_drawn,
				(unsigned)earth->triangles_drawn, (unsigned)earth->chosen.finest, (unsigned)earth->chosen.wanted,
				(unsigned)earth->held_count, (unsigned)(earth->units_taken / 256), (unsigned)(earth->units / 256),
				(double)earth->most_error, (unsigned)loads.meshes, (unsigned)loads.failed, (unsigned)loads.busy,
				(unsigned)app->globe.patch_count, work_seconds * 1000.0 / (double)status_frames,
				names_seconds * 1000.0 / (double)status_frames, wait_seconds * 1000.0 / (double)status_frames,
				(unsigned)app->globe.ribbons_drawn);
			// The first line is of the start, when maps are decoded and little is drawn.
			if (now - started > STATUS_SECONDS * 1.5) {
				app->status_lines++;
				app->status_slow += (double)status_frames < SLOW_FRAMES_A_SECOND * (now - status_at);
			}
			status_at = now;
			status_frames = 0;
			work_seconds = 0.0;
			names_seconds = 0.0;
			wait_seconds = 0.0;
		}
		if (now - status_at >= STATUS_SECONDS) {
			app_log("app: %.0f s in, %.1f frames a second from %.1f km up over land %.0f m high, with %u patches of "
				"ground, %u spared, and %u triangles of buildings in %u tiles and %u blocks; %.1f ms a frame the app's "
				"own work, %.2f of them the names, and %.1f waiting; %u ribbons of borders", now - started,
				(double)status_frames / (now - status_at), (double)app->camera.height * EARTH_RADIUS_KM,
				(double)app->camera.under * TERRAIN_EARTH_RADIUS_M, (unsigned)app->globe.patch_count,
				(unsigned)app->globe.patches_spared, (unsigned)city->triangles_drawn, (unsigned)city->tiles_drawn,
				(unsigned)city->blocks_held, work_seconds * 1000.0 / (double)status_frames,
				names_seconds * 1000.0 / (double)status_frames, wait_seconds * 1000.0 / (double)status_frames,
				(unsigned)app->globe.ribbons_drawn);
			// The first line is of the start, when maps are decoded and little is drawn.
			if (now - started > STATUS_SECONDS * 1.5) {
				app->status_lines++;
				app->status_slow += (double)status_frames < SLOW_FRAMES_A_SECOND * (now - status_at);
			}
			status_at = now;
			status_frames = 0;
			work_seconds = 0.0;
			names_seconds = 0.0;
			wait_seconds = 0.0;
		}
		if (!checking && app->feed_full > 0.0f) {
			// A picture that fills the frame has only its own words over it.
			draw_feed_text(app);
		} else if (!checking) {
			if (globe_frame.borders * atlas_borders_shown(app->camera.clear) > 0.0f && app->globe.line_memory)
				app->border_frames++;
			if (app->atlas_on) {
				const double names_start = seconds_now();
				draw_names(app);
				names_seconds += seconds_now() - names_start;
			}
			if (app->hud)
				draw_aircraft_text(app);
			if (app->hud)
				draw_cams_text(app);
			// Google's terms ask for the tiles' owners wherever the tiles show, so X doesn't hide those.
			if (app->hud)
				draw_hud(app, utc);
			else
				credits_draw(app);
			draw_map_text(app);
			draw_feed_text(app);
		}
		work_seconds += seconds_now() - drawing;
		guard_mark(GUARD_CHECK);
		// The resolve copies eDRAM into the front buffer, then clears eDRAM for the next frame.
		xsdk_gpu_resolve(address, app->width, app->height, SPACE_ARGB);
		if (frame == CHECK_FRAME)
			check_frame(app, address);

		const char *why = NULL;
		if (shot_button && !checking) {
			why = "the Y button";
		} else if (app->street_view && !app->shot_street && app->street_seconds >= SHOT_AFTER_STREET_SECONDS) {
			app->shot_street = true;
			why = "the street's photographs first shown";
		} else if (app->cast_checked && !app->shot_cast && !checking) {
			app->shot_cast = true;
			why = "the forecast model's clouds first shown";
		} else if (app->playing && !app->shot_played && app->played_seconds >= SHOT_AFTER_PLAY_SECONDS && !checking) {
			app->shot_played = true;
			why = "the clock first run through its hours";
		} else if (app->driving && !app->shot_car && app->car_seconds >= SHOT_AFTER_CAR_SECONDS) {
			app->shot_car = true;
			why = "the car first driven";
		} else if (!app->shot_first && app->seconds >= SHOT_AT_SECONDS) {
			app->shot_first = true;
			why = "a few seconds after the start";
		} else if (!app->shot_clouds && app->clouds_at >= 0.0 &&
			app->seconds >= app->clouds_at + SHOT_AFTER_CLOUDS_SECONDS) {
			app->shot_clouds = true;
			why = "a few seconds after the clouds arrived";
		} else if (app->field_drawn >= 0 && !app->shot_field[app->field_drawn] &&
			app->field_full_seconds >= SHOT_AFTER_FIELD_SECONDS) {
			static const char *const field_shot_names[FORECAST_FIELDS] = {
				"the forecast's temperature first shown",
				"the forecast's humidity first shown",
				"the forecast's rain first shown",
			};
			app->shot_field[app->field_drawn] = true;
			why = field_shot_names[app->field_drawn];
		} else if (!app->shot_earth && earth_sharp) {
			app->shot_earth = true;
			why = "Google's tiles first whole and sharp";
		} else if (earth_sharp && app->camera.altitude < low_shot_altitudes[0]) {
			static const char *const earth_shot_names[LOW_SHOTS] = {
				"Google's tiles first sharp from under 300 km",
				"Google's tiles first sharp from under 2 km",
			};
			for (uint32_t i = 0; i < LOW_SHOTS && !why; i++) {
				if (!app->shot_earth_low[i] && app->camera.altitude < earth_shot_altitudes[i]) {
					app->shot_earth_low[i] = true;
					why = earth_shot_names[i];
					app_log("app: Google's tiles are sharp from %.2f km up: %u tiles of %u triangles, the finest of "
						"level %u, at %.0f fps", (double)app->camera.height * EARTH_RADIUS_KM,
						(unsigned)earth->tiles_drawn, (unsigned)earth->triangles_drawn, (unsigned)earth->chosen.finest,
						app->frame_seconds > 0.0f ? 1.0 / app->frame_seconds : 0.0);
				}
			}
		} else if (!app->shot_city && city->standing && city->buildings_shown > 0) {
			app->shot_city = true;
			why = "the buildings first standing";
			app_log("app: %u buildings stand about the place looked at, %u triangles in %u tiles, at %.0f fps",
				(unsigned)city->buildings_shown, (unsigned)city->triangles_drawn, (unsigned)city->tiles_drawn,
				app->frame_seconds > 0.0f ? 1.0 / app->frame_seconds : 0.0);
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
		guard_mark(GUARD_PRESENT_END);
		xsdk_present_end();
	}
}

// Ends the network's threads, and libcurl with them unless one is still busy, which the title's exit then ends.
static void stop_network(void)
{
	http_stop();
	const bool net_ended = net_stop();
	const bool tiles_ended = tile_loader_stop();
	const bool city_ended = city_loader_stop();
	const bool terrain_ended = terrain_loader_stop();
	const bool weather_ended = weather_stop();
	const bool earth_ended = earth_loader_stop();
	const bool street_ended = street_loader_stop();
	const bool map_ended = map_loader_stop();
	const bool aircraft_ended = aircraft_loader_stop();
	const bool cams_ended = cams_loader_stop();
	const bool watch_ended = http_watch_stop();
	if (net_ended && tiles_ended && city_ended && terrain_ended && weather_ended && earth_ended && street_ended &&
		map_ended && aircraft_ended && cams_ended && watch_ended)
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
	// From here a fault or a frame that stands still is logged, and the app starts itself again.
	guard_start();
	// With the user's access token for Google's Photorealistic 3D Tiles beside the .xex (mac/push-ion-token.sh),
	// those are the ground and what stands on it, and the ground's own tiles and the buildings aren't fetched.
	static char token[EARTH_TOKEN_MAX];
	const bool with_earth = earth_loader_token(token);
	app_log(with_earth ? "app: an access token for Google's 3D tiles is here, so they are the ground"
		: "app: no access token for Google's 3D tiles (ion.token), so the ground is EOX's tiles and OpenStreetMap's");
	// The network's threads start now, so the clouds and the first tiles are on their way while the maps load.
	// With the user's Mapillary token beside the .xex (mac/push-mapillary-token.sh), the car drives through
	// the street's own photographs where there are any.
	static char street_token[STREET_TOKEN_MAX];
	const bool with_street = street_loader_token(street_token);
	app_log(with_street ? "app: a Mapillary token is here, so the car drives through street photographs"
		: "app: no Mapillary token (mapillary.token), so there are no street photographs");
	// Whether the video's decoder is in the build and opens, and which FFmpeg it is.
	(void)video_check();
	const bool http = http_start();
	app_check("net: the TLS library has its locks, as many threads make connections at once", http && http_locked());
	if (http) {
		// The watch says in the log where a silence of the network was, by trying the server most is asked of.
		http_watch_start(with_earth ? "tile.googleapis.com" : "s3.amazonaws.com");
		net_start();
		terrain_loader_start();
		if (with_earth) {
			earth_loader_start(token);
		} else {
			tile_loader_start();
			city_loader_start();
		}
		weather_start();
		if (with_street)
			street_loader_start(street_token);
		// The little map's roads are of the tiles the buildings are: with Google's ground nobody else fetches them.
		map_loader_start(with_earth);
		aircraft_loader_start();
		cams_loader_start();
	}
	memset(token, 0, sizeof token);
	memset(street_token, 0, sizeof street_token);
	static App app;
	app.with_earth = with_earth;
	app.with_street = with_street;
	// The car's sound: the driver is fed silence until there is a car.
	app.sound_on = sound_out_start(asset_sounds.bytes, asset_sounds.size_bytes);
	app_check("sound: the console's audio driver opened, and a thread feeds it", app.sound_on);
	// The street's photographs are a mode, off until the left stick's click asks for them.
	app.street_on = false;
	app.hud = true;
	app.atlas_on = true;
	app.markers_on = true;
	app.feed_cam = -1;
	app.feed_under = -1;
	app.clouds_at = -1.0;
	app.clouds_on = true;
	app.clouds_amount = 1.0f;
	app.clouds_source_amount = 1.0f;
	app.cast_room = cloudcast_wrap_make(&app.cast_wrap) && cloudcast_cube_make(&app.cast_cube);
	if (!app.cast_room)
		app_log("app: no memory for the forecast model's clouds");
	app.field = -1;
	app.field_drawn = -1;
	app.frame_seconds = 1.0f / 60.0f;
	app.camera = (Camera){ .lat = CHECK_LAT, .lon = CHECK_LON, .altitude = CHECK_ALTITUDE };
	const double start = seconds_now();
	if (!globe_create(&app.globe, with_earth, with_street)) {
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
	if (!globe_make_clouds_frame(&app.globe, app.width, app.height))
		app_log("app: no clouds will be drawn");
	run(&app);
	guard_mark(GUARD_LEAVING);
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
	if (!app.with_earth) {
		app_check("app: satellite tiles reached the globe as textures", app.globe.tiles_taken > 0);
		app_check("app: every patch of ground in view came to show its own tile", app.sharp_frames > 0);
	}
	app_log("app: the borders, %u ribbons, were drawn in %u frames, and of %u places with names %u stood in a frame "
		"at the most", (unsigned)app.globe.atlas.ribbon_count, (unsigned)app.border_frames,
		(unsigned)app.globe.atlas.place_count, (unsigned)app.labels_most);
	app_check("app: the atlas built in was read, its borders were drawn and names of places stood on the screen",
		app.globe.atlas.ribbon_count > 10000 && app.border_frames > 0 && app.labels_most > 0);
	app_log("app: of %u status lines, %u had fewer than %.0f frames a second", (unsigned)app.status_lines,
		(unsigned)app.status_slow, SLOW_FRAMES_A_SECOND);
	app_check("app: nine status lines in ten after the start had 25 frames a second or more",
		app.status_slow * 10 <= app.status_lines);
	const CarDraw *const car = &app.globe.car;
	app_check("car: the model built in was read and is on the GPU", car->ready && car->triangles > 50000);
	if (app.cars_placed > 0) {
		app_log("app: a car was placed %u times and driven %.0f m in %.0f s, %.0f km/h at the most; something "
			"stopped it %u times; %u frames drew it; of %u heights asked for it and its camera, the map of its road "
			"on Google's meshes gave %u", (unsigned)app.cars_placed, app.car.driven, (double)app.car_seconds,
			(double)app.car_fastest * 3.6, (unsigned)app.car_stopped, (unsigned)car->frames_drawn,
			(unsigned)app.car_asked, (unsigned)app.car_on_meshes);
		app_check("app: the car that was placed was drawn", car->frames_drawn > 0);
		// Driven over Google's tiles for a while, it stood on their own heights more often than not.
		if (app.with_earth && app.car_seconds > 10.0f)
			app_check("app: the car drove on the road made of Google's meshes",
				app.car_on_meshes * 2 > app.car_asked);
	} else {
		app_log("app: no car was placed: A puts one where the camera looks");
	}
	if (app.with_street) {
		StreetLoaderCounts photos;
		street_loader_counts(&photos);
		const StreetDraw *const street = &app.globe.street;
		app_log("app: the street: %u of the list's cells asked for and %u answered, %u photographs known at the end; "
			"where their files are asked %u times; %u made ready, %u failed (%s), %u with no mesh, %u placed, %u too "
			"large, %u frames drew them, shown for %.0f s, up to %u about the view's own", (unsigned)photos.asked,
			(unsigned)photos.answered, (unsigned)photos.listed, (unsigned)photos.addressed, (unsigned)photos.made,
			(unsigned)photos.failed, photos.trouble[0] ? photos.trouble : "no trouble", (unsigned)photos.without,
			(unsigned)street->placed, (unsigned)street->too_large, (unsigned)street->frames_drawn,
			(double)app.street_seconds, (unsigned)street->about_most);
		app_log("app: on the street's photographs the car joined them %u times, went on %u times, %u of them turns, "
			"came to their end %u times, and with the pedal down for %.0f s waited %.0f s of it for a photograph; "
			"its fastest was %.0f km/h, and the way on was worked out %u times", (unsigned)app.street_entered,
			(unsigned)app.rail_hops, (unsigned)app.rail_turns, (unsigned)app.rail_ends,
			(double)app.rail_drive_seconds, (double)app.rail_wait_seconds, (double)app.rail_fastest * 3.6,
			(unsigned)app.rail_plans);
		app_check("street: its shaders, its memory and its textures were made", street->ready);
		app_log("app: the lines of where photographs are were wanted in %u frames: %u tiles asked for, %u answered, "
			"%u ribbons written, %u the most a frame drew", (unsigned)app.lines_frames, (unsigned)photos.lines_asked,
			(unsigned)photos.lines_answered, (unsigned)app.globe.roads.written, (unsigned)app.lines_drawn_most);
		app_check("roads: the lines of where photographs are have their memory", app.globe.roads.ready);
		if (photos.lines_asked > 0 && app.lines_frames > 600)
			app_check("roads: Mapillary answered when asked for the lines of where photographs are",
				photos.lines_answered > 0);
		if (photos.lines_pieces > 0 && app.lines_frames > 600)
			app_check("roads: the lines that came were made into ribbons and drawn",
				app.globe.roads.written > 0 && app.lines_drawn_most > 0);
		if (photos.asked > 0)
			app_check("street: Mapillary answered when asked for a place's photographs", photos.answered > 0);
		if (app.rail_drive_seconds > 20.0f)
			app_check("street: the car waited for photographs for less than a quarter of the time it was driven on them",
				app.rail_wait_seconds < app.rail_drive_seconds * 0.25f);
		if (street->placed > 0 && app.street_seconds > 0.0f)
			app_check("street: the photographs placed were drawn", street->frames_drawn > 0);
	}
	TerrainLoaderCounts land;
	terrain_loader_counts(&land);
	app_log("app: of the land's heights, %u tiles from the cache, %u from the network in %u KB, %u failed, %u held at "
		"the end; %u reliefs made of them for the ground's patches", (unsigned)land.from_cache,
		(unsigned)land.from_network, (unsigned)(land.network_bytes / 1024), (unsigned)land.failed, (unsigned)land.held,
		(unsigned)app.globe.reliefs_made);
	// With Google's tiles the globe's own ground shows only until they cover the view, and under the forecast.
	if (!app.with_earth)
		app_check("app: the land's heights reached the ground as reliefs", app.globe.reliefs_made > 0);
	if (app.with_earth) {
		// And for Google's tiles: a session opened with the user's token, tile sets and meshes fetched over HTTPS,
		// read, their pictures decoded and packed, put on the GPU and drawn, until the view had all it asked for.
		// It fails without a network, with a token Cesium refuses, and when the app is left at once.
		EarthLoaderCounts loads;
		earth_loader_counts(&loads);
		const EarthDraw *const earth = &app.globe.earth;
		app_log("app: of Google's tiles, %u sessions opened, %u tile sets and %u meshes fetched in %u KB, %u failed; "
			"a mesh made in %.2f s at most, %.2f s of it its pictures", (unsigned)loads.sessions, (unsigned)loads.sets,
			(unsigned)loads.meshes, (unsigned)(loads.network_bytes / 1024), (unsigned)loads.failed,
			(double)loads.slowest_s, (double)loads.slowest_pictures_s);
		app_log("app: %u of those meshes and %u tile sets taken, a mesh put on the GPU in %.1f ms at most; %u dropped "
			"for want of room, %u given up for others; the tree forgot %u tiles out of view in %u goes and started "
			"again %u times; at most %u held in %u MB of %u", (unsigned)earth->meshes_taken,
			(unsigned)earth->sets_taken, (double)earth->slowest_take_ms, (unsigned)earth->dropped,
			(unsigned)earth->evicted, (unsigned)earth->pruned, (unsigned)earth->prunes, (unsigned)earth->restarts,
			(unsigned)earth->held_most, (unsigned)(earth->units_most / 256), (unsigned)(earth->units / 256));
		app_log("app: at most %u of Google's tiles drawn in a frame, and %u triangles; the finest of level %u; %u "
			"frames drew them, %u with every tile as fine as the view asked", (unsigned)earth->tiles_most,
			(unsigned)earth->triangles_most, (unsigned)earth->finest_most, (unsigned)app.earth_frames,
			(unsigned)app.earth_sharp_frames);
		// Only a run that came down to where they are drawn can say.
		if (app.earth_near_seconds > EARTH_NEAR_CHECKED_SECONDS)
			app_check("app: Google's 3D tiles reached the screen", app.earth_frames > 0 && earth->triangles_most > 0);
		if (app.far_frames > 0)
			app_check("app: from far out the ground was the globe's own, with the sea's glint and the night's lights",
				app.far_earth_frames == 0);
		app_log("app: a view with room for the finest tiles asked for coarser ones for %u frames running at most",
			(unsigned)earth->coarse_most);
		app_check("app: a view with room for the finest tiles went back to asking for them within 600 frames",
			earth->coarse_most < 600);
		if (app.earth_near_seconds > EARTH_NEAR_CHECKED_SECONDS)
			app_check("app: every tile of Google's in view came to be as fine as the view asked",
				app.earth_sharp_frames > 0);
	}

	// And for the forecast: three fields fetched or read from the cache, read as numbers, painted as maps and made
	// into textures. The first time, that takes PacIOOS about a minute.
	WeatherCounts weather;
	weather_counts(&weather);
	app_log("app: of the forecast, %u fields from the cache, %u from the network in %u KB and %.1f s, %u failed",
		(unsigned)weather.from_cache, (unsigned)weather.from_network, (unsigned)(weather.network_bytes / 1024),
		weather.network_seconds, (unsigned)weather.failed);
	app_check("app: the forecast's temperature, humidity and rain reached the globe as maps", app.forecast_whole);

	// The aircraft: what the two kinds of server gave, and whether any were drawn. A run too short for the
	// world's answer, which is asked for once the clock is known, has nothing to say of it.
	AircraftLoaderCounts air;
	aircraft_loader_counts(&air);
	app_log("app: of the aircraft, the world's from OpenSky %u times, %u failed, %u KB in %.1f s and read in %.2f s "
		"the last time; those about the place looked at %u times, %u failed; %u at the most in a list, drawn in "
		"%u frames, some in view in %u and one under the cross in %u", (unsigned)air.world,
		(unsigned)air.world_failed, (unsigned)(air.world_bytes / 1024), (double)air.world_seconds,
		(double)air.world_read_seconds, (unsigned)air.near, (unsigned)air.near_failed,
		(unsigned)app.globe.aircraft.most, (unsigned)app.globe.aircraft.frames, (unsigned)app.aircraft_frames,
		(unsigned)app.aircraft_picked_frames);
	app_check("aircraft: their shaders and their memory were made", app.globe.aircraft.ready);
	app_log("app: of the aircraft's models, %u were drawn in a frame at the most, in %u frames; those drawn at all, "
		"a bit each: 0x%04X", (unsigned)app.globe.hangar.most, (unsigned)app.globe.hangar.frames_drawn,
		(unsigned)app.globe.hangar.models_seen);
	app_check("aircraft: the thirteen models built in were read and put on the GPU", app.globe.hangar.ready);
	if (air.world + air.world_failed > 0)
		app_check("aircraft: the world's arrived from OpenSky, hundreds of them, and were drawn",
			air.world > 0 && app.globe.aircraft.most >= 300 && app.globe.aircraft.frames > 0);
	if (air.near + air.near_failed > 0)
		app_check("aircraft: those about the place looked at arrived", air.near > 0);

	// The cameras: the lists that arrived, the marks drawn, and the pictures of those that were watched.
	CamsLoaderCounts cams;
	cams_loader_counts(&cams);
	app_log("app: of the cameras, %u held, %u with video, from %u lists of %u, %u not had; their marks were drawn "
		"in %u frames, %u of them written, and one was near the frame's middle in %u; %u were watched, %u pictures "
		"arrived and %u requests for one failed; a picture was drawn in %u frames, over the whole frame in %u, and "
		"made to fill it %u times", (unsigned)cams.cameras, (unsigned)cams.with_video, (unsigned)cams.lists,
		(unsigned)cams.lists_all, (unsigned)cams.lists_failed, (unsigned)app.globe.cams.frames,
		(unsigned)app.globe.cams.written, (unsigned)app.cam_frames, (unsigned)cams.watched, (unsigned)cams.pictures,
		(unsigned)cams.pictures_failed, (unsigned)app.feed_frames, (unsigned)app.feed_full_frames,
		(unsigned)app.feed_full_times);
	app_check("cams: the marks' shaders and memory and the picture's textures were made",
		app.globe.cams.ready && app.globe.cams.pictures_ready);
	if (cams.lists > 0)
		app_check("cams: a list of cameras arrived, a hundred of them or more, and their marks were written",
			cams.cameras >= 100 && app.globe.cams.written >= 100);
	else if (cams.lists_failed > 0)
		app_check("cams: a list of cameras arrived", false);
	if (cams.watched > 0)
		app_check("cams: a picture arrived of a camera that was watched, and was drawn",
			cams.pictures > 0 && app.feed_frames > 0);

	// And for the buildings, if the camera came low enough to ask for any: tiles fetched or read from the cache,
	// unpacked, made into meshes and put on the GPU. A tile may hold none, as over the sea.
	CityLoaderCounts city;
	city_loader_counts(&city);
	app_log("app: of the buildings, %u tiles from the cache, %u from the network in %u KB, %u failed, %u empty; "
		"%u meshes of %u buildings and %u trees put on the GPU, a part in %.1f ms at most, in %u blocks of %u at most, "
		"%u parts without a block; a mesh made in %.2f s at most; %u buildings left out; at most %u stood in view, "
		"and %u triangles a frame",
		(unsigned)city.from_cache, (unsigned)city.from_network, (unsigned)(city.network_bytes / 1024),
		(unsigned)city.failed, (unsigned)city.empty, (unsigned)app.globe.city.meshes_taken,
		(unsigned)app.globe.city.buildings_taken, (unsigned)app.globe.city.trees_taken,
		(double)app.globe.city.slowest_take_ms,
		(unsigned)app.globe.city.blocks_most, (unsigned)app.globe.city.blocks, (unsigned)app.globe.city.parts_without_room,
		(double)city.slowest_s, (unsigned)city.left_out, (unsigned)app.city_buildings_most,
		(unsigned)app.city_triangles_most);
	app_log("city: %u of those tiles' buildings were made before the land's heights under them were as fine as "
		"the ground's, and may stand in it or over it", (unsigned)city.on_coarse_land);
	if (city.from_cache + city.from_network > city.empty)
		app_check("app: the buildings that arrived reached the globe as meshes and were drawn",
			app.globe.city.meshes_taken > 0 && app.city_triangles_most > 0);

	// And of the network as a whole: the console's runs have had it fall silent for a minute at a time.
	HttpWatch network;
	http_watch(&network);
	// A silence that lasted to the end is counted too.
	const float longest_s = fmaxf(network.longest_seconds, network.quiet_seconds);
	app_log("app: of the network's %u requests %u ended in silence: %u of %u on sockets with a 255 KB buffer and %u "
		"of %u on those with XAM's 63 KB; it went quiet %u times, %.0f s at the longest and %.0f s in all, and of the "
		"watch's %u looks then %u found no way to its server and %u none to the router",
		(unsigned)(network.requests[0] + network.requests[1]), (unsigned)(network.silent[0] + network.silent[1]),
		(unsigned)network.silent[0], (unsigned)network.requests[0], (unsigned)network.silent[1],
		(unsigned)network.requests[1], (unsigned)network.quiets, (double)longest_s,
		(double)(network.total_seconds + network.quiet_seconds), (unsigned)network.looks, (unsigned)network.far_lost,
		(unsigned)network.near_lost);
	app_check("net: no request ended in silence, a connection never made or a transfer that stopped",
		network.silent[0] + network.silent[1] == 0);
	app_check("net: whenever nothing arrived for some seconds, the router and the server could still be reached",
		network.far_lost + network.near_lost == 0);

	XsdkPresentStats stats;
	xsdk_present_stats(&stats);
	app_log("app: %u frames shown in %.1f s, %u vblanks missed", (unsigned)stats.flips, app.seconds,
		(unsigned)stats.missed);
	if (app.sound_on) {
		SoundOutStats heard;
		sound_out_stats(&heard);
		app_log("app: of the sound, the driver took %u frames and had none ready %u times; a car was heard for %.0f s, "
			"through %u changes of gear; a frame's mixing took %u us at the most; the loudest sample was %.2f",
			(unsigned)heard.played, (unsigned)heard.silent, (double)app.sound_seconds, (unsigned)app.motor.changes,
			(unsigned)heard.longest_mix_us, (double)heard.peak);
	}
	sound_out_stop();
	stop_network();
	guard_mark(GUARD_LEAVING);
	shot_finish();
	guard_mark(GUARD_LEAVING);
	xsdk_present_close();
	globe_destroy(&app.globe);
	cloudcast_free(&app.cast);
	cloudcast_wrap_free(&app.cast_wrap);
	cloudcast_cube_free(&app.cast_cube);
	xsdk_text_close();
	status = xsdk_gpu_close();
	if (!NT_SUCCESS(status))
		app_log("app: xsdk_gpu_close failed: 0x%08X", (unsigned)status);
	// The guard's own account: its handler was set at the start; here, that its watch found the frames coming
	// and kept the run's record, which fails when a frame stood, and that memory never ran low.
	guard_stop();
	GuardCounts guard;
	guard_counts(&guard);
	app_log("guard: a frame stood for %u s or more %u times; %u faults outside the app's own code were passed on; "
		"the run's record was written %u times; %u MB of memory were free at the least", (unsigned)GUARD_SAY_SECONDS,
		(unsigned)guard.said, (unsigned)guard.passed_on, (unsigned)guard.beats, (unsigned)guard.lowest_mb);
	app_check("guard: no frame stood for 3 s or more", guard.said == 0);
	if (app.seconds > 12.0)
		app_check("guard: the watch kept the run's record on disk", guard.beats > 0);
	if (guard.lowest_mb != 0)
		app_check("guard: 24 MB of memory or more stayed free", guard.lowest_mb >= 24);
	app_log("app: done");
	app_log_checks();
	return 0;
}
