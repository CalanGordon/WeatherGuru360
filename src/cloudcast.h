// The clouds of the hours no satellite has a picture of: the forecast model's. NOAA's GFS says, for each degree of
// the Earth and every three hours, how much of the sky low, middle and high cloud covers, and the THREDDS server
// of UCAR's Unidata hands those out as DAP2, as PacIOOS does the forecast's fields (forecast.h), with two
// differences: a request names its times by their numbers, not by their moments, and the times are hours from a
// moment that only the server's text about the data names. The three covers become one map of the kind the
// satellites' picture is made into (clouds.h), the more of it the higher the cloud stands, and the map of a moment
// goes onto a small cube for the shaders that draw the satellites'. No xsdk call in it.

#ifndef APP_CLOUDCAST_H
#define APP_CLOUDCAST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "forecast.h"

enum {
	// Low, middle and high cloud, as the model has them: under 2 km or so, to 6, and over that.
	CLOUDCAST_LAYERS = 3,
	// The steps asked for are the forecast's: from 12 hours before the three hours now is in to 51 after it.
	CLOUDCAST_STEPS = FORECAST_STEPS,
	// A degree apart: from the north pole down, and from the Greenwich meridian east.
	CLOUDCAST_ROWS = 181,
	CLOUDCAST_COLS = 360,
	// The cube a moment's map goes onto: a texel is 0.7 of a degree, a little finer than the model.
	CLOUDCAST_FACES = 6,
	CLOUDCAST_FACE_SIZE = 128,
	CLOUDCAST_FACE_LEVELS = 8,
	// The server keeps a month of times behind it and two weeks ahead, three hours apart.
	CLOUDCAST_TIMES_MAX = 2048,
	CLOUDCAST_URL_MAX = 256,
	CLOUDCAST_WHY_MAX = 128,
};

// What the server is asked: its text about the data, which names the moment its times count from; its times; and
// `steps` of a layer's steps from the time numbered `first`.
void cloudcast_about_url(char url[CLOUDCAST_URL_MAX]);
void cloudcast_times_url(char url[CLOUDCAST_URL_MAX]);
void cloudcast_layer_url(uint32_t layer, uint32_t first, uint32_t steps, char url[CLOUDCAST_URL_MAX]);
// "low", "middle" or "high".
const char *cloudcast_layer_name(uint32_t layer);

// The moment the server's times count their hours from, in seconds since 1970, out of its text about the data.
// False if the text doesn't say.
bool cloudcast_reference(const char *text, size_t size_bytes, double *reference);
// The server's times, in hours from that moment: how many there are, with the first `most` of them in `hours`. 0 if
// the answer isn't one.
uint32_t cloudcast_times(const uint8_t *bytes, size_t size_bytes, double *hours, uint32_t most);
// The number of the server's time that is the moment `start`, in seconds since 1970. False unless that time and
// the `steps` - 1 after it are there, three hours apart.
bool cloudcast_first(
	const double *hours, uint32_t count, double reference, double start, uint32_t steps, uint32_t *first);

// A layer as the server answered: how much of the sky it covers, in hundredths, at each of its steps and places, a
// step after another, each a row after another from the north pole, each from the Greenwich meridian east.
typedef struct {
	uint32_t steps;
	// Each step's moment, in seconds since 1970.
	double times[CLOUDCAST_STEPS];
	uint8_t *percent;
} CloudcastLayer;

// Reads the server's answer for a layer. False, with why and nothing to free, if it isn't a grid of the whole
// Earth a degree apart.
bool cloudcast_layer_parse(CloudcastLayer *layer, double reference, const uint8_t *bytes, size_t size_bytes,
	char why[CLOUDCAST_WHY_MAX]);
void cloudcast_layer_free(CloudcastLayer *layer);

// The model's clouds: a map a step, laid out as a layer is, each place a byte as the satellites' map has them
// once the ground is out of it (clouds.h): CLOUDS_CLEAR of 255 where the sky is clear.
typedef struct {
	uint32_t steps;
	double times[CLOUDCAST_STEPS];
	uint8_t *values;
} Cloudcast;

// A place's value in the map, 0 to 255, by how much of its sky low, middle and high cloud cover, each 0 to 1. The
// satellites' map is of how cold the cloud's top is, so of how high it stands, and thin where the cloud is broken:
// so low cloud alone comes to a low deck, cloud in all three layers to the tallest, and less cover to less.
uint8_t cloudcast_value(float low, float middle, float high);
// The three layers as one map a step. False, with why and nothing to free, unless they are of the same steps.
bool cloudcast_make(Cloudcast *cast, const CloudcastLayer layers[CLOUDCAST_LAYERS], char why[CLOUDCAST_WHY_MAX]);
void cloudcast_free(Cloudcast *cast);
// Whether a moment, in seconds since 1970, is within the steps held.
bool cloudcast_holds(const Cloudcast *cast, double moment);
// The map's value at a moment and a place, radians, 0 to 1: between the two steps about the moment, or at the
// nearest if it is outside them, and between the four places about the place.
float cloudcast_at(const Cloudcast *cast, double moment, float lat, float lon);

// The clouds as a file for the cache, and back: the steps' moments and the maps. cloudcast_pack returns the
// file's size, with its bytes for the caller to free, or 0 without memory.
size_t cloudcast_pack(const Cloudcast *cast, uint8_t **bytes);
bool cloudcast_unpack(Cloudcast *cast, const uint8_t *bytes, size_t size_bytes);

// What turns a map into a cube quickly: for each texel of the cube's finest level, which four places of the map
// are about it and how far between them it is; and room for the map of a moment, with a row and a column to
// spare so the last of each has a next.
typedef struct {
	uint32_t *cell;
	uint8_t *east;
	uint8_t *south;
	uint8_t *moment;
} CloudcastWrap;

// The unit vector a texel of the cube's finest level holds the map's value toward: its middle, but for a
// face's outermost texels, which are of the face's very edge. The console reads no face across into the next,
// so a face stops at its edge texel, and two that meet must hold the same there: with each a half texel
// short of the edge, a third of a degree, a straight line lay across the sky where they met.
void cloudcast_texel_toward(uint32_t face, uint32_t i, uint32_t j, float toward[3]);
// False, with nothing to free, without memory.
bool cloudcast_wrap_make(CloudcastWrap *wrap);
void cloudcast_wrap_free(CloudcastWrap *wrap);

// A moment's map on a cube: levels[i] holds level i's six faces one after another, as CloudsCube's do (clouds.h),
// each CLOUDCAST_FACE_SIZE >> i texels square, a byte a texel.
typedef struct {
	uint8_t *levels[CLOUDCAST_FACE_LEVELS];
} CloudcastCube;

// Room for a cube. False, with nothing to free, without memory.
bool cloudcast_cube_make(CloudcastCube *cube);
void cloudcast_cube_free(CloudcastCube *cube);
// Fills the cube with the map of a moment, between the two steps about it. False, with the cube as it was, if the
// moment is outside the steps held. A few milliseconds of one core.
bool cloudcast_cube_fill(const Cloudcast *cast, CloudcastWrap *wrap, double moment, CloudcastCube *cube);
// The cube's value toward a direction, 0 to 1, from the nearest texel of its finest level.
float cloudcast_cube_at(const CloudcastCube *cube, float x, float y, float z);

#endif
