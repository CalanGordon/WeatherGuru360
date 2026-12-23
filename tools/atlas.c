// Makes atlas.bin, the borders and the names the app has built in (src/atlas.h), from Natural Earth's GeoJSON
// (naturalearthdata.com, public domain). The build runs it on GitHub's machine, never the console:
//
//     atlas <the folder of Natural Earth's .geojson files> <atlas.bin>
//
// It takes the borders between countries, thinned to the corners the sphere needs to have them within 150 m;
// each country's name and where its label goes; the towns, the capitals among them; the airports; and the
// mountains with their heights.

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/atlas.h"
#include "../src/json.h"

enum {
	LINES_MAX = 1 << 18,
	POINTS_MAX = 400000,
	PLACES_MAX = 16384,
	NAMES_MAX = 1 << 20,
	NAME_MAX = 48,
	PATH_MAX_BYTES = 1024,
};

// A corner is dropped from a level of the borders if it lies within this of the straight line between the
// corners kept on either side: 150 m, 1.5 km and 12 km, in Earth radii (src/atlas.h has what the levels are
// for). And how far apart the points put into a line before that are, in degrees.
static const double THIN_RADII[ATLAS_LEVELS] = { 150.0 / 6371000.0, 1500.0 / 6371000.0, 12000.0 / 6371000.0 };
static const double STEP_DEGREES = 0.25;

typedef struct {
	double lon;
	double lat;
	// The same place as a unit vector from the Earth's centre.
	double at[3];
} Point;

typedef struct {
	uint32_t first;
	uint32_t count;
	uint32_t kind;
	uint32_t level;
} Line;

typedef struct {
	double lon;
	double lat;
	uint32_t name;
	uint32_t kind;
	uint32_t rank;
	int32_t extra;
} Place;

static Line lines[LINES_MAX];
static uint32_t line_count;
static Point points[POINTS_MAX];
static uint32_t point_count;
static Point line_points[POINTS_MAX];
static double line_off[POINTS_MAX];
static Place places[PLACES_MAX];
static uint32_t place_count;
static char names[NAMES_MAX];
static uint32_t names_bytes;
static uint32_t points_read;
static uint32_t line_length;

static _Noreturn void fail(const char *what, const char *which)
{
	fprintf(stderr, "atlas: %s%s%s\n", what, which ? ": " : "", which ? which : "");
	exit(1);
}

static char *read_file(const char *folder, const char *name, size_t *size_bytes)
{
	char path[PATH_MAX_BYTES];
	if (snprintf(path, sizeof path, "%s/%s", folder, name) >= (int)sizeof path)
		fail("a path is too long", name);
	FILE *const file = fopen(path, "rb");
	if (!file)
		fail("can't open", path);
	if (fseek(file, 0, SEEK_END) != 0)
		fail("can't read", path);
	const long size = ftell(file);
	rewind(file);
	char *const bytes = size > 0 ? malloc((size_t)size) : NULL;
	if (!bytes || fread(bytes, 1, (size_t)size, file) != (size_t)size)
		fail("can't read", path);
	fclose(file);
	*size_bytes = (size_t)size;
	return bytes;
}

// The features of a file of GeoJSON.
static Json features_of(const char *text, size_t size_bytes, const char *name)
{
	Json features;
	if (!json_member(json_text(text, size_bytes), "features", &features) || json_kind(features) != '[')
		fail("no features in", name);
	return features;
}

static double number_of(Json object, const char *name, double otherwise)
{
	Json value;
	double number;
	return json_member(object, name, &value) && json_number(value, &number) ? number : otherwise;
}

