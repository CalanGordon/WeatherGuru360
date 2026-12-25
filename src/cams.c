#include "cams.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "earth.h"
#include "json.h"
#include "vecmath.h"

enum {
	// A name or an address as a list has it, before it is cut to what is kept.
	FIELD_MAX = 600,
	// A row of British Columbia's list has thirteen fields.
	CSV_FIELDS_MAX = 24,
};

// A mark's place doesn't move: this much a second, in Earth radii, only so that it has a way to face, north.
static const float STANDS_STILL = 1e-9f;
// A mark is this far over the sphere, in Earth radii, 19 m: on the sphere itself, a float's last digit would
// decide whether the Earth hides it.
static const float MARK_UP = 3e-6f;
// How far a mark's picture reaches past its disc, for the dark edge about it.
static const float MARK_REACH = 1.45f;

static const CamsSourceInfo SOURCES[CAMS_SOURCES] = {
	[CAMS_QLD] = { "Queensland", "© State of Queensland (Department of Transport and Main Roads), CC BY 4.0", 1,
		30 },
	[CAMS_QLD_FLOOD] = { "Queensland's flood cameras",
		"© State of Queensland (Department of Transport and Main Roads) and its councils, CC BY 4.0", 1, 120 },
	[CAMS_NSW] = { "New South Wales", "Transport for NSW, CC BY 4.0", 1, 15 },
	[CAMS_NSW_MARITIME] = { "New South Wales's waterways", "Transport for NSW (Maritime), CC BY 4.0", 1, 60 },
	[CAMS_HONG_KONG] = { "Hong Kong", "Transport Department, Hong Kong (DATA.GOV.HK)", 1, 60 },
	[CAMS_LONDON] = { "London", "Powered by TfL Open Data", 1, 120 },
	[CAMS_FINLAND] = { "Finland", "Fintraffic / digitraffic.fi, CC BY 4.0", 1, 120 },
	[CAMS_BC] = { "British Columbia",
		"DriveBC: contains information licensed under the Open Government Licence - British Columbia", 1, 120 },
	[CAMS_IOWA] = { "Iowa", "Iowa Department of Transportation", 1, 60 },
	[CAMS_CALTRANS] = { "California", "Caltrans", 12, 60 },
	[CAMS_WASHINGTON] = { "Washington", "Camera image provided by WSDOT", 2, 120 },
	[CAMS_OREGON] = { "Oregon", "Camera courtesy of ODOT", 1, 180 },
	[CAMS_USGS] = { "the United States' rivers", "Credit: U.S. Geological Survey", 1, 600 },
	[CAMS_SURREY] = { "Surrey, British Columbia",
		"City of Surrey: contains information licensed under the Open Government Licence - Surrey", 1, 60 },
	[CAMS_ICELAND] = { "Iceland",
		"Icelandic Road and Coastal Administration (IRCA): road camera, as it is now, CC BY 4.0", 1, 120 },
	[CAMS_BUOYS] = { "the buoys at sea", "NOAA National Data Buoy Center", 1, 900 },
};

const CamsSourceInfo *cams_source(CamsSource source)
{
	return (unsigned)source < CAMS_SOURCES ? &SOURCES[source] : NULL;
}

bool cams_list_address(CamsSource source, uint32_t list, char *address, size_t room)
{
	static const char *const single[CAMS_SOURCES] = {
		[CAMS_QLD] = "https://data.qldtraffic.qld.gov.au/webcameras.geojson",
		[CAMS_QLD_FLOOD] = "https://data.qldtraffic.qld.gov.au/floodcameras.geojson",
		[CAMS_NSW] = "https://data.livetraffic.com/cameras/traffic-cam.json",
		[CAMS_NSW_MARITIME] = "https://opendata.transport.nsw.gov.au/data/dataset/"
			"8a7bf1ca-6c3c-447f-94eb-4205069a81db/resource/0a414134-8f38-4c12-854c-f5b02f67b25f/download/"
			"maritime_web_camera.geojson",
		[CAMS_HONG_KONG] = "https://static.data.gov.hk/td/traffic-snapshot-images/code/"
			"Traffic_Camera_Locations_En.xml",
		[CAMS_LONDON] = "https://api.tfl.gov.uk/Place/Type/JamCam",
		[CAMS_FINLAND] = "https://tie.digitraffic.fi/api/weathercam/v1/stations",
		[CAMS_BC] = "https://catalogue.data.gov.bc.ca/dataset/6b39a910-6c77-476f-ac96-7b4f18849b1c/resource/"
			"a9d52d85-8402-4ce7-b2ac-a2779837c48a/download/webcams.csv",
		[CAMS_IOWA] = "https://services.arcgis.com/8lRhdTsQyJpO52F1/arcgis/rest/services/Traffic_Cameras_View/"
			"FeatureServer/0/query?where=1%3D1&outFields=*&outSR=4326&f=geojson",
		[CAMS_OREGON] = "https://tripcheck.com/Scripts/map/data/cctvinventory.js",
		[CAMS_USGS] = "https://api.waterdata.usgs.gov/nims/v0/cameras?enabled=true",
		[CAMS_SURREY] = "https://services5.arcgis.com/YRpe0VKTJytZSSIB/arcgis/rest/services/Traffic%20Cameras/"
			"FeatureServer/0/query?where=1%3D1&outFields=LOCATION,IMAGE&outSR=4326&f=geojson",
		[CAMS_ICELAND] = "https://gagnaveita.vegagerdin.is/api/vefmyndavelar2014_1",
		[CAMS_BUOYS] = "https://www.ndbc.noaa.gov/buoycams.php",
	};
	if ((unsigned)source >= CAMS_SOURCES || list >= SOURCES[source].lists || room == 0)
		return false;
	int length;
	if (source == CAMS_CALTRANS)
		length = snprintf(address, room, "https://cwwp2.dot.ca.gov/data/d%u/cctv/cctvStatusD%02u.json",
			(unsigned)(list + 1), (unsigned)(list + 1));
	else if (source == CAMS_WASHINGTON)
		// A thousand cameras an answer, which is the most the server gives.
		length = snprintf(address, room, "https://data.wsdot.wa.gov/arcgis/rest/services/TravelInformation/"
			"TravelInfoCamerasWeather/FeatureServer/0/query?where=1%%3D1&outFields=CameraTitle,ImageURL&outSR=4326"
			"&f=geojson&resultOffset=%u&resultRecordCount=1000", (unsigned)(list * 1000));
	else
		length = snprintf(address, room, "%s", single[source]);
	return length > 0 && (size_t)length < room;
}

