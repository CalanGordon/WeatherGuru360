// The traffic's vehicles and the people who walk beside them (src/traffic.h), with no xsdk call in it. The
// vehicles are the Open Source Robotics Foundation's, made for its simulator Gazebo: a hatchback, an SUV and
// a coach (CC BY 3.0) and a box truck (Open Robotics, CC BY 4.0), each a mesh of a thousand triangles or two
// with a picture laid on it, which tools/fleet.c makes into fleet.bin on GitHub's machine and the build puts
// into the .xex. This is that file's format and what the GPU is given to draw a vehicle
// (src/traffic_draw.c, src/shaders/fleet.vert and fleet.frag).
//
// The people are one man, Open Robotics's "Male visitor" (CC0), whose file has him walk a stride on a
// skeleton. The app has no skeletons: tools/fleet.c makes the stride into poses, each the whole mesh as it
// stands at one moment of it, and a walker is drawn as the pose their stride has come to, in a shirt, shorts,
// hair and skin of their own colours and at their own height, so a street of him is a street of people.
#ifndef APP_FLEET_H
#define APP_FLEET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "traffic.h"

// fleet.bin, every number big-endian:
//
//     "WGF2"
//     u32 models, u32 pictures, u32 vertices, u32 indices, u32 words of pictures, u32 poses of the walker
//     models x {
//         u32 kind (a TrafficClass), u32 painted, u32 first vertex, u32 vertices
//         i32 x 6: its length, width and height, what a vertex's shares are of, and its wheels' radius, all
//             in hundredths of a millimetre, and how many of a thousand of its kind it is
//         parts x 4 { u32 first index, u32 indices, u32 picture, u32 marks, i32 x 3 its middle, likewise }
//     }
//     the walker {
//         u32 first index, u32 indices, u32 picture, u32 marks, u32 vertices of a pose
//         i32 x 4: its height, its width, what a vertex's shares are of and how far a stride takes it,
//             in hundredths of a millimetre
//         poses x u32: each pose's first vertex
//     }
//     pictures x { u32 width, u32 height, u32 levels, u32 first word, u32 words }
//     vertices x 5 words, as the GPU takes them (below)
//     indices x u16, each counted from its model's first vertex; a part of an odd number of triangles has one
//         more, of no size, so parts one after another can be drawn together
//     words x u16: the pictures, each as DXT1 with its halvings (image_to_dxt1_levels in src/image.h)
//
// A vehicle's own axes are the car's (src/car.h): x to its left, y up, z the way it faces, metres, from the
// ground under the middle of its axles. Its parts are its body, its front wheels, the left one first, and
// its rear wheels together; a wheel's vertices are in the vehicle's axes too, and its middle is the point
// of its axle it is turned about. A part has a picture and its marks, another picture of the same shape:
// red where the picture is paint, which takes a vehicle's colour, green where it is glass and blue where it
// is a rear light.
//
// The walker's axes are a vehicle's: x to their left, y up, z the way they walk, from the ground under them.
// Every pose has the same triangles and its own vertices, as many as any other. The walker's marks say what
// they wear: red where the picture is a shirt, green where it is hair and blue where it is shorts, each kept
// in the picture as light and shade with no colour, as paint is.
//
// A vertex's five words, a component after the first in the bits above it (xsdk's vertex formats):
//     two words of four 16-bit numbers: x, y, z as shares of the model's reach, -32767 to 32767, and 0
//     two words of four 16-bit numbers, of 32767: across and down the picture; how much it is of a
//         headlight; and, of the shadow's sheet, how dark the shadow is there
//     four signed bytes: the normal's x, y, z, of 127, and 0
#define FLEET_MAGIC "WGF2"

