#include "traffic.h"

#include <math.h>
#include <string.h>

#include "vecmath.h"

enum {
	HASH_SLOTS = 8192,
	SPAWN_TRIES = 8,
	SPAWNS_A_STEP = 2,
	TURNS_A_STEP = 8,
	// The line beside a piece is looked for among the lines of this many pieces on.
	LOOK_STEPS = 4,
	// A person's height is asked for every so many frames, each in a frame of their own.
	WALKER_HEIGHT_EVERY = 8,
	// The pieces whose heights are asked for in a frame, at the most.
	HEIGHTS_A_STEP = 3,
};

// The grid's cells, metres, which cover the window and a little past it.
static const float CELL_M = 32.0f;
static const float GRID_HALF_M = 288.0f;
// By the kind of road (minimap.h), a lane to a motorway: how fast it is driven, metres a second; how far from
// its middle line a vehicle keeps; and how many vehicles and people a metre of it has, in a busy hour in a town.
static const float KIND_SPEED[MINIMAP_KINDS] = { 5.0f, 10.5f, 14.5f, 23.0f };
static const float KIND_LANE[MINIMAP_KINDS] = { 1.25f, 1.6f, 1.75f, 1.9f };
static const float KIND_VEHICLES[MINIMAP_KINDS] = { 0.0015f, 0.009f, 0.024f, 0.030f };
static const float KIND_WALKERS[MINIMAP_KINDS] = { 0.006f, 0.014f, 0.020f, 0.0f };
// A footpath is this far past what is surely road; a lane has none, and people walk along its edge, and along
// a street for walking this far either side of its middle.
static const float FOOTPATH_M = 0.9f;
static const float LANE_EDGE_M = 1.1f;
static const float WALKED_STREET_M = 0.9f;
// A vehicle's front wheels are this share of its length before its back ones.
static const float AXLES = 0.58f;
// Through a bend it is pressed sideways by this much at the most, metres a second squared, and it looks
// this far along its way, metres.
static const float SIDEWAYS = 3.2f;
static const float LOOK_M = 130.0f;
// It waits at a crossing for whoever goes first and is there within this long, seconds; for less, once it has
// waited long; and for whoever came from another road and has gone this far over the crossing or less.
static const float GAP_S = 3.4f;
static const float GAP_HURRIED_S = 1.6f;
static const float PATIENCE_S = 8.0f;
static const float ON_CROSSING_M = 9.0f;
// A vehicle gains this much speed a second, sheds this much as a matter of course and this much at need, and
// stops this far behind what is before it, metres.
static const float GAINING = 2.4f;
static const float SLOWING = 2.6f;
static const float SLOWING_HARD = 7.0f;
static const float STAND_M = 2.2f;
// Everything comes and goes in this long; a vehicle that has stood for this long gives up and goes.
static const float FADE_S = 0.9f;
static const float STUCK_S = 30.0f;
// What is this far past the reach is gone at once; new ones appear no nearer than this share of the reach,
// once the first of them stand, and never this near the driven car.
static const float GONE_PAST_M = 40.0f;
static const float APPEAR_SHARE = 0.6f;
static const float APPEAR_OFF_CAR_M = 35.0f;
// A piece's heights are asked for every so many metres along it, and again after this long.
static const float HEIGHT_STEP_M = 9.0f;
static const float HEIGHTS_GOOD_S = 9.0f;
// How many strides a second somebody takes, the slowest and how much more the fastest: two steps a stride, so
// 1.7 to 2.4 steps a second.
static const float STRIDES_A_SECOND = 0.85f;
static const float STRIDES_MORE = 0.35f;

static uint32_t rnd(uint32_t *seed)
{
	*seed = *seed * 1664525u + 1013904223u;
	return *seed >> 8;
}

static float rnd_unit(uint32_t *seed)
{
	return (float)rnd(seed) / 16777216.0f;
}

bool traffic_drives_left(double lat_radians, double lon_radians)
{
	// South, north, west, east, degrees. A box that isn't one of theirs comes before the box it is cut out of.
	static const struct {
		float south, north, west, east;
		bool left;
	} boxes[] = {
		{ -44.5f, -9.5f, 112.0f, 154.5f, true }, // Australia
		{ -48.0f, -33.5f, 165.0f, 179.5f, true }, // New Zealand
		{ -11.8f, -1.0f, 140.8f, 156.0f, true }, // Papua New Guinea
		{ -11.5f, -6.5f, 156.0f, 163.0f, true }, // the Solomon Islands
		{ -20.0f, -15.5f, 176.5f, 180.0f, true }, // Fiji
		{ 49.9f, 50.88f, 1.0f, 1.78f, false }, // France's coast across from Dover
		{ 49.9f, 60.9f, -10.7f, 1.78f, true }, // Britain and Ireland
		{ 41.3f, 45.6f, 139.3f, 146.0f, true }, // Japan, north to south
		{ 34.5f, 41.6f, 135.5f, 142.2f, true },
		{ 30.9f, 35.7f, 129.5f, 136.0f, true },
		{ 24.0f, 30.9f, 122.9f, 131.5f, true },
		{ 22.15f, 22.53f, 113.82f, 114.45f, true }, // Hong Kong
		{ 22.10f, 22.22f, 113.52f, 113.60f, true }, // Macau
		{ 33.0f, 38.5f, 68.1f, 71.0f, false }, // Afghanistan's east
		{ 5.8f, 35.5f, 68.1f, 89.0f, true }, // India, Nepal, Sri Lanka and Pakistan's east
		{ 23.6f, 29.4f, 60.9f, 68.1f, true }, // Pakistan's south-west
		{ 29.4f, 31.3f, 66.3f, 68.1f, true },
		{ 21.5f, 26.8f, 88.0f, 94.2f, true }, // Bangladesh and India's north-east
		{ 26.8f, 29.5f, 88.0f, 97.4f, true },
		{ 12.5f, 20.5f, 97.4f, 101.2f, true }, // Thailand
		{ 14.3f, 17.85f, 101.2f, 105.0f, true },
		{ 5.6f, 12.5f, 98.2f, 102.3f, true },
		{ 1.15f, 6.75f, 99.6f, 104.5f, true }, // Malaysia and Singapore
		{ -11.1f, 6.0f, 95.0f, 141.0f, true }, // Indonesia, Borneo, Timor
		{ 6.0f, 7.4f, 115.0f, 119.3f, true }, // Sabah
		{ -4.5f, -1.05f, 28.8f, 30.87f, false }, // Rwanda and Burundi
		{ -35.0f, -17.4f, 11.7f, 41.0f, true }, // southern Africa
		{ -17.4f, -8.2f, 22.0f, 40.9f, true }, // Zambia, Zimbabwe, Malawi, Mozambique
		{ -11.8f, 4.2f, 29.6f, 41.5f, true }, // Tanzania, Kenya, Uganda
		{ 1.2f, 8.6f, -61.4f, -56.5f, true }, // Guyana
		{ 1.8f, 6.1f, -58.1f, -54.0f, true }, // Suriname
		{ 17.6f, 18.6f, -78.5f, -76.1f, true }, // Jamaica
		{ 23.4f, 27.3f, -79.4f, -74.0f, true }, // the Bahamas
		{ 20.9f, 23.4f, -74.6f, -72.7f, true },
		{ 10.0f, 11.4f, -61.95f, -60.45f, true }, // Trinidad and Tobago
		{ 13.0f, 13.4f, -59.7f, -59.4f, true }, // Barbados
		{ 34.5f, 35.75f, 32.2f, 34.65f, true }, // Cyprus
		{ 35.78f, 36.1f, 14.15f, 14.6f, true }, // Malta
		{ -20.55f, -19.95f, 57.3f, 57.82f, true }, // Mauritius
	};
	const float lat = (float)(lat_radians * 180.0 / (double)APP_PI);
	const float lon = (float)(lon_radians * 180.0 / (double)APP_PI);
	for (uint32_t i = 0; i < sizeof boxes / sizeof boxes[0]; i++)
		if (lat >= boxes[i].south && lat <= boxes[i].north && lon >= boxes[i].west && lon <= boxes[i].east)
			return boxes[i].left;
	return false;
}

