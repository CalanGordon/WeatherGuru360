#include "hangar.h"

#include <math.h>
#include <string.h>

#include "earth.h"
#include "fleet.h"
#include "vecmath.h"

static uint32_t get_u32(const uint8_t *at)
{
	return (uint32_t)at[0] << 24 | (uint32_t)at[1] << 16 | (uint32_t)at[2] << 8 | at[3];
}

static float metres(const uint8_t *at)
{
	return (float)((double)(int32_t)get_u32(at) / 100000.0);
}

bool hangar_open(Hangar *hangar, const void *file, size_t size_bytes)
{
	memset(hangar, 0, sizeof *hangar);
	const uint8_t *const bytes = file;
	if (!bytes || size_bytes < HANGAR_HEADER_BYTES || memcmp(bytes, HANGAR_MAGIC, 4) != 0)
		return false;
	const uint32_t models = get_u32(bytes + 4);
	const uint32_t pictures = get_u32(bytes + 8);
	const uint32_t vertices = get_u32(bytes + 12);
	const uint32_t indices = get_u32(bytes + 16);
	const uint32_t words = get_u32(bytes + 20);
	if (models != HANGAR_MODELS || pictures == 0 || pictures > HANGAR_PICTURES_MAX || vertices > 4000000 ||
		indices > 16000000 || words > 64000000)
		return false;
	const size_t tables = HANGAR_HEADER_BYTES + (size_t)models * HANGAR_MODEL_BYTES +
		(size_t)pictures * HANGAR_PICTURE_BYTES;
	const size_t index_bytes = ((size_t)indices + 1) / 2 * 4;
	if (size_bytes < tables + (size_t)vertices * HANGAR_VERTEX_BYTES + index_bytes + (size_t)words * 2)
		return false;
	const uint8_t *at = bytes + HANGAR_HEADER_BYTES;
	for (uint32_t i = 0; i < models; i++, at += HANGAR_MODEL_BYTES) {
		HangarModel *const model = &hangar->models[i];
		model->first_vertex = get_u32(at);
		model->vertex_count = get_u32(at + 4);
		model->first_index = get_u32(at + 8);
		model->index_count = get_u32(at + 12);
		model->picture = get_u32(at + 16);
		model->marks = get_u32(at + 20);
		model->length_m = metres(at + 24);
		model->span_m = metres(at + 28);
		model->height_m = metres(at + 32);
		model->reach_m = metres(at + 36);
		if (model->first_vertex > vertices || model->vertex_count > vertices - model->first_vertex ||
			model->vertex_count > 65535 || model->first_index > indices ||
			model->index_count > indices - model->first_index || model->index_count % 3 != 0 ||
			model->picture >= pictures || model->marks >= pictures || model->length_m < 1.0f || model->reach_m < 1.0f) {
			memset(hangar, 0, sizeof *hangar);
			return false;
		}
	}
	for (uint32_t i = 0; i < pictures; i++, at += HANGAR_PICTURE_BYTES) {
		HangarPicture *const picture = &hangar->pictures[i];
		picture->width = get_u32(at);
		picture->height = get_u32(at + 4);
		picture->levels = get_u32(at + 8);
		picture->first_word = get_u32(at + 12);
		picture->word_count = get_u32(at + 16);
		if (picture->width < 4 || picture->height < 4 || picture->width > 2048 || picture->height > 2048 ||
			picture->levels == 0 || picture->levels > 12 || picture->first_word > words ||
			picture->word_count > words - picture->first_word) {
			memset(hangar, 0, sizeof *hangar);
			return false;
		}
	}
	hangar->vertices = at;
	hangar->indices = hangar->vertices + (size_t)vertices * HANGAR_VERTEX_BYTES;
	hangar->words = hangar->indices + index_bytes;
	hangar->vertex_count = vertices;
	hangar->index_count = indices;
	hangar->word_count = words;
	hangar->picture_count = pictures;
	return true;
}

uint32_t hangar_word(const Hangar *hangar, uint32_t vertex, uint32_t word)
{
	return get_u32(hangar->vertices + ((size_t)vertex * HANGAR_VERTEX_WORDS + word) * 4);
}

