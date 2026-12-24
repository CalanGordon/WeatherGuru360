#include "leaves.h"

#include <math.h>
#include <string.h>

static const float TURN = 6.2831853f;

// The next of a run of numbers that looks like chance and is the same every time, and a share of 1 from it.
static uint32_t next_random(uint32_t *state)
{
	*state = *state * 1664525u + 1013904223u;
	return *state >> 8;
}

static float share(uint32_t *state)
{
	return (float)(next_random(state) & 0xFFFF) / 65535.0f;
}

static uint32_t byte_of(float value)
{
	return value <= 0.0f ? 0u : value >= 255.0f ? 255u : (uint32_t)value;
}

void leaves_picture(uint32_t *argb, uint32_t side)
{
	// No leaf, and as light as whatever is under it, so a leaf's edge isn't darkened by what is beside it.
	for (uint32_t i = 0; i < side * side; i++)
		argb[i] = 0x00808080u;
	uint32_t random = 0x1EAF5EEDu;
	for (uint32_t leaf = 0; leaf < LEAVES_PICTURE_LEAVES; leaf++) {
		const float middle_x = share(&random) * (float)side;
		const float middle_y = share(&random) * (float)side;
		const float angle = share(&random) * TURN;
		const float half_long = (float)side * (0.045f + 0.03f * share(&random));
		const float half_wide = half_long * (0.42f + 0.16f * share(&random));
		const float light = 0.80f + 0.45f * share(&random);
		const float warm = (share(&random) - 0.5f) * 0.20f;
		const float along_x = cosf(angle);
		const float along_y = sinf(angle);
		const int32_t reach = (int32_t)ceilf(half_long) + 1;
		for (int32_t down = -reach; down <= reach; down++) {
			for (int32_t across = -reach; across <= reach; across++) {
				// Where the pixel is in the leaf: -1 to 1 from its stalk to its tip, and across it.
				const float along = ((float)across * along_x + (float)down * along_y) / half_long;
				const float beside = ((float)down * along_x - (float)across * along_y) / half_wide;
				if (fabsf(along) >= 1.0f)
					continue;
				// A leaf is pointed at both ends and wider toward its stalk.
				const float half = (1.0f - along * along) * (1.0f - 0.3f * along);
				const float inside = half - fabsf(beside);
				if (inside <= 0.0f)
					continue;
				const float deep = fminf(inside / fmaxf(half, 0.05f), 1.0f);
				const float rib = fmaxf(1.0f - fabsf(beside) * 8.0f, 0.0f);
				const float shade = 128.0f * light * (0.82f + 0.18f * deep + 0.16f * rib);
				const uint32_t x = (uint32_t)(((int32_t)middle_x + across + (int32_t)side) % (int32_t)side);
				const uint32_t y = (uint32_t)(((int32_t)middle_y + down + (int32_t)side) % (int32_t)side);
				argb[y * side + x] = byte_of(128.0f + 127.0f * deep) << 24 | byte_of(shade * (1.0f + warm)) << 16 |
					byte_of(shade) << 8 | byte_of(shade * (1.0f - warm * 1.5f));
			}
		}
	}
}

// The car's own measures, metres: how far from its middle its nose and its tail are, and its sides.
static const float CAR_NOSE_M = 2.6f;
static const float CAR_TAIL_M = 2.8f;
static const float CAR_SIDE_M = 1.5f;
// The car raises leaves from this fast, metres a second; and no leaf rises faster than this.
static const float RAISE_SPEED = 1.5f;
static const float RISE_MOST = 4.0f;
// The leaves' middle moves to the car once the car is this far from it, metres.
static const float MIDDLE_MOVES_M = 120.0f;
// The field is so many squares a side, which the leaves' places are looked for among, so many a step: all of
// them every 20 steps. From the first leaf placed the field fills for so many steps more, near the car too;
// after that a new leaf lies this far from the car or further. So many leaves that lie have their ground
// asked after again in a step.
enum { FIELD_SQUARES = 94, SQUARES_A_STEP = 450, FILL_STEPS = 24, GROUNDS_A_STEP = 24 };
static const float NEW_AWAY_M = 20.0f;
// A place has a leaf or hasn't by a square of this side, metres, the same every time; so many of the squares
// along a kerb have one, and a quarter of that down the middle of the road. Leaves lie this far past a
// road's edge too.
static const float PLACE_SQUARE_M = 0.6f;
static const float PLACE_SHARE = 0.30f;
static const float OFF_ROAD_M = 0.8f;
// The longest a leaf flies, seconds, and the breath of wind that moves one now and then: so many a second.
static const float ALOFT_MOST_S = 9.0f;
static const float WIND_LEAVES_A_SECOND = 8.0f;

