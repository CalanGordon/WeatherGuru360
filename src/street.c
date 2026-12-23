#include "street.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"

static const double PI = 3.14159265358979323846;
// The most photographs an answer is asked to hold.
enum { ASKED_MOST = STREET_ASKED_MAX };
// Nothing of a mesh is drawn further off than this, metres, nor nearer the camera than that: the sky's vertices
// are anywhere, and what is at the lens is noise.
static const float DEPTH_MOST = 200.0f;
static const float DEPTH_LEAST = 0.1f;
// How far over its ground a camera is taken to be: by its mesh, where that has ground about the camera, and
// between these; else this, a car's roof.
static const float CAMERA_LEAST_M = 1.2f;
static const float CAMERA_MOST_M = 4.0f;
static const float CAMERA_USUAL_M = 2.2f;
static const float GROUND_WITHIN_M = 15.0f;
enum { GROUND_SAMPLES_LEAST = 8 };
// Photographs taken this close together, metres, looking this nearly the same way, show the same thing twice.
static const double SAME_SPOT_M = 1.0;
static const double SAME_WAY = 0.94;
static const int64_t ONE_VISIT_S = 86400;

void street_query(char query[STREET_QUERY_MAX], double lat, double lon, double reach_m)
{
	const double degrees = 180.0 / PI;
	const double up = reach_m / 6378137.0 * degrees;
	const double cos_lat = cos(lat) > 0.05 ? cos(lat) : 0.05;
	const double across = up / cos_lat;
	(void)snprintf(query, STREET_QUERY_MAX, "https://graph.mapillary.com/images?bbox=%.6f,%.6f,%.6f,%.6f&limit=%d"
		"&fields=id,camera_type,camera_parameters,computed_geometry,computed_rotation,atomic_scale,captured_at,"
		"creator,sequence,width,height,thumb_1024_url,mesh", lon * degrees - across, lat * degrees - up,
		lon * degrees + across,
		lat * degrees + up, (int)ASKED_MOST);
}

// So many numbers of an array, as doubles. False if it has fewer or one isn't a number.
static bool numbers(Json array, double *values, uint32_t count)
{
	Json element;
	if (!json_first(array, &element))
		return false;
	for (uint32_t i = 0; i < count; i++) {
		if (!json_number(element, &values[i]))
			return false;
		if (i + 1 < count && !json_next(&element))
			return false;
	}
	return true;
}