uint32_t hangar_index(const Hangar *hangar, uint32_t index)
{
	const uint8_t *const at = hangar->indices + (size_t)index * 2;
	return (uint32_t)at[0] << 8 | at[1];
}

uint32_t hangar_picture_word(const Hangar *hangar, uint32_t word)
{
	const uint8_t *const at = hangar->words + (size_t)word * 2;
	return (uint32_t)at[0] << 8 | at[1];
}

void hangar_vertex_place(const HangarModel *model, const uint32_t words[HANGAR_VERTEX_WORDS], float place[3],
	float normal[3])
{
	place[0] = (float)(int16_t)(words[0] & 0xFFFFu) / 32767.0f * model->reach_m;
	place[1] = (float)(int16_t)(words[0] >> 16) / 32767.0f * model->reach_m;
	place[2] = (float)(int16_t)(words[1] & 0xFFFFu) / 32767.0f * model->reach_m;
	for (uint32_t axis = 0; axis < 3; axis++)
		normal[axis] = (float)(int8_t)(words[4] >> (axis * 8) & 0xFFu) / 127.0f;
}

// How long each type is, metres, for those drawn at another length than their model's: a type's four letters
// and its length in whole decimetres.
static const struct {
	char type[AIRCRAFT_TYPE_MAX];
	uint16_t decimetres;
} LENGTHS[] = {
	{ "A318", 314 }, { "A319", 338 }, { "A19N", 338 }, { "A320", 376 }, { "A20N", 376 }, { "A321", 445 },
	{ "A21N", 445 }, { "BCS1", 350 }, { "BCS3", 387 }, { "E170", 299 }, { "E75L", 317 }, { "E75S", 317 },
	{ "E190", 362 }, { "E195", 387 }, { "E290", 362 }, { "E295", 415 }, { "B733", 334 }, { "B734", 364 },
	{ "B735", 310 }, { "B736", 312 }, { "B737", 336 }, { "B37M", 356 }, { "B738", 395 }, { "B38M", 395 },
	{ "B739", 421 }, { "B39M", 422 }, { "B752", 473 }, { "B753", 544 }, { "B762", 485 }, { "B763", 549 },
	{ "B764", 614 }, { "B772", 637 }, { "B77L", 637 }, { "B773", 739 }, { "B77W", 739 }, { "B788", 567 },
	{ "B789", 628 }, { "B78X", 683 }, { "A306", 541 }, { "A310", 467 }, { "A332", 588 }, { "A333", 637 },
	{ "A338", 588 }, { "A339", 637 }, { "A359", 668 }, { "A35K", 738 }, { "MD11", 612 }, { "DC10", 555 },
	{ "A342", 594 }, { "A343", 637 }, { "A345", 679 }, { "A346", 753 }, { "A388", 727 }, { "B744", 707 },
	{ "B748", 763 }, { "B742", 707 }, { "C17", 530 }, { "IL76", 466 }, { "A124", 690 }, { "A400", 451 },
	{ "CRJ2", 268 }, { "CRJ7", 325 }, { "CRJ9", 362 }, { "CRJX", 391 }, { "E135", 264 }, { "E145", 299 },
	{ "F100", 355 }, { "F70", 309 }, { "B712", 378 }, { "MD82", 451 }, { "MD83", 451 }, { "MD88", 451 },
	{ "MD90", 465 }, { "AT43", 227 }, { "AT45", 227 }, { "AT46", 227 }, { "AT72", 272 }, { "AT75", 272 },
	{ "AT76", 272 }, { "DH8A", 223 }, { "DH8B", 223 }, { "DH8C", 257 }, { "DH8D", 328 }, { "SF34", 197 },
	{ "SB20", 273 }, { "F50", 253 }, { "E120", 200 }, { "C130", 298 }, { "C30J", 298 }, { "AN26", 238 },
	{ "B190", 176 }, { "B350", 142 }, { "BE20", 133 }, { "BE9L", 108 }, { "SW4", 181 }, { "JS41", 193 },
	{ "DHC6", 158 }, { "D228", 166 }, { "L410", 144 }, { "C208", 127 }, { "PC12", 144 }, { "TBM7", 107 },
	{ "TBM8", 107 }, { "TBM9", 107 }, { "P46T", 90 }, { "KODI", 104 }, { "GLF4", 269 }, { "GLF5", 294 },
	{ "GLF6", 304 }, { "GLEX", 303 }, { "GL5T", 296 }, { "GL7T", 338 }, { "CL30", 209 }, { "CL35", 209 },
	{ "CL60", 209 }, { "F900", 202 }, { "F2TH", 202 }, { "FA7X", 233 }, { "FA8X", 245 }, { "C25A", 145 },
	{ "C25B", 156 }, { "C25C", 163 }, { "C510", 127 }, { "C525", 130 }, { "C550", 144 }, { "C560", 149 },
	{ "C56X", 160 }, { "C680", 194 }, { "C68A", 190 }, { "C700", 222 }, { "C750", 221 }, { "LJ35", 148 },
	{ "LJ45", 177 }, { "LJ60", 179 }, { "LJ75", 177 }, { "E50P", 128 }, { "E55P", 156 }, { "E545", 208 },
	{ "E550", 208 }, { "H25B", 155 }, { "PC24", 168 }, { "HDJT", 130 }, { "SF50", 94 }, { "EC35", 122 },
	{ "EC45", 130 }, { "EC30", 127 }, { "EC25", 195 }, { "AS50", 129 }, { "AS65", 137 }, { "A109", 130 },
	{ "A139", 167 }, { "A169", 147 }, { "B06", 119 }, { "B407", 127 }, { "B412", 171 }, { "B429", 131 },
	{ "R22", 88 }, { "R44", 117 }, { "R66", 117 }, { "S76", 160 }, { "S92", 209 }, { "H60", 198 },
	{ "H47", 302 }, { "H64", 178 }, { "NH90", 196 }, { "EH10", 228 }, { "C150", 73 }, { "C152", 73 },
	{ "C172", 83 }, { "C182", 88 }, { "C206", 86 }, { "C210", 86 }, { "P28A", 73 }, { "SR20", 79 },
	{ "SR22", 79 }, { "DA40", 80 }, { "DA42", 86 }, { "BE36", 84 }, { "BE58", 91 }, { "PA34", 87 },
	{ "PA31", 105 }, { "F16", 150 }, { "F18", 171 }, { "F15", 194 }, { "F35", 157 }, { "EUFI", 160 },
	{ "HAWK", 124 }, { "T38", 141 },
};