float traffic_hour_share(double utc_seconds, double lon_radians)
{
	// The hour by the sun, and how much traffic it has: little by night, the most on the way to work and back.
	static const float hours[] = { 0.0f, 4.5f, 7.5f, 9.0f, 10.0f, 15.5f, 16.5f, 18.5f, 22.0f, 24.0f };
	static const float shares[] = { 0.12f, 0.12f, 1.0f, 1.0f, 0.8f, 0.8f, 1.0f, 1.0f, 0.35f, 0.12f };
	double hour = fmod(utc_seconds / 3600.0 + lon_radians * 12.0 / (double)APP_PI, 24.0);
	if (hour < 0.0)
		hour += 24.0;
	for (uint32_t i = 1; i < sizeof hours / sizeof hours[0]; i++)
		if (hour <= (double)hours[i]) {
			const float share = ((float)hour - hours[i - 1]) / (hours[i] - hours[i - 1]);
			return shares[i - 1] + (shares[i] - shares[i - 1]) * share;
		}
	return shares[0];
}

// The colours cars are, and how many of a hundred are each: white, black, the greys and silver most of them.
static const float COLOURS[TRAFFIC_COLOURS][3] = {
	{ 0.92f, 0.92f, 0.90f }, { 0.86f, 0.87f, 0.86f }, { 0.035f, 0.035f, 0.04f }, { 0.16f, 0.17f, 0.18f },
	{ 0.38f, 0.39f, 0.40f }, { 0.66f, 0.67f, 0.68f }, { 0.56f, 0.58f, 0.61f }, { 0.07f, 0.16f, 0.36f },
	{ 0.50f, 0.04f, 0.04f }, { 0.04f, 0.07f, 0.16f }, { 0.07f, 0.20f, 0.13f }, { 0.62f, 0.56f, 0.44f },
};
static const uint8_t COLOUR_OF_100[TRAFFIC_COLOURS] = { 16, 10, 15, 10, 9, 8, 7, 8, 7, 4, 2, 4 };

void traffic_colour(uint32_t colour, float rgb[3])
{
	memcpy(rgb, COLOURS[colour < TRAFFIC_COLOURS ? colour : 0], sizeof COLOURS[0]);
}

void traffic_create(Traffic *traffic, const TrafficModel *models, uint32_t model_count, uint32_t looks, uint32_t seed)
{
	memset(traffic, 0, sizeof *traffic);
	traffic->model_count = model_count < TRAFFIC_MODELS_MAX ? model_count : TRAFFIC_MODELS_MAX;
	if (traffic->model_count)
		memcpy(traffic->models, models, traffic->model_count * sizeof models[0]);
	traffic->looks = looks ? (looks < TRAFFIC_LOOKS_MAX ? looks : TRAFFIC_LOOKS_MAX) : 1;
	for (uint32_t look = 0; look < TRAFFIC_LOOKS_MAX; look++)
		traffic->strides[look] = TRAFFIC_STRIDE_M;
	traffic->seed = seed | 1u;
	traffic->counted_at = -1e9f;
}

void traffic_set_strides(Traffic *traffic, const float *metres, uint32_t count)
{
	for (uint32_t look = 0; look < count && look < TRAFFIC_LOOKS_MAX; look++)
		traffic->strides[look] = metres[look] > 0.2f ? metres[look] : TRAFFIC_STRIDE_M;
}

void traffic_clear(Traffic *traffic)
{
	for (uint32_t i = 0; i < TRAFFIC_VEHICLES_MAX; i++)
		traffic->vehicles[i].alive = false;
	for (uint32_t i = 0; i < TRAFFIC_WALKERS_MAX; i++)
		traffic->walkers[i].alive = false;
	traffic->filled = false;
	traffic->fill_from = traffic->clock;
}

uint32_t traffic_vehicles(const Traffic *traffic)
{
	uint32_t count = 0;
	for (uint32_t i = 0; i < TRAFFIC_VEHICLES_MAX; i++)
		count += traffic->vehicles[i].alive;
	return count;
}

uint32_t traffic_walkers(const Traffic *traffic)
{
	uint32_t count = 0;
	for (uint32_t i = 0; i < TRAFFIC_WALKERS_MAX; i++)
		count += traffic->walkers[i].alive;
	return count;
}

static uint32_t cell_of(float metres)
{
	const float cell = floorf((metres + GRID_HALF_M) / CELL_M);
	return cell < 0.0f ? 0u : cell > (float)(TRAFFIC_CELLS_ACROSS - 1) ? TRAFFIC_CELLS_ACROSS - 1u : (uint32_t)cell;
}

// The way a piece is gone along, a unit vector east and north.
static void edge_way(const TrafficEdge *edge, bool back, float way[2])
{
	way[0] = back ? -edge->way[0] : edge->way[0];
	way[1] = back ? -edge->way[1] : edge->way[1];
}

// The spot so far along a piece from the end come in at, and so far to the right of its line.
static void edge_spot(const TrafficEdge *edge, bool back, float along, float side, float spot[2])
{
	float way[2];
	edge_way(edge, back, way);
	const float from = back ? edge->length - along : along;
	spot[0] = edge->from[0] + edge->way[0] * from + way[1] * side;
	spot[1] = edge->from[1] + edge->way[1] * from - way[0] * side;
}

// The piece nearest a place, within `reach`: which, how far along it from its start the nearest spot is, and
// how far off. With a way given, only pieces that lie along it or against it, by `least_cos`. TRAFFIC_NONE
// if there is none.
static uint32_t edge_near(const Traffic *traffic, const float at[2], float reach, const float *way, float least_cos,
	uint32_t except, float *along, float *away)
{
	uint32_t found = TRAFFIC_NONE;
	float least = reach;
	const uint32_t west = cell_of(at[0] - reach);
	const uint32_t east = cell_of(at[0] + reach);
	const uint32_t south = cell_of(at[1] - reach);
	const uint32_t north = cell_of(at[1] + reach);
	for (uint32_t row = south; row <= north; row++) {
		for (uint32_t column = west; column <= east; column++) {
			for (uint32_t entry = traffic->cell_first[row * TRAFFIC_CELLS_ACROSS + column]; entry != TRAFFIC_NONE;
				entry = traffic->entry_next[entry]) {
				const uint32_t index = traffic->entry_edge[entry];
				const TrafficEdge *const edge = &traffic->edges[index];
				if (index == except || (way && fabsf(edge->way[0] * way[0] + edge->way[1] * way[1]) < least_cos))
					continue;
				const float east_of = at[0] - edge->from[0];
				const float north_of = at[1] - edge->from[1];
				const float on = fminf(fmaxf(east_of * edge->way[0] + north_of * edge->way[1], 0.0f), edge->length);
				const float off_east = east_of - edge->way[0] * on;
				const float off_north = north_of - edge->way[1] * on;
				const float off = sqrtf(off_east * off_east + off_north * off_north);
				if (off < least) {
					least = off;
					found = index;
					*along = on;
				}
			}
		}
	}
	*away = least;
	return found;
}

float traffic_road_away(const Traffic *traffic, float east, float north, float reach_m, uint32_t *edge)
{
	const float at[2] = { east, north };
	float along = 0.0f;
	float away = reach_m;
	*edge = traffic->known ? edge_near(traffic, at, reach_m, NULL, 0.0f, TRAFFIC_NONE, &along, &away) : TRAFFIC_NONE;
	return away;
}

static float away_of(const float one[2], const float other[2])
{
	return sqrtf((one[0] - other[0]) * (one[0] - other[0]) + (one[1] - other[1]) * (one[1] - other[1]));
}

// How far to the right of a piece's line a vehicle keeps: its side of a road driven both ways, the middle of
// a street driven one way, and one of the two lanes of a greater road driven one way.
static float lane_side(const Traffic *traffic, const TrafficEdge *edge, const TrafficEdge *now, float side_now,
	uint32_t seed)
{
	const float lane = KIND_LANE[edge->kind];
	if (!edge->oneway)
		return traffic->left ? -lane : lane;
	if (edge->kind < MINIMAP_MAIN)
		return 0.0f;
	// One of two lanes: the one it is in, if the road it is on has the two already.
	if (now && now->oneway && now->kind >= MINIMAP_MAIN && side_now != 0.0f)
		return side_now < 0.0f ? -lane : lane;
	return seed & 16u ? lane : -lane;
}

// And a person: beside the road, on the hand they were on, and along the middle part of a street for walking.
static float walked_side(const TrafficEdge *edge, float side_before, float shift)
{
	const float off = (edge->oneway == 3 ? WALKED_STREET_M : edge->kind == MINIMAP_LANE ? LANE_EDGE_M :
		minimap_road_half_m(edge->kind) + FOOTPATH_M) + shift;
	return side_before < 0.0f ? -off : off;
}