enum {
	FLEET_BODY,
	FLEET_WHEEL_FRONT_LEFT,
	FLEET_WHEEL_FRONT_RIGHT,
	FLEET_WHEELS_REAR,
	FLEET_PARTS,
	FLEET_MODELS_MAX = TRAFFIC_MODELS_MAX,
	FLEET_PICTURES_MAX = 32,
	FLEET_POSES_MAX = 32,
	FLEET_HEADER_BYTES = 4 + 6 * 4,
	// The walker's record, without its poses' first vertices.
	FLEET_WALKER_BYTES = 9 * 4,
	// How many looks somebody on foot can have (fleet_walker_look).
	FLEET_WALKER_LOOKS = 240,
	FLEET_PART_BYTES = 7 * 4,
	FLEET_MODEL_BYTES = 10 * 4 + FLEET_PARTS * FLEET_PART_BYTES,
	FLEET_PICTURE_BYTES = 5 * 4,
	FLEET_VERTEX_WORDS = 5,
	FLEET_VERTEX_BYTES = FLEET_VERTEX_WORDS * 4,
	// The shadow under a vehicle, which the app makes: a sheet of so many vertices across and along.
	FLEET_SHADOW_ACROSS = 5,
	FLEET_SHADOW_ALONG = 7,
	FLEET_SHADOW_VERTICES = FLEET_SHADOW_ACROSS * FLEET_SHADOW_ALONG,
	FLEET_SHADOW_INDICES = (FLEET_SHADOW_ACROSS - 1) * (FLEET_SHADOW_ALONG - 1) * 6,
	// Floats of constants a part is drawn with: fleet.vert's, after the camera's matrix, and fleet.frag's.
	FLEET_VERTEX_CONSTANTS = 16,
	FLEET_PIXEL_CONSTANTS = 40,
};

typedef struct {
	uint32_t first_index;
	uint32_t index_count;
	uint32_t picture;
	uint32_t marks;
	// Metres, in the vehicle's axes.
	float middle[3];
} FleetPart;

typedef struct {
	uint32_t kind;
	bool painted;
	uint32_t first_vertex;
	uint32_t vertex_count;
	float length_m;
	float width_m;
	float height_m;
	float reach_m;
	float wheel_radius;
	float share;
	FleetPart parts[FLEET_PARTS];
} FleetModel;

typedef struct {
	uint32_t width;
	uint32_t height;
	uint32_t levels;
	uint32_t first_word;
	uint32_t word_count;
} FleetPicture;

// Somebody on foot: the poses of a stride, one after another. `pose_count` is 0 for a file with nobody.
typedef struct {
	uint32_t pose_count;
	uint32_t first_vertex[FLEET_POSES_MAX];
	uint32_t vertex_count;
	uint32_t first_index;
	uint32_t index_count;
	uint32_t picture;
	uint32_t marks;
	float height_m;
	float width_m;
	float reach_m;
	float stride_m;
} FleetWalker;

// What a walker looks like: the colours of their shirt, their shorts and their hair, what the rest of the
// picture, which is mostly skin, is multiplied by, and how tall they are beside the model.
typedef struct {
	float shirt[3];
	float shorts[3];
	float hair[3];
	float skin[3];
	float scale;
} FleetLook;

// The fleet, as the file holds it: it points into the file.
typedef struct {
	const uint8_t *vertices;
	const uint8_t *indices;
	const uint8_t *words;
	uint32_t model_count;
	uint32_t picture_count;
	uint32_t vertex_count;
	uint32_t index_count;
	uint32_t word_count;
	FleetModel models[FLEET_MODELS_MAX];
	FleetWalker walker;
	FleetPicture pictures[FLEET_PICTURES_MAX];
} Fleet;

// Reads fleet.bin. False if it is cut short or isn't one.
bool fleet_open(Fleet *fleet, const void *file, size_t size_bytes);
// A vertex's words, an index and a picture's word of the file's, for whoever puts them in GPU memory or
// draws them elsewhere.
uint32_t fleet_word(const Fleet *fleet, uint32_t vertex, uint32_t word);
uint32_t fleet_index(const Fleet *fleet, uint32_t index);
uint16_t fleet_picture_word(const Fleet *fleet, uint32_t word);
// A vertex's place in metres, its normal, and where in the picture it is, from its words.
void fleet_vertex_place(const FleetModel *model, const uint32_t words[FLEET_VERTEX_WORDS], float place[3],
	float normal[3], float coords[2]);