// What a kind is drawn as when its type says no more, and how long: a regional jet is a business jet's
// shape, its engines at its tail, at an airliner's length.
static const struct {
	HangarKind model;
	float length_m;
} KIND_MODELS[AIRCRAFT_KINDS] = {
	[AIRCRAFT_KIND_NARROW] = { HANGAR_A320, 0.0f },
	[AIRCRAFT_KIND_WIDE] = { HANGAR_A350, 0.0f },
	[AIRCRAFT_KIND_FOUR] = { HANGAR_B747, 0.0f },
	[AIRCRAFT_KIND_REGIONAL] = { HANGAR_G650, 33.0f },
	[AIRCRAFT_KIND_TURBOPROP] = { HANGAR_ATR72, 0.0f },
	[AIRCRAFT_KIND_BUSINESS] = { HANGAR_G650, 18.0f },
	[AIRCRAFT_KIND_LIGHT] = { HANGAR_LIGHT, 0.0f },
	[AIRCRAFT_KIND_HELICOPTER] = { HANGAR_HELICOPTER, 0.0f },
	[AIRCRAFT_KIND_FIGHTER] = { HANGAR_F16, 0.0f },
};

static bool one_of(const char *type, const char *list)
{
	char word[AIRCRAFT_TYPE_MAX + 2];
	word[0] = ' ';
	size_t length = 0;
	while (length < AIRCRAFT_TYPE_MAX - 1 && type[length]) {
		word[1 + length] = type[length];
		length++;
	}
	word[1 + length] = ' ';
	word[2 + length] = 0;
	return length > 0 && strstr(list, word) != NULL;
}

