// The aircraft in the air now, with no xsdk call in it: what two kinds of public server say of them, the list
// kept of both, where each is at a moment, and what is written of one.
//
// The OpenSky Network gives every aircraft its receivers hear, the whole world in one answer of a megabyte of
// JSON, to anybody, 100 times a day. adsb.lol and adsb.fi give those within 250 nautical miles of a place, every
// few seconds, with each one's type and registration. So the world's are a few minutes old and those about the
// place looked at a few seconds, and between two answers each flies on the way it was going.
#ifndef APP_AIRCRAFT_H
#define APP_AIRCRAFT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "camera.h"

enum {
	AIRCRAFT_MAX = 12000,
	// A flight's name has eight letters at the most, a type four, a registration nine.
	AIRCRAFT_CALL_MAX = 9,
	AIRCRAFT_TYPE_MAX = 5,
	AIRCRAFT_MARK_MAX = 10,
	// What kind of thing it says it is, a letter and a digit (an ADS-B emitter category: A3, a large aircraft).
	AIRCRAFT_EMITTER_MAX = 3,
	// What is kept of one for drawing it: its place on the unit sphere, how far that moves a second, how high
	// it is in Earth radii, and when it was there, seconds from the list's own start.
	AIRCRAFT_FIX_FLOATS = 8,
	// A vertex: the place, the move a second, then the height, the moment and which corner of its picture.
	AIRCRAFT_VERTEX_FLOATS = 10,
	// plane.vert takes a mat4 and four vec4, plane.frag two vec4.
	AIRCRAFT_VERTEX_CONSTANTS = 32,
	AIRCRAFT_PIXEL_CONSTANTS = 8,
	// The most a frame is asked the places of, the nearest the frame's middle first.
	AIRCRAFT_SPOTS_MAX = 10,
	AIRCRAFT_TEXT_MAX = 96,
};

// One is believed to fly on as it was for this long after it was last heard, seconds; then it is forgotten.
#define AIRCRAFT_BELIEVED_S 300.0

typedef struct {
	// Its 24-bit address, which is the aircraft's own and not the flight's.
	uint32_t id;
	char call[AIRCRAFT_CALL_MAX];
	char type[AIRCRAFT_TYPE_MAX];
	char mark[AIRCRAFT_MARK_MAX];
	char emitter[AIRCRAFT_EMITTER_MAX];
	// Whether it is on the ground, where none is drawn, and whether a server of the place looked at said so.
	bool ground;
	bool near;
	// Where it was, radians, as a map has it; how high over the sea, metres; how fast over the ground, metres a
	// second; and the way it was going, radians clockwise from north.
	float lat;
	float lon;
	float altitude_m;
	float speed_ms;
	float track;
	// How far it leans, radians, its right wing down over 0, and how fast it climbs, metres a second: only
	// a server of the place looked at says.
	float roll;
	float climb_ms;
	// When it was there, seconds since 1970.
	double seen;
} Aircraft;

// What an aircraft is, as far as which model is drawn for it goes.
typedef enum {
	// An airliner of one aisle with an engine under each wing: an A320, a 737.
	AIRCRAFT_KIND_NARROW,
	// One of two aisles and two engines: a 777, a 787, an A330, an A350.
	AIRCRAFT_KIND_WIDE,
	// One of four engines: a 747, an A380, an A340.
	AIRCRAFT_KIND_FOUR,
	// A jet with its engines at its tail: a CRJ, an ERJ, an MD-80, a 717.
	AIRCRAFT_KIND_REGIONAL,
	// Propellers turned by turbines: an ATR, a Dash 8, a King Air.
	AIRCRAFT_KIND_TURBOPROP,
	// A business jet: a Citation, a Learjet, a Gulfstream.
	AIRCRAFT_KIND_BUSINESS,
	// A light aircraft with a piston engine or two: a Cessna 172, a Piper.
	AIRCRAFT_KIND_LIGHT,
	AIRCRAFT_KIND_HELICOPTER,
	// A fast military jet.
	AIRCRAFT_KIND_FIGHTER,
	AIRCRAFT_KINDS,
} AircraftKind;