uint32_t street_read(const char *json, size_t size_bytes, StreetPhoto *photos, uint32_t room)
{
	const Json answer = json_text(json, size_bytes);
	Json data;
	Json element;
	if (!json_member(answer, "data", &data) || !json_first(data, &element))
		return 0;
	uint32_t count = 0;
	do {
		if (count >= room)
			break;
		StreetPhoto *const photo = &photos[count];
		memset(photo, 0, sizeof *photo);
		Json value;
		Json inner;
		char kind[24];
		if (!json_member(element, "id", &value) || !json_string(value, photo->id, sizeof photo->id))
			continue;
		if (!json_member(element, "camera_type", &value) || !json_string(value, kind, sizeof kind))
			continue;
		photo->spherical = strcmp(kind, "spherical") == 0 || strcmp(kind, "equirectangular") == 0;
		// A fisheye's picture is bent as neither of the two the shader knows.
		if (!photo->spherical && strcmp(kind, "perspective") != 0 && strcmp(kind, "brown") != 0)
			continue;
		double place[2];
		if (!json_member(element, "computed_geometry", &value) || !json_member(value, "coordinates", &inner) ||
			!numbers(inner, place, 2))
			continue;
		photo->lon = place[0] * PI / 180.0;
		photo->lat = place[1] * PI / 180.0;
		// A photograph Mapillary could place among the others has a way it looked; one it couldn't has none.
		if (!json_member(element, "computed_rotation", &value) || !numbers(value, photo->rotation, 3))
			continue;
		if (photo->rotation[0] == 0.0 && photo->rotation[1] == 0.0 && photo->rotation[2] == 0.0)
			continue;
		double lens[3] = { 0.5, 0.0, 0.0 };
		if (!photo->spherical && (!json_member(element, "camera_parameters", &value) || !numbers(value, lens, 3)))
			continue;
		if (!(lens[0] > 0.05 && lens[0] < 20.0))
			continue;
		photo->focal = (float)lens[0];
		photo->k1 = (float)lens[1];
		photo->k2 = (float)lens[2];
		double number = 1.0;
		photo->scale = json_member(element, "atomic_scale", &value) && json_number(value, &number) && number > 0.01 &&
			number < 100.0 ? (float)number : 1.0f;
		double width = 1.0;
		double height = 1.0;
		if (json_member(element, "width", &value))
			(void)json_number(value, &width);
		if (json_member(element, "height", &value))
			(void)json_number(value, &height);
		if (!(width >= 1.0) || !(height >= 1.0))
			width = height = 1.0;
		const double longer = width > height ? width : height;
		photo->across = (float)(longer / width);
		photo->down = (float)(longer / height);
		if (json_member(element, "captured_at", &value) && json_number(value, &number))
			photo->taken = (int64_t)(number / 1000.0);
		if (json_member(element, "creator", &value) && json_member(value, "username", &inner))
			(void)json_string(inner, photo->creator, sizeof photo->creator);
		if (json_member(element, "sequence", &value))
			(void)json_string(value, photo->sequence, sizeof photo->sequence);
		// The name goes on the screen in xsdk's font and into no address: what isn't plain ASCII is a ?.
		for (char *c = photo->creator; *c; c++)
			if (*c < 0x20 || *c > 0x7E || *c == '\\' || *c == '%')
				*c = '?';
		if (!json_member(element, "thumb_1024_url", &value) ||
			!json_string(value, photo->picture_url, sizeof photo->picture_url))
			continue;
		if (!json_member(element, "mesh", &value) || !json_member(value, "url", &inner) ||
			!json_string(inner, photo->mesh_url, sizeof photo->mesh_url))
			continue;
		if (strncmp(photo->picture_url, "https://", 8) != 0 || strncmp(photo->mesh_url, "https://", 8) != 0)
			continue;
		count++;
	} while (json_next(&element));
	return count;
}

// The world's axes into the camera's, from an angle about an axis: its rows are the camera's right, down and
// ahead, each as east, north and up.
static void turn_of(const double rotation[3], double turn[3][3])
{
	const double angle = sqrt(rotation[0] * rotation[0] + rotation[1] * rotation[1] + rotation[2] * rotation[2]);
	const double k[3] = { rotation[0] / angle, rotation[1] / angle, rotation[2] / angle };
	const double c = cos(angle);
	const double s = sin(angle);
	const double rest = 1.0 - c;
	turn[0][0] = c + k[0] * k[0] * rest;
	turn[0][1] = k[0] * k[1] * rest - k[2] * s;
	turn[0][2] = k[0] * k[2] * rest + k[1] * s;
	turn[1][0] = k[1] * k[0] * rest + k[2] * s;
	turn[1][1] = c + k[1] * k[1] * rest;
	turn[1][2] = k[1] * k[2] * rest - k[0] * s;
	turn[2][0] = k[2] * k[0] * rest - k[1] * s;
	turn[2][1] = k[2] * k[1] * rest + k[0] * s;
	turn[2][2] = c + k[2] * k[2] * rest;
}

// A place's own axes on the sphere: east, north and up, as src/camera.c has them.
static void place_axes(double lat, double lon, double east[3], double north[3], double up[3])
{
	up[0] = cos(lat) * sin(lon);
	up[1] = sin(lat);
	up[2] = cos(lat) * cos(lon);
	const double level = sqrt(up[0] * up[0] + up[2] * up[2]);
	east[0] = level > 1e-12 ? up[2] / level : 1.0;
	east[1] = 0.0;
	east[2] = level > 1e-12 ? -up[0] / level : 0.0;
	north[0] = up[1] * east[2] - up[2] * east[1];
	north[1] = up[2] * east[0] - up[0] * east[2];
	north[2] = up[0] * east[1] - up[1] * east[0];
}

// A number of a protocol buffer that takes as many bytes as it needs. False past the file's end.
static bool varint(const uint8_t *file, size_t size_bytes, size_t *at, uint64_t *value)
{
	*value = 0;
	for (uint32_t shift = 0; shift < 64 && *at < size_bytes; shift += 7) {
		const uint8_t byte = file[(*at)++];
		*value |= (uint64_t)(byte & 0x7Fu) << shift;
		if (!(byte & 0x80u))
			return true;
	}
	return false;
}

