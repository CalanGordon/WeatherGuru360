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
	STATE_CLIMB = 11,
	STATE_FIELDS = 12,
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
		one->climb_ms = read_number(fields[STATE_CLIMB], &number) && fabs(number) <= 60.0 ? (float)number : 0.0f;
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
		if (json_member(each, "category", &value))
			read_name(value, one->emitter, sizeof one->emitter);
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
		if (json_member(each, "roll", &value) && read_number(value, &number) && fabs(number) <= 80.0)
			one->roll = (float)(number * PI / 180.0);
		// Feet a minute, by the air's pressure or, without that, by the satellites.
		if ((json_member(each, "baro_rate", &value) || json_member(each, "geom_rate", &value)) &&
			read_number(value, &number) && fabs(number) <= 12000.0)
			one->climb_ms = (float)(number * FEET_M / 60.0);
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
	if (!one.emitter[0])
		memcpy(one.emitter, other->emitter, sizeof one.emitter);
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

void aircraft_vertex_constants(const Camera *camera, float seconds, float width, float height, float models_within,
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
	rest[13] = models_within;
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

// Types by kind, each an ICAO designator with a blank before and after it. What isn't here goes by its letters
// (below), then by what kind of thing the aircraft says it is.
static const char *const KIND_TYPES[AIRCRAFT_KINDS] = {
	[AIRCRAFT_KIND_NARROW] = " A318 A319 A320 A321 A19N A20N A21N B731 B732 B733 B734 B735 B736 B737 B738 B739 "
		"B37M B38M B39M B3XM B752 B753 BCS1 BCS3 E170 E175 E75L E75S E190 E195 E290 E295 C919 SU95 A148 A158 "
		"MC23 P8 E737 B701 B703 B720 ",
	[AIRCRAFT_KIND_WIDE] = " A306 A30B A310 A3ST A332 A333 A337 A338 A339 A359 A35K B762 B763 B764 B772 B773 "
		"B77L B77W B778 B779 B788 B789 B78X DC10 MD11 L101 K46 A330 KC10 ",
	[AIRCRAFT_KIND_FOUR] = " A342 A343 A345 A346 A388 B741 B742 B743 B744 B748 B74D B74R B74S BLCF IL96 IL86 "
		"IL76 IL62 A124 A225 C5M C17 C141 K35R K35E E3TF E3CF E6 B52 DC86 DC87 B461 B462 B463 RJ70 RJ85 RJ1H "
		"A400 ",
	[AIRCRAFT_KIND_REGIONAL] = " CRJ1 CRJ2 CRJ7 CRJ9 CRJX E135 E145 E45X E35L F70 F100 F28 B712 B717 MD80 MD81 "
		"MD82 MD83 MD87 MD88 MD90 DC91 DC93 DC94 DC95 B721 B722 T134 T154 YK40 YK42 AJ27 ",
	[AIRCRAFT_KIND_TURBOPROP] = " AT43 AT45 AT46 AT72 AT73 AT75 AT76 DH8A DH8B DH8C DH8D SF34 SB20 B190 B350 "
		"BE20 BE30 BE9L BE9T BE99 C208 PC12 TBM7 TBM8 TBM9 P46T C130 C30J C160 C295 CN35 AN12 AN24 AN26 AN28 "
		"AN30 AN32 E120 E110 D228 D328 F27 F50 JS31 JS32 JS41 SW3 SW4 DHC6 DHC7 DH2T DH3T L410 P180 PAY1 PAY2 "
		"PAY3 PAY4 PC6T KODI C212 P3 ATP SH36 SH33 C441 C425 MU2 E314 PC21 PC7 PC9 TEX2 C2 E2 V22 ",
	[AIRCRAFT_KIND_BUSINESS] = " C25A C25B C25C C25M C500 C501 C510 C525 C526 C550 C551 C55B C560 C56X C650 "
		"C680 C68A C700 C750 CL30 CL35 CL60 GL5T GL6T GL7T GLEX GLF2 GLF3 GLF4 GLF5 GLF6 G150 G200 G280 GA4C "
		"GA5C GA6C GA7C GA8C LJ23 LJ24 LJ25 LJ28 LJ31 LJ35 LJ40 LJ45 LJ55 LJ60 LJ70 LJ75 F2TH F900 FA10 FA20 "
		"FA50 FA5X FA6X FA7X FA8X E50P E55P E545 E550 H25A H25B H25C HA4T HDJT PC24 PRM1 BE40 SF50 EA50 ASTR "
		"GALX WW24 SBR1 SBR2 MU30 ",
	[AIRCRAFT_KIND_LIGHT] = " C120 C140 C150 C152 C162 C170 C172 C175 C177 C180 C182 C185 C188 C205 C206 C207 "
		"C210 C303 C310 C320 C335 C337 C340 C402 C404 C414 C421 C72R C77R C82R C82S P28A P28B P28R P28T P28U "
		"P32R P32T P46 PA18 PA22 PA23 PA24 PA25 PA27 PA30 PA31 PA32 PA34 PA36 PA38 PA44 PA46 SR20 SR22 S22T "
		"DA20 DA40 DA42 DA50 DA62 DV20 BE33 BE35 BE36 BE55 BE58 BE60 BE76 BE77 M20P M20T AA1 AA5 DR40 TB10 TB20 "
		"TB21 TOBA G115 G109 Z42 Z43 AC11 GLID BALL ULAC GYRO J3 CH7A BL8 SIRA EV97 PIVI C42 TL20 P208 P210 "
		"T206 T210 TAMP DIMO HR20 RV6 RV7 RV8 RV9 RV10 RV12 RV14 PTS2 GA8 DHC2 DHC3 DH82 AC50 AC68 AEST BN2P T6 ",
	[AIRCRAFT_KIND_HELICOPTER] = " EC20 EC25 EC30 EC35 EC45 EC55 EC65 EC75 AS32 AS3B AS50 AS55 AS65 A109 A119 "
		"A129 A139 A149 A169 A189 B06 B06T B105 B204 B205 B206 B212 B214 B222 B230 B407 B412 B427 B429 B430 "
		"B47G B47J B505 BK17 EXPL MD52 MD60 H500 H269 R22 R44 R66 S61 S64 S76 S92 H60 H47 H53 H64 UH1 UH1Y "
		"NH90 EH10 LYNX GAZL ALO2 ALO3 LAMA KMAX MI8 MI17 MI24 MI26 KA32 KA26 KA27 G2CA EN28 EN48 S269 S300 "
		"S330 H160 PUMA TIGR W3 CABR SCOU H46 H1 H2 A2RT ",
	[AIRCRAFT_KIND_FIGHTER] = " F15 F16 F18 F18H F18S F22 F35 F14 F4 F5 EUFI RFAL TOR HAWK T38 A10 M346 L39 "
		"L159 MG29 MG31 SU24 SU25 SU27 SU30 SU34 SU35 J10 J11 J20 F117 M339 MB39 ALPH HUNT T45 AV8B HAR GRIF "
		"JAGR MIR2 MRF1 AJET A4 ",
};

// The first letters of the types a maker numbers alike, for those the lists don't have.
static const struct {
	const char *starts;
	AircraftKind kind;
} KIND_STARTS[] = {
	{ "B73", AIRCRAFT_KIND_NARROW }, { "B3", AIRCRAFT_KIND_NARROW }, { "B75", AIRCRAFT_KIND_NARROW },
	{ "A31", AIRCRAFT_KIND_NARROW }, { "A32", AIRCRAFT_KIND_NARROW }, { "A2", AIRCRAFT_KIND_NARROW },
	{ "BCS", AIRCRAFT_KIND_NARROW }, { "E17", AIRCRAFT_KIND_NARROW }, { "E19", AIRCRAFT_KIND_NARROW },
	{ "E29", AIRCRAFT_KIND_NARROW }, { "E7", AIRCRAFT_KIND_NARROW },
	{ "B76", AIRCRAFT_KIND_WIDE }, { "B77", AIRCRAFT_KIND_WIDE }, { "B78", AIRCRAFT_KIND_WIDE },
	{ "A30", AIRCRAFT_KIND_WIDE }, { "A33", AIRCRAFT_KIND_WIDE }, { "A35", AIRCRAFT_KIND_WIDE },
	{ "B74", AIRCRAFT_KIND_FOUR }, { "A34", AIRCRAFT_KIND_FOUR }, { "A38", AIRCRAFT_KIND_FOUR },
	{ "CRJ", AIRCRAFT_KIND_REGIONAL }, { "E13", AIRCRAFT_KIND_REGIONAL }, { "E14", AIRCRAFT_KIND_REGIONAL },
	{ "MD8", AIRCRAFT_KIND_REGIONAL }, { "DC9", AIRCRAFT_KIND_REGIONAL },
	{ "AT4", AIRCRAFT_KIND_TURBOPROP }, { "AT7", AIRCRAFT_KIND_TURBOPROP }, { "DH8", AIRCRAFT_KIND_TURBOPROP },
	{ "TBM", AIRCRAFT_KIND_TURBOPROP }, { "PAY", AIRCRAFT_KIND_TURBOPROP }, { "BE9", AIRCRAFT_KIND_TURBOPROP },
	{ "B35", AIRCRAFT_KIND_TURBOPROP }, { "AN", AIRCRAFT_KIND_TURBOPROP }, { "JS", AIRCRAFT_KIND_TURBOPROP },
	{ "C5", AIRCRAFT_KIND_BUSINESS }, { "C6", AIRCRAFT_KIND_BUSINESS }, { "C7", AIRCRAFT_KIND_BUSINESS },
	{ "C25", AIRCRAFT_KIND_BUSINESS }, { "LJ", AIRCRAFT_KIND_BUSINESS }, { "GL", AIRCRAFT_KIND_BUSINESS },
	{ "GA", AIRCRAFT_KIND_BUSINESS }, { "FA", AIRCRAFT_KIND_BUSINESS }, { "CL", AIRCRAFT_KIND_BUSINESS },
	{ "H25", AIRCRAFT_KIND_BUSINESS }, { "E5", AIRCRAFT_KIND_BUSINESS }, { "G1", AIRCRAFT_KIND_BUSINESS },
	{ "G2", AIRCRAFT_KIND_BUSINESS },
	{ "EC", AIRCRAFT_KIND_HELICOPTER }, { "AS", AIRCRAFT_KIND_HELICOPTER }, { "MI", AIRCRAFT_KIND_HELICOPTER },
	{ "KA", AIRCRAFT_KIND_HELICOPTER }, { "R2", AIRCRAFT_KIND_HELICOPTER }, { "R4", AIRCRAFT_KIND_HELICOPTER },
	{ "R6", AIRCRAFT_KIND_HELICOPTER }, { "S6", AIRCRAFT_KIND_HELICOPTER }, { "S7", AIRCRAFT_KIND_HELICOPTER },
	{ "S9", AIRCRAFT_KIND_HELICOPTER }, { "H6", AIRCRAFT_KIND_HELICOPTER }, { "UH", AIRCRAFT_KIND_HELICOPTER },
	{ "F1", AIRCRAFT_KIND_FIGHTER }, { "F2", AIRCRAFT_KIND_FIGHTER }, { "F3", AIRCRAFT_KIND_FIGHTER },
	{ "SU", AIRCRAFT_KIND_FIGHTER }, { "MG", AIRCRAFT_KIND_FIGHTER },
	{ "C1", AIRCRAFT_KIND_LIGHT }, { "C2", AIRCRAFT_KIND_LIGHT }, { "C3", AIRCRAFT_KIND_LIGHT },
	{ "C4", AIRCRAFT_KIND_LIGHT }, { "P28", AIRCRAFT_KIND_LIGHT }, { "P32", AIRCRAFT_KIND_LIGHT },
	{ "PA", AIRCRAFT_KIND_LIGHT }, { "SR2", AIRCRAFT_KIND_LIGHT }, { "DA", AIRCRAFT_KIND_LIGHT },
	{ "BE", AIRCRAFT_KIND_LIGHT }, { "M20", AIRCRAFT_KIND_LIGHT }, { "RV", AIRCRAFT_KIND_LIGHT },
	{ "DR", AIRCRAFT_KIND_LIGHT }, { "TB", AIRCRAFT_KIND_LIGHT },
};

AircraftKind aircraft_kind(const Aircraft *one)
{
	// A rotorcraft says so, whatever its type is called.
	if (one->emitter[0] == 'A' && one->emitter[1] == '7')
		return AIRCRAFT_KIND_HELICOPTER;
	if (one->type[0]) {
		char word[AIRCRAFT_TYPE_MAX + 2];
		const int length = snprintf(word, sizeof word, " %s ", one->type);
		if (length > 2 && (size_t)length < sizeof word)
			for (uint32_t kind = 0; kind < AIRCRAFT_KINDS; kind++)
				if (strstr(KIND_TYPES[kind], word))
					return (AircraftKind)kind;
		for (size_t i = 0; i < sizeof KIND_STARTS / sizeof KIND_STARTS[0]; i++)
			if (strncmp(one->type, KIND_STARTS[i].starts, strlen(KIND_STARTS[i].starts)) == 0)
				return KIND_STARTS[i].kind;
	}
	const bool fast = one->speed_ms > 150.0f;
	if (one->emitter[0] == 'A')
		switch (one->emitter[1]) {
		case '1':
			return AIRCRAFT_KIND_LIGHT;
		case '2':
			return fast ? AIRCRAFT_KIND_BUSINESS : AIRCRAFT_KIND_TURBOPROP;
		case '3':
		case '4':
			return AIRCRAFT_KIND_NARROW;
		case '5':
			return AIRCRAFT_KIND_WIDE;
		case '6':
			return AIRCRAFT_KIND_FIGHTER;
		default:
			break;
		}
	// A glider, a balloon, an ultralight.
	if (one->emitter[0] == 'B')
		return AIRCRAFT_KIND_LIGHT;
	// Nothing said: what is high or fast is an airliner more often than not, and what is low and slow isn't.
	if (one->altitude_m > 6000.0f || one->speed_ms > 130.0f)
		return AIRCRAFT_KIND_NARROW;
	if (one->altitude_m < 2500.0f && one->speed_ms < 75.0f)
		return AIRCRAFT_KIND_LIGHT;
	return AIRCRAFT_KIND_TURBOPROP;
}

const char *aircraft_kind_name(AircraftKind kind)
{
	static const char *const names[AIRCRAFT_KINDS] = {
		[AIRCRAFT_KIND_NARROW] = "airliner",
		[AIRCRAFT_KIND_WIDE] = "wide-body airliner",
		[AIRCRAFT_KIND_FOUR] = "four-engined airliner",
		[AIRCRAFT_KIND_REGIONAL] = "regional jet",
		[AIRCRAFT_KIND_TURBOPROP] = "turboprop",
		[AIRCRAFT_KIND_BUSINESS] = "business jet",
		[AIRCRAFT_KIND_LIGHT] = "light aircraft",
		[AIRCRAFT_KIND_HELICOPTER] = "helicopter",
		[AIRCRAFT_KIND_FIGHTER] = "military jet",
	};
	return (unsigned)kind < AIRCRAFT_KINDS ? names[kind] : "";
}
