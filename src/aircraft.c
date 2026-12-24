#include "aircraft.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "earth.h"
#include "json.h"

enum {
	// OpenSky's state of an aircraft is an array, and these are the places in it of what is read.
	STATE_ID = 0,
	STATE_CALL = 1,
	STATE_SEEN = 3,
	STATE_LON = 5,
	STATE_LAT = 6,
	STATE_ALTITUDE = 7,
	STATE_GROUND = 8,
	STATE_SPEED = 9,
	STATE_TRACK = 10,
	STATE_FIELDS = 11,
};

static const double PI = 3.14159265358979323846;
static const double FEET_M = 0.3048;
static const double KNOTS_MS = 0.514444;
// One that stands still in the air, as a helicopter may, still has a way it points: it is drawn as going this
// fast, metres a second, which moves it a metre in a fix's life.
static const float SPEED_LEAST_MS = 0.004f;
// Half an airliner's span, in Earth radii: what a picture is the size of from close by.
static const float HALF_SPAN = 32.0f / (float)EARTH_RADIUS_M;
// The picture reaches this much past the aircraft's own shape, for the dark edge about it (plane.frag).
static const float PICTURE_REACH = 1.35f;

// An address as the servers write it, six hexadecimal digits. False for anything else: readsb marks an
// aircraft that has no address of its own with a "~" before one made up.
static bool read_id(Json value, uint32_t *id)
{
	char text[12];
	if (!json_string(value, text, sizeof text) || text[0] == 0)
		return false;
	uint32_t number = 0;
	for (const char *at = text; *at; at++) {
		const char c = *at;
		uint32_t digit;
		if (c >= '0' && c <= '9')
			digit = (uint32_t)(c - '0');
		else if (c >= 'a' && c <= 'f')
			digit = (uint32_t)(c - 'a') + 10;
		else if (c >= 'A' && c <= 'F')
			digit = (uint32_t)(c - 'A') + 10;
		else
			return false;
		number = number << 4 | digit;
	}
	*id = number & 0xFFFFFF;
	return true;
}

// A name as the app's font writes it: capitals, digits and a hyphen, with the blanks the servers pad it with
// taken off. Empty if the value is no string.
static void read_name(Json value, char *text, size_t room)
{
	char raw[32];
	text[0] = 0;
	if (!json_string(value, raw, sizeof raw))
		return;
	size_t length = 0;
	for (const char *at = raw; *at && length + 1 < room; at++) {
		const char c = *at;
		if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-')
			text[length++] = c;
		else if (c >= 'a' && c <= 'z')
			text[length++] = (char)(c - 'a' + 'A');
	}
	text[length] = 0;
}

static bool read_number(Json value, double *number)
{
	const char kind = json_kind(value);
	return (kind == '-' || (kind >= '0' && kind <= '9')) && json_number(value, number);
}

static bool placed(double lat, double lon)
{
	return lat >= -90.0 && lat <= 90.0 && lon >= -180.0 && lon <= 180.0;
}