// Whether a vehicle may go along a piece that way.
static bool edge_open(const TrafficEdge *edge, bool back)
{
	return edge->oneway == 0 || (edge->oneway != 3 && (edge->oneway == 1) != back);
}

static void step_spot(const Traffic *traffic, const TrafficStep *step, float along, float spot[2])
{
	edge_spot(&traffic->edges[step->edge], step->back, along, step->side, spot);
}

// Where a way's thing is, and which way the way goes there.
static void path_spot(const Traffic *traffic, const TrafficPath *path, float at[2], float way[2])
{
	const TrafficEdge *const edge = &traffic->edges[path->steps[0].edge];
	edge_way(edge, path->steps[0].back, way);
	if (!path->between || path->count < 2) {
		step_spot(traffic, &path->steps[0], path->along, at);
		return;
	}
	float from[2];
	float to[2];
	step_spot(traffic, &path->steps[0], edge->length, from);
	step_spot(traffic, &path->steps[1], path->steps[1].start, to);
	const float length = away_of(from, to);
	const float share = length > 1e-3f ? fminf(path->along / length, 1.0f) : 1.0f;
	at[0] = from[0] + (to[0] - from[0]) * share;
	at[1] = from[1] + (to[1] - from[1]) * share;
	if (length > 0.05f) {
		way[0] = (to[0] - from[0]) / length;
		way[1] = (to[1] - from[1]) / length;
	}
}

// Adds the piece a way goes on to from the end of its last: mostly the one straight on, not back the way it
// came, a vehicle none it may not drive into, a truck no lane, and a person no motorway. Where no piece shares
// the corner, the road may go on in the next tile, whose pieces lie along this one and share no corner with it.
// Where there is none, the way ends.
static void path_more(const Traffic *traffic, TrafficPath *path, uint32_t type, bool walker, float shift,
	uint32_t *seed)
{
	const TrafficStep *const last = &path->steps[path->count - 1];
	const TrafficEdge *const edge = &traffic->edges[last->edge];
	const TrafficNode *const node = &traffic->nodes[edge->node[last->back ? 0 : 1]];
	TrafficStep *const more = &path->steps[path->count];
	float way[2];
	edge_way(edge, last->back, way);
	float weights[TRAFFIC_NODE_EDGES];
	float all = 0.0f;
	for (uint32_t i = 0; i < node->count; i++) {
		const uint32_t index = node->ends[i] >> 1;
		// From a piece's end it is gone along backwards.
		const bool back = node->ends[i] & 1u;
		const TrafficEdge *const other = &traffic->edges[index];
		float way_on[2];
		edge_way(other, back, way_on);
		const float turn = way[0] * way_on[0] + way[1] * way_on[1];
		float weight = 0.12f + fmaxf(turn, 0.0f) * fmaxf(turn, 0.0f);
		if (index == last->edge || turn < -0.6f)
			weight = 0.0f;
		else if (walker)
			weight = other->kind == MINIMAP_HIGHWAY ? 0.0f : weight;
		else if (!edge_open(other, back) || (other->kind == MINIMAP_LANE && type >= TRAFFIC_TRUCK))
			weight = 0.0f;
		else if (other->kind == MINIMAP_LANE && edge->kind != MINIMAP_LANE)
			weight *= 0.08f;
		weights[i] = weight;
		all += weight;
	}
	if (all > 0.0f) {
		float pick = rnd_unit(seed) * all;
		uint32_t chosen = 0;
		for (uint32_t i = 0; i < node->count; i++) {
			if (weights[i] <= 0.0f)
				continue;
			chosen = i;
			pick -= weights[i];
			if (pick <= 0.0f)
				break;
		}
		const TrafficEdge *const other = &traffic->edges[node->ends[chosen] >> 1];
		*more = (TrafficStep){ .edge = (uint16_t)(node->ends[chosen] >> 1), .back = node->ends[chosen] & 1u,
			.side = walker ? walked_side(other, last->side, shift) : lane_side(traffic, other, edge, last->side, *seed) };
		path->count++;
		return;
	}
	path->ends = true;
	if (node->count > 1)
		return;
	float along = 0.0f;
	float away = 0.0f;
	const uint32_t found = edge_near(traffic, node->at, 3.0f, way, 0.8f, last->edge, &along, &away);
	if (found == TRAFFIC_NONE)
		return;
	const TrafficEdge *const other = &traffic->edges[found];
	const bool back = other->way[0] * way[0] + other->way[1] * way[1] < 0.0f;
	const float from = back ? other->length - along : along;
	if (other->length - from < 3.0f || (!walker && !edge_open(other, back)) ||
		(walker && other->kind == MINIMAP_HIGHWAY))
		return;
	*more = (TrafficStep){ .edge = (uint16_t)found, .back = back, .start = from,
		.side = walker ? walked_side(other, last->side, shift) : lane_side(traffic, other, edge, last->side, *seed) };
	path->count++;
	path->ends = false;
}

static void path_fill(const Traffic *traffic, TrafficPath *path, uint32_t type, bool walker, float shift,
	uint32_t *seed)
{
	while (!path->ends && path->count < TRAFFIC_ROUTE)
		path_more(traffic, path, type, walker, shift, seed);
}

// Takes the first pieces off a way, its thing having gone on to the one after them. A vehicle's last crossing
// among their ends is kept.
static void path_shift(const Traffic *traffic, TrafficPath *path, uint32_t by, TrafficCrossing *passed)
{
	for (uint32_t i = 0; passed && i < by; i++) {
		const TrafficStep *const step = &path->steps[i];
		const uint32_t node = traffic->edges[step->edge].node[step->back ? 0 : 1];
		if (traffic->nodes[node].count >= 3)
			*passed = (TrafficCrossing){ .node = (uint16_t)node, .from = step->edge, .to = path->steps[i + 1].edge };
	}
	memmove(path->steps, path->steps + by, (path->count - by) * sizeof path->steps[0]);
	path->count = (uint8_t)(path->count - by);
}

// Moves a way's thing on by so far. False when its way has ended.
static bool path_go(const Traffic *traffic, TrafficPath *path, float distance, uint32_t type, bool walker,
	float shift, uint32_t *seed, TrafficCrossing *passed)
{
	for (uint32_t turns = 0; turns < TURNS_A_STEP; turns++) {
		const TrafficStep *const step = &path->steps[0];
		const TrafficEdge *const edge = &traffic->edges[step->edge];
		if (path->between) {
			float from[2];
			float to[2];
			step_spot(traffic, step, edge->length, from);
			step_spot(traffic, &path->steps[1], path->steps[1].start, to);
			const float length = away_of(from, to);
			if (path->along + distance < length) {
				path->along += distance;
				return true;
			}
			distance -= fmaxf(length - path->along, 0.0f);
			const float start = path->steps[1].start;
			path_shift(traffic, path, 1, passed);
			path->between = false;
			path->along = start;
			path_fill(traffic, path, type, walker, shift, seed);
			continue;
		}
		// Where this piece's line is left: at its end, or sooner, where the line of a piece further on crosses it.
		float leave = edge->length;
		uint32_t onto = 0;
		float onto_along = 0.0f;
		float line[2];
		float way[2];
		step_spot(traffic, step, 0.0f, line);
		edge_way(edge, step->back, way);
		for (uint32_t k = 1; k < path->count && k <= LOOK_STEPS; k++) {
			const TrafficStep *const later = &path->steps[k];
			const TrafficEdge *const other = &traffic->edges[later->edge];
			float other_line[2];
			float other_way[2];
			step_spot(traffic, later, 0.0f, other_line);
			edge_way(other, later->back, other_way);
			const float cross = way[0] * other_way[1] - way[1] * other_way[0];
			if (fabsf(cross) < 0.02f)
				continue;
			const float east = other_line[0] - line[0];
			const float north = other_line[1] - line[1];
			const float on = (east * other_way[1] - north * other_way[0]) / cross;
			const float on_other = (east * way[1] - north * way[0]) / cross;
			if (on >= path->along - 0.01f && on < leave && on_other >= later->start - 0.01f &&
				on_other <= other->length + 0.01f) {
				leave = on;
				onto = k;
				onto_along = fminf(fmaxf(on_other, later->start), other->length);
			}
		}
		if (path->along + distance < leave) {
			path->along += distance;
			return true;
		}
		distance -= fmaxf(leave - path->along, 0.0f);
		if (onto) {
			path_shift(traffic, path, onto, passed);
			path->along = onto_along;
			path_fill(traffic, path, type, walker, shift, seed);
			continue;
		}
		if (path->count < 2) {
			path->along = edge->length;
			return false;
		}
		path->between = true;
		path->along = 0.0f;
	}
	return true;
}

