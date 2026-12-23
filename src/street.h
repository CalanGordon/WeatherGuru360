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
	// The most photographs an answer about a place is asked to hold, and one about a cell of the list, which
	// is the most the server gives; and how many photographs' addresses are asked for at once.
	STREET_ASKED_MAX = 200,
	STREET_CELL_ASKED_MAX = 2000,
	STREET_ADDRESSES_ASKED_MAX = 8,
	// The photographs about the one the view is from that fill the rest of the view, at the most.
	STREET_ABOUT_MAX = 5,
	STREET_BEHIND_MAX = 3,
	// The floor under the photographs: a disc of so many vertices and indices.
	STREET_FLOOR_VERTICES = 33,
	STREET_FLOOR_INDICES = 144,
	// A vertex: its place from the camera's, in the app's axes and Earth radii; where it is in the camera's own
	// frame, x right, y down and z ahead, metres; and where on the photograph it is, for a panorama.
	STREET_VERTEX_FLOATS = 8,
	// A mesh has 16-bit indices, and one of a panorama has its triangles' corners each to themselves.
	STREET_VERTICES_MAX = 65535,
	STREET_TRIANGLES_MAX = 21845,
	// Floats of constants a mesh is drawn with: street.vert's, after the camera's matrix, and street.frag's.
	STREET_VERTEX_CONSTANTS = 4,
	STREET_PIXEL_CONSTANTS = 12,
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
	// The drive it was taken on, as the server names it: the photographs of one follow one another.
	char sequence[STREET_NAME_MAX];
} StreetPhoto;

// Where a photograph's picture and its mesh are kept: addresses the server signs, good for some days, that
// are never logged.
typedef struct {
	char id[STREET_ID_MAX];
	char picture_url[STREET_URL_MAX];
	// The same picture twice as wide, 2,048 pixels, or empty: what a panorama is shown from, as its width is all
	// the way round and a view takes a fifth of it.
	char sharp_url[STREET_URL_MAX];
	char mesh_url[STREET_URL_MAX];
} StreetAddresses;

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
// Reads the server's answer: the photographs that have a place, a way they looked and a lens the shader
// knows, up to `room` of them. Returns how many.
uint32_t street_read(const char *json, size_t size_bytes, StreetPhoto *photos, uint32_t room);
// The list of a town's photographs is kept in cells of 200 m, each asked for by itself: the cell `rows_off`
// and `columns_off` from the one a place is in, radians as a map has it; a cell's box, the least latitude and
// longitude and the most; how far a place is from a cell, metres, 0 inside it; and the address that asks for
// a cell's photographs, without their files' addresses, which is what makes an answer long.
#define STREET_CELL_M 100.0
void street_cell_near(double lat, double lon, int32_t rows_off, int32_t columns_off, int32_t *row,
	int32_t *column);
void street_cell_box(int32_t row, int32_t column, double box[4]);
double street_cell_away(int32_t row, int32_t column, double lat, double lon);
void street_cell_query(char query[STREET_QUERY_MAX], int32_t row, int32_t column);
// The address that asks where the files of up to STREET_ADDRESSES_ASKED_MAX photographs are, and its
// answer's reading: those that have both a picture and a mesh. Returns how many.
void street_addresses_query(char query[STREET_QUERY_MAX], const char ids[][STREET_ID_MAX], uint32_t count);
uint32_t street_read_addresses(const char *json, size_t size_bytes, StreetAddresses *addresses, uint32_t room);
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
// Which way to go on from a photograph.
enum {
	STREET_AHEAD,
	STREET_LEFT,
	STREET_RIGHT,
	STREET_BACK,
};
// The way a photograph's camera looked along the ground, radians clockwise from north.
double street_facing(const StreetPhoto *photo);
// The way from one photograph's place to another's, radians clockwise from north, and how far, metres.
void street_way(const StreetPhoto *from, const StreetPhoto *to, double radius_m, double *bearing, double *metres);
// Whether two photographs are one rig's, taken at one spot at one moment, looking different ways.
bool street_mates(const StreetPhoto *a, const StreetPhoto *b, double radius_m);
// The photograph to go on to from one, travelling `heading`, radians clockwise from north: the next along
// that way, or the first of a street that leaves to the left or the right, or the one behind. Its camera
// looked the way it lies, so it shows where the car goes. False where the photographs end. `heading_after`
// is the way travelled once there.
bool street_next(const StreetPhoto *photos, uint32_t count, const StreetPhoto *from, double heading, int turn,
	double radius_m, uint32_t *next, double *heading_after);