// The models as the traffic wants to know them (src/traffic.h): what each is, how long and wide, and how
// many of its kind it is. Returns how many.
uint32_t fleet_traffic_models(const Fleet *fleet, TrafficModel models[FLEET_MODELS_MAX]);
// The shadow's sheet under a model, as vertices of the fleet's kind, and its triangles' indices.
void fleet_shadow(const FleetModel *model, uint32_t words[FLEET_SHADOW_VERTICES][FLEET_VERTEX_WORDS],
	uint16_t indices[FLEET_SHADOW_INDICES]);

// The shadow's sheet under somebody on foot, likewise: a small one.
void fleet_walker_shadow(const FleetWalker *walker, uint32_t words[FLEET_SHADOW_VERTICES][FLEET_VERTEX_WORDS],
	uint16_t indices[FLEET_SHADOW_INDICES]);
// A vertex of a pose's, as fleet_vertex_place gives a model's.
void fleet_walker_place(const FleetWalker *walker, const uint32_t words[FLEET_VERTEX_WORDS], float place[3],
	float normal[3], float coords[2]);
// Which pose a walker is drawn as, by how far through a stride they are, 0 to 1 (TrafficWalker.stride).
uint32_t fleet_walker_pose(const FleetWalker *walker, float stride);
// What the walker of a look, 0 to FLEET_WALKER_LOOKS - 1, looks like: the same every time.
void fleet_walker_look(uint32_t look, FleetLook *out);

// Where a window of roads lies on the sphere that is drawn (src/minimap.h): the window's middle, a unit
// vector from the Earth's centre, and what a metre east and a metre north of it are there, in Earth radii.
// Good for the few hundred metres a window is.
typedef struct {
	double middle[3];
	double east[3];
	double north[3];
	// How many metres an Earth radius of that sphere is.
	double radius_m;
} FleetGround;

// A vehicle as it stands, in a window's metres: where the middle of its axles is and how high its road, which
// way it faces, clockwise from north, how far its nose is up, how far its front wheels are turned, to the
// right over 0, and how far its wheels have rolled.
typedef struct {
	float east;
	float north;
	float height;
	float heading;
	float pitch;
	float steer;
	float rolled;
} FleetStand;

// The sphere's place of a window's place: a unit vector.
void fleet_towards(const FleetGround *ground, float east, float north, double towards[3]);
// A vehicle's axes in the world, unit vectors: its left, its up and the way it faces, nose up by its pitch.
void fleet_axes(const FleetGround *ground, const FleetStand *stand, double towards[3], float left[3], float up[3],
	float ahead[3]);
// What a part of a model is drawn with (fleet.vert): where the vehicle's middle is from the camera, in Earth
// radii, and the part's axes, each as long as the model's reach is in Earth radii. A wheel is turned by how
// far it has rolled, a front one steered too, about its own middle; `turned` false leaves the wheels as the
// model has them, which is for a vehicle too far off for anyone to tell. `eye` is the camera's place.
void fleet_part_constants(const FleetGround *ground, const FleetModel *model, uint32_t part, const FleetStand *stand,
	bool turned, const double eye[3], float constants[FLEET_VERTEX_CONSTANTS]);
// What a walker is drawn with, as fleet_part_constants gives a part's: only the place, the height and the
// heading of `stand` are theirs, and `scale` is how tall they are beside the model.
void fleet_walker_constants(const FleetGround *ground, const FleetWalker *walker, const FleetStand *stand,
	float scale, const double eye[3], float constants[FLEET_VERTEX_CONSTANTS]);
// What fleet.frag lights a vehicle with, as the car is lit (car_pixel_constants in src/car.h), and besides:
// its paint, how much of it shows, and whether its brake is on. `shadow` is for the sheet under it.
void fleet_pixel_constants(const double towards[3], const float sun[3], const float paint[3], float shown,
	bool braking, bool shadow, float constants[FLEET_PIXEL_CONSTANTS]);

// The same for somebody on foot, in the colours of their look. A walker has no lamps and mirrors nothing.
void fleet_walker_pixel_constants(const double towards[3], const float sun[3], const FleetLook *look,
	float shown, bool shadow, float constants[FLEET_PIXEL_CONSTANTS]);

#endif