bool cams_create(Cams *cams, uint32_t room, uint32_t text_room)
{
	memset(cams, 0, sizeof *cams);
	cams->list = malloc((size_t)room * sizeof *cams->list);
	cams->text = malloc(text_room);
	if (!cams->list || !cams->text || text_room < 2) {
		cams_free(cams);
		return false;
	}
	cams->room = room;
	cams->text_room = text_room;
	// Place 0 is "none": an empty text.
	cams->text[0] = 0;
	cams->text_used = 1;
	return true;
}

void cams_free(Cams *cams)
{
	free(cams->list);
	free(cams->text);
	memset(cams, 0, sizeof *cams);
}

// Keeps a text, cut to `most` bytes and not through the middle of a letter. Where it is; 0 if it is empty or
// there is no room.
static uint32_t keep(Cams *cams, const char *text, size_t most)
{
	size_t length = strlen(text);
	if (length > most) {
		length = most;
		while (length > 0 && ((unsigned char)text[length] & 0xC0) == 0x80)
			length--;
	}
	if (length == 0 || cams->text_used + length + 1 > cams->text_room)
		return 0;
	const uint32_t at = cams->text_used;
	memcpy(cams->text + at, text, length);
	cams->text[at + length] = 0;
	cams->text_used += (uint32_t)length + 1;
	return at;
}

static bool is_address(const char *text)
{
	return strncmp(text, "https://", 8) == 0 || strncmp(text, "http://", 7) == 0;
}

// Adds a camera, given in degrees. False if it isn't one to show or there is no room.
static bool add(Cams *cams, CamsSource source, double lat, double lon, const char *name, const char *still,
	const char *video, bool page)
{
	const bool has_still = still && is_address(still) && strlen(still) < CAMS_URL_MAX;
	const bool has_video = video && is_address(video) && strlen(video) < CAMS_URL_MAX;
	if (cams->count >= cams->room || !(lat >= -90.0 && lat <= 90.0) || !(lon >= -180.0 && lon <= 180.0) ||
		(lat == 0.0 && lon == 0.0) || !name || name[0] == 0 || (!has_still && !has_video))
		return false;
	const uint32_t text_before = cams->text_used;
	Cam *const cam = &cams->list[cams->count];
	memset(cam, 0, sizeof *cam);
	cam->name = keep(cams, name, CAMS_NAME_MAX - 1);
	cam->still = has_still ? keep(cams, still, CAMS_URL_MAX - 1) : 0;
	cam->video = has_video ? keep(cams, video, CAMS_URL_MAX - 1) : 0;
	if (cam->name == 0 || (has_still && cam->still == 0) || (has_video && cam->video == 0)) {
		cams->text_used = text_before;
		return false;
	}
	cam->lat = (float)(lat * APP_PI / 180.0);
	cam->lon = (float)(lon * APP_PI / 180.0);
	const double squashed = earth_sphere_latitude(lat * APP_PI / 180.0);
	const float sin_lon = sinf(cam->lon);
	const float cos_lon = cosf(cam->lon);
	cam->at[0] = cosf(cam->lat) * sin_lon;
	cam->at[1] = sinf(cam->lat);
	cam->at[2] = cosf(cam->lat) * cos_lon;
	cam->squashed[0] = (float)cos(squashed) * sin_lon;
	cam->squashed[1] = (float)sin(squashed);
	cam->squashed[2] = (float)cos(squashed) * cos_lon;
	cam->source = (uint8_t)source;
	cam->page = page;
	// By chance, and the same each time for a camera's place in the table.
	cam->rank = (uint16_t)(((cams->count + 1u) * 2654435761u) >> 16);
	cams->count++;
	return true;
}