static float float_at(const uint8_t *bytes)
{
	const uint32_t bits = (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16 |
		(uint32_t)bytes[3] << 24;
	float value;
	memcpy(&value, &bits, sizeof value);
	return value;
}

// Mapillary's mesh file, a protocol buffer: field 1 the vertices, three floats each in the camera's frame, and
// field 2 the triangles' corners, each field's numbers one by one or packed together. With no `places` and
// `corners` it only counts. False if the file isn't one.
static bool mesh_file(const uint8_t *file, size_t size_bytes, float *places, uint32_t *place_count, uint32_t *corners,
	uint32_t *corner_count)
{
	uint32_t floats = 0;
	uint32_t indices = 0;
	size_t at = 0;
	while (at < size_bytes) {
		uint64_t tag = 0;
		if (!varint(file, size_bytes, &at, &tag))
			return false;
		const uint32_t field = (uint32_t)(tag >> 3);
		const uint32_t wire = (uint32_t)(tag & 7u);
		uint64_t length = 0;
		if (wire == 5) {
			if (size_bytes - at < 4)
				return false;
			if (field == 1) {
				if (places)
					places[floats] = float_at(file + at);
				floats++;
			}
			at += 4;
		} else if (wire == 0) {
			if (!varint(file, size_bytes, &at, &length))
				return false;
			if (field == 2) {
				if (corners)
					corners[indices] = (uint32_t)length;
				indices++;
			}
		} else if (wire == 2) {
			if (!varint(file, size_bytes, &at, &length) || length > size_bytes - at)
				return false;
			const size_t end = at + (size_t)length;
			if (field == 1) {
				for (; at + 4 <= end; at += 4, floats++)
					if (places)
						places[floats] = float_at(file + at);
			} else if (field == 2) {
				while (at < end) {
					uint64_t corner = 0;
					if (!varint(file, end, &at, &corner))
						return false;
					if (corners)
						corners[indices] = (uint32_t)corner;
					indices++;
				}
			}
			at = end;
		} else if (wire == 1) {
			if (size_bytes - at < 8)
				return false;
			at += 8;
		} else {
			return false;
		}
		if (floats > 3u * 1000000u || indices > 3u * 1000000u)
			return false;
	}
	*place_count = floats / 3;
	*corner_count = indices - indices % 3;
	return floats >= 9 && indices >= 3;
}

static int by_size(const void *a, const void *b)
{
	const float x = *(const float *)a;
	const float y = *(const float *)b;
	return (x > y) - (x < y);
}

bool street_mesh_make(StreetMesh *mesh, const StreetPhoto *photo, const uint8_t *file, size_t size_bytes,
	float ground_m, double radius_m)
{
	memset(mesh, 0, sizeof *mesh);
	uint32_t place_count = 0;
	uint32_t corner_count = 0;
	if (!mesh_file(file, size_bytes, NULL, &place_count, NULL, &corner_count))
		return false;
	// A panorama's triangles have their corners each to themselves (below).
	const uint32_t vertex_count = photo->spherical ? corner_count : place_count;
	if (place_count > STREET_VERTICES_MAX || vertex_count > STREET_VERTICES_MAX ||
		corner_count / 3 > STREET_TRIANGLES_MAX)
		return false;
	float *const places = malloc((size_t)place_count * 3 * sizeof *places);
	uint32_t *const corners = malloc((size_t)corner_count * sizeof *corners);
	// Each vertex in the world's axes at the camera, east, north and up, metres, and whether it can be drawn.
	float *const world = malloc((size_t)place_count * 3 * sizeof *world);
	bool *const sound = malloc((size_t)place_count * sizeof *sound);
	float *const downs = malloc((size_t)place_count * sizeof *downs);
	mesh->vertices = calloc((size_t)vertex_count * STREET_VERTEX_FLOATS, sizeof *mesh->vertices);
	mesh->indices = malloc((size_t)corner_count * sizeof *mesh->indices);
	bool made = places && corners && world && sound && downs && mesh->vertices && mesh->indices &&
		mesh_file(file, size_bytes, places, &place_count, corners, &corner_count);
	if (made) {
		double turn[3][3];
		turn_of(photo->rotation, turn);
		uint32_t down_count = 0;
		for (uint32_t i = 0; i < place_count; i++) {
			float *const p = &places[i * 3];
			for (int axis = 0; axis < 3; axis++)
				p[axis] /= photo->scale;
			// Brought to no further than the furthest drawn, along its own ray from the camera.
			const float depth = photo->spherical ? sqrtf(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]) : p[2];
			sound[i] = depth == depth && depth > 1e-4f;
			if (sound[i]) {
				const float bounded = fminf(fmaxf(depth, DEPTH_LEAST), DEPTH_MOST);
				for (int axis = 0; axis < 3; axis++)
					p[axis] *= bounded / depth;
			}
			for (int axis = 0; axis < 3; axis++)
				world[i * 3 + axis] = (float)(turn[0][axis] * (double)p[0] + turn[1][axis] * (double)p[1] +
					turn[2][axis] * (double)p[2]);
			const float *const w = &world[i * 3];
			if (sound[i] && -w[2] > 0.3f && hypotf(w[0], w[1]) < GROUND_WITHIN_M)
				downs[down_count++] = -w[2];
		}
		// The ground about the camera is the lowest of the mesh there, but for a few vertices under it.
		mesh->camera_m = CAMERA_USUAL_M;
		if (down_count >= GROUND_SAMPLES_LEAST) {
			qsort(downs, down_count, sizeof *downs, by_size);
			mesh->camera_m = fminf(fmaxf(downs[down_count * 3 / 4], CAMERA_LEAST_M), CAMERA_MOST_M);
		}
		double east[3];
		double north[3];
		double up[3];
		place_axes(photo->lat, photo->lon, east, north, up);
		const double lift = 1.0 + ((double)ground_m + (double)mesh->camera_m) / radius_m;
		for (int axis = 0; axis < 3; axis++)
			mesh->origin[axis] = up[axis] * lift;

		for (uint32_t i = 0; i < corner_count; i += 3) {
			const uint32_t *const corner = &corners[i];
			if (corner[0] >= place_count || corner[1] >= place_count || corner[2] >= place_count ||
				!sound[corner[0]] || !sound[corner[1]] || !sound[corner[2]])
				continue;
			float first_u = 0.0f;
			for (uint32_t k = 0; k < 3; k++) {
				// A panorama's left edge is its right edge: a triangle over that seam has its corners on one
				// side of it, past the picture's edge, where the picture comes round again.
				const uint32_t vertex = photo->spherical ? mesh->vertex_count++ : corner[k];
				float *const out = &mesh->vertices[(size_t)vertex * STREET_VERTEX_FLOATS];
				const float *const p = &places[corner[k] * 3];
				const float *const w = &world[corner[k] * 3];
				for (int axis = 0; axis < 3; axis++) {
					out[axis] = (float)((east[axis] * (double)w[0] + north[axis] * (double)w[1] +
						up[axis] * (double)w[2]) / radius_m);
					out[3 + axis] = p[axis];
				}
				out[6] = out[7] = 0.0f;
				if (photo->spherical) {
					float u = atan2f(p[0], p[2]) / (2.0f * (float)PI) + 0.5f;
					if (k == 0)
						first_u = u;
					u += u - first_u > 0.5f ? -1.0f : u - first_u < -0.5f ? 1.0f : 0.0f;
					out[6] = u;
					out[7] = 0.5f + atan2f(p[1], hypotf(p[0], p[2])) / (float)PI;
				}
				mesh->indices[mesh->index_count++] = (uint16_t)vertex;
			}
		}
		if (!photo->spherical)
			mesh->vertex_count = place_count;
		made = mesh->index_count >= 3;
	}
	free(places);
	free(corners);
	free(world);
	free(sound);
	free(downs);
	if (!made)
		street_mesh_free(mesh);
	return made;
}

