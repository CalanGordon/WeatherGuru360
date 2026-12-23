#include "car.h"

#include <math.h>
#include <string.h>

// How the car drives. Metres, seconds and radians.
// How hard it pulls away and brakes, and what slows it by itself: a share of its speed a second, and a little
// besides, which brings it to a stand.
static const float PULL = 7.0f;
static const float PULL_BACK = 4.0f;
static const float BRAKE = 16.0f;
static const float DRAG = 0.03f;
static const float ROLLING = 0.8f;
// How far the front wheels turn when it stands, the speed at which they turn half as far, and how fast they
// turn.
static const float STEER_MOST = 0.55f;
static const float STEER_HALF_SPEED = 9.0f;
static const float STEER_RATE = 2.2f;
// Ground that rises this much in the last metre before the car's leading end is in its way: a kerb and a
// steep street aren't, a parked car and a wall are. It comes back off what it hits with this share of its
// speed.
static const float STEP_MOST = 0.55f;
static const float STEP_WITHIN = 1.0f;
static const float BOUNCE = 0.2f;
// What is in its way at a slant it slides along: it is tried this far turned from it, radians, turns that
// fast while it slides, radians a second, and loses its speed at that rate.
static const float SLIDE_ANGLE = 0.4f;
static const float SLIDE_TURN = 1.8f;
static const float SLIDE_DRAG = 1.2f;
// The ground gone this far from under it, it falls; else it follows the ground, and tips to it, at these rates.
static const float DROP = 0.35f;
static const float GRAVITY = 9.81f;
static const float FOLLOW_RATE = 30.0f;
static const float TIP_RATE = 6.0f;
static const float TIP_MOST = 0.45f;
// A frame that took longer than this moves the car no further than one that took this long.
static const float STEP_SECONDS_MOST = 0.1f;

// The shadow: how far past the car's sides its sheet reaches, how far in from them it is at its darkest, how
// high over the ground it lies, and how dark it is there, of 255.
static const float SHADOW_PAST = 0.7f;
static const float SHADOW_IN = 0.35f;
static const float SHADOW_LIFT = 0.04f;
static const float SHADOW_DARK = 150.0f;

static const float PI = 3.14159265f;

static uint32_t get_u32(const uint8_t *at)
{
	return (uint32_t)at[0] << 24 | (uint32_t)at[1] << 16 | (uint32_t)at[2] << 8 | (uint32_t)at[3];
}

static float get_metres(const uint8_t *at)
{
	return (float)(int32_t)get_u32(at) / 100000.0f;
}

bool car_model_open(CarModel *model, const void *file, size_t size_bytes)
{
	const uint8_t *const bytes = file;
	memset(model, 0, sizeof *model);
	if (!bytes || size_bytes < CAR_HEADER_BYTES || memcmp(bytes, CAR_MAGIC, 4) != 0)
		return false;
	const uint32_t part_count = get_u32(bytes + 4);
	const uint32_t vertex_count = get_u32(bytes + 8);
	const uint32_t index_count = get_u32(bytes + 12);
	if (part_count == 0 || part_count > CAR_PARTS_MAX || vertex_count == 0 || vertex_count > 1u << 22 ||
		index_count == 0 || index_count > 1u << 24 || index_count % 2 != 0 ||
		size_bytes != CAR_HEADER_BYTES + (size_t)part_count * CAR_PART_BYTES + (size_t)vertex_count * CAR_VERTEX_BYTES +
			(size_t)index_count * 2)
		return false;
	const uint8_t *at = bytes + 16;
	for (uint32_t wheel = 0; wheel < CAR_WHEELS; wheel++)
		for (uint32_t axis = 0; axis < 3; axis++, at += 4)
			model->wheels[wheel][axis] = get_metres(at);
	model->wheel_radius = get_metres(at);
	at += 4;
	for (uint32_t axis = 0; axis < 3; axis++, at += 4)
		model->low[axis] = get_metres(at);
	for (uint32_t axis = 0; axis < 3; axis++, at += 4)
		model->high[axis] = get_metres(at);
	if (model->wheel_radius <= 0.0f)
		return false;
	const uint8_t *const indices = at + (size_t)part_count * CAR_PART_BYTES + (size_t)vertex_count * CAR_VERTEX_BYTES;
	for (uint32_t i = 0; i < part_count; i++, at += CAR_PART_BYTES) {
		CarPart *const part = &model->parts[i];
		part->group = get_u32(at);
		part->glass = get_u32(at + 4) != 0;
		part->first_vertex = get_u32(at + 8);
		part->vertex_count = get_u32(at + 12);
		part->first_index = get_u32(at + 16);
		part->index_count = get_u32(at + 20);
		if (part->group >= CAR_GROUPS || part->vertex_count == 0 || part->vertex_count > CAR_PART_VERTICES_MAX ||
			part->first_vertex > vertex_count || part->vertex_count > vertex_count - part->first_vertex ||
			part->first_index % 2 != 0 || part->index_count % 3 != 0 || part->first_index > index_count ||
			part->index_count > index_count - part->first_index)
			return false;
		// No index names a vertex its part hasn't: the GPU would read past the part's.
		for (uint32_t k = 0; k < part->index_count; k++) {
			const uint8_t *const index = indices + ((size_t)part->first_index + k) * 2;
			if (((uint32_t)index[0] << 8 | index[1]) >= part->vertex_count)
				return false;
		}
	}
	model->vertices = at;
	model->indices = indices;
	model->vertex_count = vertex_count;
	model->index_count = index_count;
	model->part_count = part_count;
	return true;
}