// A piece's heights along it, asked for when something first comes onto it, and again after a while, as the
// ground changes while finer meshes of it arrive. Each is the least of five about its spot, and where a piece
// is long enough what stands up from it over less than three of them is taken off: a tree's crown over the
// road, a parked car. False while the ground there isn't known.
static bool edge_heights(Traffic *traffic, uint32_t index, TrafficGround ground, void *context)
{
	TrafficEdge *const edge = &traffic->edges[index];
	// Where the ground wasn't known it is asked again in a second, not every frame.
	if (traffic->clock - edge->heights_made < (edge->heights ? HEIGHTS_GOOD_S : 1.0f))
		return edge->heights != 0;
	// A few pieces a frame are asked about, as a long one is a hundred places.
	if (traffic->heights_left == 0)
		return edge->heights != 0;
	traffic->heights_left--;
	uint32_t count = (uint32_t)ceilf(edge->length / HEIGHT_STEP_M) + 1u;
	count = count < 2 ? 2 : count > TRAFFIC_HEIGHTS_A_PIECE ? TRAFFIC_HEIGHTS_A_PIECE : count;
	float raw[TRAFFIC_HEIGHTS_A_PIECE];
	static const float about[5][2] = { { 0.0f, 0.0f }, { 1.6f, 0.0f }, { -1.6f, 0.0f }, { 0.0f, 1.2f }, { 0.0f, -1.2f } };
	for (uint32_t i = 0; i < count; i++) {
		const float along = edge->length * (float)i / (float)(count - 1);
		bool any = false;
		float least = 0.0f;
		for (uint32_t k = 0; k < 5; k++) {
			const float on = fminf(fmaxf(along + about[k][0], 0.0f), edge->length);
			const float east = edge->from[0] + edge->way[0] * on + edge->way[1] * about[k][1];
			const float north = edge->from[1] + edge->way[1] * on - edge->way[0] * about[k][1];
			float metres = 0.0f;
			if (!ground(context, east, north, &metres))
				continue;
			least = any ? fminf(least, metres) : metres;
			any = true;
		}
		if (!any) {
			// Asked again in a while, and what it had stays until then.
			edge->heights_made = edge->heights ? traffic->clock - HEIGHTS_GOOD_S * 0.75f : traffic->clock;
			return edge->heights != 0;
		}
		raw[i] = least;
	}
	if (!edge->heights) {
		if (traffic->heights_used + count > TRAFFIC_HEIGHTS) {
			// No room: all are forgotten, and asked for again as they are needed.
			for (uint32_t i = 0; i < traffic->edge_count; i++)
				traffic->edges[i].heights = 0;
			traffic->heights_used = 0;
		}
		edge->heights_at = (uint16_t)traffic->heights_used;
		traffic->heights_used += count;
	}
	float *const heights = traffic->heights + edge->heights_at;
	if (count >= 4) {
		float worn[TRAFFIC_HEIGHTS_A_PIECE];
		for (uint32_t i = 0; i < count; i++)
			worn[i] = fminf(raw[i], fminf(raw[i ? i - 1 : 0], raw[i + 1 < count ? i + 1 : i]));
		for (uint32_t i = 0; i < count; i++)
			heights[i] = fmaxf(worn[i], fmaxf(worn[i ? i - 1 : 0], worn[i + 1 < count ? i + 1 : i]));
	} else {
		memcpy(heights, raw, count * sizeof raw[0]);
	}
	edge->heights = (uint8_t)count;
	edge->heights_made = traffic->clock;
	return true;
}

// The road's height so far along a piece, and how steeply it rises the way gone.
static bool edge_height(const Traffic *traffic, const TrafficEdge *edge, bool back, float along, float *height,
	float *rise)
{
	if (!edge->heights)
		return false;
	const float *const heights = traffic->heights + edge->heights_at;
	const float step = edge->length / (float)(edge->heights - 1);
	const float from = fminf(fmaxf(back ? edge->length - along : along, 0.0f), edge->length) / step;
	uint32_t first = (uint32_t)from;
	first = first > (uint32_t)edge->heights - 2u ? (uint32_t)edge->heights - 2u : first;
	const float share = from - (float)first;
	*height = heights[first] + (heights[first + 1] - heights[first]) * share;
	*rise = (heights[first + 1] - heights[first]) / step * (back ? -1.0f : 1.0f);
	return true;
}

// Which model a new vehicle on a kind of road is: mostly cars; vans, and on the greater roads trucks and buses.
static uint32_t model_for(const Traffic *traffic, uint32_t kind, uint32_t *seed)
{
	static const float of_kind[MINIMAP_KINDS][TRAFFIC_CLASSES] = {
		{ 0.86f, 0.14f, 0.0f, 0.0f }, { 0.85f, 0.10f, 0.03f, 0.02f }, { 0.74f, 0.11f, 0.11f, 0.04f },
		{ 0.70f, 0.10f, 0.17f, 0.03f },
	};
	float pick = rnd_unit(seed);
	uint32_t type = TRAFFIC_CAR;
	for (uint32_t i = 0; i < TRAFFIC_CLASSES; i++) {
		type = i;
		pick -= of_kind[kind][i];
		if (pick <= 0.0f)
			break;
	}
	for (uint32_t tries = 0; tries < 2; tries++) {
		float all = 0.0f;
		for (uint32_t i = 0; i < traffic->model_count; i++)
			all += traffic->models[i].type == type ? traffic->models[i].share : 0.0f;
		if (all > 0.0f) {
			float left = rnd_unit(seed) * all;
			uint32_t chosen = 0;
			for (uint32_t i = 0; i < traffic->model_count; i++) {
				if (traffic->models[i].type != type || traffic->models[i].share <= 0.0f)
					continue;
				chosen = i;
				left -= traffic->models[i].share;
				if (left <= 0.0f)
					break;
			}
			return chosen;
		}
		// None of that class: a car.
		type = TRAFFIC_CAR;
	}
	return 0;
}

static uint32_t colour_for(uint32_t *seed)
{
	uint32_t pick = rnd(seed) % 100u;
	for (uint32_t i = 0; i < TRAFFIC_COLOURS; i++) {
		if (pick < COLOUR_OF_100[i])
			return i;
		pick -= COLOUR_OF_100[i];
	}
	return 0;
}

static const TrafficCrossing NO_CROSSING = { TRAFFIC_NONE, TRAFFIC_NONE, TRAFFIC_NONE, false, 0.0f };

// A place on the roads for something new: a piece by chance, more often a long one and one of a kind that has
// more of them; within the reach, far from the place once the first stand, and off the driven car.
static bool appear_at(Traffic *traffic, const TrafficAbout *about, bool walker, TrafficStep *step, float *along,
	float at[2])
{
	const float *const of_kind = walker ? KIND_WALKERS : KIND_VEHICLES;
	const uint32_t index = rnd(&traffic->seed) % traffic->edge_count;
	const TrafficEdge *const edge = &traffic->edges[index];
	const bool walked = edge->oneway == 3;
	float most = 0.0f;
	for (uint32_t kind = 0; kind < MINIMAP_KINDS; kind++)
		most = fmaxf(most, of_kind[kind]);
	if (edge->length < 6.0f || (walked && !walker) ||
		(!walked && rnd_unit(&traffic->seed) * most >= of_kind[edge->kind]) ||
		rnd_unit(&traffic->seed) * 40.0f > edge->length)
		return false;
	const bool either = walker || edge->oneway == 0;
	*step = (TrafficStep){ .edge = (uint16_t)index, .back = either ? (rnd(&traffic->seed) & 1u) != 0 : edge->oneway == 2 };
	*along = 1.0f + rnd_unit(&traffic->seed) * (edge->length - 2.0f);
	edge_spot(edge, step->back, *along, 0.0f, at);
	const float away = away_of(at, about->at);
	return away <= about->reach_m && !(traffic->filled && away < about->reach_m * APPEAR_SHARE) &&
		!(about->car && away_of(at, about->car_at) < APPEAR_OFF_CAR_M);
}