void street_mesh_free(StreetMesh *mesh)
{
	free(mesh->vertices);
	free(mesh->indices);
	memset(mesh, 0, sizeof *mesh);
}

double street_away(const StreetPhoto *photo, const double towards[3], double radius_m)
{
	const double at[3] = { cos(photo->lat) * sin(photo->lon), sin(photo->lat), cos(photo->lat) * cos(photo->lon) };
	const double apart[3] = { at[0] - towards[0], at[1] - towards[1], at[2] - towards[2] };
	return sqrt(apart[0] * apart[0] + apart[1] * apart[1] + apart[2] * apart[2]) * radius_m;
}

uint32_t street_choose(const StreetPhoto *photos, uint32_t count, const double towards[3], double radius_m,
	double reach_m, uint32_t *chosen, uint32_t most)
{
	uint32_t nearest = count;
	double nearest_m = 0.0;
	for (uint32_t i = 0; i < count; i++) {
		const double away = street_away(&photos[i], towards, radius_m);
		if (nearest == count || away < nearest_m) {
			nearest = i;
			nearest_m = away;
		}
	}
	if (nearest == count || nearest_m > reach_m)
		return 0;
	uint32_t chosen_count = 0;
	double chosen_m[32];
	most = most < 32 ? most : 32;
	for (uint32_t i = 0; i < count; i++) {
		const double away = street_away(&photos[i], towards, radius_m);
		const int64_t apart_s = photos[i].taken - photos[nearest].taken;
		if (away > reach_m || apart_s > ONE_VISIT_S || apart_s < -ONE_VISIT_S)
			continue;
		// In its place among those chosen so far, the nearest first; the furthest falls off the end.
		uint32_t place = chosen_count;
		while (place > 0 && chosen_m[place - 1] > away)
			place--;
		if (place >= most)
			continue;
		const uint32_t last = chosen_count < most ? chosen_count : most - 1;
		for (uint32_t k = last; k > place; k--) {
			chosen[k] = chosen[k - 1];
			chosen_m[k] = chosen_m[k - 1];
		}
		chosen[place] = i;
		chosen_m[place] = away;
		chosen_count = chosen_count < most ? chosen_count + 1 : most;
	}
	// Of two from one spot that look the same way, the further from the place goes.
	uint32_t kept = 0;
	for (uint32_t i = 0; i < chosen_count; i++) {
		const StreetPhoto *const photo = &photos[chosen[i]];
		double turn[3][3];
		turn_of(photo->rotation, turn);
		bool twice = false;
		for (uint32_t k = 0; k < kept && !twice; k++) {
			const StreetPhoto *const other = &photos[chosen[k]];
			const double at[3] = { cos(other->lat) * sin(other->lon), sin(other->lat),
				cos(other->lat) * cos(other->lon) };
			double other_turn[3][3];
			turn_of(other->rotation, other_turn);
			const double same_way = turn[2][0] * other_turn[2][0] + turn[2][1] * other_turn[2][1] +
				turn[2][2] * other_turn[2][2];
			twice = street_away(photo, at, radius_m) < SAME_SPOT_M && same_way > SAME_WAY &&
				photo->spherical == other->spherical;
		}
		if (!twice)
			chosen[kept++] = chosen[i];
	}
	return kept;
}