uint32_t car_model_word(const CarModel *model, uint32_t vertex, uint32_t word)
{
	return get_u32(model->vertices + (size_t)vertex * CAR_VERTEX_BYTES + (size_t)word * 4);
}

uint32_t car_model_index(const CarModel *model, uint32_t index)
{
	const uint8_t *const at = model->indices + (size_t)index * 2;
	return (uint32_t)at[0] << 8 | at[1];
}

void car_vertex_place(const uint32_t words[CAR_VERTEX_WORDS], float place[3], float normal[3])
{
	const float share = (float)CAR_REACH_M / 32767.0f;
	place[0] = (float)(int16_t)(words[0] & 0xFFFFu) * share;
	place[1] = (float)(int16_t)(words[0] >> 16) * share;
	place[2] = (float)(int16_t)(words[1] & 0xFFFFu) * share;
	normal[0] = (float)(int8_t)(words[2] & 0xFFu) / 127.0f;
	normal[1] = (float)(int8_t)(words[2] >> 8 & 0xFFu) / 127.0f;
	normal[2] = (float)(int8_t)(words[2] >> 16 & 0xFFu) / 127.0f;
}

static uint32_t share_of(float metres)
{
	return (uint32_t)(int32_t)lroundf(metres / (float)CAR_REACH_M * 32767.0f) & 0xFFFFu;
}

void car_shadow(const CarModel *model, uint32_t words[CAR_SHADOW_VERTICES][CAR_VERTEX_WORDS],
	uint16_t indices[CAR_SHADOW_INDICES])
{
	// The sheet may reach no further than a vertex can say.
	const float most = (float)CAR_REACH_M * 0.99f;
	const float low_x = fmaxf(model->low[0] - SHADOW_PAST, -most);
	const float high_x = fminf(model->high[0] + SHADOW_PAST, most);
	const float low_z = fmaxf(model->low[2] - SHADOW_PAST, -most);
	const float high_z = fminf(model->high[2] + SHADOW_PAST, most);
	for (uint32_t along = 0; along < CAR_SHADOW_ALONG; along++) {
		for (uint32_t across = 0; across < CAR_SHADOW_ACROSS; across++) {
			const float x = low_x + (high_x - low_x) * (float)across / (float)(CAR_SHADOW_ACROSS - 1);
			const float z = low_z + (high_z - low_z) * (float)along / (float)(CAR_SHADOW_ALONG - 1);
			// How far outside the car's own outline, drawn in a little: darkest within it, gone at the sheet's edge.
			const float out_x = fmaxf(fmaxf(model->low[0] + SHADOW_IN - x, x - (model->high[0] - SHADOW_IN)), 0.0f);
			const float out_z = fmaxf(fmaxf(model->low[2] + SHADOW_IN - z, z - (model->high[2] - SHADOW_IN)), 0.0f);
			const float out = sqrtf(out_x * out_x + out_z * out_z) / (SHADOW_PAST + SHADOW_IN);
			const float left = fmaxf(1.0f - out, 0.0f);
			const bool edge = across == 0 || along == 0 || across == CAR_SHADOW_ACROSS - 1 || along == CAR_SHADOW_ALONG - 1;
			const uint32_t dark = edge ? 0 : (uint32_t)lroundf(SHADOW_DARK * left * left * (3.0f - 2.0f * left));
			uint32_t *const vertex = words[along * CAR_SHADOW_ACROSS + across];
			vertex[0] = share_of(x) | share_of(SHADOW_LIFT) << 16;
			vertex[1] = share_of(z);
			vertex[2] = 127u << 8;
			vertex[3] = 0;
			vertex[4] = dark << 24;
		}
	}
	uint32_t count = 0;
	for (uint32_t along = 0; along + 1 < CAR_SHADOW_ALONG; along++) {
		for (uint32_t across = 0; across + 1 < CAR_SHADOW_ACROSS; across++) {
			const uint16_t corner = (uint16_t)(along * CAR_SHADOW_ACROSS + across);
			indices[count++] = corner;
			indices[count++] = (uint16_t)(corner + 1);
			indices[count++] = (uint16_t)(corner + CAR_SHADOW_ACROSS);
			indices[count++] = (uint16_t)(corner + 1);
			indices[count++] = (uint16_t)(corner + CAR_SHADOW_ACROSS + 1);
			indices[count++] = (uint16_t)(corner + CAR_SHADOW_ACROSS);
		}
	}
}