void leaves_clear(Leaves *leaves)
{
	memset(leaves, 0, sizeof *leaves);
	leaves->random = 0xFA11EAF5u;
}

// Where a place is from the leaves' middle, metres east and north.
static void where(const Leaves *leaves, const double towards[3], float at[2])
{
	double east = 0.0;
	double north = 0.0;
	for (uint32_t axis = 0; axis < 3; axis++) {
		const double step = towards[axis] - leaves->centre[axis];
		east += step * leaves->east[axis];
		north += step * leaves->north[axis];
	}
	at[0] = (float)(east * leaves->radius_m);
	at[1] = (float)(north * leaves->radius_m);
}

// And back: the unit vector to a spot so far east and north of the middle.
static void towards_of(const Leaves *leaves, const float at[2], double towards[3])
{
	double length_squared = 0.0;
	for (uint32_t axis = 0; axis < 3; axis++) {
		towards[axis] = leaves->centre[axis] + (leaves->east[axis] * (double)at[0] +
			leaves->north[axis] * (double)at[1]) / leaves->radius_m;
		length_squared += towards[axis] * towards[axis];
	}
	const double length = sqrt(length_squared);
	for (uint32_t axis = 0; axis < 3; axis++)
		towards[axis] /= length;
}

// Whether a square of the ground has a leaf: a share of 1 that is the same every time for the square.
static float square_share(int32_t x, int32_t y)
{
	uint32_t mixed = (uint32_t)x * 0x9E3779B1u ^ (uint32_t)y * 0x85EBCA77u;
	mixed ^= mixed >> 15;
	mixed *= 0x2C1B3C6Du;
	mixed ^= mixed >> 12;
	return (float)(mixed & 0xFFFF) / 65535.0f;
}

// Which square a spot is in, and where the map of squares taken has it. The map goes round: it is wider
// than the field, so no two squares of the field share a place in it.
static int32_t square_of(float metres)
{
	return (int32_t)floorf(metres / PLACE_SQUARE_M);
}

static uint8_t *taken_at(Leaves *leaves, int32_t x, int32_t y)
{
	return &leaves->taken[((uint32_t)y & (LEAVES_SQUARES - 1)) * LEAVES_SQUARES + ((uint32_t)x & (LEAVES_SQUARES - 1))];
}

// A leaf is no more, and its square is free again.
static void leaf_gone(Leaves *leaves, Leaf *leaf)
{
	*taken_at(leaves, square_of(leaf->home[0]), square_of(leaf->home[1])) = 0;
	leaf->state = LEAVES_NOWHERE;
}