void street_vertex_constants(const double origin[3], const double eye[3], float depth,
	float constants[STREET_VERTEX_CONSTANTS])
{
	for (int axis = 0; axis < 3; axis++)
		constants[axis] = (float)(origin[axis] - eye[axis]);
	constants[3] = depth;
}

void street_pixel_constants(const StreetPhoto *photo, float daylight, float across, float down,
	float cover, float constants[STREET_PIXEL_CONSTANTS])
{
	constants[0] = photo->focal * photo->across;
	constants[1] = photo->focal * photo->down;
	constants[2] = photo->k1;
	constants[3] = photo->k2;
	constants[4] = photo->spherical ? 1.0f : 0.0f;
	constants[5] = daylight;
	constants[6] = across;
	constants[7] = down;
	constants[8] = cover;
	constants[9] = constants[10] = constants[11] = 0.0f;
}

// A hop is to a photograph taken no nearer and no further than these, metres; a turn asks for one this far
// round from the way travelled; and the next photograph may lie this far off the way asked for, and its camera
// have looked this far off the way to it.
static const double HOP_LEAST_M = 2.0;
static const double HOP_MOST_M = 25.0;
static const double TURN_ASKED = 70.0 * 3.14159265358979323846 / 180.0;
static const double OFF_AHEAD_MOST = 40.0 * 3.14159265358979323846 / 180.0;
static const double OFF_TURN_MOST = 55.0 * 3.14159265358979323846 / 180.0;
static const double LOOKS_OFF_MOST = 65.0 * 3.14159265358979323846 / 180.0;
static const double TURNED_LEAST = 30.0 * 3.14159265358979323846 / 180.0;
static const double MATES_M = 1.0;
static const int64_t MATES_S = 3;