uint32_t cams_append(Cams *cams, const Cams *more)
{
	uint32_t added = 0;
	for (uint32_t i = 0; i < more->count; i++) {
		const Cam *const from = &more->list[i];
		if (cams->count >= cams->room)
			break;
		const uint32_t text_before = cams->text_used;
		Cam cam = *from;
		cam.name = keep(cams, more->text + from->name, CAMS_NAME_MAX - 1);
		cam.still = from->still ? keep(cams, more->text + from->still, CAMS_URL_MAX - 1) : 0;
		cam.video = from->video ? keep(cams, more->text + from->video, CAMS_URL_MAX - 1) : 0;
		if (cam.name == 0 || (from->still && cam.still == 0) || (from->video && cam.video == 0)) {
			cams->text_used = text_before;
			break;
		}
		cam.rank = (uint16_t)(((cams->count + 1u) * 2654435761u) >> 16);
		cams->list[cams->count++] = cam;
		added++;
	}
	return added;
}

const char *cams_name(const Cams *cams, const Cam *cam)
{
	return cams->text + cam->name;
}

const char *cams_still(const Cams *cams, const Cam *cam)
{
	return cams->text + cam->still;
}

const char *cams_video(const Cams *cams, const Cam *cam)
{
	return cams->text + cam->video;
}

// An object's member as text: "" if it has none, it is no text, or it doesn't fit.
static void member_text(Json object, const char *name, char *text, size_t room)
{
	Json value;
	text[0] = 0;
	if (json_member(object, name, &value) && json_kind(value) == '"')
		json_string(value, text, room);
}

// A number, written as one or as a text of one.
static bool member_number(Json object, const char *name, double *number)
{
	Json value;
	if (!json_member(object, name, &value))
		return false;
	const char kind = json_kind(value);
	if (kind == '"') {
		char text[48];
		char *end = text;
		if (!json_string(value, text, sizeof text) || text[0] == 0)
			return false;
		*number = strtod(text, &end);
		return end != text;
	}
	return (kind == '-' || (kind >= '0' && kind <= '9')) && json_number(value, number);
}

// A GeoJSON feature's place, which is written longitude first.
static bool feature_place(Json feature, double *lat, double *lon)
{
	Json geometry;
	Json coordinates;
	Json each;
	return json_member(feature, "geometry", &geometry) && json_member(geometry, "coordinates", &coordinates) &&
		json_first(coordinates, &each) && json_number(each, lon) && json_next(&each) && json_number(each, lat);
}

// A list in GeoJSON whose features name their camera and its addresses under the given members; `video_page`
// if the stream's member is a page's address.
static uint32_t read_features(Cams *cams, CamsSource source, Json root, const char *name_member,
	const char *still_member, const char *video_member, bool video_page)
{
	Json features;
	Json feature;
	uint32_t added = 0;
	if (!json_member(root, "features", &features))
		return 0;
	for (bool more = json_first(features, &feature); more; more = json_next(&feature)) {
		Json properties;
		double lat = 0.0;
		double lon = 0.0;
		char name[FIELD_MAX];
		char still[FIELD_MAX] = "";
		char video[FIELD_MAX] = "";
		if (!feature_place(feature, &lat, &lon) || !json_member(feature, "properties", &properties))
			continue;
		member_text(properties, name_member, name, sizeof name);
		if (still_member)
			member_text(properties, still_member, still, sizeof still);
		if (video_member)
			member_text(properties, video_member, video, sizeof video);
		// New South Wales lists one photograph of a lookout among its cameras, 2.5 MB and never new.
		if (source == CAMS_NSW && strstr(still, "victoriapass_16"))
			continue;
		// Washington lists Oregon's cameras by the border, which are in Oregon's own list under Oregon's name.
		if (source == CAMS_WASHINGTON && strstr(still, "tripcheck.com"))
			continue;
		added += add(cams, source, lat, lon, name, still, video, video_page);
	}
	return added;
}