// A name the console's font can draw, which has Latin with its accents and no more: code points to U+017F as
// they are, the curly quotes as straight ones, and anything else left out. False if that leaves nothing, or
// left something out and `whole` asks for all of it.
static bool font_name(const char *from, char *to, size_t room, bool whole)
{
	size_t length = 0;
	bool all = true;
	for (const unsigned char *at = (const unsigned char *)from; *at;) {
		uint32_t point = *at;
		uint32_t bytes = 1;
		if (point >= 0xF0)
			bytes = 4;
		else if (point >= 0xE0)
			bytes = 3;
		else if (point >= 0xC0)
			bytes = 2;
		if (bytes > 1) {
			point &= 0xFFu >> (bytes + 1);
			for (uint32_t i = 1; i < bytes; i++) {
				if ((at[i] & 0xC0) != 0x80)
					return false;
				point = point << 6 | (at[i] & 0x3F);
			}
		}
		if (point == 0x2018 || point == 0x2019 || point == 0x02BB || point == 0x02BC) {
			if (length + 1 >= room)
				break;
			to[length++] = '\'';
		} else if (point >= 0x20 && point <= 0x017F) {
			if (length + bytes >= room)
				break;
			memcpy(to + length, at, bytes);
			length += bytes;
		} else {
			all = false;
		}
		at += bytes;
	}
	to[length] = 0;
	return length > 0 && (all || !whole);
}

// A member's string as a name the font can draw; false if it has none.
static bool name_of(Json object, const char *member, char *name, size_t room, bool whole)
{
	Json value;
	char text[256];
	return json_member(object, member, &value) && json_string(value, text, sizeof text) &&
		font_name(text, name, room, whole);
}

static void add_place(double lon, double lat, const char *name, uint32_t kind, uint32_t rank, int32_t extra)
{
	const size_t length = strlen(name) + 1;
	if (place_count == PLACES_MAX || names_bytes + length > NAMES_MAX)
		fail("too many places", NULL);
	if (lon < -180.0 || lon > 180.0 || lat < -90.0 || lat > 90.0)
		fail("a place is off the map", name);
	places[place_count++] = (Place){ lon, lat, names_bytes, kind, rank > 255 ? 255 : rank, extra };
	memcpy(names + names_bytes, name, length);
	names_bytes += (uint32_t)length;
}

static Point point_at(double lon, double lat)
{
	const double degree = M_PI / 180.0;
	const double cos_lat = cos(lat * degree);
	return (Point){ lon, lat, { cos_lat * sin(lon * degree), sin(lat * degree), cos_lat * cos(lon * degree) } };
}

// How far a point of the sphere is from the straight line between two others, in Earth radii. The app draws a
// line straight from a corner to the next, so this is how far from the border it would draw it.
static double off_line(const Point *point, const Point *from, const Point *to)
{
	double along[3];
	double out[3];
	double length = 0.0;
	double dot = 0.0;
	for (int i = 0; i < 3; i++) {
		along[i] = to->at[i] - from->at[i];
		out[i] = point->at[i] - from->at[i];
		length += along[i] * along[i];
		dot += along[i] * out[i];
	}
	const double t = length > 0.0 ? fmin(fmax(dot / length, 0.0), 1.0) : 0.0;
	double off = 0.0;
	for (int i = 0; i < 3; i++)
		off += (out[i] - along[i] * t) * (out[i] - along[i] * t);
	return sqrt(off);
}

// Douglas and Peucker's thinning of line_points[first..last], whose ends are kept: for each point between them,
// how far off the line it would be were it left out, or less where a point chosen before it was nearer. So the
// points further off than a level's limit are that level's corners, and a coarser level's are among a finer's.
static void thin(uint32_t first, uint32_t last, double under)
{
	double furthest = 0.0;
	uint32_t at = first;
	for (uint32_t i = first + 1; i < last; i++) {
		const double off = off_line(&line_points[i], &line_points[first], &line_points[last]);
		if (off > furthest) {
			furthest = off;
			at = i;
		}
	}
	if (furthest <= THIN_RADII[0])
		return;
	const double off = fmin(furthest, under);
	line_off[at] = off;
	thin(first, at, off);
	thin(at, last, off);
}

static void push_point(double lon, double lat)
{
	if (line_length == POINTS_MAX)
		fail("a border has too many points", NULL);
	line_points[line_length++] = point_at(lon, lat);
}

