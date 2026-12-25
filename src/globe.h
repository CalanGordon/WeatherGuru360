// The globe on the GPU: the Earth's maps as textures, the ground as patches that show satellite tiles as they
// arrive, the stars behind it and the air around it.

#ifndef APP_GLOBE_H
#define APP_GLOBE_H

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#include "atlas.h"
#include "camera.h"
#include "car_draw.h"
#include "aircraft_draw.h"
#include "hangar_draw.h"
#include "cams_draw.h"
#include "roads_draw.h"
#include "street_draw.h"
#include "city_draw.h"
#include "cloudcast.h"
#include "clouds.h"
#include "earth_draw.h"
#include "image.h"
#include "leaves_draw.h"
#include "minimap_draw.h"
#include "terrain.h"
#include "tiles.h"
#include "traffic_draw.h"
#include "weather.h"
#include "xsdk/gpu.h"

enum {
	// The tile textures' memory comes in a few large blocks (xsdk:docs/GUIDE.md, "Allocate few, large blocks").
	GLOBE_TILE_BLOCK_SLOTS = 32,
	GLOBE_TILE_BLOCKS = TILE_SLOTS / GLOBE_TILE_BLOCK_SLOTS,
	// The forecast's colours are one texture: a band of rows for each field, and one to spare.
	GLOBE_RAMP_BANDS = 4,
	GLOBE_RAMP_BAND_ROWS = 8,
	// The clouds are drawn into a frame of their own, a quarter of the screen's pixels, and laid over the ground.
	GLOBE_CLOUDS_WIDTH = 640,
	GLOBE_CLOUDS_HEIGHT = 360,
};

// A field of the forecast as textures: a map for each of its steps.
// A frame's passes, for what the GPU takes over each (Globe.pass_ms): the clouds into their own frame; the
// ground, with the buildings; the leaves about the trees; the car; the clouds laid over; the air and the
// vignette; the lines, the borders and the logos; and the little map.
enum {
	GLOBE_PASS_CLOUDS,
	GLOBE_PASS_GROUND,
	GLOBE_PASS_LEAVES,
	GLOBE_PASS_CAR,
	GLOBE_PASS_OVER,
	GLOBE_PASS_AIR,
	GLOBE_PASS_LINES,
	GLOBE_PASS_MAP,
	GLOBE_PASSES,
};

typedef struct {
	// How many steps the field has, and how many of them are textures so far; it shows once all are.
	uint32_t steps;
	uint32_t ready;
	// The steps in hand belong together under this number (weather.h), and each step's moment.
	uint32_t generation;
	double times[FORECAST_STEPS];
	// The last frame the field was painted over the ground, or 0 if it never was.
	uint32_t shown_at;
} GlobeField;

