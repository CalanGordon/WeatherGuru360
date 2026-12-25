// The cameras: public cameras by the road and the water, whose owners publish where each is and its picture, for
// anybody to show with their name beside it. Each is a mark on the globe; the one under the cross at the frame's
// middle shows its picture in a box at the bottom right, and full screen if asked. A camera has a still picture
// that its owner makes anew every minute or few, or a stream of video (HLS, H.264), or both.
//
// No xsdk call in it: the lists as their servers send them, each in its own shape, read into one table; the marks
// as corners for plane.vert, which draws the aircraft too (src/aircraft.h); which marks are near the frame's
// middle; and the sums that fit a picture into a box. src/cams_loader.c fetches the lists and the pictures,
// src/cams_draw.c draws the marks and the picture.
#ifndef APP_CAMS_H
#define APP_CAMS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "aircraft.h"
#include "camera.h"

enum {
	CAMS_MAX = 16000,
	// The names and the addresses, one after another, each with a 0 after it.
	CAMS_TEXT_BYTES = 4 * 1024 * 1024,
	CAMS_NAME_MAX = 80,
	CAMS_URL_MAX = 512,
	CAMS_SPOTS_MAX = 6,
	// spot.frag's: three colours.
	CAMS_PIXEL_CONSTANTS = 12,
	// The largest picture kept: a larger one is halved until it fits.
	CAMS_PICTURE_WIDTH = 1280,
	CAMS_PICTURE_HEIGHT = 720,
};

// Whose cameras, in the order their lists are asked for: Australia's first.
typedef enum {
	CAMS_QLD,
	CAMS_QLD_FLOOD,
	CAMS_NSW,
	CAMS_NSW_MARITIME,
	CAMS_HONG_KONG,
	CAMS_LONDON,
	CAMS_FINLAND,
	CAMS_BC,
	CAMS_IOWA,
	CAMS_CALTRANS,
	CAMS_WASHINGTON,
	CAMS_OREGON,
	CAMS_USGS,
	CAMS_SURREY,
	CAMS_ICELAND,
	CAMS_BUOYS,
	CAMS_SOURCES,
} CamsSource;

typedef struct {
	// For the log and the screen: where they are.
	const char *name;
	// The line shown with a picture: whose it is, as its owner asks to be named.
	const char *credit;
	// How many lists it has: one, but for California's twelve districts and Washington's two thousands.
	uint32_t lists;
	// How often a camera's still picture is asked for again, seconds.
	uint32_t every_s;
} CamsSourceInfo;

typedef struct {
	// Its place on the unit sphere of a map, and on the one under Google's tiles (src/earth.h).
	float at[3];
	float squashed[3];
	// Radians.
	float lat;
	float lon;
	// Where in the table's text its name, its picture's address and its stream's start; 0 for none.
	uint32_t name;
	uint32_t still;
	uint32_t video;
	uint8_t source;
	// The stream's address is that of a page which has the playlist's address in it.
	uint8_t page;
	// 0 to 65535, by chance: from far out only those under a share of that are drawn (cams_share).
	uint16_t rank;
} Cam;

typedef struct {
	Cam *list;
	uint32_t count;
	uint32_t room;
	char *text;
	uint32_t text_used;
	uint32_t text_room;
} Cams;

typedef struct {
	uint32_t index;
	// Where in the frame, in pixels from its top left, and how far from its middle.
	float x;
	float y;
	float away;
} CamsSpot;

const CamsSourceInfo *cams_source(CamsSource source);
// The address of one of a source's lists; false if it has no such list or there isn't room.
bool cams_list_address(CamsSource source, uint32_t list, char *address, size_t room);

// A table with room for that many cameras and bytes of text, from malloc; false without memory.
bool cams_create(Cams *cams, uint32_t room, uint32_t text_room);
void cams_free(Cams *cams);
// Reads one of a source's lists as its server sent it and adds its cameras: those with a place on the Earth, a
// name and a picture or a stream. How many were added; 0 if the text isn't such a list.
uint32_t cams_read(Cams *cams, CamsSource source, const char *text, size_t size_bytes);
// Adds another table's cameras, as many as there is room for. How many.
uint32_t cams_append(Cams *cams, const Cams *more);
// "" where a camera has none.
const char *cams_name(const Cams *cams, const Cam *cam);
const char *cams_still(const Cams *cams, const Cam *cam);
const char *cams_video(const Cams *cams, const Cam *cam);
// The address of the first HLS playlist a page names; false if it names none or there isn't room.
bool cams_page_stream(const char *page, size_t size_bytes, char *address, size_t room);
// Whether bytes start as a JPEG or a PNG does: a server that has no picture may answer 200 with a page.
bool cams_is_picture(const uint8_t *bytes, size_t size_bytes);

// The share of the cameras drawn from a camera's height, in Earth radii: all of them from under 500 km, a
// twentieth from an Earth's radius out, where all of them would be a smear over a city.
float cams_share(float camera_height);
// Half a mark's size in pixels: 4 from far out, 9 from near.
float cams_least_px(float camera_height);
// A camera's mark as the four corners plane.vert takes, AIRCRAFT_VERTEX_FLOATS each: it stands still, and its
// time is its rank, so that the shader's "heard too long ago" leaves out those over the share.
void cams_vertices(const Cam *cam, bool squashed, float vertices[4 * AIRCRAFT_VERTEX_FLOATS]);
void cams_vertex_constants(const Camera *camera, float width, float height,
	float constants[AIRCRAFT_VERTEX_CONSTANTS]);
// The mark's colours, each times `shown`, 0 to 1: blue, or red for a camera that streams video (`live`).
void cams_pixel_constants(float shown, bool live, float constants[CAMS_PIXEL_CONSTANTS]);
// The first `count` cameras' marks that are drawn, in the frame, not behind the Earth and within `within`
// pixels of the frame's middle: the nearest it first, `room` at the most. How many.
uint32_t cams_spots(const Cams *cams, uint32_t count, const Camera *camera, bool squashed, float width, float height,
	float within, CamsSpot *spots, uint32_t room);

// How much of a picture's width is one view: all of it, but of a strip four times as wide as it is high or
// more, which is several views side by side as a buoy's six are, the first of them.
uint32_t cams_view_width(uint32_t width, uint32_t height);
// How many times a picture is halved to be no larger than CAMS_PICTURE_WIDTH by CAMS_PICTURE_HEIGHT.
uint32_t cams_halvings(uint32_t width, uint32_t height);
// The size a picture is shown at in a box, the whole of it, as large as fits, its shape kept.
void cams_fit(uint32_t picture_width, uint32_t picture_height, float box_width, float box_height, float *width,
	float *height);

#endif