// An angle as one from -pi to pi.
static double within_turn(double angle)
{
	while (angle > PI)
		angle -= 2.0 * PI;
	while (angle < -PI)
		angle += 2.0 * PI;
	return angle;
}

double street_facing(const StreetPhoto *photo)
{
	double turn[3][3];
	turn_of(photo->rotation, turn);
	return atan2(turn[2][0], turn[2][1]);
}

void street_way(const StreetPhoto *from, const StreetPhoto *to, double radius_m, double *bearing, double *metres)
{
	const double north = (to->lat - from->lat) * radius_m;
	const double east = within_turn(to->lon - from->lon) * cos(from->lat) * radius_m;
	*bearing = atan2(east, north);
	*metres = sqrt(east * east + north * north);
}

bool street_mates(const StreetPhoto *a, const StreetPhoto *b, double radius_m)
{
	double bearing;
	double metres;
	street_way(a, b, radius_m, &bearing, &metres);
	const int64_t apart = a->taken - b->taken;
	return metres < MATES_M && apart <= MATES_S && apart >= -MATES_S;
}

bool street_next(const StreetPhoto *photos, uint32_t count, const StreetPhoto *from, double heading, int turn,
	double radius_m, uint32_t *next, double *heading_after)
{
	const double asked = heading + (turn == STREET_LEFT ? -TURN_ASKED : turn == STREET_RIGHT ? TURN_ASKED :
		turn == STREET_BACK ? PI : 0.0);
	const double off_most = turn == STREET_AHEAD ? OFF_AHEAD_MOST : OFF_TURN_MOST;
	bool found = false;
	double best = 0.0;
	for (uint32_t i = 0; i < count; i++) {
		const StreetPhoto *const to = &photos[i];
		if (strcmp(to->id, from->id) == 0)
			continue;
		double bearing;
		double metres;
		street_way(from, to, radius_m, &bearing, &metres);
		if (metres < HOP_LEAST_M || metres > HOP_MOST_M)
			continue;
		const double off = fabs(within_turn(bearing - asked));
		if (off > off_most)
			continue;
		// A photograph shows where the car goes only if its camera looked that way; a panorama looks every way.
		const double after = to->spherical ? bearing : street_facing(to);
		if (fabs(within_turn(after - bearing)) > LOOKS_OFF_MOST)
			continue;
		// A turn ends looking another way than before it.
		const double turned = within_turn(after - heading);
		if ((turn == STREET_LEFT && turned > -TURNED_LEAST) || (turn == STREET_RIGHT && turned < TURNED_LEAST))
			continue;
		// And onto a street: a photograph with another ahead of it. A camera that only looked aside is none.
		uint32_t onward;
		double onward_heading;
		if ((turn == STREET_LEFT || turn == STREET_RIGHT) &&
			!street_next(photos, count, to, after, STREET_AHEAD, radius_m, &onward, &onward_heading))
			continue;
		// The nearest along the way asked for; one of the same drive, or the same day, before a stranger.
		double score = metres * (1.0 + off * 2.0);
		const int64_t apart = to->taken - from->taken;
		if (from->sequence[0] && strcmp(from->sequence, to->sequence) == 0)
			score *= 0.5;
		else if (apart < ONE_VISIT_S && apart > -ONE_VISIT_S)
			score *= 0.7;
		if (!found || score < best) {
			found = true;
			best = score;
			*next = i;
			*heading_after = after;
		}
	}
	return found;
}

bool street_enter(const StreetPhoto *photos, uint32_t count, const double towards[3], double heading,
	double radius_m, double reach_m, uint32_t *entry, double *heading_after)
{
	bool found = false;
	double best = 0.0;
	for (uint32_t i = 0; i < count; i++) {
		const double away = street_away(&photos[i], towards, radius_m);
		if (away > reach_m)
			continue;
		const double facing = photos[i].spherical ? heading : street_facing(&photos[i]);
		const double off = fabs(within_turn(facing - heading));
		// The nearest, a camera that looked the car's way before one that looked across it or back.
		const double score = away + off * 12.0;
		if (!found || score < best) {
			found = true;
			best = score;
			*entry = i;
			*heading_after = facing;
		}
	}
	return found;
}
