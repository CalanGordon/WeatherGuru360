// The view from the street, with no xsdk call in it: Mapillary's street-level photographs, each with where its
// camera stood and looked and a mesh of what it saw, which Mapillary made of the photographs themselves
// (structure from motion). A photograph is drawn on its own mesh, so from a few metres off the place it was
// taken the walls and the ground shift as they would: a street in 3D, made of pictures of it. This is the
// answer's reading, the mesh's, the sums that put a mesh on the app's sphere, and which photographs a place shows.
#ifndef APP_STREET_H
#define APP_STREET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
	STREET_ID_MAX = 24,
	STREET_NAME_MAX = 32,
	// A file's address is signed, and some 540 characters.
	STREET_URL_MAX = 768,
	// The address a place's photographs are asked at, without the token, which goes in a header.
	STREET_QUERY_MAX = 512,
	// The most photographs an answer is asked to hold.
	STREET_ASKED_MAX = 200,
	// A vertex: its place from the camera's, in the app's axes and Earth radii; where it is in the camera's own
	// frame, x right, y down and z ahead, metres; and where on the photograph it is, for a panorama.
	STREET_VERTEX_FLOATS = 8,
	// A mesh has 16-bit indices, and one of a panorama has its triangles' corners each to themselves.
	STREET_VERTICES_MAX = 65535,
	STREET_TRIANGLES_MAX = 21845,
	// Floats of constants a mesh is drawn with: street.vert's, after the camera's matrix, and street.frag's.
	STREET_VERTEX_CONSTANTS = 4,
	STREET_PIXEL_CONSTANTS = 8,
};

// A photograph as the server describes it.
typedef struct {
	char id[STREET_ID_MAX];
	// Where its camera stood, radians, as a map has it.
	double lat;
	double lon;
	// How the world's axes at that place, east, north and up, turn into the camera's: an angle about an axis, the
	// vector's length the angle.
	double rotation[3];
	// The camera's focal length as a share of the photograph's longer side, and how its lens bends: two numbers.
	float focal;
	float k1;
	float k2;
	// The photograph's longer side over its width, and over its height.
	float across;
	float down;
	// How many of the mesh's units a metre is.
	float scale;
	// Whether it is a panorama, all the way round and from straight up to straight down.
	bool spherical;
	// When it was taken, seconds since 1970.
	int64_t taken;
	// Whose it is: the name Mapillary knows its maker by, ASCII.
	char creator[STREET_NAME_MAX];
	char picture_url[STREET_URL_MAX];
	char mesh_url[STREET_URL_MAX];
} StreetPhoto;

// A photograph's mesh, ready for the GPU, all from malloc.
typedef struct {
	float *vertices;
	uint16_t *indices;
	uint32_t vertex_count;
	uint32_t index_count;
	// Where the camera stood, in the app's axes and Earth radii, and how far over its ground it was taken to be,
	// metres.
	double origin[3];
	float camera_m;
} StreetMesh;

// The address that asks for the photographs within `reach_m` of a place, radians, with all of the above.
void street_query(char query[STREET_QUERY_MAX], double lat, double lon, double reach_m);
// Reads the server's answer: the photographs that have a place, a way they looked and a mesh, up to `room` of
// them. Returns how many.
uint32_t street_read(const char *json, size_t size_bytes, StreetPhoto *photos, uint32_t room);
// Makes a photograph's mesh of the file the server keeps it in, for a camera whose ground is `ground_m` over a
// sphere of radius `radius_m`. False, with nothing kept, if the file isn't a mesh or there is no memory.
bool street_mesh_make(StreetMesh *mesh, const StreetPhoto *photo, const uint8_t *file, size_t size_bytes,
	float ground_m, double radius_m);
void street_mesh_free(StreetMesh *mesh);
// How far a photograph's camera stood from a place, a unit vector from the Earth's centre, in metres along the
// ground of a sphere of that radius.
double street_away(const StreetPhoto *photo, const double towards[3], double radius_m);
// The photographs to show at a place, the nearest first, up to `most`: those within `reach_m` that were taken
// within a day of the nearest of all, so one visit's light and season, and no two from the same spot looking
// the same way. Returns how many, with their numbers in `chosen`.
uint32_t street_choose(const StreetPhoto *photos, uint32_t count, const double towards[3], double radius_m,
	double reach_m, uint32_t *chosen, uint32_t most);
// What a mesh is drawn with: where its camera stood from the eye, for street.vert; and the camera's lens and
// how much daylight there is, 0 to 1, for street.frag, with the share of its texture the picture takes, across
// and down.
void street_vertex_constants(const StreetMesh *mesh, const double eye[3], float constants[STREET_VERTEX_CONSTANTS]);
void street_pixel_constants(const StreetPhoto *photo, float daylight, float across, float down,
	float constants[STREET_PIXEL_CONSTANTS]);

#endif