// The line gathered in line_points, thinned and added to each level's lines. A level past the finest has no line
// shorter than what it is good to: from where it is drawn, that is under a pixel.
static void end_line(uint32_t kind)
{
	const uint32_t count = line_length;
	line_length = 0;
	if (count < 2)
		return;
	for (uint32_t i = 0; i < count; i++)
		line_off[i] = 0.0;
	line_off[0] = INFINITY;
	line_off[count - 1] = INFINITY;
	thin(0, count - 1, INFINITY);
	for (uint32_t level = 0; level < ATLAS_LEVELS; level++) {
		double length = 0.0;
		uint32_t before = 0;
		for (uint32_t i = 1; i < count; i++) {
			if (line_off[i] <= THIN_RADII[level])
				continue;
			double step = 0.0;
			for (int axis = 0; axis < 3; axis++)
				step += pow(line_points[i].at[axis] - line_points[before].at[axis], 2.0);
			length += sqrt(step);
			before = i;
		}
		if (length <= (level ? THIN_RADII[level] : 0.0))
			continue;
		if (line_count == LINES_MAX)
			fail("too many borders", NULL);
		Line *const line = &lines[line_count++];
		*line = (Line){ .first = point_count, .kind = kind, .level = level };
		for (uint32_t i = 0; i < count; i++) {
			if (line_off[i] <= THIN_RADII[level])
				continue;
			if (point_count == POINTS_MAX)
				fail("the borders have too many points", NULL);
			points[point_count++] = line_points[i];
			line->count++;
		}
	}
}

// A line of GeoJSON, an array of [longitude, latitude]. Between two of its points a border runs straight on a map,
// along a parallel as often as not, which on the sphere is a curve: so points are put in between, a quarter of a
// degree apart, before the line is thinned to the corners the sphere needs.
static void add_line(Json coordinates, uint32_t kind)
{
	line_length = 0;
	bool any = false;
	double before_lon = 0.0;
	double before_lat = 0.0;
	Json point;
	for (bool more = json_first(coordinates, &point); more; more = json_next(&point)) {
		Json number;
		double lon = 0.0;
		double lat = 0.0;
		if (!json_first(point, &number) || !json_number(number, &lon) || !json_next(&number) ||
			!json_number(number, &lat) || lon < -180.0 || lon > 180.0 || lat < -90.0 || lat > 90.0)
			fail("a border has a point that is no place", NULL);
		points_read++;
		// A point twice running would make a ribbon of no length.
		if (any && lon == before_lon && lat == before_lat)
			continue;
		// Across the map's edge at 180 degrees the line is two.
		if (any && fabs(lon - before_lon) > 180.0) {
			end_line(kind);
			any = false;
		}
		if (any) {
			const double span = fmax(fabs(lon - before_lon), fabs(lat - before_lat));
			const uint32_t steps = (uint32_t)ceil(span / STEP_DEGREES);
			for (uint32_t step = 1; step < steps; step++) {
				const double t = (double)step / (double)steps;
				push_point(before_lon + (lon - before_lon) * t, before_lat + (lat - before_lat) * t);
			}
		}
		push_point(lon, lat);
		before_lon = lon;
		before_lat = lat;
		any = true;
	}
	end_line(kind);
}

static void read_borders(const char *folder)
{
	static const char name[] = "ne_10m_admin_0_boundary_lines_land.geojson";
	size_t size_bytes;
	char *const text = read_file(folder, name, &size_bytes);
	Json feature;
	for (bool more = json_first(features_of(text, size_bytes, name), &feature); more; more = json_next(&feature)) {
		Json properties;
		Json geometry;
		Json type;
		Json coordinates;
		char class[64] = "";
		char shape[32] = "";
		if (!json_member(feature, "properties", &properties) || !json_member(feature, "geometry", &geometry) ||
			!json_member(geometry, "type", &type) || !json_string(type, shape, sizeof shape) ||
			!json_member(geometry, "coordinates", &coordinates))
			fail("a border has no line", NULL);
		Json value;
		if (json_member(properties, "FEATURECLA", &value))
			(void)json_string(value, class, sizeof class);
		// A border both sides agree on is drawn whole, any other fainter: Natural Earth marks those in
		// dispute, lines of control and the like, and takes no side.
		const uint32_t kind = strncmp(class, "International boundary", 22) == 0 ? ATLAS_LINE_AGREED : ATLAS_LINE_OTHER;
		if (strcmp(shape, "LineString") == 0) {
			add_line(coordinates, kind);
		} else if (strcmp(shape, "MultiLineString") == 0) {
			Json line;
			for (bool another = json_first(coordinates, &line); another; another = json_next(&line))
				add_line(line, kind);
		} else {
			fail("a border is neither a line nor lines", shape);
		}
	}
	free(text);
}

