// The car: a model to stand on the ground and drive over it, with no xsdk call in it. The model is Khronos's
// "Car Concept" (Eric Chadwick, Darmstadt Graphics Group GmbH, CC BY 4.0), which tools/car.c makes into car.bin
// on GitHub's machine and the build puts into the .xex; this is that file's format, the car's place and
// motion, and what the GPU is given to draw it (src/car_draw.c, src/shaders/car.vert and car.frag).
#ifndef APP_CAR_H
#define APP_CAR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// car.bin, every number big-endian:
//
//     "WGC1"
//     u32 parts, u32 vertices, u32 indices
//     i32 x 12: the four wheels' middles, x y z each, in hundredths of a millimetre
//     i32: the wheels' radius, likewise
//     i32 x 6: the least and the greatest x, y and z of the whole car, likewise
//     parts x { u32 group, u32 glass, u32 first vertex, u32 vertices, u32 first index, u32 indices }
//     vertices x 5 words, as the GPU takes them (below)
//     indices x u16, each counted from its part's first vertex; a part's are padded to an even number
//
// The car's own axes: x to its left, y up, z the way it faces, metres, from the ground under its middle. A
// wheel's vertices are from the wheel's middle, its axle along x, and the app turns and steers it.
//
// A vertex's five words, a component after the first in the bits above it (xsdk's vertex formats):
//     two words of four 16-bit numbers: x, y, z as shares of CAR_REACH_M, -32767 to 32767, and 0
//     four signed bytes: the normal's x, y, z, of 127, and 0
//     four bytes: red, green, blue as the screen takes them, and how glossy
//     four bytes: how much a metal, which lamp, how much glass, and how much light reaches it of 255
#define CAR_MAGIC "WGC1"
#define CAR_REACH_M 4.0
// A lamp's byte: none, a turn signal, a brake light, a headlight.
#define CAR_LAMP_SIGNAL 64
#define CAR_LAMP_BRAKE 128
#define CAR_LAMP_HEAD 255

enum {
	// The body, then the wheels: front left, front right, rear left, rear right.
	CAR_GROUP_BODY,
	CAR_GROUP_WHEEL,
	CAR_WHEELS = 4,
	CAR_GROUPS = CAR_GROUP_WHEEL + CAR_WHEELS,
	CAR_PARTS_MAX = 32,
	CAR_HEADER_BYTES = 4 + 3 * 4 + (CAR_WHEELS * 3 + 1 + 6) * 4,
	CAR_PART_BYTES = 6 * 4,
	CAR_VERTEX_WORDS = 5,
	CAR_VERTEX_BYTES = CAR_VERTEX_WORDS * 4,
	// A part has 16-bit indices.
	CAR_PART_VERTICES_MAX = 65535,
	// The shadow under the car, which the app makes: a sheet of so many vertices across and along.
	CAR_SHADOW_ACROSS = 9,
	CAR_SHADOW_ALONG = 13,
	CAR_SHADOW_VERTICES = CAR_SHADOW_ACROSS * CAR_SHADOW_ALONG,
	CAR_SHADOW_INDICES = (CAR_SHADOW_ACROSS - 1) * (CAR_SHADOW_ALONG - 1) * 6,
	// Floats of constants a group is drawn with: car.vert's, after the camera's matrix, and car.frag's.
	CAR_VERTEX_CONSTANTS = 16,
	CAR_PIXEL_CONSTANTS = 28,
};

typedef struct {
	uint32_t group;
	bool glass;
	uint32_t first_vertex;
	uint32_t vertex_count;
	uint32_t first_index;
	uint32_t index_count;
} CarPart;

// The model, as the file holds it: it points into the file.
typedef struct {
	const uint8_t *vertices;
	const uint8_t *indices;
	uint32_t vertex_count;
	uint32_t index_count;
	uint32_t part_count;
	CarPart parts[CAR_PARTS_MAX];
	// Metres, in the car's axes.
	float wheels[CAR_WHEELS][3];
	float wheel_radius;
	float low[3];
	float high[3];
} CarModel;