// Finland's: a station has a place and a name, and its cameras' pictures are named after each one's id. The
// first of a station's that is in use stands for it.
static uint32_t read_finland(Cams *cams, Json root)
{
	Json features;
	Json feature;
	uint32_t added = 0;
	if (!json_member(root, "features", &features))
		return 0;
	for (bool more = json_first(features, &feature); more; more = json_next(&feature)) {
		Json properties;
		Json presets;
		Json preset;
		double lat = 0.0;
		double lon = 0.0;
		char name[FIELD_MAX];
		char id[32] = "";
		if (!feature_place(feature, &lat, &lon) || !json_member(feature, "properties", &properties) ||
			!json_member(properties, "presets", &presets))
			continue;
		member_text(properties, "name", name, sizeof name);
		for (bool next = json_first(presets, &preset); next && id[0] == 0; next = json_next(&preset)) {
			Json in_use;
			if (json_member(preset, "inCollection", &in_use) && json_kind(in_use) == 't')
				member_text(preset, "id", id, sizeof id);
		}
		// An id is letters and digits, and nothing else goes into an address.
		bool plain = id[0] != 0;
		for (const char *c = id; *c; c++)
			plain = plain && ((*c >= '0' && *c <= '9') || (*c >= 'A' && *c <= 'Z') || (*c >= 'a' && *c <= 'z'));
		if (!plain)
			continue;
		// "vt2_Karkkila_Korpi" reads better with its spaces.
		for (char *c = name; *c; c++)
			if (*c == '_')
				*c = ' ';
		char still[96];
		snprintf(still, sizeof still, "https://weathercam.digitraffic.fi/%s.jpg", id);
		added += add(cams, CAMS_FINLAND, lat, lon, name, still, NULL, false);
	}
	return added;
}

// London's: an array of places, each with its picture's address among a list of properties.
static uint32_t read_london(Cams *cams, Json root)
{
	Json place;
	uint32_t added = 0;
	for (bool more = json_first(root, &place); more; more = json_next(&place)) {
		Json properties;
		Json property;
		double lat = 0.0;
		double lon = 0.0;
		char name[FIELD_MAX];
		char still[FIELD_MAX] = "";
		bool available = true;
		if (!member_number(place, "lat", &lat) || !member_number(place, "lon", &lon) ||
			!json_member(place, "additionalProperties", &properties))
			continue;
		member_text(place, "commonName", name, sizeof name);
		for (bool next = json_first(properties, &property); next; next = json_next(&property)) {
			char key[24];
			char value[FIELD_MAX];
			member_text(property, "key", key, sizeof key);
			member_text(property, "value", value, sizeof value);
			if (strcmp(key, "imageUrl") == 0)
				snprintf(still, sizeof still, "%s", value);
			else if (strcmp(key, "available") == 0)
				available = strcmp(value, "false") != 0;
		}
		if (available)
			added += add(cams, CAMS_LONDON, lat, lon, name, still, NULL, false);
	}
	return added;
}

// California's, a district's: each camera under "cctv", its numbers written as text.
static uint32_t read_caltrans(Cams *cams, Json root)
{
	Json data;
	Json each;
	uint32_t added = 0;
	if (!json_member(root, "data", &data))
		return 0;
	for (bool more = json_first(data, &each); more; more = json_next(&each)) {
		Json cctv;
		Json location;
		Json image;
		Json fixed;
		double lat = 0.0;
		double lon = 0.0;
		char name[FIELD_MAX];
		char still[FIELD_MAX] = "";
		char video[FIELD_MAX] = "";
		char in_service[8];
		if (!json_member(each, "cctv", &cctv) || !json_member(cctv, "location", &location) ||
			!json_member(cctv, "imageData", &image) || !member_number(location, "latitude", &lat) ||
			!member_number(location, "longitude", &lon))
			continue;
		member_text(cctv, "inService", in_service, sizeof in_service);
		if (strcmp(in_service, "true") != 0)
			continue;
		member_text(location, "locationName", name, sizeof name);
		member_text(image, "streamingVideoURL", video, sizeof video);
		if (json_member(image, "static", &fixed))
			member_text(fixed, "currentImageURL", still, sizeof still);
		added += add(cams, CAMS_CALTRANS, lat, lon, name, still, video, false);
	}
	return added;
}

// A file's or a camera's name as the last part of an address: a letter, a digit, "-", "_", "." or "~" as it
// is, anything else as its byte in hex, so a blank is %20 and nothing of a name can end the address's path.
// False if there isn't room.
static bool address_join(char *address, size_t room, const char *before, const char *name, const char *after)
{
	static const char hex[] = "0123456789ABCDEF";
	size_t length = strlen(before);
	if (name[0] == 0 || length >= room)
		return false;
	memcpy(address, before, length);
	for (const unsigned char *c = (const unsigned char *)name; *c; c++) {
		const bool plain = (*c >= '0' && *c <= '9') || (*c >= 'A' && *c <= 'Z') || (*c >= 'a' && *c <= 'z') ||
			*c == '-' || *c == '_' || *c == '.' || *c == '~';
		if (length + 4 >= room)
			return false;
		if (plain) {
			address[length++] = (char)*c;
		} else {
			address[length++] = '%';
			address[length++] = hex[*c >> 4];
			address[length++] = hex[*c & 15];
		}
	}
	const size_t after_length = strlen(after);
	if (length + after_length >= room)
		return false;
	memcpy(address + length, after, after_length + 1);
	return true;
}