static void read_countries(const char *folder)
{
	static const char name[] = "ne_50m_admin_0_countries.geojson";
	size_t size_bytes;
	char *const text = read_file(folder, name, &size_bytes);
	Json feature;
	for (bool more = json_first(features_of(text, size_bytes, name), &feature); more; more = json_next(&feature)) {
		Json properties;
		char label[NAME_MAX];
		if (!json_member(feature, "properties", &properties) ||
			!name_of(properties, "NAME", label, sizeof label, false))
			continue;
		const double lon = number_of(properties, "LABEL_X", 1000.0);
		const double lat = number_of(properties, "LABEL_Y", 1000.0);
		if (lon > 180.0 || lat > 90.0)
			continue;
		add_place(lon, lat, label, ATLAS_COUNTRY, (uint32_t)number_of(properties, "LABELRANK", 6.0), 0);
	}
	free(text);
}

// A feature's point, [longitude, latitude].
static bool point_of(Json feature, double *lon, double *lat)
{
	Json geometry;
	Json coordinates;
	Json number;
	return json_member(feature, "geometry", &geometry) && json_member(geometry, "coordinates", &coordinates) &&
		json_first(coordinates, &number) && json_number(number, lon) && json_next(&number) &&
		json_number(number, lat);
}

static void read_towns(const char *folder)
{
	static const char name[] = "ne_10m_populated_places_simple.geojson";
	size_t size_bytes;
	char *const text = read_file(folder, name, &size_bytes);
	Json feature;
	for (bool more = json_first(features_of(text, size_bytes, name), &feature); more; more = json_next(&feature)) {
		Json properties;
		char label[NAME_MAX];
		double lon;
		double lat;
		if (!json_member(feature, "properties", &properties) || !point_of(feature, &lon, &lat))
			continue;
		// The name as its people write it where the font has the letters, else as English does.
		if (!name_of(properties, "name", label, sizeof label, true) &&
			!name_of(properties, "nameascii", label, sizeof label, false))
			continue;
		const bool capital = number_of(properties, "adm0cap", 0.0) > 0.5;
		const double thousands = number_of(properties, "pop_max", 0.0) / 1000.0;
		add_place(lon, lat, label, capital ? ATLAS_CAPITAL : ATLAS_TOWN,
			(uint32_t)number_of(properties, "scalerank", 10.0), (int32_t)fmin(fmax(thousands, 0.0), 65535.0));
	}
	free(text);
}

static void read_airports(const char *folder)
{
	static const char name[] = "ne_10m_airports.geojson";
	size_t size_bytes;
	char *const text = read_file(folder, name, &size_bytes);
	Json feature;
	for (bool more = json_first(features_of(text, size_bytes, name), &feature); more; more = json_next(&feature)) {
		Json properties;
		char airport[NAME_MAX - 8];
		char code[8];
		char label[NAME_MAX];
		double lon;
		double lat;
		if (!json_member(feature, "properties", &properties) || !point_of(feature, &lon, &lat) ||
			!name_of(properties, "name", airport, sizeof airport, false))
			continue;
		// With the three letters a ticket has for it, which say it is an airport.
		if (name_of(properties, "iata_code", code, sizeof code, true) && strlen(code) == 3)
			(void)snprintf(label, sizeof label, "%.39s (%.3s)", airport, code);
		else
			(void)snprintf(label, sizeof label, "%s", airport);
		add_place(lon, lat, label, ATLAS_AIRPORT, (uint32_t)number_of(properties, "scalerank", 9.0), 0);
	}
	free(text);
}

static void read_peaks(const char *folder)
{
	static const char name[] = "ne_10m_geography_regions_elevation_points.geojson";
	size_t size_bytes;
	char *const text = read_file(folder, name, &size_bytes);
	Json feature;
	for (bool more = json_first(features_of(text, size_bytes, name), &feature); more; more = json_next(&feature)) {
		Json properties;
		char label[NAME_MAX];
		double lon;
		double lat;
		if (!json_member(feature, "properties", &properties) || !point_of(feature, &lon, &lat) ||
			!name_of(properties, "name", label, sizeof label, false))
			continue;
		const double metres = number_of(properties, "elevation", 0.0);
		add_place(lon, lat, label, ATLAS_PEAK, (uint32_t)number_of(properties, "scalerank", 9.0),
			(int32_t)fmin(fmax(metres, -30000.0), 30000.0));
	}
	free(text);
}

