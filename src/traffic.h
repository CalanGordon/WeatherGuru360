// The traffic: cars, vans, trucks and buses on the roads about a place, and people on the footpaths beside
// them, with no xsdk call in it. None of it is anybody's data: the roads are OpenStreetMap's, as the little
// map has them (minimap.h), and what goes along them is made up, the same way each time for a seed. A road
// is a line and a kind, so a kind has its lanes: a vehicle keeps to its side of the line, the left where the
// country drives on the left, goes as fast as the road's kind, slows for a corner and for whatever is before
// it, the driven car too, stops behind it, and at a road's end is gone. People keep to either side of a road,
// a little past its edge, and turn back at its end.
//
// Everything is in the metres of the window of roads it was given, east and north of that window's middle. A
// new window moves all of it over, and each thing finds its road again in it.
#ifndef APP_TRAFFIC_H
#define APP_TRAFFIC_H

#include <stdbool.h>
#include <stdint.h>

#include "minimap.h"

enum {
	TRAFFIC_EDGES_MAX = MINIMAP_SHOWN_MAX,
	TRAFFIC_NODES_MAX = 2 * MINIMAP_SHOWN_MAX,
	// The pieces of road that meet at a place: more than these, and the last aren't turned into.
	TRAFFIC_NODE_EDGES = 6,
	TRAFFIC_VEHICLES_MAX = 56,
	TRAFFIC_WALKERS_MAX = 72,
	// The looks a person can have, at the most.
	TRAFFIC_LOOKS_MAX = 256,
	TRAFFIC_MODELS_MAX = 12,
	TRAFFIC_COLOURS = 12,
	// A piece's heights along it, of all the pieces that have been asked about.
	TRAFFIC_HEIGHTS = 12288,
	TRAFFIC_HEIGHTS_A_PIECE = 26,
	// A grid over the window, for finding the pieces near a place.
	TRAFFIC_CELLS_ACROSS = 18,
	TRAFFIC_CELL_ENTRIES = 6 * MINIMAP_SHOWN_MAX,
	// The pieces of road something's way ahead is known by, the one it is on the first.
	TRAFFIC_ROUTE = 8,
	TRAFFIC_NONE = 0xFFFF,
};

// What a model is, which says where it goes and how it is driven.
// A stride of the walker the build makes, both steps of it, as its tool measures it (tools/fleet.c), metres.
#define TRAFFIC_STRIDE_M 1.09f

typedef enum { TRAFFIC_CAR, TRAFFIC_VAN, TRAFFIC_TRUCK, TRAFFIC_BUS, TRAFFIC_CLASSES } TrafficClass;

typedef struct {
	uint8_t type;
	// Whether its paint is one of the traffic's colours, or its own.
	bool painted;
	float length_m;
	float width_m;
	// How many of its class are this one, against the others of the class.
	float share;
} TrafficModel;

typedef struct {
	float from[2];
	// A unit vector from its start to its end, and how long it is, metres.
	float way[2];
	float length;
	uint16_t node[2];
	uint8_t kind;
	// 0: driven both ways; 1: only from its start to its end; 2: only from its end; 3: a street for walking.
	uint8_t oneway;
	// Its heights: where in the list, how many, and when they were asked for; none while `heights` is 0.
	uint16_t heights_at;
	uint8_t heights;
	float heights_made;
} TrafficEdge;

typedef struct {
	float at[2];
	// Each is a piece's number twice over, and 1 more if it is the piece's end that is here.
	uint16_t ends[TRAFFIC_NODE_EDGES];
	uint8_t count;
} TrafficNode;

// A piece of something's way: which, the way along it, how far to the right of the piece's line the way
// keeps, and how far along the piece it is come onto: 0, but for a piece of the next tile's, whose pieces
// share no corner with this tile's and which is come onto where this tile's road ends.
typedef struct {
	uint16_t edge;
	bool back;
	float side;
	float start;
} TrafficStep;

// Where something is on the roads: the pieces its way goes along, and how far along the first it is, from
// the end it came in at. The way is a line beside each piece, left where the line beside a piece further on
// crosses it, which is the inside of a corner; where none does, the outside of one, it goes straight from
// one line's end to the next one's start, and `along` is then how far along that.
typedef struct {
	TrafficStep steps[TRAFFIC_ROUTE];
	uint8_t count;
	bool between;
	float along;
	// Whether the way ends with its last piece, or more are still to be chosen.
	bool ends;
} TrafficPath;

// A crossing on a vehicle's way, a place three roads or more meet: which, the pieces it comes to it on and
// leaves it on, and how far off it is, metres, or how far it has gone since. None: TRAFFIC_NONE.
typedef struct {
	uint16_t node;
	uint16_t from;
	uint16_t to;
	// Whether it turns there, or goes straight on.
	bool turns;
	float away;
} TrafficCrossing;