typedef struct {
	XsdkShader tile_vertex;
	XsdkShader globe_pixel;
	XsdkShader atmo_vertex;
	XsdkShader atmo_pixel;
	XsdkShader star_vertex;
	XsdkShader star_pixel;
	XsdkShader bar_vertex;
	XsdkShader bar_pixel;
	XsdkShader cloud_pixel;
	XsdkShader over_pixel;
	XsdkShader vignette_pixel;
	XsdkShader timeline_pixel;
	XsdkShader panel_pixel;
	XsdkShader feed_pixel;
	XsdkShader line_vertex;
	XsdkShader line_pixel;
	XsdkShader road_vertex;
	XsdkShader road_pixel;
	XsdkTexture day;
	XsdkTexture night;
	// The clouds: the satellites' map on a cube, the noise that gives them billows, and the frame they are drawn
	// into, which is then a texture.
	XsdkTexture cover;
	// The forecast model's clouds of the moment shown, on a smaller cube, twice over: the one written is the
	// one the frames already queued don't read. Which was written last, and whether either has been.
	XsdkTexture cast[2];
	uint32_t cast_at;
	bool has_cast;
	XsdkTexture noise;
	// Its middle value, 0 to 1.
	float noise_middle;
	XsdkTexture clouds_frame;
	XsdkTexture ramp;
	XsdkSamplerState map_sampler;
	XsdkSamplerState tile_sampler;
	XsdkSamplerState ramp_sampler;
	XsdkSamplerState cover_sampler;
	XsdkSamplerState noise_sampler;
	XsdkSamplerState frame_sampler;
	XsdkDepthStencilState depth_on;
	XsdkDepthStencilState depth_off;
	XsdkDepthStencilState depth_read;
	XsdkBlendState blend_add;
	XsdkBlendState blend_over;
	XsdkBlendState blend_cover;
	XsdkBlendState blend_multiply;
	// Each level's patch mesh, then the indices they share.
	volatile uint32_t *tile_meshes;
	volatile uint32_t *star_vertices;
	volatile uint32_t *quad_vertices;
	// The land's relief for the ground's patches (terrain.h): one of no height, then reliefs.slots' own, slot i's the
	// i-th after it; and for each of the frame's patches its relief's slot, or -1 and the one height it is drawn at,
	// in Earth radii, until its relief is made.
	volatile uint32_t *relief_memory;
	ReliefCache reliefs;
	int16_t patch_relief[TILE_PATCHES_MAX];
	float patch_lift[TILE_PATCHES_MAX];
	// Reliefs made since the start, and how many tiles the frame was spared as their land doesn't reach the view.
	uint32_t reliefs_made;
	uint32_t patches_spared;
	uint32_t reliefs_frame;
	// The tiles held as textures: tile_textures[i] is the cache's slot i.
	volatile uint32_t *tile_memory[GLOBE_TILE_BLOCKS];
	XsdkTexture tile_textures[TILE_SLOTS];
	TileCache cache;
	// The forecast: a texture for each step of each field, their memory in one block, and a map that has been
	// painted and waits to become one.
	volatile uint32_t *field_memory;
	XsdkTexture field_textures[FORECAST_FIELDS][FORECAST_STEPS];
	GlobeField fields[FORECAST_FIELDS];
	WeatherMap waiting_map;
	bool map_waiting;
	// What the frame's ground is drawn as, from globe_prepare.
	TilePatch patches[TILE_PATCHES_MAX];
	uint32_t patch_count;
	// How many of the frame's patches show their own tile, and the finest level of the textures on them, 0 while they
	// all show the built-in map.
	uint32_t patches_sharp;
	uint32_t finest_shown;
	// Tiles made into textures since the start, and the seconds that took.
	uint32_t tiles_taken;
	double take_seconds;
	// The borders and the names (atlas.h): the borders as ribbons in GPU memory, with the indices of as many as a
	// draw takes after them. No memory if the atlas built in could not be read, and then neither shows.
	Atlas atlas;
	volatile uint32_t *line_memory;
	// How many ribbons the last frame drew.
	uint32_t ribbons_drawn;
	// The buildings, which show once the camera is within a few kilometres of the ground.
	CityDraw city;
	// A small copy of the day map, for the app's check of what it drew.
	Image day_small;
	// Where in eDRAM the clouds' frame is drawn, past the screen's own frame and its depth, and how many tiles it
	// takes; none if eDRAM has no room for it, and then no clouds are drawn.
	uint32_t clouds_tile;
	uint32_t clouds_tiles;
	// The size of the clouds' frame, pixels: GLOBE_CLOUDS_WIDTH by GLOBE_CLOUDS_HEIGHT, or smaller once the clouds
	// have been timed and found to take the GPU too long at that.
	// Whether the clouds' frame was drawn this frame, and the part of it they were drawn in, its pixels from
	// its top left: from under them, looking down, no ray comes to a cloud and nothing is drawn.
	bool clouds_in_frame;
	uint32_t clouds_part[4];
	// What the GPU took over each pass of the last frame that was timed (GlobeFrame.timed), milliseconds,
	// and when the pass being timed began.
	float pass_ms[GLOBE_PASSES];
	double pass_from;
	uint32_t clouds_width;
	uint32_t clouds_height;
	// How much of the clouds shows, 0 until a clouds map arrives, then rising to 1.
	float cloud_amount;
	bool has_clouds;
	// Google's Photorealistic 3D Tiles, which take the place of the ground's tiles and the buildings when the
	// user's access token for them is on the console: the meshes, whether the last frame drew them, and the
	// logos their terms ask for wherever they show, each a texture once it has arrived.
	bool with_earth;
	bool earth_drawn;
	// Whether the camera is low enough for them: from far out the ground is the globe's own (GLOBE_EARTH_UNDER).
	bool earth_near;
	EarthDraw earth;
	// The car, which the app places and drives (src/car.h): its model on the GPU.
	CarDraw car;
	// The traffic on the roads (traffic_draw.h): the vehicles' models and their pictures on the GPU.
	TrafficDraw traffic;
	// The street's photographs (street_draw.h), which the app makes room for if it has a token for them, and
	// whether this frame draws them in place of the ground.
	StreetDraw street;
	bool street_drawn;
	// The lines of where the street's photographs are (roads_draw.h), made room for with the photographs.
	RoadsDraw roads;
	// The little map of the roads about the car (minimap_draw.h).
	MinimapDraw minimap;
	// The aircraft in the air now (aircraft_draw.h).
	AircraftDraw aircraft;
	// Those of them near the camera, as models (hangar_draw.h).
	HangarDraw hangar;
	// The cameras' marks and the picture of the one watched (cams_draw.h).
	CamsDraw cams;
	// The leaves that lie on the road about the car (leaves_draw.h).
	LeavesDraw fallen;
	XsdkTexture logos[EARTH_LOGOS];
	uint32_t logo_width[EARTH_LOGOS];
	uint32_t logo_height[EARTH_LOGOS];
} Globe;