static void put_u32(FILE *file, uint32_t value)
{
	const unsigned char bytes[4] = { (unsigned char)(value >> 24), (unsigned char)(value >> 16),
		(unsigned char)(value >> 8), (unsigned char)value };
	if (fwrite(bytes, 1, 4, file) != 4)
		fail("can't write the atlas", NULL);
}

// A hundred-millionth of a turn is 4 mm on the ground; the file keeps degrees in units of 1e-7.
static uint32_t degrees_e7(double degrees)
{
	return (uint32_t)(int32_t)lround(degrees * 1e7);
}

int main(int argc, char **argv)
{
	if (argc != 3)
		fail("usage: atlas <folder of Natural Earth's .geojson files> <atlas.bin>", NULL);
	read_borders(argv[1]);
	// A level after another, and in each the agreed borders first, as the app draws the two kinds apart.
	static Line sorted[LINES_MAX];
	uint32_t sorted_count = 0;
	uint32_t level_lines[ATLAS_LEVELS] = { 0 };
	uint32_t level_agreed[ATLAS_LEVELS] = { 0 };
	uint32_t level_corners[ATLAS_LEVELS] = { 0 };
	for (uint32_t level = 0; level < ATLAS_LEVELS; level++) {
		for (uint32_t kind = 0; kind < ATLAS_LINE_KINDS; kind++) {
			for (uint32_t i = 0; i < line_count; i++) {
				if (lines[i].level != level || lines[i].kind != kind)
					continue;
				sorted[sorted_count++] = lines[i];
				level_lines[level]++;
				level_agreed[level] += kind == ATLAS_LINE_AGREED;
				level_corners[level] += lines[i].count;
			}
		}
	}
	read_countries(argv[1]);
	const uint32_t countries = place_count;
	read_towns(argv[1]);
	const uint32_t towns = place_count - countries;
	read_airports(argv[1]);
	const uint32_t airports = place_count - countries - towns;
	read_peaks(argv[1]);
	const uint32_t peaks = place_count - countries - towns - airports;
	if (line_count == 0 || countries == 0 || towns == 0 || airports == 0 || peaks == 0)
		fail("one of Natural Earth's files held nothing", NULL);

	FILE *const file = fopen(argv[2], "wb");
	if (!file)
		fail("can't write", argv[2]);
	if (fwrite(ATLAS_MAGIC, 1, 4, file) != 4)
		fail("can't write the atlas", NULL);
	for (uint32_t level = 0; level < ATLAS_LEVELS; level++) {
		put_u32(file, level_lines[level]);
		put_u32(file, level_agreed[level]);
	}
	put_u32(file, point_count);
	put_u32(file, place_count);
	put_u32(file, names_bytes);
	for (uint32_t i = 0; i < line_count; i++) {
		put_u32(file, sorted[i].first);
		put_u32(file, sorted[i].count);
	}
	for (uint32_t i = 0; i < point_count; i++) {
		put_u32(file, degrees_e7(points[i].lon));
		put_u32(file, degrees_e7(points[i].lat));
	}
	for (uint32_t i = 0; i < place_count; i++) {
		put_u32(file, degrees_e7(places[i].lon));
		put_u32(file, degrees_e7(places[i].lat));
		put_u32(file, places[i].name);
		put_u32(file, places[i].kind << 24 | places[i].rank << 16 | ((uint32_t)places[i].extra & 0xFFFF));
	}
	if (fwrite(names, 1, names_bytes, file) != names_bytes || fclose(file) != 0)
		fail("can't write the atlas", NULL);
	for (uint32_t level = 0; level < ATLAS_LEVELS; level++)
		printf("atlas: the borders good to %.0f m are %u lines, %u of them agreed, of %u corners\n",
			THIN_RADII[level] * 6371000.0, (unsigned)level_lines[level], (unsigned)level_agreed[level],
			(unsigned)level_corners[level]);
	printf("atlas: %u points of borders were read; %u countries, %u towns, %u airports and %u peaks, their names "
		"in %u bytes\n", (unsigned)points_read, (unsigned)countries, (unsigned)towns, (unsigned)airports,
		(unsigned)peaks, (unsigned)names_bytes);
	return 0;
}