HangarKind hangar_model_for(const Aircraft *one, float *length_m)
{
	const AircraftKind kind = aircraft_kind(one);
	HangarKind model = KIND_MODELS[kind].model;
	const char *const type = one->type;
	switch (kind) {
	case AIRCRAFT_KIND_NARROW:
		// Boeing's have the 737's nose and Airbus's and the rest the A320's.
		if (type[0] == 'B' && (type[1] == '7' || type[1] == '3'))
			model = HANGAR_B737;
		if (one_of(type, " P8 E737 B701 B703 B720 "))
			model = HANGAR_B737;
		break;
	case AIRCRAFT_KIND_WIDE:
		if (type[0] == 'B' || one_of(type, " K46 KC10 DC10 MD11 L101 "))
			model = HANGAR_B787;
		break;
	case AIRCRAFT_KIND_FOUR:
		if (type[0] == 'A' && type[1] == '3')
			model = HANGAR_A380;
		break;
	case AIRCRAFT_KIND_TURBOPROP:
		// One engine in the nose and a high wing, or two on a low wing; the rest are airliners.
		if (one_of(type, " C208 PC12 TBM7 TBM8 TBM9 P46T KODI PC6T DH2T DH3T PC21 PC7 PC9 TEX2 E314 "))
			model = HANGAR_CARAVAN;
		else if (one_of(type, " B190 B350 BE20 BE30 BE9L BE9T BE99 PAY1 PAY2 PAY3 PAY4 C441 C425 MU2 SW3 SW4 "
				"JS31 JS32 P180 L410 D228 DHC6 E110 AN28 C212 ") ||
			(!type[0] && one->emitter[0] == 'A' && one->emitter[1] == '2'))
			model = HANGAR_KING_AIR;
		break;
	default:
		break;
	}
	float length = KIND_MODELS[kind].length_m;
	for (size_t i = 0; i < sizeof LENGTHS / sizeof LENGTHS[0]; i++)
		if (strncmp(type, LENGTHS[i].type, AIRCRAFT_TYPE_MAX) == 0) {
			length = (float)LENGTHS[i].decimetres * 0.1f;
			break;
		}
	if (length_m)
		*length_m = length;
	return model;
}

const char *hangar_model_name(HangarKind kind)
{
	static const char *const names[HANGAR_MODELS] = {
		[HANGAR_A320] = "Airbus A320",
		[HANGAR_B737] = "Boeing 737",
		[HANGAR_B787] = "Boeing 787",
		[HANGAR_A350] = "Airbus A350",
		[HANGAR_A380] = "Airbus A380",
		[HANGAR_B747] = "Boeing 747",
		[HANGAR_ATR72] = "ATR 72",
		[HANGAR_KING_AIR] = "Beech King Air",
		[HANGAR_CARAVAN] = "Cessna Caravan",
		[HANGAR_G650] = "Gulfstream G650",
		[HANGAR_LIGHT] = "light aircraft",
		[HANGAR_HELICOPTER] = "helicopter",
		[HANGAR_F16] = "F-16",
	};
	return (unsigned)kind < HANGAR_MODELS ? names[kind] : "";
}

float hangar_least_px(float away)
{
	const float near = 0.0094f;
	const float share = (logf(fmaxf(away, 1e-7f)) - logf(near)) / (logf(HANGAR_WITHIN) - logf(near));
	return 40.0f - 18.0f * fminf(fmaxf(share, 0.0f), 1.0f);
}