uint32_t aircraft_read_world(const char *text, size_t size_bytes, Aircraft *list, uint32_t room)
{
	const Json root = json_text(text, size_bytes);
	Json states;
	if (!json_member(root, "states", &states))
		return 0;
	uint32_t count = 0;
	Json state = { 0 };
	for (bool more = json_first(states, &state); more && count < room; more = json_next(&state)) {
		Json fields[STATE_FIELDS];
		uint32_t held = 0;
		Json field = { 0 };
		for (bool next = json_first(state, &field); next && held < STATE_FIELDS; next = json_next(&field))
			fields[held++] = field;
		if (held < STATE_FIELDS)
			continue;
		Aircraft *const one = &list[count];
		memset(one, 0, sizeof *one);
		double lat = 0.0;
		double lon = 0.0;
		double seen = 0.0;
		// One with no place, which a receiver may hear without knowing where it is, is none to draw.
		if (!read_id(fields[STATE_ID], &one->id) || !read_number(fields[STATE_LAT], &lat) ||
			!read_number(fields[STATE_LON], &lon) || !read_number(fields[STATE_SEEN], &seen) || !placed(lat, lon))
			continue;
		read_name(fields[STATE_CALL], one->call, sizeof one->call);
		double number = 0.0;
		one->ground = json_kind(fields[STATE_GROUND]) == 't';
		one->lat = (float)(lat * PI / 180.0);
		one->lon = (float)(lon * PI / 180.0);
		one->altitude_m = read_number(fields[STATE_ALTITUDE], &number) ? (float)number : 0.0f;
		one->speed_ms = read_number(fields[STATE_SPEED], &number) ? (float)number : 0.0f;
		one->track = read_number(fields[STATE_TRACK], &number) ? (float)(number * PI / 180.0) : 0.0f;
		one->seen = seen;
		count++;
	}
	return count;
}

bool aircraft_near_answer(const char *text, size_t size_bytes)
{
	const Json root = json_text(text, size_bytes);
	Json all;
	return (json_member(root, "ac", &all) || json_member(root, "aircraft", &all)) && json_kind(all) == '[';
}

uint32_t aircraft_read_near(const char *text, size_t size_bytes, Aircraft *list, uint32_t room)
{
	const Json root = json_text(text, size_bytes);
	Json all;
	if (!json_member(root, "ac", &all) && !json_member(root, "aircraft", &all))
		return 0;
	// The moment of the answer: adsb.lol's is in milliseconds, adsb.fi's in seconds.
	Json value;
	double now = 0.0;
	if (!json_member(root, "now", &value) || !read_number(value, &now))
		return 0;
	if (now > 1e11)
		now /= 1000.0;
	uint32_t count = 0;
	Json each = { 0 };
	for (bool more = json_first(all, &each); more && count < room; more = json_next(&each)) {
		Aircraft *const one = &list[count];
		memset(one, 0, sizeof *one);
		double lat = 0.0;
		double lon = 0.0;
		if (!json_member(each, "hex", &value) || !read_id(value, &one->id) || !json_member(each, "lat", &value) ||
			!read_number(value, &lat) || !json_member(each, "lon", &value) || !read_number(value, &lon) ||
			!placed(lat, lon))
			continue;
		if (json_member(each, "flight", &value))
			read_name(value, one->call, sizeof one->call);
		if (json_member(each, "t", &value))
			read_name(value, one->type, sizeof one->type);
		if (json_member(each, "r", &value))
			read_name(value, one->mark, sizeof one->mark);
		double number = 0.0;
		// The height by the air's pressure is a number of feet, or the word "ground".
		if (json_member(each, "alt_baro", &value)) {
			if (read_number(value, &number))
				one->altitude_m = (float)(number * FEET_M);
			else
				one->ground = json_kind(value) == '"';
		} else if (json_member(each, "alt_geom", &value) && read_number(value, &number)) {
			one->altitude_m = (float)(number * FEET_M);
		}
		if (json_member(each, "gs", &value) && read_number(value, &number))
			one->speed_ms = (float)(number * KNOTS_MS);
		if (json_member(each, "track", &value) && read_number(value, &number))
			one->track = (float)(number * PI / 180.0);
		// How long before the answer the place was heard.
		double ago = 0.0;
		if (json_member(each, "seen_pos", &value) && read_number(value, &number))
			ago = number;
		one->lat = (float)(lat * PI / 180.0);
		one->lon = (float)(lon * PI / 180.0);
		one->seen = now - ago;
		one->near = true;
		count++;
	}
	return count;
}

static int by_id(const void *a, const void *b)
{
	const Aircraft *const one = a;
	const Aircraft *const other = b;
	if (one->id != other->id)
		return one->id < other->id ? -1 : 1;
	// Of two words of one aircraft, the later first.
	return one->seen > other->seen ? -1 : one->seen < other->seen ? 1 : 0;
}