// The ground's own axes at the car, in doubles: east, north and up, as src/camera.c has them.
static void ground_axes(const Car *car, double east[3], double north[3])
{
	const double *const up = car->towards;
	// East is across the pole's axis and the way up: (0, 1, 0) x up.
	const double length = sqrt(up[0] * up[0] + up[2] * up[2]);
	east[0] = length > 1e-12 ? up[2] / length : 1.0;
	east[1] = 0.0;
	east[2] = length > 1e-12 ? -up[0] / length : 0.0;
	north[0] = up[1] * east[2] - up[2] * east[1];
	north[1] = up[2] * east[0] - up[0] * east[2];
	north[2] = up[0] * east[1] - up[1] * east[0];
}

// The way the car faces along the level ground and the way to its left, unit vectors.
static void level_axes(const Car *car, double left[3], double ahead[3])
{
	double east[3];
	double north[3];
	ground_axes(car, east, north);
	const double sin_heading = sin((double)car->heading);
	const double cos_heading = cos((double)car->heading);
	for (int axis = 0; axis < 3; axis++) {
		ahead[axis] = north[axis] * cos_heading + east[axis] * sin_heading;
		left[axis] = north[axis] * sin_heading - east[axis] * cos_heading;
	}
}

void car_towards(const Car *car, float left_m, float ahead_m, double towards[3])
{
	double left[3];
	double ahead[3];
	level_axes(car, left, ahead);
	double length = 0.0;
	for (int axis = 0; axis < 3; axis++) {
		towards[axis] = car->towards[axis] + (left[axis] * (double)left_m + ahead[axis] * (double)ahead_m) / car->radius_m;
		length += towards[axis] * towards[axis];
	}
	length = sqrt(length);
	for (int axis = 0; axis < 3; axis++)
		towards[axis] /= length;
}

void car_axes(const Car *car, float left[3], float up[3], float ahead[3])
{
	double level_left[3];
	double level_ahead[3];
	level_axes(car, level_left, level_ahead);
	const double sin_pitch = sin((double)car->pitch);
	const double cos_pitch = cos((double)car->pitch);
	const double sin_roll = sin((double)car->roll);
	const double cos_roll = cos((double)car->roll);
	for (int axis = 0; axis < 3; axis++) {
		// The nose up about the car's left; then the left side up about the way it now faces.
		const double tipped_up = car->towards[axis] * cos_pitch - level_ahead[axis] * sin_pitch;
		ahead[axis] = (float)(level_ahead[axis] * cos_pitch + car->towards[axis] * sin_pitch);
		left[axis] = (float)(level_left[axis] * cos_roll + tipped_up * sin_roll);
		up[axis] = (float)(tipped_up * cos_roll - level_left[axis] * sin_roll);
	}
}