// What one is: by its type where that is known (an ICAO designator, "B738"), else by what kind of thing
// it says it is, else by how high and fast it flies. The whole world's answer has neither of the first
// two for most, and most of those are airliners.
AircraftKind aircraft_kind(const Aircraft *one);
// A kind's name, for the log and the screen.
const char *aircraft_kind_name(AircraftKind kind);

// Reads OpenSky's answer for the whole world ("states"). How many aircraft it gave, at the most `room`.
uint32_t aircraft_read_world(const char *text, size_t size_bytes, Aircraft *list, uint32_t room);
// Reads adsb.lol's or adsb.fi's answer for a place ("ac" or "aircraft", readsb's JSON).
uint32_t aircraft_read_near(const char *text, size_t size_bytes, Aircraft *list, uint32_t room);
// Whether a text is such an answer at all: one for a place with nothing in the air has an empty list.
bool aircraft_near_answer(const char *text, size_t size_bytes);

// The list kept: in order of address, each aircraft once.
typedef struct {
	Aircraft list[AIRCRAFT_MAX];
	uint32_t count;
} AircraftTable;

// Takes an answer's aircraft into the list at the moment `now`: one the list has is replaced if the answer's
// word of it is the later, keeping the type and the registration the list knew; one unheard for
// AIRCRAFT_BELIEVED_S is forgotten. `fresh` is put in order, and `scratch` has room for AIRCRAFT_MAX.
void aircraft_merge(AircraftTable *table, Aircraft *fresh, uint32_t count, double now, Aircraft *scratch);

// What is drawn: those of the list in the air, each with its fix, on one of the app's two spheres (earth.h).
typedef struct {
	Aircraft list[AIRCRAFT_MAX];
	float fix[AIRCRAFT_MAX][AIRCRAFT_FIX_FLOATS];
	uint32_t count;
	// The moment the fixes' own count from, seconds since 1970.
	double base;
	bool squashed;
} AircraftShown;

void aircraft_show(const AircraftTable *table, bool squashed, double base, AircraftShown *shown);
// One aircraft's fix.
void aircraft_fix(const Aircraft *one, bool squashed, double base, float fix[AIRCRAFT_FIX_FLOATS]);
// Where a fix has got to `seconds` after the list's start: its place from the Earth's centre, in Earth radii.
void aircraft_place(const float fix[AIRCRAFT_FIX_FLOATS], float seconds, float place[3]);
// A fix as the four corners of its picture.
void aircraft_vertices(const float fix[AIRCRAFT_FIX_FLOATS], float vertices[4 * AIRCRAFT_VERTEX_FLOATS]);
// The indices of `count` pictures, six each.
void aircraft_indices(uint16_t *indices, uint32_t count);

// What plane.vert and plane.frag take for a view, `seconds` after the list's start. One nearer the camera than
// `models_within`, in Earth radii, isn't drawn, as a model of it is (src/hangar.h): 0 draws them all.
void aircraft_vertex_constants(const Camera *camera, float seconds, float width, float height, float models_within,
	float constants[AIRCRAFT_VERTEX_CONSTANTS]);
void aircraft_pixel_constants(float shown, float constants[AIRCRAFT_PIXEL_CONSTANTS]);
// Half the side of an aircraft's picture in a view from a height, pixels, for one that is far off: a view of the
// whole Earth has thousands, so they are small from far out.
float aircraft_least_px(float camera_height);
// Whether the Earth is between a camera and a place, both from its centre in Earth radii.
bool aircraft_hidden(const float eye[3], const float place[3]);

// An aircraft that shows in a frame: which of the list, and where its middle is, pixels from the top left.
typedef struct {
	uint32_t index;
	float x;
	float y;
	// How far it is from the frame's middle, pixels.
	float away;
} AircraftSpot;

// The aircraft that show in a view, those nearest the frame's middle first, at the most `room`.
uint32_t aircraft_spots(const AircraftShown *shown, const Camera *camera, float seconds, float width, float height,
	AircraftSpot *spots, uint32_t room);
// What is written of one: its flight, type and registration, how high and how fast.
void aircraft_describe(const Aircraft *one, char text[AIRCRAFT_TEXT_MAX]);
// The short name written beside one: the flight, else the registration, else its address.
void aircraft_name(const Aircraft *one, char text[AIRCRAFT_TEXT_MAX]);

#endif
