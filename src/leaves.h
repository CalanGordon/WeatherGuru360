// Leaves, with no xsdk call in it: the picture of leaves a tree's crown is drawn with (src/shaders/leaf.frag),
// and the leaves that lie on the road about a car, which the car raises as it passes and its wake carries
// along behind it until they settle (src/leaves_draw.c, src/shaders/litter.vert and litter.frag).
//
// Both are the app's own. The fallen leaves are objects of its own laid over the ground, on Google's tiles as
// on any other, and none is made from the tiles: where a road is comes from OpenStreetMap (minimap.h), and
// how high it is from whoever answers for the car's ground.
#ifndef APP_LEAVES_H
#define APP_LEAVES_H

#include <stdbool.h>
#include <stdint.h>

enum {
	// The picture: a square of so many pixels a side, with so many leaves in it.
	LEAVES_PICTURE_SIDE = 256,
	LEAVES_PICTURE_LEAVES = 130,
	// The most leaves that lie or fly about a car, and how many colours they come in.
	LEAVES_FALLEN = 900,
	LEAVES_SHADES = 8,
	// The map of which squares of the ground have a leaf is this many squares a side, and goes round.
	LEAVES_SQUARES = 128,
	// A leaf as the GPU takes it: four corners of LEAVES_VERTEX_FLOATS floats. A corner is metres east and
	// north of the leaves' middle and up from its height; where in the leaf it is, -1 to 1 along it and
	// across; and the leaf's colour, 0 to LEAVES_SHADES - 1, with a half more for a leaf that lies.
	LEAVES_VERTEX_FLOATS = 6,
};

// The leaves lie within this far of the car, east and north, metres.
#define LEAVES_FIELD_HALF_M 28.0f
// A leaf lies this far over the ground, metres.
#define LEAVES_LIE_OVER_M 0.02f

// Fills the picture, side by side pixels of 0xAARRGGBB, which repeats at its edges, the same every time.
// Alpha is 0 where there is no leaf and from 128 at a leaf's edge to 255 at its rib. The colour is how
// light the leaf is there, 128 for as light as whatever it is drawn on: each leaf a little lighter or
// darker than the next, yellower or bluer, with a lighter rib.
void leaves_picture(uint32_t *argb, uint32_t side);

// How high the ground stands at a place, a unit vector from the Earth's centre, in metres above the sphere.
// With `off_road`, also how far the place is from the nearest road's edge, metres, under 0 on the road, and
// half that road's width. False where nobody knows.
typedef bool (*LeavesGround)(void *context, const double towards[3], float *metres, float *off_road,
	float *half_m);

enum { LEAVES_NOWHERE, LEAVES_LIES, LEAVES_FLIES };

typedef struct {
	// Metres east and north of the leaves' middle, and over the sphere.
	float at[3];
	// Where it first lay, metres east and north of the middle: the square it is the leaf of.
	float home[2];
	// Metres a second east, north and up.
	float speed[3];
	// Which way it lies, radians from east toward north; how far it is tipped about its length; and how fast
	// both change, radians a second.
	float turn;
	float flip;
	float spin;
	// Half its length, metres; the ground under it, metres over the sphere; and how long it has flown.
	float half;
	float ground;
	float aloft;
	uint8_t state;
	uint8_t shade;
} Leaf;

typedef struct {
	bool placed;
	// The leaves' middle, a unit vector from the Earth's centre; east and north along the ground there; how
	// many metres an Earth radius of the sphere is; and the height their own are measured from, metres.
	double centre[3];
	double east[3];
	double north[3];
	double radius_m;
	float base;
	uint32_t random;
	// Which square of the field is next looked at for a leaf to lie in, and which leaf next has its ground
	// asked after; whether any leaf has been given a place yet, and for how many steps more the field
	// fills near the car too.
	uint32_t at_square;
	uint32_t at_ground;
	bool any_placed;
	uint32_t fill_left;
	// The steps so far, and the seconds, which the wind goes by.
	uint32_t steps;
	float seconds;
	Leaf leaf[LEAVES_FALLEN];
	// Which squares of the ground have a leaf: one each at the most, so the leaves lie evenly, and a square
	// whose leaf was blown away has no other until that one is gone.
	uint8_t taken[LEAVES_SQUARES * LEAVES_SQUARES];
	// How many lie and how many fly, and how many the car has raised since the start.
	uint32_t lying;
	uint32_t flying;
	uint32_t raised;
} Leaves;

// What the car is doing: where it is, a unit vector from the Earth's centre; which way it faces, clockwise
// from north; how fast it goes, metres a second, backwards under 0; how high its ground is, metres over the
// sphere; and how many metres an Earth radius of that sphere is.
typedef struct {
	double towards[3];
	float heading;
	float speed;
	float height;
	double radius_m;
} LeavesCar;

// No leaves anywhere.
void leaves_clear(Leaves *leaves);
// Goes on through a frame's time: leaves are given places on the roads about the car, a few a step, more
// along a road's kerbs than down its middle; those the car goes over or close by are raised; those in the
// air are carried by the car's wake, turn over, fall and settle.
void leaves_step(Leaves *leaves, const LeavesCar *car, float seconds, LeavesGround ground, void *context);
// The leaves as the GPU takes them: four corners each. How many leaves.
uint32_t leaves_vertices(const Leaves *leaves, float *vertices);
// Their indices, six a leaf.
void leaves_indices(uint16_t *indices, uint32_t count);

#endif