void hangar_stand(const HangarModel *model, const Aircraft *one, const float fix[AIRCRAFT_FIX_FLOATS], float seconds,
	const Camera *camera, float length_m, float height, HangarStand *stand)
{
	// Where it has flown on to, the float's digits kept by taking the camera's place off in doubles.
	const double age = (double)seconds - (double)fix[7];
	const double moved[3] = { (double)fix[0] + (double)fix[3] * age, (double)fix[1] + (double)fix[4] * age,
		(double)fix[2] + (double)fix[5] * age };
	const double above = sqrt(moved[0] * moved[0] + moved[1] * moved[1] + moved[2] * moved[2]);
	const double out = (1.0 + (double)fix[6]) / above;
	double away = 0.0;
	for (int axis = 0; axis < 3; axis++) {
		const double from = moved[axis] * out - camera->eye_exact[axis];
		stand->from_eye[axis] = (float)from;
		away += from * from;
	}
	stand->away = (float)sqrt(away);
	const Vec3 sky = { (float)(moved[0] / above), (float)(moved[1] / above), (float)(moved[2] / above) };
	// The way it goes over the ground: the way its place moves, or north for one that has none.
	Vec3 way = { fix[3], fix[4], fix[5] };
	way = vec3_sub(way, vec3_scale(sky, vec3_dot(way, sky)));
	if (vec3_dot(way, way) < 1e-22f) {
		const Vec3 east = vec3_cross((Vec3){ 0.0f, 1.0f, 0.0f }, sky);
		way = vec3_cross(sky, vec3_dot(east, east) > 1e-12f ? east : (Vec3){ 1.0f, 0.0f, 0.0f });
	}
	way = vec3_normalize(way);
	// Its nose is up by as much as it climbs, and a little more, as a wing flies tipped up.
	const float speed = fmaxf(one->speed_ms, 20.0f);
	const float climb = fminf(fmaxf(atan2f(one->climb_ms, speed), -0.35f), 0.35f) + 0.035f;
	const Vec3 nose = vec3_add(vec3_scale(way, cosf(climb)), vec3_scale(sky, sinf(climb)));
	const Vec3 roof = vec3_sub(vec3_scale(sky, cosf(climb)), vec3_scale(way, sinf(climb)));
	const Vec3 left = vec3_cross(roof, nose);
	// Leaning to the right, its left wing is up.
	const float lean = fminf(fmaxf(one->roll, -1.2f), 1.2f);
	const Vec3 left_now = vec3_add(vec3_scale(left, cosf(lean)), vec3_scale(roof, sinf(lean)));
	const Vec3 roof_now = vec3_sub(vec3_scale(roof, cosf(lean)), vec3_scale(left, sinf(lean)));
	const float axes[3][3] = { { left_now.x, left_now.y, left_now.z }, { roof_now.x, roof_now.y, roof_now.z },
		{ nose.x, nose.y, nose.z } };
	memcpy(stand->left, axes[0], sizeof stand->left);
	memcpy(stand->up, axes[1], sizeof stand->up);
	memcpy(stand->nose, axes[2], sizeof stand->nose);
	// As long as its type is, or the least it is drawn at: its length in pixels is its length over how far
	// off it is, times half the frame's height over the tangent of half the view.
	const float as_long = length_m > 0.0f ? length_m : model->length_m;
	const float real_px = (float)((double)as_long / EARTH_RADIUS_M) / fmaxf(stand->away, 1e-12f) * height * 0.5f /
		camera->tan_half_fov_y;
	stand->scale = as_long / model->length_m * fmaxf(hangar_least_px(stand->away) / fmaxf(real_px, 1e-6f), 1.0f);
}

// How far a model's furthest vertex is from its middle as it is drawn, in Earth radii.
static float reach_of(const HangarModel *model, const HangarStand *stand)
{
	return (float)((double)model->reach_m / EARTH_RADIUS_M) * stand->scale;
}

bool hangar_in_view(const HangarModel *model, const HangarStand *stand, const Camera *camera)
{
	const float reach = reach_of(model, stand);
	const Vec3 from = { stand->from_eye[0], stand->from_eye[1], stand->from_eye[2] };
	const float ahead = vec3_dot(from, camera->forward);
	return ahead > -reach && fabsf(vec3_dot(from, camera->right)) <= (ahead + reach) * camera->tan_half_fov_x + reach &&
		fabsf(vec3_dot(from, camera->up)) <= (ahead + reach) * camera->tan_half_fov_y + reach;
}