static void vehicle_appear(Traffic *traffic, const TrafficAbout *about)
{
	uint32_t slot = 0;
	while (slot < TRAFFIC_VEHICLES_MAX && traffic->vehicles[slot].alive)
		slot++;
	if (slot == TRAFFIC_VEHICLES_MAX || traffic->model_count == 0)
		return;
	for (uint32_t tries = 0; tries < SPAWN_TRIES; tries++) {
		TrafficVehicle *const vehicle = &traffic->vehicles[slot];
		TrafficStep step;
		float along = 0.0f;
		float at[2];
		if (!appear_at(traffic, about, false, &step, &along, at))
			continue;
		const TrafficEdge *const edge = &traffic->edges[step.edge];
		uint32_t seed = rnd(&traffic->seed) | 1u;
		const uint32_t model = model_for(traffic, edge->kind, &seed);
		const TrafficModel *const made = &traffic->models[model];
		if (edge->kind == MINIMAP_LANE && made->type >= TRAFFIC_TRUCK)
			continue;
		bool clear = true;
		for (uint32_t i = 0; i < TRAFFIC_VEHICLES_MAX && clear; i++)
			clear = !traffic->vehicles[i].alive || away_of(at, traffic->vehicles[i].at) >
				9.0f + made->length_m + traffic->models[traffic->vehicles[i].model].length_m;
		if (!clear)
			continue;
		memset(vehicle, 0, sizeof *vehicle);
		vehicle->alive = true;
		vehicle->model = (uint8_t)model;
		vehicle->colour = (uint8_t)colour_for(&seed);
		step.side = lane_side(traffic, edge, NULL, 0.0f, seed);
		vehicle->path.steps[0] = step;
		vehicle->path.count = 1;
		vehicle->path.along = along;
		path_fill(traffic, &vehicle->path, made->type, false, 0.0f, &seed);
		float front[2];
		float way[2];
		path_spot(traffic, &vehicle->path, front, way);
		const float axles = AXLES * made->length_m;
		vehicle->rear[0] = front[0] - way[0] * axles;
		vehicle->rear[1] = front[1] - way[1] * axles;
		vehicle->at[0] = front[0] - way[0] * axles * 0.5f;
		vehicle->at[1] = front[1] - way[1] * axles * 0.5f;
		vehicle->heading = atan2f(way[0], way[1]);
		vehicle->wish = 0.84f + 0.26f * rnd_unit(&seed);
		// No faster than it can stop by its piece's end, where a crossing may be.
		vehicle->speed = fminf(KIND_SPEED[edge->kind] * vehicle->wish * 0.7f,
			3.0f + sqrtf(2.0f * SLOWING * (edge->length - along)));
		vehicle->next = NO_CROSSING;
		vehicle->passed = NO_CROSSING;
		vehicle->seed = seed;
		traffic->appeared++;
		return;
	}
}

static void walker_appear(Traffic *traffic, const TrafficAbout *about)
{
	uint32_t slot = 0;
	while (slot < TRAFFIC_WALKERS_MAX && traffic->walkers[slot].alive)
		slot++;
	if (slot == TRAFFIC_WALKERS_MAX)
		return;
	for (uint32_t tries = 0; tries < SPAWN_TRIES; tries++) {
		TrafficWalker *const walker = &traffic->walkers[slot];
		TrafficStep step;
		float along = 0.0f;
		float at[2];
		if (!appear_at(traffic, about, true, &step, &along, at))
			continue;
		uint32_t seed = rnd(&traffic->seed) | 1u;
		memset(walker, 0, sizeof *walker);
		walker->alive = true;
		walker->look = (uint8_t)(rnd(&seed) % traffic->looks);
		// Not all in a line: a little nearer the road or further from it.
		walker->shift = (rnd_unit(&seed) - 0.5f) * 0.9f;
		step.side = walked_side(&traffic->edges[step.edge], seed & 32u ? 1.0f : -1.0f, walker->shift);
		walker->path.steps[0] = step;
		walker->path.count = 1;
		walker->path.along = along;
		path_fill(traffic, &walker->path, TRAFFIC_CAR, true, walker->shift, &seed);
		float way[2];
		path_spot(traffic, &walker->path, walker->at, way);
		walker->heading = atan2f(way[0], way[1]);
		// As fast as their own stride takes them at a pace of their own.
		walker->speed = traffic->strides[walker->look] * (STRIDES_A_SECOND + STRIDES_MORE * rnd_unit(&seed));
		walker->stride = rnd_unit(&seed);
		walker->seed = seed;
		traffic->walkers_appeared++;
		return;
	}
}

// How many vehicles and people the roads within the reach are good for, and how built up the place is: by
// its streets, half a kilometre of which is a road through fields and two and a half a town.
static void count_wanted(Traffic *traffic, const TrafficAbout *about)
{
	float vehicles = 0.0f;
	float walkers = 0.0f;
	float streets = 0.0f;
	for (uint32_t i = 0; i < traffic->edge_count; i++) {
		const TrafficEdge *const edge = &traffic->edges[i];
		float middle[2];
		edge_spot(edge, false, edge->length * 0.5f, 0.0f, middle);
		if (away_of(middle, about->at) > about->reach_m)
			continue;
		// A street for walking has no vehicles, and three times a lane's people.
		vehicles += edge->oneway == 3 ? 0.0f : edge->length * KIND_VEHICLES[edge->kind] * (edge->oneway ? 0.6f : 1.0f);
		walkers += edge->length * KIND_WALKERS[edge->kind] * (edge->oneway == 3 ? 3.0f : 1.0f);
		if (edge->kind == MINIMAP_STREET || edge->kind == MINIMAP_MAIN || edge->oneway == 3)
			streets += edge->length;
	}
	traffic->built = fminf(fmaxf((streets - 500.0f) / 2000.0f, 0.0f), 1.0f);
	traffic->wanted_vehicles = fminf(vehicles * (0.1f + 0.9f * traffic->built) * about->busy,
		(float)TRAFFIC_VEHICLES_MAX);
	// Fewer people than cars are out late.
	traffic->wanted_walkers = fminf(walkers * traffic->built * about->busy * about->busy, (float)TRAFFIC_WALKERS_MAX);
	traffic->counted_at = traffic->clock;
}

// How fast the corner from one piece of a way into the next may be taken: by how tight a bend the two make,
// by how far it turns, slowly into a greater road at a crossing, and slower by a truck.
static float corner_speed(const Traffic *traffic, const TrafficStep *first, const TrafficStep *second, bool heavy,
	bool *turns)
{
	const TrafficEdge *const one = &traffic->edges[first->edge];
	const TrafficEdge *const two = &traffic->edges[second->edge];
	float way[2];
	float way_on[2];
	edge_way(one, first->back, way);
	edge_way(two, second->back, way_on);
	const float turn = fminf(fmaxf(way[0] * way_on[0] + way[1] * way_on[1], -1.0f), 1.0f);
	*turns = turn < 0.7f;
	float speed = 100.0f;
	if (turn < 0.9995f) {
		speed = sqrtf(SIDEWAYS * fminf(one->length, two->length) / acosf(turn));
		speed = fminf(speed, turn > 0.96f ? 100.0f : turn > 0.7f ? 8.0f : turn > 0.3f ? 5.5f : 3.8f);
		speed = fmaxf(speed, 2.8f);
	}
	if (two->kind > one->kind && traffic->nodes[one->node[first->back ? 0 : 1]].count >= 3)
		speed = fminf(speed, 3.0f);
	return heavy ? speed * 0.75f : speed;
}