// Puts the leaves' middle at the car. The leaves there are keep their places on the ground.
static void set_middle(Leaves *leaves, const LeavesCar *car)
{
	const bool kept = leaves->placed && leaves->radius_m == car->radius_m;
	float moved[2] = { 0.0f, 0.0f };
	if (kept)
		where(leaves, car->towards, moved);
	memset(leaves->taken, 0, sizeof leaves->taken);
	for (uint32_t i = 0; i < LEAVES_FALLEN; i++) {
		Leaf *const leaf = &leaves->leaf[i];
		if (!kept)
			leaf->state = LEAVES_NOWHERE;
		if (leaf->state == LEAVES_NOWHERE)
			continue;
		for (uint32_t axis = 0; axis < 2; axis++) {
			leaf->at[axis] -= moved[axis];
			leaf->home[axis] -= moved[axis];
		}
		*taken_at(leaves, square_of(leaf->home[0]), square_of(leaf->home[1])) = 1;
	}
	if (!kept) {
		leaves->fill_left = 0;
		leaves->any_placed = false;
	}
	memcpy(leaves->centre, car->towards, sizeof leaves->centre);
	// East along the ground, and north, which is up across east.
	const double level = sqrt(car->towards[0] * car->towards[0] + car->towards[2] * car->towards[2]);
	leaves->east[0] = level > 1e-9 ? car->towards[2] / level : 1.0;
	leaves->east[1] = 0.0;
	leaves->east[2] = level > 1e-9 ? -car->towards[0] / level : 0.0;
	leaves->north[0] = car->towards[1] * leaves->east[2] - car->towards[2] * leaves->east[1];
	leaves->north[1] = car->towards[2] * leaves->east[0] - car->towards[0] * leaves->east[2];
	leaves->north[2] = car->towards[0] * leaves->east[1] - car->towards[1] * leaves->east[0];
	leaves->radius_m = car->radius_m;
	leaves->base = car->height;
	leaves->placed = true;
}

// Goes on through the squares of the field about the car, so many a step, and gives each that is to have a
// leaf and has none its leaf: a square that the sums say has one, on a road or just off it, more of them
// along the kerb than down the road's middle. Once the field has first filled, only out of the car's sight
// of what is near, so that none appears beside it and what it blew away stays away.
static void place_leaves(Leaves *leaves, const float car_at[2], LeavesGround ground, void *context)
{
	const bool filling = !leaves->any_placed || leaves->fill_left > 0;
	leaves->fill_left -= leaves->fill_left > 0;
	const int32_t car_square[2] = { square_of(car_at[0]), square_of(car_at[1]) };
	uint32_t free_at = 0;
	for (uint32_t swept = 0; swept < SQUARES_A_STEP; swept++) {
		const int32_t x = car_square[0] + (int32_t)(leaves->at_square % FIELD_SQUARES) - FIELD_SQUARES / 2;
		const int32_t y = car_square[1] + (int32_t)(leaves->at_square / FIELD_SQUARES) - FIELD_SQUARES / 2;
		leaves->at_square = (leaves->at_square + 1) % (FIELD_SQUARES * FIELD_SQUARES);
		const float has = square_share(x, y);
		if (has >= PLACE_SHARE || *taken_at(leaves, x, y))
			continue;
		const float spot[2] = { ((float)x + 0.1f + 0.8f * share(&leaves->random)) * PLACE_SQUARE_M,
			((float)y + 0.1f + 0.8f * share(&leaves->random)) * PLACE_SQUARE_M };
		if (!filling && hypotf(spot[0] - car_at[0], spot[1] - car_at[1]) < NEW_AWAY_M)
			continue;
		// A leaf to give it, if any is left.
		while (free_at < LEAVES_FALLEN && leaves->leaf[free_at].state != LEAVES_NOWHERE)
			free_at++;
		if (free_at == LEAVES_FALLEN)
			return;
		double towards[3];
		towards_of(leaves, spot, towards);
		float metres = 0.0f;
		float off_road = 0.0f;
		float half_m = 0.0f;
		if (!ground(context, towards, &metres, &off_road, &half_m) || off_road > OFF_ROAD_M)
			continue;
		// All of the squares that have one along the kerb, a quarter of them down the road's middle.
		const float in = off_road >= 0.0f || half_m <= 0.0f ? 0.0f : fminf(-off_road / half_m, 1.0f);
		if (has >= PLACE_SHARE * (1.0f - 0.75f * in))
			continue;
		leaves->leaf[free_at] = (Leaf){
			.at = { spot[0], spot[1], metres + LEAVES_LIE_OVER_M },
			.home = { spot[0], spot[1] },
			.turn = share(&leaves->random) * TURN,
			.half = 0.08f + 0.05f * share(&leaves->random),
			.ground = metres,
			.state = LEAVES_LIES,
			.shade = (uint8_t)(next_random(&leaves->random) % LEAVES_SHADES),
		};
		*taken_at(leaves, x, y) = 1;
		if (!leaves->any_placed) {
			leaves->any_placed = true;
			leaves->fill_left = FILL_STEPS;
		}
	}
}