uint32_t hangar_choose(const Hangar *hangar, const AircraftShown *shown, const Camera *camera, float seconds,
	float height, HangarChosen chosen[HANGAR_SHOWN_MAX], float *within)
{
	*within = 0.0f;
	if (!hangar || !shown || hangar->vertex_count == 0 || camera->height > HANGAR_WITHIN)
		return 0;
	// One that is within reach is within a few hundredths of a radian of the camera's place on the sphere,
	// even after five minutes' flying since it was heard: the rest are passed over by one sum each.
	const float eye_far = sqrtf(vec3_dot(camera->eye, camera->eye));
	const Vec3 under = vec3_scale(camera->eye, 1.0f / fmaxf(eye_far, 1e-6f));
	const float eye[3] = { camera->eye.x, camera->eye.y, camera->eye.z };
	uint32_t count = 0;
	// How far the nearest is that was in the view and found no room.
	float next = HANGAR_WITHIN;
	for (uint32_t i = 0; i < shown->count; i++) {
		const float *const fix = shown->fix[i];
		if (fix[0] * under.x + fix[1] * under.y + fix[2] * under.z < 0.9968f || seconds - fix[7] > (float)AIRCRAFT_BELIEVED_S)
			continue;
		float place[3];
		aircraft_place(fix, seconds, place);
		const float to[3] = { place[0] - eye[0], place[1] - eye[1], place[2] - eye[2] };
		const float far = sqrtf(to[0] * to[0] + to[1] * to[1] + to[2] * to[2]);
		if (far >= HANGAR_WITHIN || aircraft_hidden(eye, place))
			continue;
		HangarChosen one;
		one.index = i;
		float length_m = 0.0f;
		one.model = hangar_model_for(&shown->list[i], &length_m);
		hangar_stand(&hangar->models[one.model], &shown->list[i], fix, seconds, camera, length_m, height, &one.stand);
		if (!hangar_in_view(&hangar->models[one.model], &one.stand, camera))
			continue;
		// Kept in order, the furthest first: one that is nearer than the furthest kept takes its place.
		if (count == HANGAR_SHOWN_MAX) {
			if (one.stand.away >= chosen[0].stand.away) {
				next = fminf(next, one.stand.away);
				continue;
			}
			next = fminf(next, chosen[0].stand.away);
			memmove(&chosen[0], &chosen[1], (count - 1) * sizeof chosen[0]);
			count--;
		}
		uint32_t at = count;
		while (at > 0 && chosen[at - 1].stand.away < one.stand.away) {
			chosen[at] = chosen[at - 1];
			at--;
		}
		chosen[at] = one;
		count++;
	}
	if (count > 0)
		// Half the way from the furthest chosen to the nearest left out, so that a float's last digit decides
		// nothing.
		*within = (chosen[0].stand.away + next) * 0.5f;
	return count;
}

void hangar_slice(uint32_t rank, uint32_t count, float *nearest, float *furthest)
{
	const float each = 0.98f / (float)(count > 0 ? count : 1);
	*furthest = 0.99f - each * (float)rank;
	*nearest = *furthest - each * 0.9f;
}