// What is on a vehicle's way: how fast it may go for the corners and the slower roads ahead, the first
// crossing, which is kept, and how far off its road's end is, or 1000 where that isn't in sight.
static float way_ahead(const Traffic *traffic, TrafficVehicle *vehicle, bool heavy, float *wish)
{
	const TrafficPath *const path = &vehicle->path;
	const TrafficEdge *const edge = &traffic->edges[path->steps[0].edge];
	vehicle->next = NO_CROSSING;
	uint32_t first = 0;
	float away = edge->length - path->along;
	if (path->between && path->count >= 2) {
		// Between two pieces, their corner is being taken: the next is the one after.
		float from[2];
		float to[2];
		step_spot(traffic, &path->steps[0], edge->length, from);
		step_spot(traffic, &path->steps[1], path->steps[1].start, to);
		away = fmaxf(away_of(from, to) - path->along, 0.0f) + traffic->edges[path->steps[1].edge].length -
			path->steps[1].start;
		first = 1;
	}
	for (uint32_t i = first; i + 1 < path->count; i++) {
		if (away > LOOK_M)
			return 1000.0f;
		const TrafficStep *const one = &path->steps[i];
		const TrafficStep *const two = &path->steps[i + 1];
		const TrafficEdge *const onto = &traffic->edges[two->edge];
		bool turns = false;
		const float corner = corner_speed(traffic, one, two, heavy, &turns);
		const float slow = fminf(corner, KIND_SPEED[onto->kind] * vehicle->wish);
		*wish = fminf(*wish, sqrtf(slow * slow + 2.0f * SLOWING * away));
		const uint32_t node = traffic->edges[one->edge].node[one->back ? 0 : 1];
		if (vehicle->next.node == TRAFFIC_NONE && traffic->nodes[node].count >= 3)
			vehicle->next = (TrafficCrossing){ (uint16_t)node, one->edge, two->edge, turns, away };
		away += onto->length - two->start;
	}
	return path->ends ? away : 1000.0f;
}

// How fast a vehicle may come up to the crossing ahead, for the others at it: it stops short of it for one
// that is on it, having come from another road, and for one that comes to it from another road and goes
// first. That is the one on the greater road; of two on roads of a kind, the one that goes straight on; then
// the one that is there sooner. Two that pass one another on one road are in nobody's way.
static float speed_to_crossing(const Traffic *traffic, uint32_t index)
{
	const TrafficVehicle *const vehicle = &traffic->vehicles[index];
	const TrafficCrossing *const next = &vehicle->next;
	if (next->node == TRAFFIC_NONE)
		return 1000.0f;
	// It stops before the widest road there, and a little.
	const TrafficNode *const node = &traffic->nodes[next->node];
	uint32_t widest = 0;
	for (uint32_t i = 0; i < node->count; i++) {
		const uint32_t kind = traffic->edges[node->ends[i] >> 1].kind;
		widest = kind > widest ? kind : widest;
	}
	const float line = minimap_road_half_m(widest) + 2.0f;
	// Past the line it is on the crossing, and goes on.
	if (next->away < line - 1.0f || next->away > 80.0f)
		return 1000.0f;
	const uint32_t kind = traffic->edges[next->from].kind;
	const float sooner = next->away / fmaxf(vehicle->speed, 4.0f);
	const float gap = vehicle->stood > PATIENCE_S ? GAP_HURRIED_S : GAP_S;
	bool wait = false;
	for (uint32_t i = 0; i < TRAFFIC_VEHICLES_MAX && !wait; i++) {
		const TrafficVehicle *const other = &traffic->vehicles[i];
		if (i == index || !other->alive || other->shown < 0.2f)
			continue;
		const TrafficCrossing *const went = &other->passed;
		if (went->node == next->node && went->from != next->from && !(went->from == next->to && went->to == next->from) &&
			went->away < ON_CROSSING_M + traffic->models[other->model].length_m) {
			wait = true;
			continue;
		}
		const TrafficCrossing *const theirs = &other->next;
		if (theirs->node != next->node || theirs->from == next->from ||
			(theirs->from == next->to && theirs->to == next->from))
			continue;
		// Past its own line it is on the crossing, whoever would have gone first.
		if (theirs->away < line - 1.0f) {
			wait = true;
			continue;
		}
		const float their_sooner = theirs->away / fmaxf(other->speed, 4.0f);
		if (their_sooner > gap)
			continue;
		const uint32_t their_kind = traffic->edges[theirs->from].kind;
		if (their_kind != kind)
			wait = their_kind > kind;
		else if (theirs->turns != next->turns)
			wait = next->turns;
		else
			wait = their_sooner < sooner || (their_sooner == sooner && i < index);
	}
	return wait ? sqrtf(2.0f * SLOWING * fmaxf(next->away - line, 0.0f)) : 1000.0f;
}

// How fast a vehicle may go for what is before it: another, or the driven car, in the strip it is about to
// drive over. What comes the other way passes by. Of two that have stood across one another for a while, the
// first of the list goes.
static float speed_behind(const TrafficVehicle *vehicle, uint32_t index, const float way[2], float length_m,
	float width_m, const float other_at[2], float other_heading, float other_speed, float other_length_m,
	float other_width_m, uint32_t other_index)
{
	const float east = other_at[0] - vehicle->at[0];
	const float north = other_at[1] - vehicle->at[1];
	const float ahead = east * way[0] + north * way[1];
	const float look = 9.0f + vehicle->speed * vehicle->speed / (2.0f * SLOWING) + (length_m + other_length_m) * 0.5f;
	if (ahead <= 0.0f || ahead > look)
		return 1000.0f;
	const float aside = fabsf(east * way[1] - north * way[0]);
	const float other_way[2] = { sinf(other_heading), cosf(other_heading) };
	const float facing = way[0] * other_way[0] + way[1] * other_way[1];
	// Seen from the side the other is as wide as it is long.
	const float other_across = other_width_m + (other_length_m - other_width_m) * (1.0f - fabsf(facing));
	if (aside > (width_m + other_across) * 0.5f + 0.35f || facing < -0.3f)
		return 1000.0f;
	if (facing < 0.5f && index < other_index && other_speed < 0.5f && vehicle->stood > 5.0f)
		return 1000.0f;
	const float other_along = other_length_m + (other_width_m - other_length_m) * (1.0f - fabsf(facing));
	const float gap = ahead - (length_m + other_along) * 0.5f;
	const float going = fmaxf(other_speed * facing, 0.0f);
	return gap > STAND_M ? sqrtf(going * going + 2.0f * SLOWING * (gap - STAND_M)) : gap > STAND_M - 0.6f ? going : 0.0f;
}

static void ease_slip(float slip[2], float seconds)
{
	const float kept = expf(-4.0f * seconds);
	slip[0] *= kept;
	slip[1] *= kept;
}