// Oregon's: a list in Esri's own shape, each camera's place, title and picture's file under "attributes".
static uint32_t read_oregon(Cams *cams, Json root)
{
	Json features;
	Json feature;
	uint32_t added = 0;
	if (!json_member(root, "features", &features))
		return 0;
	for (bool more = json_first(features, &feature); more; more = json_next(&feature)) {
		Json attributes;
		double lat = 0.0;
		double lon = 0.0;
		char name[FIELD_MAX];
		char file[FIELD_MAX];
		char still[FIELD_MAX];
		if (!json_member(feature, "attributes", &attributes) || !member_number(attributes, "latitude", &lat) ||
			!member_number(attributes, "longitude", &lon))
			continue;
		member_text(attributes, "title", name, sizeof name);
		member_text(attributes, "filename", file, sizeof file);
		if (address_join(still, sizeof still, "https://tripcheck.com/RoadCams/cams/", file, ""))
			added += add(cams, CAMS_OREGON, lat, lon, name, still, NULL, false);
	}
	return added;
}

// The U.S. Geological Survey's cameras by its rivers: an array, each camera's newest picture a file named
// after it in a folder the list gives. One marked as hidden isn't shown.
static uint32_t read_usgs(Cams *cams, Json root)
{
	Json each;
	uint32_t added = 0;
	for (bool more = json_first(root, &each); more; more = json_next(&each)) {
		Json hidden;
		double lat = 0.0;
		double lon = 0.0;
		char name[FIELD_MAX];
		char id[FIELD_MAX];
		char folder[FIELD_MAX];
		char still[FIELD_MAX];
		if ((json_member(each, "hideCam", &hidden) && json_kind(hidden) == 't') ||
			!member_number(each, "lat", &lat) || !member_number(each, "lng", &lon))
			continue;
		member_text(each, "camDesc", name, sizeof name);
		if (name[0] == 0)
			member_text(each, "camName", name, sizeof name);
		member_text(each, "camId", id, sizeof id);
		member_text(each, "smallDir", folder, sizeof folder);
		const size_t folder_length = strlen(folder);
		if (strncmp(folder, "https://", 8) != 0 || folder[folder_length - 1] != '/')
			continue;
		if (address_join(still, sizeof still, folder, id, "_newest.jpg"))
			added += add(cams, CAMS_USGS, lat, lon, name, still, NULL, false);
	}
	return added;
}

// Iceland's: an array, a view an entry, a station's views one after another at one place. The first of a
// station's that has a picture stands for it, as marks on one spot can't be told apart.
static uint32_t read_iceland(Cams *cams, Json root)
{
	Json each;
	uint32_t added = 0;
	double station_before = -1.0;
	for (bool more = json_first(root, &each); more; more = json_next(&each)) {
		double station = 0.0;
		double lat = 0.0;
		double lon = 0.0;
		char name[FIELD_MAX];
		char still[FIELD_MAX];
		if (!member_number(each, "Maelist_nr", &station) || station == station_before ||
			!member_number(each, "Breidd", &lat) || !member_number(each, "Lengd", &lon))
			continue;
		member_text(each, "Myndavel", name, sizeof name);
		member_text(each, "Slod", still, sizeof still);
		if (add(cams, CAMS_ICELAND, lat, lon, name, still, NULL, false)) {
			station_before = station;
			added++;
		}
	}
	return added;
}

// The buoys': an array, a station an entry, one with no camera having no picture's name. A station's
// picture is asked for by its id, which is letters and digits.
static uint32_t read_buoys(Cams *cams, Json root)
{
	Json each;
	uint32_t added = 0;
	for (bool more = json_first(root, &each); more; more = json_next(&each)) {
		Json picture;
		double lat = 0.0;
		double lon = 0.0;
		char name[FIELD_MAX];
		char id[32];
		char still[96];
		if (!json_member(each, "img", &picture) || json_kind(picture) != '"' || !member_number(each, "lat", &lat) ||
			!member_number(each, "lng", &lon))
			continue;
		member_text(each, "id", id, sizeof id);
		member_text(each, "name", name, sizeof name);
		bool plain = id[0] != 0;
		for (const char *c = id; *c; c++)
			plain = plain && ((*c >= '0' && *c <= '9') || (*c >= 'A' && *c <= 'Z') || (*c >= 'a' && *c <= 'z'));
		if (!plain)
			continue;
		snprintf(still, sizeof still, "https://www.ndbc.noaa.gov/buoycam.php?station=%s", id);
		added += add(cams, CAMS_BUOYS, lat, lon, name, still, NULL, false);
	}
	return added;
}

