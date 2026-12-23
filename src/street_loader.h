// Fetches Mapillary's street-level photographs (src/street.h) on a thread of its own, so no frame waits for the
// network: which photographs a place has, and each one's mesh and picture, made ready for the GPU, the picture
// as DXT1. They come with the user's own Mapillary token, which goes in a header and is never logged, and nor
// is an address of a photograph, which is signed. Nothing of them is written to the drive.
#ifndef APP_STREET_LOADER_H
#define APP_STREET_LOADER_H

#include <stdbool.h>
#include <stdint.h>

#include "street.h"

enum {
	STREET_TOKEN_MAX = 128,
	// The photographs shown at once, and so asked for about a place.
	STREET_SHOWN_MAX = 16,
	// A picture's texture is this many texels a side, the picture in its top left.
	STREET_PICTURE_SIDE = 1024,
	STREET_TROUBLE_MAX = 96,
};

// A photograph ready for the GPU: its mesh, for a camera at the level of the sea, and its picture as DXT1
// blocks of a texture STREET_PICTURE_SIDE a side, four words each, the picture width by height in its top left.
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
	// Requests for a place's photographs, those answered, and how many photographs the last answer had.
	uint32_t asked;
	uint32_t answered;
	uint32_t listed;
	// Photographs made ready, and those whose mesh or picture couldn't be had or made.
	uint32_t made;
	uint32_t failed;
	// What the last failure was, or empty.
	char trouble[STREET_TROUBLE_MAX];
} StreetLoaderCounts;

// Reads the token from `mapillary.token` beside the .xex. False, with nothing found, if there is none.
bool street_loader_token(char found[STREET_TOKEN_MAX]);
void street_loader_start(const char *with_token);
// Says where photographs are wanted, or that none are: the place's latitude as a map has it and its longitude,
// radians; whether the app's sphere is the one under Google's tiles, where a place has another latitude, and
// that sphere's radius in metres; and which photographs of the place's are to be fetched, the first first.
// Each frame, from the drawing thread.
void street_loader_want(bool wanted, double lat, double lon, bool squashed, double radius_m,
	const char asked[][STREET_ID_MAX], uint32_t asked_count);
// The photographs the place asked about last has, their latitudes the app's sphere's, if `number` isn't that
// answer's already: `photos` has room for STREET_ASKED_MAX. Returns how many, and the answer's number.
uint32_t street_loader_list(StreetPhoto *photos, uint32_t *number);
// A photograph that has arrived, its latitude the app's sphere's. The caller frees it with street_loaded_free.
bool street_loader_take(StreetLoaded *loaded);
void street_loaded_free(StreetLoaded *loaded);
void street_loader_counts(StreetLoaderCounts *counts);
// Waits for the thread to end, after http_stop. False if it was still busy and is left to the exit.
bool street_loader_stop(void);

#endif