typedef struct {
	bool alive;
	uint8_t model;
	uint8_t colour;
	TrafficPath path;
	// Metres a second, and what share of a road's speed it likes.
	float speed;
	float wish;
	// Its front wheels keep to its way and its back wheels are drawn after them, as a car's are: where the
	// back ones are, and how far the front ones are turned, radians, to the right over 0.
	float rear[2];
	float steer;
	// The crossing it comes to next, and the one it went over last.
	TrafficCrossing next;
	TrafficCrossing passed;
	// Where it is, metres east and north; which way it faces, clockwise from north; how high the road is
	// under it, metres, once known; and how far its nose is up.
	float at[2];
	float heading;
	float height;
	bool height_known;
	float pitch;
	// How much of it shows, 0 to 1: it comes and goes in a second. Leaving, it goes for good.
	float shown;
	bool leaving;
	// Whether it is braking, for its lights; how long it has stood, seconds; and how far its wheels have
	// rolled, metres.
	bool braking;
	float stood;
	float rolled;
	// What is left of the step from where a new window's roads put it to where it was, which dies away.
	float slip[2];
	uint32_t seed;
} TrafficVehicle;

typedef struct {
	bool alive;
	// Whose clothes: the app has a few.
	uint8_t look;
	TrafficPath path;
	float speed;
	float at[2];
	float heading;
	float height;
	bool height_known;
	float shown;
	bool leaving;
	// How much further from the road than others they keep, metres.
	float shift;
	// How far through a stride, 0 to 1, round and round.
	float stride;
	float slip[2];
	uint32_t seed;
} TrafficWalker;

// What the traffic is about, a frame: a place in the window's metres, and how far from it there is any; how
// much of it there is, 0 to 1, by the hour; whether anything new may appear near the place, which it may
// until the first of it stands; and the driven car, which the traffic keeps off.
typedef struct {
	float at[2];
	float reach_m;
	float busy;
	bool car;
	float car_at[2];
	float car_heading;
	float car_speed;
} TrafficAbout;

// How high the ground is at a place of the window, metres. False where nobody knows.
typedef bool (*TrafficGround)(void *context, float east, float north, float *metres);

typedef struct {
	// Whether it has roads, and the middle of the window they are of, as a map has it.
	bool known;
	double lat;
	double lon;
	// Whether they drive on the left there.
	bool left;
	uint32_t edge_count;
	uint32_t node_count;
	TrafficEdge edges[TRAFFIC_EDGES_MAX];
	TrafficNode nodes[TRAFFIC_NODES_MAX];
	// The pieces by the cell of the grid they cross: a cell's first entry, and each entry's piece and the next.
	uint16_t cell_first[TRAFFIC_CELLS_ACROSS * TRAFFIC_CELLS_ACROSS];
	uint16_t entry_edge[TRAFFIC_CELL_ENTRIES];
	uint16_t entry_next[TRAFFIC_CELL_ENTRIES];
	uint32_t entry_count;
	float heights[TRAFFIC_HEIGHTS];
	uint32_t heights_used;
	// How many more pieces may have their heights asked for this frame.
	uint32_t heights_left;
	TrafficVehicle vehicles[TRAFFIC_VEHICLES_MAX];
	TrafficWalker walkers[TRAFFIC_WALKERS_MAX];
	TrafficModel models[TRAFFIC_MODELS_MAX];
	uint32_t model_count;
	uint32_t looks;
	// How far a stride, both steps of it, takes somebody of each look, metres.
	float strides[TRAFFIC_LOOKS_MAX];
	uint32_t seed;
	// Seconds since it was made; how many vehicles and people the roads about the place are good for; and
	// whether the first of them stand, after which new ones appear only far off.
	float clock;
	float wanted_vehicles;
	float wanted_walkers;
	float counted_at;
	bool filled;
	float fill_from;
	// Where the traffic was about, the frame before: a place far from that starts it anew.
	bool about_known;
	float about_before[2];
	// How built up the place is, 0 to 1, by its streets.
	float built;
	// For the log: vehicles and people that appeared, that left, and vehicles that lost their road to a new window.
	uint32_t appeared;
	uint32_t left_count;
	uint32_t lost;
	uint32_t walkers_appeared;
} Traffic;

// Whether a place's country drives on the left, by boxes about those that do: near a border it may be wrong.
bool traffic_drives_left(double lat, double lon);
// How much traffic an hour has, 0 to 1, by the sun's time at a longitude: `utc_seconds` since midnight.
float traffic_hour_share(double utc_seconds, double lon);
// The paint a vehicle's colour is, as the screen takes it.
void traffic_colour(uint32_t colour, float rgb[3]);

// With the models there are, and how many looks a person can have. Nothing on the roads yet.
void traffic_create(Traffic *traffic, const TrafficModel *models, uint32_t model_count, uint32_t looks, uint32_t seed);
// How far a stride takes somebody of each of the first `count` looks, metres, as the model that is drawn for them
// walks: somebody goes through a stride in that far, or their feet would slide. Until told, TRAFFIC_STRIDE_M.
void traffic_set_strides(Traffic *traffic, const float *metres, uint32_t count);
// Takes a window's roads: a graph of them, and everything that was on the old ones moved to its road in these.
void traffic_roads(Traffic *traffic, const MinimapWindow *window);
// Takes every vehicle and person off.
void traffic_clear(Traffic *traffic);
// A frame's time: new ones appear, each goes on, and those far from the place are gone.
void traffic_step(Traffic *traffic, const TrafficAbout *about, float seconds, TrafficGround ground, void *context);
// How many are on the roads.
uint32_t traffic_vehicles(const Traffic *traffic);
uint32_t traffic_walkers(const Traffic *traffic);
// How far a place is from the middle line of the nearest piece of road, metres, and that piece; `reach_m` and
// TRAFFIC_NONE where none comes within it.
float traffic_road_away(const Traffic *traffic, float east, float north, float reach_m, uint32_t *edge);

#endif