// Stands the car on the ground under its wheels: its height their ground's, and tipped as they stand. At once,
// or as much as a frame's time allows; and falling, where the ground has gone from under it.
static void settle(Car *car, const CarModel *model, float seconds, bool at_once, CarGround ground, void *context)
{
	float at[CAR_WHEELS];
	for (uint32_t wheel = 0; wheel < CAR_WHEELS; wheel++) {
		double towards[3];
		car_towards(car, model->wheels[wheel][0], model->wheels[wheel][2], towards);
		// Where nobody knows the ground, the car stays as it is.
		if (!ground(context, towards, &at[wheel]))
			return;
	}
	const float front = (at[0] + at[1]) * 0.5f;
	const float rear = (at[2] + at[3]) * 0.5f;
	const float left = (at[0] + at[2]) * 0.5f;
	const float right = (at[1] + at[3]) * 0.5f;
	const float under = (front + rear) * 0.5f;
	const float wheelbase = model->wheels[0][2] - model->wheels[2][2];
	const float track = model->wheels[0][0] - model->wheels[1][0];
	const float pitch = fminf(fmaxf(atan2f(front - rear, wheelbase), -TIP_MOST), TIP_MOST);
	const float roll = fminf(fmaxf(atan2f(left - right, track), -TIP_MOST), TIP_MOST);
	if (at_once) {
		car->height = under;
		car->pitch = pitch;
		car->roll = roll;
		car->falling = 0.0f;
		return;
	}
	if (car->height > under + DROP) {
		car->falling += GRAVITY * seconds;
		car->height -= car->falling * seconds;
		if (car->height <= under) {
			car->height = under;
			car->falling = 0.0f;
		}
	} else {
		car->height += (under - car->height) * fminf(seconds * FOLLOW_RATE, 1.0f);
		car->falling = 0.0f;
	}
	const float tip = fminf(seconds * TIP_RATE, 1.0f);
	car->pitch += (pitch - car->pitch) * tip;
	car->roll += (roll - car->roll) * tip;
}

void car_place(Car *car, const CarModel *model, const double towards[3], float heading, double radius_m,
	CarGround ground, void *context)
{
	memset(car, 0, sizeof *car);
	memcpy(car->towards, towards, sizeof car->towards);
	car->heading = heading;
	car->radius_m = radius_m;
	car->placed = true;
	float under = 0.0f;
	if (ground(context, towards, &under))
		car->height = under;
	settle(car, model, 0.0f, true, ground, context);
}

// What stands in the way of a car moved to a place: ground that steps up just before the middle or a corner of
// its leading end. A bit each: 1 for its right corner, 2 for its middle, 4 for its left.
static uint32_t in_the_way(const Car *moved, const CarModel *model, float step, CarGround ground, void *context)
{
	const float lead = step > 0.0f ? model->high[2] : model->low[2];
	uint32_t way = 0;
	for (int side = -1; side <= 1; side++) {
		double probe[3];
		double before[3];
		float there = 0.0f;
		float short_of = 0.0f;
		car_towards(moved, (float)side * model->high[0] * 0.9f, lead, probe);
		car_towards(moved, (float)side * model->high[0] * 0.9f, lead - (step > 0.0f ? STEP_WITHIN : -STEP_WITHIN),
			before);
		if (ground(context, probe, &there) && ground(context, before, &short_of) && there - short_of > STEP_MOST)
			way |= 1u << (side + 1);
	}
	return way;
}