// What stands between <tag> and </tag> from `from` up to `end`, with &amp; undone. False if there is none.
static bool xml_tag(const char *from, const char *end, const char *tag, char *text, size_t room)
{
	char open[32];
	char close[32];
	const int open_length = snprintf(open, sizeof open, "<%s>", tag);
	const int close_length = snprintf(close, sizeof close, "</%s>", tag);
	text[0] = 0;
	if (open_length <= 0 || close_length <= 0 || (size_t)close_length >= sizeof close)
		return false;
	const char *start = NULL;
	for (const char *c = from; c + open_length <= end; c++)
		if (memcmp(c, open, (size_t)open_length) == 0) {
			start = c + open_length;
			break;
		}
	if (!start)
		return false;
	size_t length = 0;
	for (const char *c = start; c + close_length <= end; c++) {
		if (memcmp(c, close, (size_t)close_length) == 0) {
			text[length] = 0;
			return true;
		}
		if (length + 1 >= room)
			break;
		if (*c == '&' && c + 5 <= end && memcmp(c, "&amp;", 5) == 0) {
			text[length++] = '&';
			c += 4;
		} else {
			text[length++] = *c;
		}
	}
	text[0] = 0;
	return false;
}

// Hong Kong's: XML, an <image> a camera.
static uint32_t read_hong_kong(Cams *cams, const char *text, size_t size_bytes)
{
	const char *const end = text + size_bytes;
	uint32_t added = 0;
	const char *at = text;
	while (at + 7 <= end) {
		const char *start = NULL;
		for (const char *c = at; c + 7 <= end; c++)
			if (memcmp(c, "<image>", 7) == 0) {
				start = c + 7;
				break;
			}
		if (!start)
			break;
		const char *stop = end;
		for (const char *c = start; c + 8 <= end; c++)
			if (memcmp(c, "</image>", 8) == 0) {
				stop = c;
				break;
			}
		char name[FIELD_MAX];
		char still[FIELD_MAX];
		char number[48];
		char *number_end = number;
		bool whole = xml_tag(start, stop, "description", name, sizeof name) &&
			xml_tag(start, stop, "url", still, sizeof still) && xml_tag(start, stop, "latitude", number, sizeof number);
		const double lat = whole ? strtod(number, &number_end) : 0.0;
		whole = whole && number_end != number && xml_tag(start, stop, "longitude", number, sizeof number);
		const double lon = whole ? strtod(number, &number_end) : 0.0;
		if (whole && number_end != number)
			added += add(cams, CAMS_HONG_KONG, lat, lon, name, still, NULL, false);
		at = stop;
	}
	return added;
}

// One row of a CSV from `at`: its fields, each cut to FIELD_MAX, quotes taken off and a doubled quote one.
// Where the next row starts.
static const char *csv_row(const char *at, const char *end, char fields[CSV_FIELDS_MAX][FIELD_MAX], uint32_t *count)
{
	*count = 0;
	bool row_ended = false;
	while (!row_ended) {
		char *const field = *count < CSV_FIELDS_MAX ? fields[*count] : NULL;
		size_t length = 0;
		bool quoted = at < end && *at == '"';
		if (quoted)
			at++;
		while (at < end) {
			const char c = *at;
			if (quoted && c == '"') {
				if (at + 1 < end && at[1] == '"') {
					at++;
				} else {
					quoted = false;
					at++;
					continue;
				}
			} else if (!quoted && (c == ',' || c == '\n' || c == '\r')) {
				break;
			}
			if (field && length + 1 < FIELD_MAX)
				field[length++] = c;
			at++;
		}
		if (field) {
			field[length] = 0;
			(*count)++;
		}
		if (at >= end || *at != ',')
			row_ended = true;
		else
			at++;
	}
	while (at < end && (*at == '\n' || *at == '\r'))
		at++;
	return at;
}

// British Columbia's: a CSV whose first row names its columns.
static uint32_t read_bc(Cams *cams, const char *text, size_t size_bytes)
{
	static const char *const wanted[4] = { "camName", "links_imageURL", "latitude", "longitude" };
	// A row at a time, and too large for a stack: one thread reads lists.
	static char fields[CSV_FIELDS_MAX][FIELD_MAX];
	const char *const end = text + size_bytes;
	const char *at = text;
	// A byte-order mark comes first.
	if (size_bytes >= 3 && memcmp(at, "\xEF\xBB\xBF", 3) == 0)
		at += 3;
	uint32_t count = 0;
	uint32_t column[4] = { CSV_FIELDS_MAX, CSV_FIELDS_MAX, CSV_FIELDS_MAX, CSV_FIELDS_MAX };
	at = csv_row(at, end, fields, &count);
	for (uint32_t i = 0; i < count; i++)
		for (uint32_t want = 0; want < 4; want++)
			if (strcmp(fields[i], wanted[want]) == 0)
				column[want] = i;
	for (uint32_t want = 0; want < 4; want++)
		if (column[want] == CSV_FIELDS_MAX)
			return 0;
	uint32_t added = 0;
	while (at < end) {
		at = csv_row(at, end, fields, &count);
		if (column[0] >= count || column[1] >= count || column[2] >= count || column[3] >= count)
			continue;
		char *lat_end = fields[column[2]];
		char *lon_end = fields[column[3]];
		const double lat = strtod(fields[column[2]], &lat_end);
		const double lon = strtod(fields[column[3]], &lon_end);
		if (lat_end != fields[column[2]] && lon_end != fields[column[3]])
			added += add(cams, CAMS_BC, lat, lon, fields[column[0]], fields[column[1]], NULL, false);
	}
	return added;
}