// A panel of the app's own, drawn over the frame and under its text: a rectangle with rounded corners, in
// pixels from the frame's top left, its corners' radius and its edge's width, and what fills it and what its
// edge is, each 0xAARRGGBB.
typedef struct {
	float x;
	float y;
	float width;
	float height;
	float radius;
	float edge;
	uint32_t fill_argb;
	uint32_t edge_argb;
} GlobePanel;

enum { GLOBE_PANELS_MAX = 24 };

// What one frame shows.
typedef struct {
	// The moment drawn, which puts the sun and the stars where they are then.
	time_t utc;
	// The day map alone, as it is, with no sun, sky, air or tiles: what the check compares with the map.
	bool plain;
	// Whether the GPU is waited for after each pass of this frame, so that `pass_ms` says what each took.
	bool timed;
	// The frame's number, the seconds since the app started, and the frame's size in pixels.
	uint32_t number;
	float seconds;
	float width;
	float height;
	// The forecast's field painted over the ground, or -1 for none, and how much of it shows, 0 to 1.
	int32_t field;
	float field_amount;
	// Where the field's colours are drawn as a bar, in pixels from the frame's top left: x, y, width and height.
	// No bar with no width.
	float legend[4];
	// The panels of the app's own that lie under its text, drawn in this order, or none.
	const GlobePanel *panels;
	uint32_t panel_count;
	// And those drawn after a camera's picture, over it.
	const GlobePanel *panels_over;
	uint32_t panel_over_count;
	// Where the timeline's bar is drawn, as the legend's is, none with no width; the hours it spans and the
	// hours between its marks; and where along it now is, 0 to 1, where the moment shown is, how far either
	// side of now the clouds are the satellites' picture, and 1 if the model's are held for the other hours.
	float timeline[4];
	float timeline_hours[2];
	float timeline_marks[4];
	// The car to draw where it stands, or NULL for none.
	const Car *car;
	// The traffic to draw, or NULL for none: on the street's photographs there is none either way.
	const TrafficFrame *traffic;
	// The leaves that lie on the road about the car, or NULL for none (leaves.h).
	const Leaves *leaves;
	// The roads about the car, or NULL for none, and the window's number: Google's meshes near the car are
	// drawn with them known (earth_draw.h, EarthLook).
	const MinimapWindow *road_map;
	uint32_t road_map_number;
	// Whether the street's photographs are drawn in place of the ground and what stands on it.
	bool street;
	// The view Google's tiles are chosen and asked for by, if not the frame's own: on the street's photographs
	// none of them is drawn, and the ground about the car is kept ready from above for when it leaves them.
	const Camera *earth_camera;
	// The photograph the camera is at or leaving, the one it is on its way to, or NULL, and how far in that is.
	const StreetPhoto *street_from;
	const StreetPhoto *street_to;
	float street_arrived;
	// How much of the lines of where the street's photographs are shows, 0 to 1.
	float roads;
	// How much of the aircraft shows, 0 to 1, and the true moment they are drawn at, seconds since 1970.
	float aircraft;
	double aircraft_now;
	// How much of the cameras' marks shows, 0 to 1; where the picture of the camera watched is drawn, as the
	// legend's bar is, none with no width; and how much of it shows.
	float cams;
	float feed[4];
	float feed_shown;
	// How much of the borders shows, 0 to 1: the app's to turn off.
	float borders;
	// The little map of the roads about the car, or NULL for none: where in the frame it is, and how its
	// window lies in it. Over Google's tiles its ground is those tiles from straight above, and elsewhere
	// it has none: no map of another's is drawn beside Google's (minimap.h).
	const MinimapFrame *map;
	// How much of the clouds shows, 0 to 1: the app's to turn off.
	float clouds;
	// Whether the clouds are the forecast model's of the moment shown (globe_set_cast), and not the satellites'
	// picture, which is of now.
	bool clouds_model;
} GlobeFrame;