// The later of two words of one aircraft, with what only the other knew of it.
static Aircraft later_of(const Aircraft *a, const Aircraft *b)
{
	const Aircraft *const later = b->seen > a->seen ? b : a;
	const Aircraft *const other = later == a ? b : a;
	Aircraft one = *later;
	if (!one.call[0])
		memcpy(one.call, other->call, sizeof one.call);
	if (!one.type[0])
		memcpy(one.type, other->type, sizeof one.type);
	if (!one.mark[0])
		memcpy(one.mark, other->mark, sizeof one.mark);
	return one;
}

void aircraft_merge(AircraftTable *table, Aircraft *fresh, uint32_t count, double now, Aircraft *scratch)
{
	qsort(fresh, count, sizeof *fresh, by_id);
	uint32_t made = 0;
	uint32_t old = 0;
	uint32_t next = 0;
	while ((old < table->count || next < count) && made < AIRCRAFT_MAX) {
		Aircraft one;
		if (next >= count || (old < table->count && table->list[old].id < fresh[next].id)) {
			one = table->list[old++];
		} else if (old >= table->count || fresh[next].id < table->list[old].id) {
			one = fresh[next++];
		} else {
			one = later_of(&table->list[old], &fresh[next]);
			old++;
			next++;
		}
		// An answer may have an aircraft twice: the later word of it came first.
		while (next < count && fresh[next].id == one.id)
			next++;
		if (now - one.seen <= AIRCRAFT_BELIEVED_S)
			scratch[made++] = one;
	}
	memcpy(table->list, scratch, (size_t)made * sizeof *scratch);
	table->count = made;
}

void aircraft_fix(const Aircraft *one, bool squashed, double base, float fix[AIRCRAFT_FIX_FLOATS])
{
	const double lat = squashed ? earth_sphere_latitude((double)one->lat) : (double)one->lat;
	const float sin_lat = (float)sin(lat);
	const float cos_lat = (float)cos(lat);
	const float sin_lon = sinf(one->lon);
	const float cos_lon = cosf(one->lon);
	fix[0] = cos_lat * sin_lon;
	fix[1] = sin_lat;
	fix[2] = cos_lat * cos_lon;
	// East and north there (vecmath.h), and the way it goes between them.
	const float east = sinf(one->track);
	const float north = cosf(one->track);
	const float speed = fmaxf(one->speed_ms, SPEED_LEAST_MS) / (float)EARTH_RADIUS_M;
	fix[3] = (cos_lon * east - sin_lat * sin_lon * north) * speed;
	fix[4] = cos_lat * north * speed;
	fix[5] = (-sin_lon * east - sin_lat * cos_lon * north) * speed;
	fix[6] = fmaxf(one->altitude_m, 0.0f) / (float)EARTH_RADIUS_M;
	fix[7] = (float)(one->seen - base);
}

void aircraft_show(const AircraftTable *table, bool squashed, double base, AircraftShown *shown)
{
	uint32_t count = 0;
	for (uint32_t i = 0; i < table->count; i++) {
		if (table->list[i].ground)
			continue;
		shown->list[count] = table->list[i];
		aircraft_fix(&table->list[i], squashed, base, shown->fix[count]);
		count++;
	}
	shown->count = count;
	shown->base = base;
	shown->squashed = squashed;
}

void aircraft_place(const float fix[AIRCRAFT_FIX_FLOATS], float seconds, float place[3])
{
	const float age = seconds - fix[7];
	const float x = fix[0] + fix[3] * age;
	const float y = fix[1] + fix[4] * age;
	const float z = fix[2] + fix[5] * age;
	const float up = (1.0f + fix[6]) / sqrtf(x * x + y * y + z * z);
	place[0] = x * up;
	place[1] = y * up;
	place[2] = z * up;
}