uint32_t cams_read(Cams *cams, CamsSource source, const char *text, size_t size_bytes)
{
	if (!text || size_bytes == 0)
		return 0;
	if (source == CAMS_HONG_KONG)
		return read_hong_kong(cams, text, size_bytes);
	if (source == CAMS_BC)
		return read_bc(cams, text, size_bytes);
	const Json root = json_text(text, size_bytes);
	if (!json_after(root))
		return 0;
	switch (source) {
	case CAMS_QLD:
	case CAMS_QLD_FLOOD:
		return read_features(cams, source, root, "description", "image_url", NULL, false);
	case CAMS_NSW:
		return read_features(cams, source, root, "title", "href", NULL, false);
	case CAMS_NSW_MARITIME:
		return read_features(cams, source, root, "LOCATION", NULL, "LIVE_FEED", true);
	case CAMS_IOWA:
		return read_features(cams, source, root, "Desc_", "ImageURL", "VideoURL", false);
	case CAMS_FINLAND:
		return read_finland(cams, root);
	case CAMS_LONDON:
		return read_london(cams, root);
	case CAMS_CALTRANS:
		return read_caltrans(cams, root);
	case CAMS_WASHINGTON:
		return read_features(cams, source, root, "CameraTitle", "ImageURL", NULL, false);
	case CAMS_SURREY:
		return read_features(cams, source, root, "LOCATION", "IMAGE", NULL, false);
	case CAMS_OREGON:
		return read_oregon(cams, root);
	case CAMS_USGS:
		return read_usgs(cams, root);
	case CAMS_ICELAND:
		return read_iceland(cams, root);
	case CAMS_BUOYS:
		return read_buoys(cams, root);
	default:
		return 0;
	}
}

bool cams_page_stream(const char *page, size_t size_bytes, char *address, size_t room)
{
	static const char ending[] = ".m3u8";
	const size_t ending_length = sizeof ending - 1;
	if (room > 0)
		address[0] = 0;
	for (size_t at = 0; at + ending_length <= size_bytes; at++) {
		if (memcmp(page + at, ending, ending_length) != 0)
			continue;
		// Back to the quote the address starts after, and on to the one it ends before.
		size_t first = at;
		while (first > 0 && page[first - 1] != '"' && page[first - 1] != '\'' && page[first - 1] > ' ' &&
			at - first < CAMS_URL_MAX)
			first--;
		size_t last = at + ending_length;
		while (last < size_bytes && page[last] != '"' && page[last] != '\'' && page[last] > ' ' && page[last] != '<' &&
			last - first < CAMS_URL_MAX)
			last++;
		const size_t length = last - first;
		if (length + 1 > room || length >= CAMS_URL_MAX || first == 0 ||
			(page[first - 1] != '"' && page[first - 1] != '\''))
			continue;
		memcpy(address, page + first, length);
		address[length] = 0;
		if (is_address(address))
			return true;
		address[0] = 0;
	}
	return false;
}

bool cams_is_picture(const uint8_t *bytes, size_t size_bytes)
{
	static const uint8_t png[4] = { 0x89, 'P', 'N', 'G' };
	return size_bytes >= 4 && ((bytes[0] == 0xFF && bytes[1] == 0xD8 && bytes[2] == 0xFF) ||
		memcmp(bytes, png, sizeof png) == 0);
}

// 0 at `near` and under, 1 at `far` and over, by the height's logarithm between.
static float between(float camera_height, float near, float far)
{
	const float share = (logf(fmaxf(camera_height, 1e-6f)) - logf(near)) / (logf(far) - logf(near));
	return fminf(fmaxf(share, 0.0f), 1.0f);
}

float cams_share(float camera_height)
{
	// 500 km and an Earth's radius.
	return 1.0f - 0.95f * between(camera_height, 0.078f, 1.0f);
}

float cams_least_px(float camera_height)
{
	// 200 km and an Earth's radius.
	return 9.0f - 5.0f * between(camera_height, 0.031f, 1.0f);
}

void cams_vertices(const Cam *cam, bool squashed, float vertices[4 * AIRCRAFT_VERTEX_FLOATS])
{
	const float *const at = squashed ? cam->squashed : cam->at;
	// North there (vecmath.h), which a mark that stands still faces.
	const float sin_lat = at[1];
	const float cos_lat = sqrtf(fmaxf(1.0f - sin_lat * sin_lat, 0.0f));
	const float north[3] = { -sin_lat * sinf(cam->lon), cos_lat, -sin_lat * cosf(cam->lon) };
	for (uint32_t corner = 0; corner < 4; corner++) {
		float *const vertex = vertices + corner * AIRCRAFT_VERTEX_FLOATS;
		vertex[0] = at[0];
		vertex[1] = at[1];
		vertex[2] = at[2];
		vertex[3] = north[0] * STANDS_STILL;
		vertex[4] = north[1] * STANDS_STILL;
		vertex[5] = north[2] * STANDS_STILL;
		// A little over the ground; and the moment it was "heard" is its rank before the moment drawn, which is 0.
		vertex[6] = MARK_UP;
		vertex[7] = -(float)cam->rank / 65536.0f;
		vertex[8] = corner & 1 ? 1.0f : -1.0f;
		vertex[9] = corner & 2 ? 1.0f : -1.0f;
	}
}