// The camera's height, in Earth radii, under which Google's tiles take the place of the globe's own ground,
// and over which they give it back. From far out the globe's own is the better picture: the sea mirrors
// the sun, the night has its cities' lights and the land its relief, none of which a photograph has, and
// Google's from there show nothing more. The day map has a pixel to 10 km, which is a pixel of the screen
// from 9,700 km, so under 5,000 km it is twice too coarse and the tiles are the sharper.
#define GLOBE_EARTH_UNDER 0.80f
#define GLOBE_EARTH_OVER 0.90f

// Loads the shaders, builds the meshes and decodes the maps built into the .xex into textures. The GPU open; drawing
// thread. False, with the reason logged, if anything fails. With Google's tiles, the memory the ground's own tiles
// and the buildings would take is theirs. With the street's photographs, their memory is taken first, so
// that Google's tiles, which take all but a share of what is free, leave that share whole.
bool globe_create(Globe *globe, bool with_earth, bool with_street);
// Once the display's size is known: makes the frame the clouds are drawn into, which lies past the display's own in
// eDRAM. Drawing thread. False if its texture can't be made; where eDRAM has no room for it, true, and no clouds
// are drawn.
bool globe_make_clouds_frame(Globe *globe, uint32_t width, uint32_t height);
// Before a frame is drawn: chooses the patches of ground the camera sees, makes textures of the tiles and of the
// forecast's maps that have arrived, and asks for the tiles still wanted. Drawing thread.
void globe_prepare(Globe *globe, const Camera *camera, const GlobeFrame *frame);
// Draws the frame's clouds into their own frame and makes a texture of it, for globe_draw to lay over the ground.
// Before the frame's own target is set: it sets another, and resolves it. Drawing thread.
void globe_draw_clouds(Globe *globe, const Camera *camera, const GlobeFrame *frame);
// Draws the frame into the target that's set: the stars, the ground and its buildings, or Google's tiles in
// their place once they cover the view and while no field of the forecast shows, the clouds over them, the
// air, then the forecast's bar of colours. Drawing thread. It leaves the depth test off.
void globe_draw(Globe *globe, const Camera *camera, const GlobeFrame *frame);
// Takes the roads the little map draws: the window about the car, as the map's loader made it.
void globe_take_map(Globe *globe, const MinimapWindow *window);
// Takes a new map of the clouds, on a cube. Drawing thread; it waits for the GPU to finish with the old one.
bool globe_set_clouds(Globe *globe, const CloudsCube *clouds);
// Takes the forecast model's clouds of a moment, for the frames that ask for them. Drawing thread; a
// millisecond or two.
void globe_set_cast(Globe *globe, const CloudcastCube *cube);
// What globe_check_clouds found of the clouds drawn from far out.
typedef struct {
	// The latitude and longitude it looked from over, radians.
	float lat;
	float lon;
	// The places looked at where the map is thick with cloud all about, and how many of them the frame covers;
	// those where the map is clear all about, and how many of them the frame leaves clear.
	uint32_t thick;
	uint32_t thick_covered;
	uint32_t clear;
	uint32_t clear_left;
	// The cover in the frame's corner, off the Earth: 0 for none, to 255.
	uint32_t corner;
	// The milliseconds the GPU takes over a frame's clouds from there, and from inside the layer, at the frame's
	// largest size; then the size the frame was left at, the largest that keeps the clouds within what they may
	// take of a frame, and the milliseconds the slower of the two takes at it.
	float far_ms;
	float near_ms;
	uint32_t width;
	uint32_t height;
	float fitted_ms;
} GlobeCloudsCheck;
// Draws the clouds, all of them showing, from far out over a place about which the map has both thick cloud and
// clear sky, and reads their frame back against the map; then times a few frames of them, and makes their frame
// smaller if they take too long. Once, while the frame is at its largest size. Drawing thread,
// between frames: it waits for the GPU several times. False, with the reason logged, if the frame can't be
// drawn or read.
bool globe_check_clouds(Globe *globe, const CloudsCube *clouds, time_t utc, GlobeCloudsCheck *found);
// Whether every step of a field of the forecast is a texture, so the field can be shown, and the moments its steps
// run between.
bool globe_field_ready(const Globe *globe, ForecastField field);
void globe_field_span(const Globe *globe, ForecastField field, double *first, double *last);
// Moves on by seconds: the clouds fade in once they have arrived.
void globe_advance(Globe *globe, float seconds);
void globe_destroy(Globe *globe);

#endif
