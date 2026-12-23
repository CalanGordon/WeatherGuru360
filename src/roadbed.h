// The ground a car drives on where the ground is a photographed mesh (earth.h), with no xsdk call in it. Such a
// mesh has everything the aeroplane saw as one skin: the road, and the parked cars, the trees over it, the bus
// shelters and the hedges as lumps on it, and the houses as bigger ones. A car that takes the skin for its ground
// climbs the lumps, tips over them, floats on a tree's crown and is stopped by a parked car.
//
// So about the car there are two maps of heights, a square of cells a metre across. The top is the skin itself,
// which a camera must keep over. The road is the skin with every lump narrower than a house taken off it: what
// is left when each cell takes the least height within a few metres of it, and then the greatest of those within
// the same few metres (an opening, as those who work on pictures call it). A slope stays as it is, a kerb stays a
// kerb and a house's wall a wall where it stands, and a lump narrower than twice those few metres is gone: the
// car drives through the picture of a tree as if under it.
//
// The maps are made over several frames, a few rows of the skin's heights at a time, and a new one takes the old
// one's place when it is whole.
#ifndef APP_ROADBED_H
#define APP_ROADBED_H

#include <stdbool.h>
#include <stdint.h>

enum {
	// Cells across a map and along it.
	ROADBED_CELLS = 80,
	// How many cells either way a lump must be wider than to stay in the road: 4 m, so anything under 9 m wide
	// goes.
	ROADBED_OPEN_CELLS = 4,
};

// A cell's side, metres.
#define ROADBED_CELL_M 1.0
// What a cell has where nobody knows the skin's height.
#define ROADBED_NONE (-1e30f)

// How high the skin stands at a place, a unit vector from the Earth's centre, in metres above the sphere. False
// where nobody knows.
typedef bool (*RoadbedTop)(void *context, const double towards[3], float *metres);

typedef struct {
	// The map's middle, a unit vector from the Earth's centre; east and north along the ground there; and how
	// many metres an Earth radius of the sphere is.
	double centre[3];
	double east[3];
	double north[3];
	double radius_m;
	// Metres above the sphere, a row a step north, ROADBED_NONE where nobody knows.
	float top[ROADBED_CELLS * ROADBED_CELLS];
	float road[ROADBED_CELLS * ROADBED_CELLS];
} RoadbedMap;

typedef struct {
	// Two maps: the one in use, and the one being made.
	RoadbedMap maps[2];
	float scratch[ROADBED_CELLS * ROADBED_CELLS];
	uint32_t used;
	bool ready;
	bool making;
	// How far the making has got: rows of the skin's heights, then the steps of the road.
	uint32_t rows_made;
	uint32_t step;
	// Counts: maps made whole, and of the last one the cells that have a height.
	uint32_t made;
	uint32_t known;
} Roadbed;

// No map: nothing is known until one is made.
void roadbed_clear(Roadbed *bed);
// Starts a map about a place, in place of one being made.
void roadbed_begin(Roadbed *bed, const double towards[3], double radius_m);
// The middle of the map being made, for whoever answers for its heights. False if none is.
bool roadbed_making(const Roadbed *bed, double towards[3]);
// Goes on with the map being made: so many rows of the skin's heights, or one step of the road. True when the map
// is whole, and is the one in use from then.
bool roadbed_work(Roadbed *bed, uint32_t rows, RoadbedTop top, void *context);
// Makes a map about a place at once.
void roadbed_make(Roadbed *bed, const double towards[3], double radius_m, RoadbedTop top, void *context);
// How far a place is from the middle of the map in use, metres along the ground; more than any map reaches if
// there is none.
float roadbed_away(const Roadbed *bed, const double towards[3]);
// How high the road and the skin stand at a place, by the map in use, between the cells about the place. False
// where the map doesn't reach or has no height.
bool roadbed_road(const Roadbed *bed, const double towards[3], float *metres);
bool roadbed_top(const Roadbed *bed, const double towards[3], float *metres);

#endif