void car_drive(Car *car, const CarModel *model, float seconds, const CarControls *controls, CarGround ground,
	void *context)
{
	if (!car->placed || seconds <= 0.0f)
		return;
	const float step_seconds = fminf(seconds, STEP_SECONDS_MOST);
	const float pedal = fminf(fmaxf(controls->pedal, -1.0f), 1.0f);
	// The pedal one way pulls that way, and brakes a car going the other way first.
	car->braking = (pedal < 0.0f && car->speed > 0.5f) || (pedal > 0.0f && car->speed < -0.5f);
	if (car->braking) {
		const float slower = BRAKE * fabsf(pedal) * step_seconds;
		car->speed = car->speed > 0.0f ? fmaxf(car->speed - slower, 0.0f) : fminf(car->speed + slower, 0.0f);
	} else if (pedal > 0.0f) {
		car->speed += PULL * pedal * fmaxf(1.0f - car->speed / CAR_SPEED_MOST, 0.0f) * step_seconds;
	} else if (pedal < 0.0f) {
		car->speed += PULL_BACK * pedal * fmaxf(1.0f + car->speed / CAR_SPEED_BACK_MOST, 0.0f) * step_seconds;
	}
	car->speed *= expf(-DRAG * step_seconds);
	if (pedal == 0.0f) {
		const float slower = ROLLING * step_seconds;
		car->speed = car->speed > 0.0f ? fmaxf(car->speed - slower, 0.0f) : fminf(car->speed + slower, 0.0f);
	}
	car->speed = fminf(fmaxf(car->speed, -CAR_SPEED_BACK_MOST), CAR_SPEED_MOST);

	// The faster it goes, the less the wheels turn; a wheel held right turns them right, which is under 0.
	const float most = STEER_MOST / (1.0f + fabsf(car->speed) / STEER_HALF_SPEED);
	const float wanted = -fminf(fmaxf(controls->wheel, -1.0f), 1.0f) * most;
	const float turn = STEER_RATE * step_seconds;
	car->steer += fminf(fmaxf(wanted - car->steer, -turn), turn);
	const float wheelbase = model->wheels[0][2] - model->wheels[2][2];
	// Wheels turned to the left turn the car against the clock, and its heading counts with the clock.
	car->heading -= car->speed * tanf(car->steer) / wheelbase * step_seconds;
	if (car->heading > PI)
		car->heading -= 2.0f * PI;
	if (car->heading < -PI)
		car->heading += 2.0f * PI;

	const float step = car->speed * step_seconds;
	if (step != 0.0f) {
		Car moved = *car;
		car_towards(car, 0.0f, step, moved.towards);
		const uint32_t way = in_the_way(&moved, model, step, ground, context);
		bool goes = way == 0;
		if (!goes && step > 0.0f) {
			// A wall met at a slant is slid along: the car turns from it a little a frame and goes on, slower.
			// It turns from the corner that met it, or the way the wheel is held; one met head on stops it.
			const float first = (way & 4u) && !(way & 1u) ? 1.0f
				: (way & 1u) && !(way & 4u) ? -1.0f
				: controls->wheel >= 0.0f ? 1.0f : -1.0f;
			for (uint32_t attempt = 0; attempt < 2 && !goes; attempt++) {
				const float turn_to = attempt == 0 ? first : -first;
				Car turned = *car;
				turned.heading = car->heading + turn_to * SLIDE_ANGLE;
				car_towards(&turned, 0.0f, step, turned.towards);
				if (in_the_way(&turned, model, step, ground, context) != 0)
					continue;
				goes = true;
				moved = turned;
				moved.heading = car->heading + turn_to * SLIDE_TURN * step_seconds;
				moved.speed = car->speed * expf(-SLIDE_DRAG * step_seconds);
				moved.slid += fabs((double)step);
			}
		}
		car->blocked = !goes;
		if (!goes) {
			car->speed = -car->speed * BOUNCE;
		} else {
			memcpy(car->towards, moved.towards, sizeof car->towards);
			car->heading = moved.heading > PI ? moved.heading - 2.0f * PI
				: moved.heading < -PI ? moved.heading + 2.0f * PI : moved.heading;
			car->speed = moved.speed;
			car->slid = moved.slid;
			car->rolled += (double)step;
			car->driven += fabs((double)step);
		}
	}
	settle(car, model, step_seconds, false, ground, context);
}