void cams_vertex_constants(const Camera *camera, float width, float height,
	float constants[AIRCRAFT_VERTEX_CONSTANTS])
{
	aircraft_vertex_constants(camera, 0.0f, width, height, 0.0f, constants);
	float *const rest = constants + 16;
	// "Heard" no longer ago than the share drawn; no smaller than the least; and of no size of its own.
	rest[7] = cams_share(camera->height);
	rest[10] = cams_least_px(camera->height);
	rest[11] = 0.0f;
	rest[12] = MARK_REACH;
}

void cams_pixel_constants(float shown, bool live, float constants[CAMS_PIXEL_CONSTANTS])
{
	// Blue for a camera of stills, red for one that streams video.
	const float still[4] = { 0.05f, 0.62f, 0.92f, 1.0f };
	const float video[4] = { 0.96f, 0.26f, 0.20f, 1.0f };
	const float *const body = live ? video : still;
	const float lens[4] = { 0.97f, 0.99f, 1.0f, 1.0f };
	const float edge[4] = { 0.02f * 0.85f, 0.04f * 0.85f, 0.08f * 0.85f, 0.85f };
	for (uint32_t i = 0; i < 4; i++) {
		constants[i] = body[i] * shown;
		constants[4 + i] = lens[i] * shown;
		constants[8 + i] = edge[i] * shown;
	}
}

uint32_t cams_spots(const Cams *cams, uint32_t count, const Camera *camera, bool squashed, float width, float height,
	float within, CamsSpot *spots, uint32_t room)
{
	const float eye[3] = { camera->eye.x, camera->eye.y, camera->eye.z };
	const float middle_x = width * 0.5f;
	const float middle_y = height * 0.5f;
	const float share = cams_share(camera->height);
	uint32_t found = 0;
	for (uint32_t i = 0; i < count && i < cams->count && room > 0; i++) {
		const Cam *const cam = &cams->list[i];
		if ((float)cam->rank / 65536.0f > share)
			continue;
		const float *const at = squashed ? cam->squashed : cam->at;
		// Behind the camera's own plane there is nothing to work out.
		if ((at[0] - eye[0]) * camera->forward.x + (at[1] - eye[1]) * camera->forward.y +
			(at[2] - eye[2]) * camera->forward.z <= 0.0f)
			continue;
		float x = 0.0f;
		float y = 0.0f;
		if (!camera_project(camera, (Vec3){ at[0], at[1], at[2] }, width, height, &x, &y))
			continue;
		const float away = sqrtf((x - middle_x) * (x - middle_x) + (y - middle_y) * (y - middle_y));
		const float up[3] = { at[0] * (1.0f + MARK_UP), at[1] * (1.0f + MARK_UP), at[2] * (1.0f + MARK_UP) };
		if (away > within || x < 0.0f || y < 0.0f || x >= width || y >= height || aircraft_hidden(eye, up))
			continue;
		if (found == room && away >= spots[found - 1].away)
			continue;
		uint32_t place = found < room ? found++ : found - 1;
		while (place > 0 && spots[place - 1].away > away) {
			spots[place] = spots[place - 1];
			place--;
		}
		spots[place] = (CamsSpot){ .index = i, .x = x, .y = y, .away = away };
	}
	return found;
}

uint32_t cams_view_width(uint32_t width, uint32_t height)
{
	if (height == 0 || width < 4 * height)
		return width;
	// A buoy's strip is six views of 480 by 300; another's, views as wide as eight fifths of their height.
	const uint32_t view = width % 6 == 0 && width / 6 >= height ? width / 6 : height * 8 / 5;
	return view < width ? view : width;
}

uint32_t cams_halvings(uint32_t width, uint32_t height)
{
	uint32_t halvings = 0;
	while ((width >> halvings) > CAMS_PICTURE_WIDTH || (height >> halvings) > CAMS_PICTURE_HEIGHT)
		halvings++;
	return halvings;
}

void cams_fit(uint32_t picture_width, uint32_t picture_height, float box_width, float box_height, float *width,
	float *height)
{
	if (picture_width == 0 || picture_height == 0) {
		*width = 0.0f;
		*height = 0.0f;
		return;
	}
	const float scale = fminf(box_width / (float)picture_width, box_height / (float)picture_height);
	*width = floorf((float)picture_width * scale + 0.5f);
	*height = floorf((float)picture_height * scale + 0.5f);
}