static void vehicle_step(Traffic *traffic, uint32_t index, const TrafficAbout *about, float seconds,
	TrafficGround ground, void *context)
{
	TrafficVehicle *const vehicle = &traffic->vehicles[index];
	const TrafficModel *const model = &traffic->models[vehicle->model];
	TrafficPath *const path = &vehicle->path;
	vehicle->shown = vehicle->leaving ? fmaxf(vehicle->shown - seconds / FADE_S, 0.0f)
		: fminf(vehicle->shown + seconds / FADE_S, 1.0f);
	if ((vehicle->leaving && vehicle->shown <= 0.0f) ||
		away_of(vehicle->at, about->at) > about->reach_m + GONE_PAST_M) {
		vehicle->alive = false;
		traffic->left_count++;
		return;
	}
	const bool heavy = model->type >= TRAFFIC_TRUCK;
	float wish = KIND_SPEED[traffic->edges[path->steps[0].edge].kind] * vehicle->wish * (heavy ? 0.88f : 1.0f);
	// Its road ends: it stops a little short of the end, and is gone.
	const float end = way_ahead(traffic, vehicle, heavy, &wish);
	wish = fminf(wish, sqrtf(2.0f * SLOWING * fmaxf(end - 2.0f, 0.0f)));
	const float way[2] = { sinf(vehicle->heading), cosf(vehicle->heading) };
	float behind = 1000.0f;
	for (uint32_t i = 0; i < TRAFFIC_VEHICLES_MAX; i++) {
		const TrafficVehicle *const other = &traffic->vehicles[i];
		if (i == index || !other->alive || other->shown < 0.2f)
			continue;
		const TrafficModel *const other_model = &traffic->models[other->model];
		behind = fminf(behind, speed_behind(vehicle, index, way, model->length_m, model->width_m, other->at,
			other->heading, other->speed, other_model->length_m, other_model->width_m, i));
	}
	if (about->car)
		behind = fminf(behind, speed_behind(vehicle, TRAFFIC_VEHICLES_MAX, way, model->length_m, model->width_m,
			about->car_at, about->car_heading, fabsf(about->car_speed), 4.6f, 2.0f, 0));
	const float target = fminf(fminf(wish, speed_to_crossing(traffic, index)), behind);
	const float before = vehicle->speed;
	if (target >= vehicle->speed)
		vehicle->speed = fminf(vehicle->speed + GAINING * (heavy ? 0.6f : 1.0f) * seconds, target);
	else
		vehicle->speed = fmaxf(vehicle->speed - (vehicle->speed - target > 1.2f ? SLOWING_HARD : SLOWING * 1.15f) *
			seconds, target);
	vehicle->braking = vehicle->speed < before - 0.02f || (vehicle->speed < 0.2f && target < 0.2f);
	const float went = vehicle->speed * seconds;
	vehicle->rolled += went;
	vehicle->passed.away += went;
	const bool on = path_go(traffic, path, went, model->type, false, 0.0f, &vehicle->seed, &vehicle->passed);
	vehicle->stood = vehicle->speed < 0.2f ? vehicle->stood + seconds : 0.0f;
	if (!on || (end < 3.0f && vehicle->speed < 0.3f) || vehicle->stood > STUCK_S)
		vehicle->leaving = true;
	// Its front wheels are on its way, and its back wheels are drawn after them.
	float front[2];
	float now_way[2];
	path_spot(traffic, path, front, now_way);
	ease_slip(vehicle->slip, seconds);
	front[0] += vehicle->slip[0];
	front[1] += vehicle->slip[1];
	const float axles = AXLES * model->length_m;
	float drawn[2] = { front[0] - vehicle->rear[0], front[1] - vehicle->rear[1] };
	const float far = sqrtf(drawn[0] * drawn[0] + drawn[1] * drawn[1]);
	drawn[0] = far > 1e-3f ? drawn[0] / far : way[0];
	drawn[1] = far > 1e-3f ? drawn[1] / far : way[1];
	vehicle->rear[0] = front[0] - drawn[0] * axles;
	vehicle->rear[1] = front[1] - drawn[1] * axles;
	vehicle->at[0] = front[0] - drawn[0] * axles * 0.5f;
	vehicle->at[1] = front[1] - drawn[1] * axles * 0.5f;
	vehicle->heading = atan2f(drawn[0], drawn[1]);
	vehicle->steer = asinf(fminf(fmaxf(drawn[1] * now_way[0] - drawn[0] * now_way[1], -0.53f), 0.53f));
	// The road's height under its middle, which is behind its front wheels.
	const TrafficEdge *const edge = &traffic->edges[path->steps[0].edge];
	const float under = path->between ? edge->length : fmaxf(path->along - axles * 0.5f, 0.0f);
	float height = 0.0f;
	float rise = 0.0f;
	if (edge_heights(traffic, path->steps[0].edge, ground, context) &&
		edge_height(traffic, edge, path->steps[0].back, under, &height, &rise)) {
		const float ease = vehicle->height_known ? fminf(seconds * 8.0f, 1.0f) : 1.0f;
		vehicle->height += (height - vehicle->height) * ease;
		vehicle->pitch += (atanf(fminf(fmaxf(rise, -0.35f), 0.35f)) - vehicle->pitch) * (vehicle->height_known ?
			fminf(seconds * 5.0f, 1.0f) : 1.0f);
		vehicle->height_known = true;
	}
}

static void walker_step(Traffic *traffic, uint32_t index, const TrafficAbout *about, float seconds, uint32_t frame,
	TrafficGround ground, void *context)
{
	TrafficWalker *const walker = &traffic->walkers[index];
	TrafficPath *const path = &walker->path;
	walker->shown = walker->leaving ? fmaxf(walker->shown - seconds / FADE_S, 0.0f)
		: fminf(walker->shown + seconds / FADE_S, 1.0f);
	if ((walker->leaving && walker->shown <= 0.0f) || away_of(walker->at, about->at) > about->reach_m + GONE_PAST_M) {
		walker->alive = false;
		return;
	}
	const float went = walker->speed * seconds;
	if (!path_go(traffic, path, went, TRAFFIC_CAR, true, walker->shift, &walker->seed, NULL)) {
		// The road's end: back the way they came, on the side of it they were on.
		TrafficStep back = path->steps[0];
		back.back = !back.back;
		back.side = -back.side;
		back.start = 0.0f;
		memset(path, 0, sizeof *path);
		path->steps[0] = back;
		path->count = 1;
		path_fill(traffic, path, TRAFFIC_CAR, true, walker->shift, &walker->seed);
	}
	float at[2];
	float way[2];
	path_spot(traffic, path, at, way);
	ease_slip(walker->slip, seconds);
	walker->at[0] = at[0] + walker->slip[0];
	walker->at[1] = at[1] + walker->slip[1];
	// They turn about over a moment, not at once.
	float turn = atan2f(way[0], way[1]) - walker->heading;
	turn -= 2.0f * APP_PI * floorf(turn / (2.0f * APP_PI) + 0.5f);
	walker->heading += turn * fminf(seconds * 6.0f, 1.0f);
	walker->stride += went / traffic->strides[walker->look];
	walker->stride -= floorf(walker->stride);
	if (walker->height_known && (frame + index) % WALKER_HEIGHT_EVERY != 0)
		return;
	// The road's height beside them, or the ground's where they stand if that is much the same: a kerb's, not
	// a tree's over the footpath or a roof's.
	const TrafficEdge *const edge = &traffic->edges[path->steps[0].edge];
	float road = 0.0f;
	float rise = 0.0f;
	const bool road_known = edge_heights(traffic, path->steps[0].edge, ground, context) &&
		edge_height(traffic, edge, path->steps[0].back, path->between ? edge->length : path->along, &road, &rise);
	float own = 0.0f;
	const bool own_known = ground(context, walker->at[0], walker->at[1], &own);
	if (!road_known && !own_known)
		return;
	const float height = own_known && (!road_known || fabsf(own - road) < 0.45f) ? own : road;
	walker->height += (height - walker->height) * (walker->height_known ? 0.5f : 1.0f);
	walker->height_known = true;
}

void traffic_step(Traffic *traffic, const TrafficAbout *about, float seconds, TrafficGround ground, void *context)
{
	if (!traffic->known || traffic->edge_count == 0)
		return;
	traffic->clock += seconds;
	traffic->heights_left = HEIGHTS_A_STEP;
	// A place far from the last one is a view of somewhere else, where things may stand at once.
	if (!traffic->about_known || away_of(traffic->about_before, about->at) > about->reach_m * 0.5f) {
		traffic->filled = false;
		traffic->fill_from = traffic->clock;
		traffic->counted_at = -1e9f;
	}
	traffic->about_known = true;
	traffic->about_before[0] = about->at[0];
	traffic->about_before[1] = about->at[1];
	if (traffic->clock - traffic->counted_at >= 1.0f)
		count_wanted(traffic, about);
	uint32_t vehicles = traffic_vehicles(traffic);
	uint32_t walkers = traffic_walkers(traffic);
	for (uint32_t i = 0; i < SPAWNS_A_STEP && (float)vehicles + 0.5f < traffic->wanted_vehicles; i++, vehicles++)
		vehicle_appear(traffic, about);
	for (uint32_t i = 0; i < SPAWNS_A_STEP && (float)walkers + 0.5f < traffic->wanted_walkers; i++, walkers++)
		walker_appear(traffic, about);
	if (!traffic->filled && (traffic->clock - traffic->fill_from > 3.0f ||
		((float)traffic_vehicles(traffic) + 0.5f >= traffic->wanted_vehicles &&
		(float)traffic_walkers(traffic) + 0.5f >= traffic->wanted_walkers)))
		traffic->filled = true;
	const uint32_t frame = (uint32_t)(traffic->clock * 60.0f);
	for (uint32_t i = 0; i < TRAFFIC_VEHICLES_MAX; i++)
		if (traffic->vehicles[i].alive)
			vehicle_step(traffic, i, about, seconds, ground, context);
	for (uint32_t i = 0; i < TRAFFIC_WALKERS_MAX; i++)
		if (traffic->walkers[i].alive)
			walker_step(traffic, i, about, seconds, frame, ground, context);
	// More than the hour has: the furthest goes.
	if ((float)traffic_vehicles(traffic) > traffic->wanted_vehicles + 3.0f) {
		uint32_t furthest = TRAFFIC_NONE;
		float most = 0.0f;
		for (uint32_t i = 0; i < TRAFFIC_VEHICLES_MAX; i++) {
			const float away = away_of(traffic->vehicles[i].at, about->at);
			if (traffic->vehicles[i].alive && !traffic->vehicles[i].leaving && away >= most) {
				most = away;
				furthest = i;
			}
		}
		if (furthest != TRAFFIC_NONE)
			traffic->vehicles[furthest].leaving = true;
	}
	if ((float)traffic_walkers(traffic) > traffic->wanted_walkers + 3.0f) {
		for (uint32_t i = 0; i < TRAFFIC_WALKERS_MAX; i++) {
			if (traffic->walkers[i].alive && !traffic->walkers[i].leaving) {
				traffic->walkers[i].leaving = true;
				break;
			}
		}
	}
}

