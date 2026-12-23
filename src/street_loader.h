// Fetches Mapillary's street-level photographs (src/street.h) on threads of its own, so no frame waits for the
// network. Two keep a list of every photograph within 300 m of the place wanted, asked for a cell of 100 m at
// a time, those ahead of the car first, so the app knows the streets about the car before it is in them. Three
// make ready the photographs the app names, the first first: where a photograph's files are, asked for a few
// at once, then its mesh and its picture, the picture as DXT1. They come with the user's own Mapillary token,
// which goes in a header and is never logged, and nor is an address of a photograph, which is signed.
// Nothing of them is written to the drive.
#ifndef APP_STREET_LOADER_H
#define APP_STREET_LOADER_H

#include <stdbool.h>
#include <stdint.h>

#include "roads.h"
#include "street.h"

enum {
	STREET_TOKEN_MAX = 128,
	// The photographs held on the GPU at once, and so the most the app names as wanted; and the most the list
	// holds, 180 bytes each.
	STREET_SHOWN_MAX = 24,
	STREET_KNOWN_MAX = 12000,
	// A picture's texture is this many texels down and twice as many across, the picture in its top left: a
	// panorama, 2,048 by 1,024, fills it, and a photograph that looked one way is 1,024 at the most either way.
	STREET_PICTURE_SIDE = 1024,
	STREET_PICTURE_ACROSS = 2048,
	STREET_TROUBLE_MAX = 96,
};

// A photograph ready for the GPU: its mesh, for a camera at the level of the sea, and its picture as DXT1
// blocks of a texture STREET_PICTURE_ACROSS by STREET_PICTURE_SIDE, four words each, the picture width by height
// in its top left.
typedef struct {
	StreetPhoto photo;
	StreetMesh mesh;
	uint16_t *blocks;
	uint32_t width;
	uint32_t height;
	// Whether its latitude is that of the sphere under Google's tiles.
	bool squashed;
} StreetLoaded;

typedef struct {
	// Requests for a cell of the list, those answered, and how many photographs the list holds.
	uint32_t asked;
	uint32_t answered;
	uint32_t listed;
	// Requests for where photographs' files are that were answered, and the photographs the server named no
	// picture or no mesh for.
	uint32_t addressed;
	uint32_t without;
	// Photographs made ready, and those whose mesh or picture couldn't be had or made.
	uint32_t made;
	uint32_t failed;
	// Tiles of the lines of where photographs are asked for, those answered, and the pieces of line held.
	uint32_t lines_asked;
	uint32_t lines_answered;
	uint32_t lines_pieces;
	// And how many of those pieces are of panoramas.
	uint32_t lines_round;
	// What the last failure was, or empty.
	char trouble[STREET_TROUBLE_MAX];
} StreetLoaderCounts;

// Reads the token from `mapillary.token` beside the .xex. False, with nothing found, if there is none.
bool street_loader_token(char found[STREET_TOKEN_MAX]);
void street_loader_start(const char *with_token);
// Says where photographs are wanted, or that none are: the place's latitude as a map has it and its longitude,
// radians, and the way the car goes, radians from north, as the list's cells that way are asked for first;
// whether the app's sphere is the one under Google's tiles, where a place has another latitude, and
// that sphere's radius in metres; and which photographs of the list are to be made ready, the first first,
// up to STREET_SHOWN_MAX, as the list gave them. Each frame, from the drawing thread.
void street_loader_want(bool wanted, double lat, double lon, double heading, bool squashed, double radius_m,
	const StreetPhoto *photos, uint32_t count);
// The list, its latitudes the app's sphere's, if `number` isn't that of the list as it stands: `photos` has
// room for STREET_KNOWN_MAX. Returns how many it holds, and the list's number, which changes when it does.
uint32_t street_loader_list(StreetPhoto *photos, uint32_t *number);
// Whether the list has every photograph within `reach_m` of a place, its latitude as a map has it: where it
// has, a street that goes no further in the list goes no further.
bool street_loader_settled(double lat, double lon, double reach_m);
// Says where the lines of where photographs are (src/roads.h) are wanted, or that none are: the place's
// latitude as a map has it and its longitude, radians. A thread of its own then keeps the tiles of lines
// about that place, ROADS_TILES of them at the most. Each frame, from the drawing thread.
void street_loader_want_lines(bool wanted, double lat, double lon);
// One of the ROADS_TILES places for a tile of lines: if a tile is in it and `number` isn't that tile's, the
// tile's lines and its number, and true. A number of 0 is no tile's.
bool street_loader_lines(uint32_t place, uint32_t *number, RoadsLines *lines);
// Whether a photograph couldn't be made ready: it has no mesh, or a file of it couldn't be had.
bool street_loader_failed(const char *id);
// A photograph that has arrived, its latitude the app's sphere's. The caller frees it with street_loaded_free.
bool street_loader_take(StreetLoaded *loaded);
void street_loaded_free(StreetLoaded *loaded);
void street_loader_counts(StreetLoaderCounts *counts);
// Waits for the threads to end, after http_stop. False if one was still busy and is left to the exit.
bool street_loader_stop(void);

#endif
