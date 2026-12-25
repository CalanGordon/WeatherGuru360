// The aircraft as models, with no xsdk call in it: thirteen of them, each of a kind of aircraft, which
// tools/hangar.c makes into hangar.bin on GitHub's machine and the build puts into the .xex. An aircraft near
// the camera is drawn as the model of its type (src/aircraft.h has the types), the size its type is, turned
// the way it flies, leaning as it says it does and climbing as it climbs; the rest stay small pictures
// (src/aircraft_draw.c). This is the file's format, which model an aircraft takes, and what the GPU is given
// to draw one (src/hangar_draw.c, with the traffic's src/shaders/fleet.vert and fleet.frag).
//
// The models: an Airbus A320, a Boeing 737, a Boeing 787, an Airbus A350 and an Airbus A380 (amvlab,
// CC BY 4.0); a Boeing 747-400, a Gulfstream G650, a Cessna 208B Caravan and an F-16 (Zuujis, CC0); an
// ATR 72-600 (Sofyan Kurniawan, CC BY 4.0); a Beech King Air (SkyDeck, CC0); a light aircraft ("Small
// Airplane", Vojtech Balak, CC BY 3.0); and a helicopter ("Helicopter", Zsky, CC BY 3.0).
#ifndef APP_HANGAR_H
#define APP_HANGAR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "aircraft.h"
#include "camera.h"

// hangar.bin, every number big-endian:
//
//     "WGH1"
//     u32 models, u32 pictures, u32 vertices, u32 indices, u32 words of pictures
//     models x { u32 first vertex, u32 vertices, u32 first index, u32 indices, u32 picture, u32 marks,
//                i32 x 4: its length, its span, its height and what a vertex's shares are of, in hundredths
//                of a millimetre }
//     pictures x { u32 width, u32 height, u32 levels, u32 first word, u32 words }
//     vertices x 5 words, as the GPU takes them: the traffic's vertex (src/fleet.h)
//     indices x u16, each counted from its model's first vertex; one more if they are an odd number
//     words x u16: the pictures, each as DXT1 with its halvings (image_to_dxt1_levels in src/image.h)
//
// A model's own axes are the car's (src/car.h): x to its left, y up, z the way its nose points, metres, from
// its middle. Its picture is the one its maker painted, or, of a model that has only colours, a picture with
// a square of each, which every such model shares. Beside a picture the traffic's shader reads marks: of
// an aircraft only green, where a colour is glass, and a model with a picture of its own has none, the
// first picture, which is black.
#define HANGAR_MAGIC "WGH1"

typedef enum {
	HANGAR_A320,
	HANGAR_B737,
	HANGAR_B787,
	HANGAR_A350,
	HANGAR_A380,
	HANGAR_B747,
	HANGAR_ATR72,
	HANGAR_KING_AIR,
	HANGAR_CARAVAN,
	HANGAR_G650,
	HANGAR_LIGHT,
	HANGAR_HELICOPTER,
	HANGAR_F16,
	HANGAR_MODELS,
} HangarKind;

enum {
	HANGAR_PICTURES_MAX = 16,
	HANGAR_HEADER_BYTES = 4 + 5 * 4,
	HANGAR_MODEL_BYTES = 10 * 4,
	HANGAR_PICTURE_BYTES = 5 * 4,
	HANGAR_VERTEX_WORDS = 5,
	HANGAR_VERTEX_BYTES = HANGAR_VERTEX_WORDS * 4,
	// The most drawn as models in a frame, the nearest the camera.
	HANGAR_SHOWN_MAX = 24,
	// What fleet.vert takes after the camera's matrix.
	HANGAR_VERTEX_CONSTANTS = 16,
	HANGAR_MATRIX_FLOATS = 16,
};

typedef struct {
	uint32_t first_vertex;
	uint32_t vertex_count;
	uint32_t first_index;
	uint32_t index_count;
	uint32_t picture;
	uint32_t marks;
	float length_m;
	float span_m;
	float height_m;
	float reach_m;
} HangarModel;

typedef struct {
	uint32_t width;
	uint32_t height;
	uint32_t levels;
	uint32_t first_word;
	uint32_t word_count;
} HangarPicture;

// The file, which this points into.
typedef struct {
	const uint8_t *vertices;
	const uint8_t *indices;
	const uint8_t *words;
	uint32_t vertex_count;
	uint32_t index_count;
	uint32_t word_count;
	uint32_t picture_count;
	HangarModel models[HANGAR_MODELS];
	HangarPicture pictures[HANGAR_PICTURES_MAX];
} Hangar;