void aircraft_vertices(const float fix[AIRCRAFT_FIX_FLOATS], float vertices[4 * AIRCRAFT_VERTEX_FLOATS])
{
	for (uint32_t corner = 0; corner < 4; corner++) {
		float *const vertex = vertices + corner * AIRCRAFT_VERTEX_FLOATS;
		memcpy(vertex, fix, AIRCRAFT_FIX_FLOATS * sizeof *fix);
		vertex[8] = corner & 1 ? 1.0f : -1.0f;
		vertex[9] = corner & 2 ? 1.0f : -1.0f;
	}
}

void aircraft_indices(uint16_t *indices, uint32_t count)
{
	for (uint32_t i = 0; i < count; i++) {
		const uint16_t first = (uint16_t)(i * 4);
		uint16_t *const six = indices + i * 6;
		six[0] = first;
		six[1] = (uint16_t)(first + 1);
		six[2] = (uint16_t)(first + 2);
		six[3] = (uint16_t)(first + 2);
		six[4] = (uint16_t)(first + 1);
		six[5] = (uint16_t)(first + 3);
	}
}

float aircraft_least_px(float camera_height)
{
	// 4 pixels from an Earth's radius out and more, 9 from 300 km and under, by the height's logarithm between.
	const float far = 1.0f;
	const float near = 0.047f;
	const float share = (logf(fmaxf(camera_height, 1e-6f)) - logf(near)) / (logf(far) - logf(near));
	return 9.0f - 5.0f * fminf(fmaxf(share, 0.0f), 1.0f);
}

void aircraft_vertex_constants(const Camera *camera, float seconds, float width, float height,
	float constants[AIRCRAFT_VERTEX_CONSTANTS])
{
	memcpy(constants, camera->ground_projection.m, sizeof camera->ground_projection.m);
	float *const rest = constants + 16;
	// The camera's place in two parts, the float nearest it and what that float leaves (line.vert).
	rest[0] = camera->eye.x;
	rest[1] = camera->eye.y;
	rest[2] = camera->eye.z;
	rest[3] = seconds;
	rest[4] = (float)(camera->eye_exact[0] - (double)camera->eye.x);
	rest[5] = (float)(camera->eye_exact[1] - (double)camera->eye.y);
	rest[6] = (float)(camera->eye_exact[2] - (double)camera->eye.z);
	rest[7] = (float)AIRCRAFT_BELIEVED_S;
	rest[8] = width * 0.5f;
	rest[9] = height * 0.5f;
	rest[10] = aircraft_least_px(camera->height);
	// Half a span at a distance of one Earth radius, in pixels: over the distance, its size as it is.
	rest[11] = HALF_SPAN * height * 0.5f / camera->tan_half_fov_y;
	rest[12] = PICTURE_REACH;
	rest[13] = 0.0f;
	rest[14] = 0.0f;
	rest[15] = 0.0f;
}

void aircraft_pixel_constants(float shown, float constants[AIRCRAFT_PIXEL_CONSTANTS])
{
	// A warm yellow, as the aircraft of a radar's screen are, with a dark edge that keeps it over cloud and snow.
	constants[0] = 1.00f * shown;
	constants[1] = 0.84f * shown;
	constants[2] = 0.26f * shown;
	constants[3] = shown;
	constants[4] = 0.03f * 0.85f * shown;
	constants[5] = 0.04f * 0.85f * shown;
	constants[6] = 0.07f * 0.85f * shown;
	constants[7] = 0.85f * shown;
}

bool aircraft_hidden(const float eye[3], const float place[3])
{
	const float to[3] = { place[0] - eye[0], place[1] - eye[1], place[2] - eye[2] };
	const float along = -(eye[0] * to[0] + eye[1] * to[1] + eye[2] * to[2]);
	// Looking up from the camera's own level, nothing of the sphere is in the way.
	if (along <= 0.0f)
		return false;
	const float length = to[0] * to[0] + to[1] * to[1] + to[2] * to[2];
	const float share = fminf(along / fmaxf(length, 1e-20f), 1.0f);
	const float nearest[3] = { eye[0] + to[0] * share, eye[1] + to[1] * share, eye[2] + to[2] * share };
	return nearest[0] * nearest[0] + nearest[1] * nearest[1] + nearest[2] * nearest[2] < 1.0f;
}