void hangar_constants(const HangarModel *model, const HangarStand *stand, const Camera *camera, float aspect,
	float nearest, float furthest, float matrix[HANGAR_MATRIX_FLOATS], float constants[HANGAR_VERTEX_CONSTANTS])
{
	// Every vertex is within the model's reach of its middle, at the size it is drawn; the sheet behind it
	// is 1.7 of that past its middle (hangar_cover).
	const float reach = reach_of(model, stand);
	const float along = vec3_dot((Vec3){ stand->from_eye[0], stand->from_eye[1], stand->from_eye[2] },
		camera->forward);
	const float near_plane = fmaxf(along - reach * 1.2f, reach * 0.02f);
	const float far_plane = fmaxf(along, 0.0f) + reach * 2.0f;
	Mat4 projection = mat4_perspective(CAMERA_FOV_Y, aspect, near_plane, far_plane);
	// Its depth goes into its slice: z becomes z times the slice's thickness and w times where it starts.
	const float thick = furthest - nearest;
	for (int column = 0; column < 4; column++)
		projection.m[column * 4 + 2] = projection.m[column * 4 + 2] * thick + projection.m[column * 4 + 3] * nearest;
	const Mat4 turn = mat4_view((Vec3){ 0, 0, 0 }, camera->right, camera->up, camera->forward);
	const Mat4 whole = mat4_multiply(&projection, &turn);
	memcpy(matrix, whole.m, sizeof whole.m);
	memcpy(constants, stand->from_eye, 3 * sizeof(float));
	constants[3] = 1.0f / fmaxf(reach, 1e-20f);
	for (int axis = 0; axis < 3; axis++) {
		constants[4 + axis] = stand->left[axis] * reach;
		constants[8 + axis] = stand->up[axis] * reach;
		constants[12 + axis] = stand->nose[axis] * reach;
	}
	constants[7] = constants[11] = constants[15] = 0.0f;
}

void hangar_cover(const HangarModel *model, const HangarStand *stand, const Camera *camera,
	float constants[HANGAR_VERTEX_CONSTANTS])
{
	const float reach = reach_of(model, stand);
	const Vec3 from = { stand->from_eye[0], stand->from_eye[1], stand->from_eye[2] };
	const float along = vec3_dot(from, camera->forward);
	// How far ahead of the camera the sheet stands, square to the way it looks.
	const float behind = fmaxf(along, 0.0f) + reach * 1.7f;
	Vec3 middle = vec3_scale(camera->forward, behind);
	// Half its side: with the camera in the model or beside it, more than the frame is wide at that distance.
	float half = behind * 4.0f;
	if (along > reach * 1.05f && stand->away > reach * 1.05f) {
		// The model is inside a ball that the camera sees as a cone: how far off the middle of the view the
		// cone's middle is, and half its width. On the sheet it reaches furthest outward from the view's
		// middle, and less every other way.
		const float off = acosf(fminf(fmaxf(along / stand->away, 0.0f), 1.0f));
		const float wide = asinf(fminf(reach / stand->away, 1.0f));
		if (off + wide < 1.35f) {
			half = behind * (tanf(off + wide) - tanf(off)) * 1.08f;
			middle = vec3_scale(from, behind / along);
		}
	}
	constants[0] = middle.x;
	constants[1] = middle.y;
	constants[2] = middle.z;
	constants[3] = 1.0f;
	const float right[3] = { camera->right.x, camera->right.y, camera->right.z };
	const float up[3] = { camera->up.x, camera->up.y, camera->up.z };
	for (int axis = 0; axis < 3; axis++) {
		constants[4 + axis] = right[axis] * half;
		constants[8 + axis] = up[axis] * half;
		constants[12 + axis] = 0.0f;
	}
	constants[7] = constants[11] = constants[15] = 0.0f;
}

void hangar_pixel_constants(const float place[3], const float sun[3], float shown, float constants[40])
{
	_Static_assert(FLEET_PIXEL_CONSTANTS == 40, "fleet.frag takes ten vec4");
	// By night an aircraft is lit at the least by this much, of the day's light: the moon's alone leaves a
	// model black on a black sky.
	static const float least[3] = { 0.34f, 0.38f, 0.46f };
	// An aircraft has no paint that the app chooses: its picture is as its maker made it.
	static const float no_paint[3] = { 1.0f, 1.0f, 1.0f };
	const double far = sqrt((double)place[0] * place[0] + (double)place[1] * place[1] + (double)place[2] * place[2]);
	const double scale = far > 1e-9 ? 1.0 / far : 1.0;
	const double towards[3] = { place[0] * scale, place[1] * scale, place[2] * scale };
	fleet_pixel_constants(towards, sun, no_paint, shown, false, false, constants);
	// The light's colour is the sixth of the ten.
	for (int channel = 0; channel < 3; channel++)
		constants[20 + channel] = fmaxf(constants[20 + channel], least[channel]);
}