// Which of the corners a place is, added if it is new: pieces of one road in a tile share theirs to the unit.
static uint32_t node_for(Traffic *traffic, const float at[2], uint16_t *slots, int32_t (*keys)[2])
{
	const int32_t key[2] = { (int32_t)lroundf(at[0] * 4.0f), (int32_t)lroundf(at[1] * 4.0f) };
	uint32_t slot = (((uint32_t)key[0] * 73856093u) ^ ((uint32_t)key[1] * 19349663u)) % HASH_SLOTS;
	while (slots[slot] != TRAFFIC_NONE) {
		if (keys[slots[slot]][0] == key[0] && keys[slots[slot]][1] == key[1])
			return slots[slot];
		slot = (slot + 1) % HASH_SLOTS;
	}
	if (traffic->node_count == TRAFFIC_NODES_MAX)
		return TRAFFIC_NONE;
	const uint32_t index = traffic->node_count++;
	slots[slot] = (uint16_t)index;
	keys[index][0] = key[0];
	keys[index][1] = key[1];
	traffic->nodes[index] = (TrafficNode){ .at = { at[0], at[1] } };
	return index;
}

// Puts a thing that was on the old roads on its road in the new ones: its way's place there, which is a
// vehicle's front wheels', and the way it faces. False if it has no road there.
static bool path_again(const Traffic *traffic, TrafficPath *path, const float at[2], const float way[2], float slip[2],
	uint32_t type, bool walker, float shift, uint32_t *seed)
{
	// Its road's line is to its left by as much as it keeps to the right of it.
	const float side_before = path->count ? path->steps[0].side : 0.0f;
	const float line[2] = { at[0] - way[1] * side_before, at[1] + way[0] * side_before };
	float along = 0.0f;
	float away = 0.0f;
	const uint32_t found = edge_near(traffic, line, walker ? 6.0f : 4.0f, way, 0.6f, TRAFFIC_NONE, &along, &away);
	if (found == TRAFFIC_NONE)
		return false;
	const TrafficEdge *const edge = &traffic->edges[found];
	const bool back = edge->way[0] * way[0] + edge->way[1] * way[1] < 0.0f;
	if (!walker && !edge_open(edge, back))
		return false;
	memset(path, 0, sizeof *path);
	path->steps[0] = (TrafficStep){ .edge = (uint16_t)found, .back = back, .side = walker ?
		walked_side(edge, side_before, shift) : lane_side(traffic, edge, edge, side_before, *seed) };
	path->count = 1;
	path->along = back ? edge->length - along : along;
	path_fill(traffic, path, type, walker, shift, seed);
	float now[2];
	float now_way[2];
	path_spot(traffic, path, now, now_way);
	slip[0] = at[0] - now[0];
	slip[1] = at[1] - now[1];
	if (fabsf(slip[0]) + fabsf(slip[1]) > 6.0f) {
		slip[0] = 0.0f;
		slip[1] = 0.0f;
	}
	return true;
}

void traffic_roads(Traffic *traffic, const MinimapWindow *window)
{
	static uint16_t slots[HASH_SLOTS];
	static int32_t keys[TRAFFIC_NODES_MAX][2];
	float moved[2] = { 0.0f, 0.0f };
	const bool had = traffic->known;
	if (had && window->known)
		minimap_place(window, traffic->lat, traffic->lon, &moved[0], &moved[1]);
	traffic->lat = window->lat;
	traffic->lon = window->lon;
	traffic->left = traffic_drives_left(window->lat, window->lon);
	traffic->edge_count = 0;
	traffic->node_count = 0;
	traffic->entry_count = 0;
	traffic->heights_used = 0;
	traffic->counted_at = -1e9f;
	memset(slots, 0xFF, sizeof slots);
	memset(traffic->cell_first, 0xFF, sizeof traffic->cell_first);
	for (uint32_t i = 0; window->known && i < window->road_count && traffic->edge_count < TRAFFIC_EDGES_MAX; i++) {
		const MinimapShown *const piece = &window->roads[i];
		const float east = piece->to[0] - piece->from[0];
		const float north = piece->to[1] - piece->from[1];
		const float length = sqrtf(east * east + north * north);
		if (length < 0.5f)
			continue;
		const uint32_t first = node_for(traffic, piece->from, slots, keys);
		const uint32_t second = node_for(traffic, piece->to, slots, keys);
		if (first == TRAFFIC_NONE || second == TRAFFIC_NONE || first == second)
			continue;
		const uint32_t index = traffic->edge_count++;
		traffic->edges[index] = (TrafficEdge){ .from = { piece->from[0], piece->from[1] },
			.way = { east / length, north / length }, .length = length, .node = { (uint16_t)first, (uint16_t)second },
			.kind = piece->kind < MINIMAP_KINDS ? piece->kind : MINIMAP_STREET, .oneway = piece->oneway,
			.heights_made = -1e9f };
		for (uint32_t end = 0; end < 2; end++) {
			TrafficNode *const node = &traffic->nodes[end ? second : first];
			if (node->count < TRAFFIC_NODE_EDGES)
				node->ends[node->count++] = (uint16_t)(index * 2 + end);
		}
		const uint32_t west = cell_of(fminf(piece->from[0], piece->to[0]));
		const uint32_t east_cell = cell_of(fmaxf(piece->from[0], piece->to[0]));
		const uint32_t south = cell_of(fminf(piece->from[1], piece->to[1]));
		const uint32_t north_cell = cell_of(fmaxf(piece->from[1], piece->to[1]));
		for (uint32_t row = south; row <= north_cell; row++) {
			for (uint32_t column = west; column <= east_cell && traffic->entry_count < TRAFFIC_CELL_ENTRIES; column++) {
				const uint32_t entry = traffic->entry_count++;
				traffic->entry_edge[entry] = (uint16_t)index;
				traffic->entry_next[entry] = traffic->cell_first[row * TRAFFIC_CELLS_ACROSS + column];
				traffic->cell_first[row * TRAFFIC_CELLS_ACROSS + column] = (uint16_t)entry;
			}
		}
	}
	traffic->known = window->known && traffic->edge_count > 0;
	// What was on the old roads: moved over by as far as the window's middle has, and onto its road in these.
	if (!had || !traffic->known || fabsf(moved[0]) + fabsf(moved[1]) > 1500.0f) {
		traffic_clear(traffic);
		traffic->about_known = false;
		return;
	}
	traffic->about_before[0] += moved[0];
	traffic->about_before[1] += moved[1];
	for (uint32_t i = 0; i < TRAFFIC_VEHICLES_MAX; i++) {
		TrafficVehicle *const vehicle = &traffic->vehicles[i];
		if (!vehicle->alive)
			continue;
		const TrafficModel *const model = &traffic->models[vehicle->model];
		const float way[2] = { sinf(vehicle->heading), cosf(vehicle->heading) };
		vehicle->at[0] += moved[0];
		vehicle->at[1] += moved[1];
		vehicle->rear[0] += moved[0];
		vehicle->rear[1] += moved[1];
		// The crossings are numbered anew.
		vehicle->next = NO_CROSSING;
		vehicle->passed = NO_CROSSING;
		const float front[2] = { vehicle->at[0] + way[0] * AXLES * model->length_m * 0.5f,
			vehicle->at[1] + way[1] * AXLES * model->length_m * 0.5f };
		if (!path_again(traffic, &vehicle->path, front, way, vehicle->slip, model->type, false, 0.0f,
			&vehicle->seed)) {
			vehicle->alive = false;
			traffic->lost++;
		}
	}
	for (uint32_t i = 0; i < TRAFFIC_WALKERS_MAX; i++) {
		TrafficWalker *const walker = &traffic->walkers[i];
		if (!walker->alive)
			continue;
		const float way[2] = { sinf(walker->heading), cosf(walker->heading) };
		walker->at[0] += moved[0];
		walker->at[1] += moved[1];
		if (!path_again(traffic, &walker->path, walker->at, way, walker->slip, TRAFFIC_CAR, true, walker->shift,
			&walker->seed))
			walker->alive = false;
	}
}