// The same, from no nearer than `least_m`: a car that goes fast passes photographs over.
bool street_next_from(const StreetPhoto *photos, uint32_t count, const StreetPhoto *from, double heading, int turn,
	double radius_m, double least_m, uint32_t *next, double *heading_after);
// The photographs that fill the view about one: a forward camera's picture is of what was ahead of it, so
// what is beside and behind is shown by those taken nearest it that looked other ways, each another way than
// the rest, the nearest first, up to `most`; or by one panorama, which shows it all. None for a panorama, and
// none of the photograph's own mates. Returns how many, with their numbers in `chosen`.
uint32_t street_surround(const StreetPhoto *photos, uint32_t count, const StreetPhoto *at, double radius_m,
	uint32_t *chosen, uint32_t most);
// And from behind: a camera that stood further back along the street and looked the same way has in its
// picture the walls and the road beside this one, which this one's own picture has not. Whether `photo` is
// such a one for `of`, how far back it stood, metres, and a score, the better the lower: one of the same
// drive before a stranger. Up to STREET_BEHIND_MAX are drawn behind what `street_surround` chose: the best,
// and each next at least STREET_BEHIND_APART_M further back than the one before, which
// `street_behind_choose` picks from a list, returning how many, with their numbers in `chosen`.
#define STREET_BEHIND_APART_M 7.0
bool street_behind(const StreetPhoto *photo, const StreetPhoto *of, double radius_m, double *metres, double *score);
uint32_t street_behind_choose(const StreetPhoto *photos, uint32_t count, const StreetPhoto *of, double radius_m,
	uint32_t chosen[STREET_BEHIND_MAX]);
// The photograph to start from at a place, travelling `heading`: the nearest within reach whose camera
// looked that way, if any did.
bool street_enter(const StreetPhoto *photos, uint32_t count, const double towards[3], double heading,
	double radius_m, double reach_m, uint32_t *entry, double *heading_after);
// What a mesh is drawn with. For street.vert: where its camera stood from the eye, and where in the frame's
// depth the photograph's own hundredth of it starts, so that one photograph is drawn over another whatever
// their meshes say: the one the view is going to over the one it is from, those over the photographs about
// them, the nearest of which is STREET_DEPTH_ABOUT and each further one a hundredth behind, and all over
// the floor. The car, within 25 m, is in front of them all. For street.frag: the camera's lens, how much
// daylight there is, 0 to 1, the share of its texture the picture takes, across and down, and how much of
// what is under it the photograph covers, 0 to 1.
#define STREET_DEPTH_OVER 0.92f
#define STREET_DEPTH_UNDER 0.93f
#define STREET_DEPTH_ABOUT 0.94f
#define STREET_DEPTH_FLOOR 0.99f
void street_vertex_constants(const double origin[3], const double eye[3], float depth,
	float constants[STREET_VERTEX_CONSTANTS]);
void street_pixel_constants(const StreetPhoto *photo, float daylight, float across, float down,
	float cover, float constants[STREET_PIXEL_CONSTANTS]);
// The floor: where no photograph shows the ground, a road's grey lies under them all, level, out to 400 m
// about a place, a unit vector from the Earth's centre, `ground_m` over a sphere of radius `radius_m`. Its
// vertices are as a mesh's, from `origin`, and street.frag paints it plain with these constants.
void street_floor_make(const double towards[3], float ground_m, double radius_m,
	float vertices[STREET_FLOOR_VERTICES * STREET_VERTEX_FLOATS], uint16_t indices[STREET_FLOOR_INDICES],
	double origin[3]);
void street_floor_constants(float daylight, float constants[STREET_PIXEL_CONSTANTS]);

#endif