void leaves_step(Leaves *leaves, const LeavesCar *car, float seconds, LeavesGround ground, void *context)
{
	seconds = seconds < 0.0f ? 0.0f : seconds > 0.1f ? 0.1f : seconds;
	float car_at[2] = { 0.0f, 0.0f };
	if (leaves->placed)
		where(leaves, car->towards, car_at);
	if (!leaves->placed || leaves->radius_m != car->radius_m ||
		hypotf(car_at[0], car_at[1]) > MIDDLE_MOVES_M) {
		set_middle(leaves, car);
		car_at[0] = 0.0f;
		car_at[1] = 0.0f;
	}
	leaves->seconds += seconds;
	leaves->steps++;

	// The way the car goes and its left, east and north; and how fast, whichever way.
	const float way = car->speed < 0.0f ? -1.0f : 1.0f;
	const float forward[2] = { sinf(car->heading) * way, cosf(car->heading) * way };
	const float left[2] = { -forward[1], forward[0] };
	const float fast = fabsf(car->speed);
	leaves->lying = 0;
	leaves->flying = 0;
	for (uint32_t i = 0; i < LEAVES_FALLEN; i++) {
		Leaf *const leaf = &leaves->leaf[i];
		if (leaf->state == LEAVES_NOWHERE)
			continue;
		const float off[2] = { leaf->at[0] - car_at[0], leaf->at[1] - car_at[1] };
		if (fabsf(off[0]) > LEAVES_FIELD_HALF_M || fabsf(off[1]) > LEAVES_FIELD_HALF_M) {
			leaf_gone(leaves, leaf);
			continue;
		}
		// Where the leaf is from the car: ahead of its middle, and to its left.
		const float ahead = off[0] * forward[0] + off[1] * forward[1];
		const float side = off[0] * left[0] + off[1] * left[1];
		if (leaf->state == LEAVES_LIES) {
			leaves->lying++;
			if (fast < RAISE_SPEED)
				continue;
			// Under the car and at its wheels every leaf is raised; behind it, where its wake comes down, and
			// beside it, where the air it pushes aside goes, some are, more the faster it goes.
			float lift = 0.0f;
			if (fabsf(side) < CAR_SIDE_M && ahead > -CAR_TAIL_M && ahead < CAR_NOSE_M)
				lift = 1.0f;
			else if (fabsf(side) < 2.6f && ahead > -9.0f && ahead <= -CAR_TAIL_M)
				lift = share(&leaves->random) < seconds * fast * 0.12f ? 0.6f : 0.0f;
			else if (fabsf(side) < 3.0f && ahead > -CAR_TAIL_M && ahead < CAR_NOSE_M)
				lift = share(&leaves->random) < seconds * fast * 0.08f ? 0.4f : 0.0f;
			if (lift <= 0.0f)
				continue;
			const float along = fast * (0.18f + 0.30f * share(&leaves->random)) * lift;
			const float across = (side < 0.0f ? -1.0f : 1.0f) * (0.6f + fast * 0.09f * share(&leaves->random)) * lift +
				(share(&leaves->random) - 0.5f) * 1.2f;
			leaf->speed[0] = forward[0] * along + left[0] * across;
			leaf->speed[1] = forward[1] * along + left[1] * across;
			leaf->speed[2] = fminf((0.7f + fast * (0.035f + 0.05f * share(&leaves->random))) * lift, RISE_MOST);
			leaf->spin = (share(&leaves->random) - 0.5f) * 18.0f;
			leaf->aloft = 0.0f;
			leaf->state = LEAVES_FLIES;
			leaves->lying--;
			leaves->flying++;
			leaves->raised++;
			continue;
		}
		leaves->flying++;
		leaf->aloft += seconds;
		// The air about the leaf. Behind the car the air goes along with it, less the further behind and
		// beside, rolls outwards over the road and rises a little; elsewhere there is a breath of wind.
		float air[3] = { 0.35f * sinf(leaves->seconds * 0.7f), 0.2f, 0.0f };
		if (fast >= RAISE_SPEED && fabsf(side) < 3.5f && ahead < CAR_NOSE_M && ahead > -16.0f) {
			const float behind = ahead < -CAR_TAIL_M ? expf((ahead + CAR_TAIL_M) / 6.0f) : 1.0f;
			const float beside = 1.0f - fabsf(side) / 3.5f;
			const float drag = fast * 0.5f * behind * beside;
			const float roll = fast * 0.10f * behind * beside * sinf(leaf->flip * 0.5f + ahead * 0.9f);
			air[0] = forward[0] * drag + left[0] * roll;
			air[1] = forward[1] * drag + left[1] * roll;
			air[2] = fast * 0.08f * behind * beside;
		}
		// A leaf takes the air's speed in a third of a second, flutters across its way as it turns over,
		// and falls at under a metre a second through still air.
		const float take = fminf(seconds * 3.0f, 1.0f);
		const float flutter = 4.0f * seconds;
		leaf->speed[0] += (air[0] - leaf->speed[0]) * take + cosf(leaf->flip * 0.7f + leaf->turn) * flutter;
		leaf->speed[1] += (air[1] - leaf->speed[1]) * take + sinf(leaf->flip * 0.7f + leaf->turn) * flutter;
		leaf->speed[2] += ((air[2] - leaf->speed[2]) * 2.2f - 9.81f * 0.20f) * seconds;
		const float before[2] = { leaf->at[0], leaf->at[1] };
		for (uint32_t axis = 0; axis < 3; axis++)
			leaf->at[axis] += leaf->speed[axis] * seconds;
		leaf->flip += leaf->spin * seconds;
		leaf->turn += leaf->spin * 0.3f * seconds;
		// The ground where it has got to. A step up higher than the leaf is a wall, which it falls back from.
		double towards[3];
		towards_of(leaves, leaf->at, towards);
		float metres = 0.0f;
		if (ground(context, towards, &metres, NULL, NULL)) {
			if (metres > leaf->at[2] + 0.5f && metres > leaf->ground + 0.5f) {
				leaf->at[0] = before[0];
				leaf->at[1] = before[1];
				leaf->speed[0] *= -0.25f;
				leaf->speed[1] *= -0.25f;
			} else {
				leaf->ground = metres;
			}
		}
		const float lies_at = leaf->ground + LEAVES_LIE_OVER_M;
		if (leaf->at[2] > lies_at && leaf->aloft < ALOFT_MOST_S)
			continue;
		leaf->at[2] = lies_at;
		const float run = hypotf(leaf->speed[0], leaf->speed[1]);
		if (leaf->speed[2] <= 0.0f && run > 1.8f && leaf->aloft < ALOFT_MOST_S * 0.7f) {
			// Still going along: it skips over the road and is slower for it.
			leaf->speed[0] *= 0.6f;
			leaf->speed[1] *= 0.6f;
			leaf->speed[2] = run * 0.18f * (0.5f + share(&leaves->random));
			leaf->spin *= 0.8f;
		} else if (leaf->speed[2] <= 0.0f || leaf->aloft >= ALOFT_MOST_S) {
			memset(leaf->speed, 0, sizeof leaf->speed);
			leaf->flip = 0.0f;
			leaf->spin = 0.0f;
			leaf->state = LEAVES_LIES;
		}
	}

	place_leaves(leaves, car_at, ground, context);
	// The ground under those that lie changes as finer ground arrives: a few are asked after each step.
	for (uint32_t asked = 0; asked < GROUNDS_A_STEP; asked++) {
		Leaf *const leaf = &leaves->leaf[leaves->at_ground];
		leaves->at_ground = (leaves->at_ground + 1) % LEAVES_FALLEN;
		if (leaf->state != LEAVES_LIES)
			continue;
		double towards[3];
		towards_of(leaves, leaf->at, towards);
		float metres = 0.0f;
		if (ground(context, towards, &metres, NULL, NULL)) {
			leaf->ground = metres;
			leaf->at[2] = metres + LEAVES_LIE_OVER_M;
		}
	}
	// And a breath of wind moves one now and then, a hop along the road.
	if (share(&leaves->random) < seconds * WIND_LEAVES_A_SECOND) {
		Leaf *const leaf = &leaves->leaf[next_random(&leaves->random) % LEAVES_FALLEN];
		if (leaf->state == LEAVES_LIES) {
			const float angle = leaves->seconds * 0.05f + share(&leaves->random);
			const float gust = 0.8f + 0.8f * share(&leaves->random);
			leaf->speed[0] = cosf(angle) * gust;
			leaf->speed[1] = sinf(angle) * gust;
			leaf->speed[2] = 0.3f + 0.3f * share(&leaves->random);
			leaf->spin = (share(&leaves->random) - 0.5f) * 10.0f;
			leaf->aloft = 0.0f;
			leaf->state = LEAVES_FLIES;
		}
	}
}