uint32_t aircraft_spots(const AircraftShown *shown, const Camera *camera, float seconds, float width, float height,
	AircraftSpot *spots, uint32_t room)
{
	const float eye[3] = { camera->eye.x, camera->eye.y, camera->eye.z };
	const float middle_x = width * 0.5f;
	const float middle_y = height * 0.5f;
	uint32_t count = 0;
	for (uint32_t i = 0; i < shown->count && room > 0; i++) {
		const float *const fix = shown->fix[i];
		const float age = seconds - fix[7];
		if (age > (float)AIRCRAFT_BELIEVED_S)
			continue;
		float place[3];
		aircraft_place(fix, seconds, place);
		// Behind the camera's own plane there is nothing to work out.
		if ((place[0] - eye[0]) * camera->forward.x + (place[1] - eye[1]) * camera->forward.y +
			(place[2] - eye[2]) * camera->forward.z <= 0.0f)
			continue;
		float x = 0.0f;
		float y = 0.0f;
		if (!camera_project(camera, (Vec3){ place[0], place[1], place[2] }, width, height, &x, &y) || x < 0.0f ||
			y < 0.0f || x >= width || y >= height || aircraft_hidden(eye, place))
			continue;
		const float away = sqrtf((x - middle_x) * (x - middle_x) + (y - middle_y) * (y - middle_y));
		// Kept in order, the nearest the middle first.
		if (count == room && away >= spots[count - 1].away)
			continue;
		uint32_t at = count < room ? count++ : count - 1;
		while (at > 0 && spots[at - 1].away > away) {
			spots[at] = spots[at - 1];
			at--;
		}
		spots[at] = (AircraftSpot){ .index = i, .x = x, .y = y, .away = away };
	}
	return count;
}

void aircraft_name(const Aircraft *one, char text[AIRCRAFT_TEXT_MAX])
{
	if (one->call[0])
		(void)snprintf(text, AIRCRAFT_TEXT_MAX, "%s", one->call);
	else if (one->mark[0])
		(void)snprintf(text, AIRCRAFT_TEXT_MAX, "%s", one->mark);
	else
		(void)snprintf(text, AIRCRAFT_TEXT_MAX, "%06X", (unsigned)one->id);
}

void aircraft_describe(const Aircraft *one, char text[AIRCRAFT_TEXT_MAX])
{
	char name[AIRCRAFT_TEXT_MAX];
	aircraft_name(one, name);
	size_t length = (size_t)snprintf(text, AIRCRAFT_TEXT_MAX, "%s", name);
	if (one->type[0] && length < AIRCRAFT_TEXT_MAX)
		length += (size_t)snprintf(text + length, AIRCRAFT_TEXT_MAX - length, "  %s", one->type);
	if (one->mark[0] && one->call[0] && length < AIRCRAFT_TEXT_MAX)
		length += (size_t)snprintf(text + length, AIRCRAFT_TEXT_MAX - length, "  %s", one->mark);
	// A pilot's height is in feet the world over, and a hundred of them is as fine as it is flown.
	const double feet = floor((double)one->altitude_m / FEET_M / 100.0 + 0.5) * 100.0;
	const double degrees = fmod((double)one->track * 180.0 / PI + 360.0, 360.0);
	if (length < AIRCRAFT_TEXT_MAX)
		(void)snprintf(text + length, AIRCRAFT_TEXT_MAX - length, "  %.0f ft (%.1f km)  %.0f km/h  %03.0f\xC2\xB0", feet,
			(double)one->altitude_m / 1000.0, (double)one->speed_ms * 3.6, degrees);
}