void car_group_constants(const Car *car, const CarModel *model, uint32_t group, const double eye[3],
	float constants[CAR_VERTEX_CONSTANTS])
{
	float left[3];
	float up[3];
	float ahead[3];
	car_axes(car, left, up, ahead);
	// A group's own axes in the car's: the body's are the car's, and a wheel's are rolled about its axle, then
	// steered about its upright if it is a front one.
	float own[3][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
	float middle[3] = { 0, 0, 0 };
	if (group >= CAR_GROUP_WHEEL && group < CAR_GROUPS) {
		const uint32_t wheel = group - CAR_GROUP_WHEEL;
		const double around = 2.0 * 3.14159265358979 * (double)model->wheel_radius;
		const float spin = (float)(fmod(car->rolled, around) / (double)model->wheel_radius);
		const float steer = wheel < 2 ? car->steer : 0.0f;
		const float sin_spin = sinf(spin);
		const float cos_spin = cosf(spin);
		const float sin_steer = sinf(steer);
		const float cos_steer = cosf(steer);
		own[0][0] = cos_steer;
		own[0][1] = 0.0f;
		own[0][2] = -sin_steer;
		own[1][0] = sin_spin * sin_steer;
		own[1][1] = cos_spin;
		own[1][2] = sin_spin * cos_steer;
		own[2][0] = cos_spin * sin_steer;
		own[2][1] = -sin_spin;
		own[2][2] = cos_spin * cos_steer;
		memcpy(middle, model->wheels[wheel], sizeof middle);
	}
	const double lift = 1.0 + (double)car->height / car->radius_m;
	const float reach = (float)(CAR_REACH_M / car->radius_m);
	for (int axis = 0; axis < 3; axis++) {
		const double at = car->towards[axis] * lift +
			((double)left[axis] * (double)middle[0] + (double)up[axis] * (double)middle[1] +
				(double)ahead[axis] * (double)middle[2]) / car->radius_m;
		constants[axis] = (float)(at - eye[axis]);
		for (int k = 0; k < 3; k++)
			constants[4 + k * 4 + axis] = (left[axis] * own[k][0] + up[axis] * own[k][1] + ahead[axis] * own[k][2]) * reach;
	}
	// 1 over the reach: the axes, each as long as the reach, are a unit long by it for the normal.
	constants[3] = 1.0f / reach;
	constants[7] = constants[11] = constants[15] = 0.0f;
}

static float smooth(float low, float high, float x)
{
	const float t = fminf(fmaxf((x - low) / (high - low), 0.0f), 1.0f);
	return t * t * (3.0f - 2.0f * t);
}

void car_pixel_constants(const Car *car, const float sun[3], bool shadow, float constants[CAR_PIXEL_CONSTANTS])
{
	// The day at the car, as the ground about it has it (earth.frag): full day, the red of dusk, and the night.
	const float height =
		(float)(car->towards[0] * (double)sun[0] + car->towards[1] * (double)sun[1] + car->towards[2] * (double)sun[2]);
	const float day = smooth(-0.10f, 0.22f, height);
	const float dusk = smooth(-0.10f, 0.02f, height) * (1.0f - smooth(0.02f, 0.30f, height));
	const float tint[3] = { 1.0f, 1.0f + (0.62f - 1.0f) * dusk, 1.0f + (0.38f - 1.0f) * dusk };
	// The sky overhead, the sky at the horizon and the ground, by day and by night: what the car mirrors, and
	// what lights its sides.
	static const float high_day[3] = { 0.26f, 0.46f, 0.86f };
	static const float low_day[3] = { 0.80f, 0.87f, 0.95f };
	static const float ground_day[3] = { 0.30f, 0.29f, 0.27f };
	static const float high_night[3] = { 0.010f, 0.014f, 0.032f };
	static const float low_night[3] = { 0.022f, 0.028f, 0.048f };
	static const float ground_night[3] = { 0.012f, 0.014f, 0.022f };
	// By night the moon lights it from overhead, dark and blue as the land about it is (earth.frag): the light
	// comes from the sun by day and from over the car by night.
	static const float moon[3] = { 0.050f, 0.068f, 0.120f };
	float from[3];
	float length = 0.0f;
	for (int axis = 0; axis < 3; axis++) {
		from[axis] = sun[axis] * day + (float)car->towards[axis] * (1.0f - day);
		length += from[axis] * from[axis];
	}
	length = sqrtf(length);
	for (int axis = 0; axis < 3; axis++) {
		constants[axis] = length > 1e-6f ? from[axis] / length : (float)car->towards[axis];
		constants[4 + axis] = (float)car->towards[axis];
		constants[8 + axis] = high_night[axis] + (high_day[axis] * tint[axis] - high_night[axis]) * day;
		constants[12 + axis] = low_night[axis] + (low_day[axis] * tint[axis] - low_night[axis]) * day;
		constants[16 + axis] = ground_night[axis] + (ground_day[axis] * tint[axis] - ground_night[axis]) * day;
		constants[20 + axis] = tint[axis] * day + moon[axis] * (1.0f - day);
	}
	// How much of the sky's light the sides have besides the sun's.
	constants[3] = 0.0f;
	constants[7] = 0.62f;
	// The headlights, full by night and a glimmer by day; the rear lights, bright under the brake and dim by
	// night; and the turn signals, which stay dark.
	constants[11] = 0.35f + 0.65f * (1.0f - day);
	constants[15] = car->braking ? 1.0f : 0.4f * (1.0f - day);
	constants[19] = shadow ? 1.0f : 0.0f;
	// The shadow is darkest under a high sun, and never gone: the sky's own light is kept off the ground too.
	constants[23] = 0.55f + 0.45f * day;
	constants[24] = 0.0f;
	constants[25] = 0.0f;
	constants[26] = 0.0f;
	constants[27] = 0.0f;
}