uint32_t leaves_vertices(const Leaves *leaves, float *vertices)
{
	uint32_t count = 0;
	for (uint32_t i = 0; leaves->placed && i < LEAVES_FALLEN; i++) {
		const Leaf *const leaf = &leaves->leaf[i];
		if (leaf->state == LEAVES_NOWHERE)
			continue;
		// Along the leaf, and across it, which goes up as the leaf tips about its length; one in the air has
		// its tip up or down too.
		const float wide = leaf->half * 0.6f;
		const float tipped = leaf->state == LEAVES_FLIES ? sinf(leaf->flip * 0.6f) * 0.5f : 0.0f;
		const float along[3] = { cosf(leaf->turn) * leaf->half, sinf(leaf->turn) * leaf->half, tipped * leaf->half };
		const float across[3] = { -sinf(leaf->turn) * wide * cosf(leaf->flip),
			cosf(leaf->turn) * wide * cosf(leaf->flip), wide * sinf(leaf->flip) };
		const float kind = (float)leaf->shade + (leaf->state == LEAVES_LIES ? 0.5f : 0.0f);
		for (uint32_t corner = 0; corner < 4; corner++) {
			const float u = corner & 1 ? 1.0f : -1.0f;
			const float v = corner & 2 ? 1.0f : -1.0f;
			float *const to = vertices + ((size_t)count * 4 + corner) * LEAVES_VERTEX_FLOATS;
			to[0] = leaf->at[0] + along[0] * u + across[0] * v;
			to[1] = leaf->at[1] + along[1] * u + across[1] * v;
			to[2] = leaf->at[2] - leaves->base + along[2] * u + across[2] * v;
			to[3] = u;
			to[4] = v;
			to[5] = kind;
		}
		count++;
	}
	return count;
}

void leaves_indices(uint16_t *indices, uint32_t count)
{
	for (uint32_t i = 0; i < count; i++) {
		const uint16_t first = (uint16_t)(i * 4);
		const uint16_t six[6] = { first, (uint16_t)(first + 1), (uint16_t)(first + 2), (uint16_t)(first + 2),
			(uint16_t)(first + 1), (uint16_t)(first + 3) };
		memcpy(indices + (size_t)i * 6, six, sizeof six);
	}
}