// Reads car.bin. False if it is cut short or isn't one.
bool car_model_open(CarModel *model, const void *file, size_t size_bytes);
// A vertex's words and an index of the file's, for whoever puts them in GPU memory or draws them elsewhere.
uint32_t car_model_word(const CarModel *model, uint32_t vertex, uint32_t word);
uint32_t car_model_index(const CarModel *model, uint32_t index);
// A vertex's place in metres and its normal, from its words.
void car_vertex_place(const uint32_t words[CAR_VERTEX_WORDS], float place[3], float normal[3]);
// The shadow's sheet under the car, as vertices of the model's kind, their last byte how dark the shadow is
// there, and its triangles' indices.
void car_shadow(const CarModel *model, uint32_t words[CAR_SHADOW_VERTICES][CAR_VERTEX_WORDS],
	uint16_t indices[CAR_SHADOW_INDICES]);

// How high the ground stands at a place, a unit vector from the Earth's centre, in metres above the sphere.
// False where nobody knows.
typedef bool (*CarGround)(void *context, const double towards[3], float *metres);

// What the driver's hands and feet do: the pedal from -1, the brake and then backwards, to 1; and the wheel
// from -1, hard left, to 1.
typedef struct {
	float pedal;
	float wheel;
} CarControls;

typedef struct {
	bool placed;
	// Where the car's middle is, a unit vector from the Earth's centre on the sphere that is drawn, and how high
	// the ground it stands on is above that sphere, metres.
	double towards[3];
	float height;
	// Which way it faces along the ground, clockwise from north; how fast it goes, metres a second, backwards
	// under 0; and how fast it falls, when its ground has gone from under it.
	float heading;
	float speed;
	float falling;
	// How far the front wheels are turned, to the left over 0; how far the car's nose is up and its left side
	// is up, by the ground under its wheels, all radians; and how far the wheels have rolled, metres.
	float steer;
	float pitch;
	float roll;
	double rolled;
	// Whether the brake is on, for its lights; and whether the last move was stopped by something in the way.
	bool braking;
	bool blocked;
	// How far it has gone since it was placed, metres, and how far of that along something in its way.
	double driven;
	double slid;
	// How many metres an Earth radius of the sphere it stands on is.
	double radius_m;
} Car;

// The fastest the car goes forwards and backwards, metres a second.
#define CAR_SPEED_MOST 38.0f
#define CAR_SPEED_BACK_MOST 8.0f

// Puts the car at a place of a sphere whose radius is so many metres, facing a way, standing still on the
// ground there.
void car_place(Car *car, const CarModel *model, const double towards[3], float heading, double radius_m,
	CarGround ground, void *context);
// Moves the car through a frame's time: the pedal and the wheel, the ground under its wheels, and whatever
// stands in its way: met head on that stops it, and met at a slant the car slides along it.
void car_drive(Car *car, const CarModel *model, float seconds, const CarControls *controls, CarGround ground,
	void *context);
// The place on the sphere that lies so far to the car's left and ahead of its middle, metres.
void car_towards(const Car *car, float left_m, float ahead_m, double towards[3]);
// The car's axes in the world, unit vectors: its left, its up and the way it faces, tipped as it stands.
void car_axes(const Car *car, float left[3], float up[3], float ahead[3]);

// What a group of the model is drawn with (car.vert): where its vertices' middle is from the camera, in Earth
// radii, and its axes, each as long as CAR_REACH_M is in Earth radii, so a vertex's shares need no more sums.
// `eye` is the camera's place.
void car_group_constants(const Car *car, const CarModel *model, uint32_t group, const double eye[3],
	float constants[CAR_VERTEX_CONSTANTS]);
// What car.frag lights the car with, by the sun's way, a unit vector, and by night by a moon overhead: for the
// car itself, or for the shadow under it.
void car_pixel_constants(const Car *car, const float sun[3], bool shadow, float constants[CAR_PIXEL_CONSTANTS]);

#endif