// Reads hangar.bin. False if it is cut short or isn't one.
bool hangar_open(Hangar *hangar, const void *file, size_t size_bytes);
uint32_t hangar_word(const Hangar *hangar, uint32_t vertex, uint32_t word);
uint32_t hangar_index(const Hangar *hangar, uint32_t index);
uint32_t hangar_picture_word(const Hangar *hangar, uint32_t word);
// A vertex's place in metres in its model's axes, and its normal.
void hangar_vertex_place(const HangarModel *model, const uint32_t words[HANGAR_VERTEX_WORDS], float place[3],
	float normal[3]);

// Which model an aircraft is drawn as, and how long that is drawn, metres: its type's own length where the
// type is one this knows, else the model's.
HangarKind hangar_model_for(const Aircraft *one, float *length_m);
const char *hangar_model_name(HangarKind kind);

// An aircraft in a frame: where it is from the camera and how it stands in the air.
typedef struct {
	// Its middle from the camera, in Earth radii, worked out in doubles.
	float from_eye[3];
	// Its own axes in the world, unit vectors: to its left, up through its roof, and the way its nose points.
	float left[3];
	float up[3];
	float nose[3];
	// How far off it is, in Earth radii, and how many times the model's own size it is drawn: as long as its
	// type is, and larger from far off, so that it is never less than a few pixels long.
	float away;
	float scale;
} HangarStand;

// One of a list that a frame draws as a model.
typedef struct {
	uint32_t index;
	HangarKind model;
	HangarStand stand;
} HangarChosen;

// An aircraft is drawn as a model from within this of the camera, in Earth radii: 300 km.
#define HANGAR_WITHIN 0.047f

// The least length an aircraft's model is drawn at, pixels, by how far off it is: 40 from within 60 km, where
// it is soon as large as it is, to 22 at the furthest a model is drawn from, which is about what the picture
// of one further off is across (aircraft_least_px).
float hangar_least_px(float away);
// How an aircraft stands `seconds` after its list's start: at the place it has flown on to
// (aircraft_place), its nose the way it goes and up or down as it climbs, leaning as it said, seen from a
// camera, in a frame `height` pixels high. `length_m` is how long it is drawn, or 0 for as long as the model.
void hangar_stand(const HangarModel *model, const Aircraft *one, const float fix[AIRCRAFT_FIX_FLOATS], float seconds,
	const Camera *camera, float length_m, float height, HangarStand *stand);
// Whether any of one that stands so may be in the view.
bool hangar_in_view(const HangarModel *model, const HangarStand *stand, const Camera *camera);
// The aircraft of a list that a view draws as models, the furthest first: the HANGAR_SHOWN_MAX nearest the
// camera of those within HANGAR_WITHIN of it that are in the view and that the Earth doesn't hide. `within`
// is how near the camera an aircraft in the view has to be to be one of them, which is what the pictures of
// the others are drawn by (plane.vert): 0 with none chosen.
uint32_t hangar_choose(const Hangar *hangar, const AircraftShown *shown, const Camera *camera, float seconds,
	float height, HangarChosen chosen[HANGAR_SHOWN_MAX], float *within);
// The slice of the frame's depth, 0 to 1, that the `rank`th of `count` chosen takes, the furthest being the
// first: those nearer the camera take the nearer slices.
void hangar_slice(uint32_t rank, uint32_t count, float *nearest, float *furthest);
// What fleet.vert takes for one: the matrix that puts it in a slice of the frame's depth by itself, and its
// middle and axes. A slice each, the nearer aircraft's the nearer, so each hides what of itself is behind
// and the nearer hide the further.
void hangar_constants(const HangarModel *model, const HangarStand *stand, const Camera *camera, float aspect,
	float nearest, float furthest, float matrix[HANGAR_MATRIX_FLOATS], float constants[HANGAR_VERTEX_CONSTANTS]);
// The same for a sheet behind it, square to the way the camera looks, that covers all the frame the model
// can: drawn first with no colour, it sets the depth there to the far end of the model's slice. The sheet's
// corners are at 1 and -1 across and up, as fleet.vert has a vertex.
void hangar_cover(const HangarModel *model, const HangarStand *stand, const Camera *camera,
	float constants[HANGAR_VERTEX_CONSTANTS]);

// What fleet.frag lights one with, 40 floats (fleet_pixel_constants in src/fleet.h): the hour's light at its
// place, as a vehicle on the ground under it has it, and never less than a bright moon's, as by the moon's
// own a model is black on a black sky. `place` is where it is from the Earth's centre, and `shown` how
// much of it shows, 0 to 1.
void hangar_pixel_constants(const float place[3], const float sun[3], float shown, float constants[40]);

#endif
