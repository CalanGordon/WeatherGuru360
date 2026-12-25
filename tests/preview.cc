// Draws frames of the globe on GitHub's machine with the app's own pixel shaders, compiled here as C++, and writes
// them as JPEGs, which the build publishes beside the .xex (mac/previews.sh fetches them). Nothing can run the app
// but the console, so this is how a change to how the clouds, the ground or the air look is seen before it goes
// there. It is a stand-in for the GPU: it draws the ground as a plain sphere under the day map, with no tiles,
// stars or text, and it knows nothing of what xost makes of a shader. The buildings it draws as the console
// does, a tile of them (tests/osm_sample.pbf.gz) through city.vert and city.frag, and there it is a test
// too: it fails if city.vert puts a vertex anywhere but where the sphere has its place.
//
//   sed 1d src/shaders/cloud.frag > cloud.frag.h   (and atmo, globe, over and city, and city.vert as
//     city.vert.h: each without its #version line)
//   c++ -std=gnu++20 -O2 -fopenmp -I. -isystem third_party/stb tests/preview.cc app_log.o camera.o city.o
//     clouds.o gzip.o image.o sun.o stb_impl.o -o preview && ./preview out
// It reads the maps from assets/ and tests/, so it runs from the repository's root.

// The C headers the app's own headers ask for come first, outside the extern "C" below.
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <cstring>
#include <ctime>
#include <functional>
#include <string>
#include <vector>

extern "C" {
#include "../src/aircraft.h"
#include "../src/atlas.h"
#include "../src/camera.h"
#include "../src/car.h"
#include "../src/city.h"
#include "../src/cloudcast.h"
#include "../src/clouds.h"
#include "../src/earth.h"
#include "../src/fleet.h"
#include "../src/hangar.h"
#include "../src/gzip.h"
#include "../src/image.h"
#include "../src/roads.h"
#include "../src/street.h"
#include "../src/sun.h"
#include "../src/terrain.h"
#include "../src/tiles.h"
#include "stb_image_write.h"
}

// The font xsdk draws text in, where the build has xsdk's source: the names of places are drawn with it.
#ifdef PREVIEW_FONT
#include "text_font.h"
#endif

// GLSL's vectors and the functions the shaders call, as far as the shaders use them.
namespace glsl {

// A vector's parts read together, as .xy or .rgb: plain floats, as a struct without a name may hold nothing with a
// constructor; they turn into the vector they are of where one is wanted.
struct parts2 {
	float x, y;
};
struct parts3 {
	float x, y, z;
};

struct vec2 {
	float x, y;
	vec2() = default;
	vec2(float a, float b)
	{
		x = a;
		y = b;
	}
	vec2(parts2 p)
	{
		x = p.x;
		y = p.y;
	}
};

struct vec3 {
	union {
		struct {
			parts2 xy;
			float after_xy;
		};
		struct {
			float x, y, z;
		};
		struct {
			float r, g, b;
		};
	};
	vec3() = default;
	explicit vec3(float s)
	{
		x = y = z = s;
	}
	vec3(float a, float b, float c)
	{
		x = a;
		y = b;
		z = c;
	}
	vec3(parts3 p)
	{
		x = p.x;
		y = p.y;
		z = p.z;
	}
};

struct vec4 {
	union {
		struct {
			float x, y, z, w;
		};
		struct {
			float r, g, b, a;
		};
		struct {
			parts3 xyz;
			float after_xyz;
		};
		struct {
			parts3 rgb;
			float after_rgb;
		};
		struct {
			parts2 xy;
			parts2 zw;
		};
	};
	vec4() = default;
	vec4(float a_, float b_, float c_, float d_)
	{
		x = a_;
		y = b_;
		z = c_;
		w = d_;
	}
	vec4(vec2 a_, vec2 b_)
	{
		x = a_.x;
		y = a_.y;
		z = b_.x;
		w = b_.y;
	}
	vec4(vec3 v, float d_)
	{
		x = v.x;
		y = v.y;
		z = v.z;
		w = d_;
	}
};

inline vec2 operator+(vec2 a, vec2 b) { return vec2(a.x + b.x, a.y + b.y); }
inline vec2 operator-(vec2 a, vec2 b) { return vec2(a.x - b.x, a.y - b.y); }
inline vec2 operator*(vec2 a, float s) { return vec2(a.x * s, a.y * s); }
inline vec2 operator*(vec2 a, vec2 b) { return vec2(a.x * b.x, a.y * b.y); }
inline vec2 operator/(vec2 a, float s) { return vec2(a.x / s, a.y / s); }
inline vec3 operator+(vec3 a, vec3 b) { return vec3(a.x + b.x, a.y + b.y, a.z + b.z); }
inline vec3 operator-(vec3 a, vec3 b) { return vec3(a.x - b.x, a.y - b.y, a.z - b.z); }
inline vec3 operator-(vec3 a) { return vec3(-a.x, -a.y, -a.z); }
inline vec3 operator*(vec3 a, vec3 b) { return vec3(a.x * b.x, a.y * b.y, a.z * b.z); }
inline vec3 operator*(vec3 a, float s) { return vec3(a.x * s, a.y * s, a.z * s); }
inline vec3 operator*(float s, vec3 a) { return vec3(a.x * s, a.y * s, a.z * s); }
inline vec3 operator/(vec3 a, float s) { return vec3(a.x / s, a.y / s, a.z / s); }
inline vec3 &operator+=(vec3 &a, vec3 b) { return a = a + b; }
inline vec3 &operator*=(vec3 &a, float s) { return a = a * s; }
inline vec4 operator+(vec4 a, vec4 b) { return vec4(a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w); }
inline vec4 operator-(vec4 a, vec4 b) { return vec4(a.x - b.x, a.y - b.y, a.z - b.z, a.w - b.w); }
inline vec4 operator*(vec4 a, float s) { return vec4(a.x * s, a.y * s, a.z * s, a.w * s); }
inline vec2 operator+(vec2 a, float s) { return vec2(a.x + s, a.y + s); }

// A matrix as GLSL reads one from constants: a column after another.
struct mat4 {
	float m[16];
};
inline vec4 operator*(const mat4 &a, vec4 v)
{
	return vec4(a.m[0] * v.x + a.m[4] * v.y + a.m[8] * v.z + a.m[12] * v.w,
		a.m[1] * v.x + a.m[5] * v.y + a.m[9] * v.z + a.m[13] * v.w,
		a.m[2] * v.x + a.m[6] * v.y + a.m[10] * v.z + a.m[14] * v.w,
		a.m[3] * v.x + a.m[7] * v.y + a.m[11] * v.z + a.m[15] * v.w);
}

inline float sqrt(float x) { return std::sqrt(x); }
inline float exp(float x) { return std::exp(x); }
inline float log2(float x) { return std::log2(x); }
inline float pow(float x, float y) { return std::pow(x, y); }
inline float abs(float x) { return std::fabs(x); }
inline float floor(float x) { return std::floor(x); }
inline float fract(float x) { return x - std::floor(x); }
inline vec2 floor(vec2 a) { return vec2(std::floor(a.x), std::floor(a.y)); }
inline vec2 fract(vec2 a) { return vec2(a.x - std::floor(a.x), a.y - std::floor(a.y)); }
inline float max(float a, float b) { return a > b ? a : b; }
inline float min(float a, float b) { return a < b ? a : b; }
inline float clamp(float x, float low, float high) { return x < low ? low : x > high ? high : x; }
inline float step(float edge, float x) { return x >= edge ? 1.0f : 0.0f; }
inline float mix(float a, float b, float t) { return a + (b - a) * t; }
inline vec3 mix(vec3 a, vec3 b, float t) { return a + (b - a) * t; }
inline vec4 mix(vec4 a, vec4 b, float t) { return a + (b - a) * t; }
inline float smoothstep(float low, float high, float x)
{
	const float t = clamp((x - low) / (high - low), 0.0f, 1.0f);
	return t * t * (3.0f - 2.0f * t);
}
inline float dot(vec2 a, vec2 b) { return a.x * b.x + a.y * b.y; }
inline float dot(vec3 a, vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float length(vec2 a) { return std::sqrt(dot(a, a)); }
inline float length(vec3 a) { return std::sqrt(dot(a, a)); }
inline vec3 normalize(vec3 a) { return a * (1.0f / length(a)); }
inline vec3 cross(vec3 a, vec3 b) { return vec3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }

// A texture of bytes, `channels` to a texel, with its smaller levels; the level read is the sampler's to say, as
// nothing here works out how much of the texture a pixel covers.
struct Level {
	uint32_t width = 0;
	uint32_t height = 0;
	std::vector<uint8_t> texels;
};

struct sampler2D {
	const std::vector<Level> *levels = nullptr;
	uint32_t channels = 4;
	bool wraps = false;
	float level = 0.0f;
};

static float texel(const Level &level, uint32_t channels, int32_t x, int32_t y, uint32_t channel, bool wraps)
{
	const int32_t w = (int32_t)level.width;
	const int32_t h = (int32_t)level.height;
	x = wraps ? ((x % w) + w) % w : x < 0 ? 0 : x >= w ? w - 1 : x;
	y = y < 0 ? 0 : y >= h ? h - 1 : y;
	return (float)level.texels[((size_t)y * level.width + (uint32_t)x) * channels + channel] / 255.0f;
}

inline vec4 texture(const sampler2D &sampler, vec2 uv)
{
	const std::vector<Level> &levels = *sampler.levels;
	const size_t index = (size_t)clamp(std::round(sampler.level), 0.0f, (float)(levels.size() - 1));
	const Level &level = levels[index];
	const float x = uv.x * (float)level.width - 0.5f;
	const float y = uv.y * (float)level.height - 0.5f;
	const float fx = x - std::floor(x);
	const float fy = y - std::floor(y);
	const int32_t x0 = (int32_t)std::floor(x);
	const int32_t y0 = (int32_t)std::floor(y);
	float out[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
	for (uint32_t c = 0; c < sampler.channels; c++) {
		const float top = mix(texel(level, sampler.channels, x0, y0, c, sampler.wraps),
			texel(level, sampler.channels, x0 + 1, y0, c, sampler.wraps), fx);
		const float bottom = mix(texel(level, sampler.channels, x0, y0 + 1, c, sampler.wraps),
			texel(level, sampler.channels, x0 + 1, y0 + 1, c, sampler.wraps), fx);
		out[c] = mix(top, bottom, fy);
	}
	return vec4(out[0], out[1], out[2], out[3]);
}

// The clouds' cube, as src/clouds.c lays it out, read between a face's four texels about the direction. A lookup
// that names no level reads the sampler's.
struct samplerCube {
	const CloudsCube *cube = nullptr;
	float level = 0.0f;
	// The forecast model's clouds in place of the satellites', on their smaller cube.
	const CloudcastCube *cast = nullptr;
};

static float cube_level(const samplerCube &sampler, vec3 direction, uint32_t index)
{
	float s = 0.0f;
	float t = 0.0f;
	const uint32_t face = clouds_face_of(Vec3{ direction.x, direction.y, direction.z }, &s, &t);
	const int32_t side = (int32_t)((sampler.cast ? (uint32_t)CLOUDCAST_FACE_SIZE : (uint32_t)CLOUDS_FACE_SIZE) >> index);
	const uint8_t *const level = sampler.cast ? sampler.cast->levels[index] : sampler.cube->levels[index];
	const uint8_t *const texels = level + (size_t)face * (size_t)side * (size_t)side;
	const float x = (s + 1.0f) / 2.0f * (float)side - 0.5f;
	const float y = (t + 1.0f) / 2.0f * (float)side - 0.5f;
	const float fx = x - std::floor(x);
	const float fy = y - std::floor(y);
	const int32_t x0 = (int32_t)std::floor(x);
	const int32_t y0 = (int32_t)std::floor(y);
	// A face stops at its edges, as the console's do.
	const auto at = [&](int32_t i, int32_t j) {
		i = i < 0 ? 0 : i >= side ? side - 1 : i;
		j = j < 0 ? 0 : j >= side ? side - 1 : j;
		return (float)texels[(size_t)j * (size_t)side + (size_t)i] / 255.0f;
	};
	return mix(mix(at(x0, y0), at(x0 + 1, y0), fx), mix(at(x0, y0 + 1), at(x0 + 1, y0 + 1), fx), fy);
}

inline vec4 textureLod(const samplerCube &sampler, vec3 direction, float level)
{
	const uint32_t levels = sampler.cast ? (uint32_t)CLOUDCAST_FACE_LEVELS : (uint32_t)CLOUDS_FACE_LEVELS;
	const float held = clamp(level, 0.0f, (float)(levels - 1));
	const uint32_t finer = (uint32_t)held;
	const uint32_t coarser = finer + 1 < levels ? finer + 1 : finer;
	const float value = mix(cube_level(sampler, direction, finer), cube_level(sampler, direction, coarser),
		held - (float)finer);
	return vec4(value, 0.0f, 0.0f, 1.0f);
}

inline vec4 texture(const samplerCube &sampler, vec3 direction)
{
	return textureLod(sampler, direction, sampler.level);
}

// The noise: a cube of bytes that repeats, read between the eight about a place.
struct sampler3D {
	const uint8_t *values = nullptr;
	int32_t side = 0;
};

inline vec4 texture(const sampler3D &sampler, vec3 place)
{
	const int32_t side = sampler.side;
	const float p[3] = { place.x * (float)side - 0.5f, place.y * (float)side - 0.5f, place.z * (float)side - 0.5f };
	int32_t low[3];
	int32_t high[3];
	float part[3];
	for (int axis = 0; axis < 3; axis++) {
		const float whole = std::floor(p[axis]);
		part[axis] = p[axis] - whole;
		low[axis] = (((int32_t)whole % side) + side) % side;
		high[axis] = (low[axis] + 1) % side;
	}
	const auto at = [&](int32_t i, int32_t j, int32_t k) {
		return (float)sampler.values[((size_t)k * (size_t)side + (size_t)j) * (size_t)side + (size_t)i] / 255.0f;
	};
	const float near = mix(mix(at(low[0], low[1], low[2]), at(high[0], low[1], low[2]), part[0]),
		mix(at(low[0], high[1], low[2]), at(high[0], high[1], low[2]), part[0]), part[1]);
	const float far = mix(mix(at(low[0], low[1], high[2]), at(high[0], low[1], high[2]), part[0]),
		mix(at(low[0], high[1], high[2]), at(high[0], high[1], high[2]), part[0]), part[1]);
	return vec4(mix(near, far, part[2]), 0.0f, 0.0f, 1.0f);
}

// The pixel being drawn, as a shader reads it; each thread draws its own.
thread_local vec4 gl_FragCoord;
// And where a vertex shader puts its vertex.
thread_local vec4 gl_Position;

// A shader's inputs, outputs, textures and constants become a thread's own variables, and its block of constants a
// struct, so each file below is C++ as it stands, less its #version line.
#define layout(...)
#define in thread_local
#define out thread_local
#define uniform thread_local struct

namespace cloud_frag {
#include "cloud.frag.h"
}
namespace globe_frag {
#include "globe.frag.h"
}
namespace atmo_frag {
#include "atmo.frag.h"
}
namespace over_frag {
#include "over.frag.h"
}
namespace tile_vert {
#include "tile.vert.h"
}
namespace city_vert {
#include "city.vert.h"
}
namespace line_vert {
#include "line.vert.h"
}
namespace road_vert {
#include "road.vert.h"
}
namespace plane_vert {
#include "plane.vert.h"
}
namespace plane_frag {
#include "plane.frag.h"
}
namespace line_frag {
#include "line.frag.h"
}
namespace street_vert {
#include "street.vert.h"
}
namespace street_frag {
#include "street.frag.h"
}
namespace car_vert {
#include "car.vert.h"
}
namespace fleet_vert {
#include "fleet.vert.h"
}
namespace fleet_frag {
#include "fleet.frag.h"
}
namespace car_frag {
#include "car.frag.h"
}
namespace city_frag {
#include "city.frag.h"
}

#undef layout
#undef in
#undef out
#undef uniform

} // namespace glsl

using glsl::Level;
using glsl::vec2;
using glsl::vec3;
using glsl::vec4;

static const uint32_t WIDTH = 1280;
static const uint32_t HEIGHT = 720;
// The clouds' own frame, as src/globe.c has it.
static const uint32_t CLOUDS_WIDTH = 640;
static const uint32_t CLOUDS_HEIGHT = 360;

static std::vector<uint8_t> read_file(const char *path)
{
	std::vector<uint8_t> bytes;
	FILE *const file = fopen(path, "rb");
	if (!file)
		return bytes;
	fseek(file, 0, SEEK_END);
	const long size = ftell(file);
	rewind(file);
	bytes.resize(size > 0 ? (size_t)size : 0);
	if (fread(bytes.data(), 1, bytes.size(), file) != bytes.size())
		bytes.clear();
	fclose(file);
	return bytes;
}

// A map from a file, as red, green and blue bytes, with every smaller level.
static bool load_map(const char *path, std::vector<Level> &levels)
{
	const std::vector<uint8_t> bytes = read_file(path);
	Image image;
	if (bytes.empty() || !image_decode(&image, bytes.data(), bytes.size(), path))
		return false;
	for (;;) {
		Level level;
		level.width = image.width;
		level.height = image.height;
		level.texels.resize((size_t)image.width * image.height * 4);
		for (size_t i = 0; i < (size_t)image.width * image.height; i++) {
			level.texels[i * 4 + 0] = (uint8_t)(image.argb[i] >> 16);
			level.texels[i * 4 + 1] = (uint8_t)(image.argb[i] >> 8);
			level.texels[i * 4 + 2] = (uint8_t)image.argb[i];
			level.texels[i * 4 + 3] = (uint8_t)(image.argb[i] >> 24);
		}
		levels.push_back(level);
		if (image.width == 1 && image.height == 1)
			break;
		Image half;
		const bool halved = image_halve(&half, &image);
		image_free(&image);
		if (!halved)
			return false;
		image = half;
	}
	image_free(&image);
	return true;
}

static void write_bytes(void *context, void *data, int size)
{
	fwrite(data, 1, (size_t)size, (FILE *)context);
}


// The buildings of one tile, as the app makes them of the server's answer (src/city.c): the sample the build's
// checks use, the middle of Vienna.
struct City {
	CityMesh mesh;
	// The tile's middle, radians.
	double lat;
	double lon;
};

// What comes of drawing them: how far, in pixels, the worst of the vertices in the frame is from where the sphere
// has its place, how many were in it, and the share of the frame the buildings cover; then how many of the mesh's
// parts the view was taken to show, and how many vertices of the others were in the frame all the same.
struct CityDrawn {
	double worst_pixels;
	uint32_t in_frame;
	double cover;
	uint32_t parts_shown;
	uint32_t hidden_in_frame;
};

// A corner of a triangle as city.vert leaves it.
struct Corner {
	vec4 clip;
	vec4 look;
	vec3 normal;
	vec3 from_eye;
};

static Corner between(const Corner &a, const Corner &b, float t)
{
	Corner c;
	c.clip = a.clip + (b.clip - a.clip) * t;
	c.look = a.look + (b.look - a.look) * t;
	c.normal = a.normal + (b.normal - a.normal) * t;
	c.from_eye = a.from_eye + (b.from_eye - a.from_eye) * t;
	return c;
}

// Draws the triangle's part in rows row_from to row_to with city.frag, where it is no further than what `depth`
// holds, as the console's depth test has it; neither side of it is left out, as on the console.
static void fill(const Corner corner[3], uint32_t row_from, uint32_t row_to, std::vector<vec3> &colour,
	std::vector<float> &depth)
{
	float x[3];
	float y[3];
	float z[3];
	float over_w[3];
	for (int i = 0; i < 3; i++) {
		over_w[i] = 1.0f / corner[i].clip.w;
		x[i] = (corner[i].clip.x * over_w[i] * 0.5f + 0.5f) * (float)WIDTH;
		y[i] = (0.5f - corner[i].clip.y * over_w[i] * 0.5f) * (float)HEIGHT;
		z[i] = corner[i].clip.z * over_w[i];
	}
	const float area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
	if (std::fabs(area) < 1e-6f)
		return;
	const float left = std::fmin(x[0], std::fmin(x[1], x[2]));
	const float right = std::fmax(x[0], std::fmax(x[1], x[2]));
	const float top = std::fmin(y[0], std::fmin(y[1], y[2]));
	const float bottom = std::fmax(y[0], std::fmax(y[1], y[2]));
	if (right < 0.0f || left >= (float)WIDTH || bottom < (float)row_from || top >= (float)row_to)
		return;
	const uint32_t x_from = (uint32_t)std::fmax(std::floor(left), 0.0f);
	const uint32_t x_to = (uint32_t)std::fmin(std::ceil(right) + 1.0f, (float)WIDTH);
	const uint32_t y_from = (uint32_t)std::fmax(std::floor(top), (float)row_from);
	const uint32_t y_to = (uint32_t)std::fmin(std::ceil(bottom) + 1.0f, (float)row_to);
	using namespace glsl::city_frag;
	for (uint32_t row = y_from; row < y_to; row++) {
		for (uint32_t column = x_from; column < x_to; column++) {
			const float px = (float)column + 0.5f;
			const float py = (float)row + 0.5f;
			// How much of each corner the pixel's middle has, none of them less than nothing inside the triangle.
			const float b0 = ((x[1] - px) * (y[2] - py) - (x[2] - px) * (y[1] - py)) / area;
			const float b1 = ((x[2] - px) * (y[0] - py) - (x[0] - px) * (y[2] - py)) / area;
			const float b2 = 1.0f - b0 - b1;
			if (b0 < 0.0f || b1 < 0.0f || b2 < 0.0f)
				continue;
			const size_t at = (size_t)row * WIDTH + column;
			const float far = b0 * z[0] + b1 * z[1] + b2 * z[2];
			if (far > depth[at])
				continue;
			// What the shader is given runs straight across the triangle in space, not across the frame.
			const float q0 = b0 * over_w[0];
			const float q1 = b1 * over_w[1];
			const float q2 = b2 * over_w[2];
			const float q = 1.0f / (q0 + q1 + q2);
			v_look = (corner[0].look * q0 + corner[1].look * q1 + corner[2].look * q2) * q;
			v_normal = (corner[0].normal * q0 + corner[1].normal * q1 + corner[2].normal * q2) * q;
			v_from_eye = (corner[0].from_eye * q0 + corner[1].from_eye * q1 + corner[2].from_eye * q2) * q;
			glsl::city_frag::main();
			depth[at] = far;
			colour[at] = vec3(o_color.r, o_color.g, o_color.b);
		}
	}
}

// Draws the tile's buildings as the console does: city.vert for every vertex, with the constants src/city.c makes
// for the app, each triangle cut at the near plane, and city.frag for every pixel of it that is nearest. `depth`
// is left under 2 where a building is. `stands` is how much of their height the buildings stand at.
static CityDrawn draw_city(const City &city, const Camera &camera, Vec3 sun, float stands,
	std::vector<vec3> &colour, std::vector<float> &depth)
{
	const CityMesh &mesh = city.mesh;
	float place[CITY_PLACE_CONSTANTS];
	city_place(city.lat, city.lon, (double)mesh.ground_m, camera.eye_exact, camera.lat, camera.lon, stands, place);
	float light[CITY_LIGHT_CONSTANTS];
	const float to_sun[3] = { sun.x, sun.y, sun.z };
	city_light(camera.lat, camera.lon, to_sun, light);

	CityDrawn drawn = { 0.0, 0, 0.0, 0, 0 };
	std::vector<Corner> corners(mesh.vertex_count);
	// How much of its height each vertex stands at, as city.vert has it.
	std::vector<float> stand(mesh.vertex_count);
	{
		using namespace glsl::city_vert;
		static_assert(sizeof pc == sizeof camera.ground_projection.m + sizeof place, "city.vert's constants");
		memcpy(&pc, camera.ground_projection.m, sizeof camera.ground_projection.m);
		memcpy((char *)&pc + sizeof camera.ground_projection.m, place, sizeof place);
		const float *const m = camera.ground_projection.m;
		for (uint32_t i = 0; i < mesh.vertex_count; i++) {
			// As the console unpacks a vertex: four signed 16-bit numbers, then four signed bytes as -1 to 1.
			const uint32_t *const words = mesh.vertices + (size_t)i * CITY_VERTEX_WORDS;
			const float east = (float)(int16_t)(words[0] & 0xFFFFu);
			const float north = (float)(int16_t)(words[0] >> 16);
			const float up = (float)(int16_t)(words[1] & 0xFFFFu);
			a_place = vec4(east, north, up, (float)(int16_t)(words[1] >> 16));
			a_face = vec4((float)(int8_t)(words[2] & 0xFFu) / 127.0f, (float)(int8_t)((words[2] >> 8) & 0xFFu) / 127.0f,
				(float)(int8_t)((words[2] >> 16) & 0xFFu) / 127.0f, (float)(int8_t)(words[2] >> 24) / 127.0f);
			glsl::city_vert::main();
			corners[i].clip = glsl::gl_Position;
			corners[i].look = v_look;
			corners[i].normal = v_normal;
			corners[i].from_eye = v_from_eye;

			// Where the sphere has that place, worked out another way, in doubles: so many metres north and east of
			// the tile's middle as latitude and longitude, and so many up from the land at the middle as a longer
			// radius, less what a building that doesn't stand whole is sunk by: so much of its height over its own
			// ground, which the vertex's third word has in two halves, and of 12 m more.
			const double per_metre = 1.0 / ((double)CITY_UNITS_PER_METRE * CITY_EARTH_RADIUS_M);
			const double lat = city.lat + (double)north * per_metre;
			const double lon = city.lon + (double)east * per_metre / cos(city.lat);
			const double own = (double)(((words[2] >> 8) & 0x7Fu) | ((words[2] >> 16) & 0x7Fu) << 7) - CITY_OWN_UNDER;
			// What stands far from the place looked at stands less, and a tree, which has under 0 for its way along
			// a wall, from half as far out as a building.
			const double far_out = std::hypot((double)east - (double)place[16], (double)north - (double)place[17]) *
				((int16_t)(words[1] >> 16) < 0 ? 2.0 : 1.0);
			const double stood = (double)stands *
				std::fmin(std::fmax(1.0 - (far_out - (double)place[18]) * (double)place[19], 0.0), 1.0);
			stand[i] = (float)stood;
			const double sunk = (1.0 - stood) * std::fmax(own + CITY_SINK_M * CITY_UNITS_PER_METRE, 0.0);
			const double radius =
				1.0 + (double)mesh.ground_m / CITY_EARTH_RADIUS_M + ((double)up - sunk) * per_metre;
			const double from_eye[3] = {
				radius * cos(lat) * sin(lon) - camera.eye_exact[0],
				radius * sin(lat) - camera.eye_exact[1],
				radius * cos(lat) * cos(lon) - camera.eye_exact[2],
			};
			const double clip_x = m[0] * from_eye[0] + m[4] * from_eye[1] + m[8] * from_eye[2] + m[12];
			const double clip_y = m[1] * from_eye[0] + m[5] * from_eye[1] + m[9] * from_eye[2] + m[13];
			const double clip_w = m[3] * from_eye[0] + m[7] * from_eye[1] + m[11] * from_eye[2] + m[15];
			if (clip_w <= 0.0 || std::fabs(clip_x) > clip_w || std::fabs(clip_y) > clip_w)
				continue;
			const double across = ((double)glsl::gl_Position.x / (double)glsl::gl_Position.w - clip_x / clip_w) *
				0.5 * (double)WIDTH;
			const double down = ((double)glsl::gl_Position.y / (double)glsl::gl_Position.w - clip_y / clip_w) *
				0.5 * (double)HEIGHT;
			const double off = sqrt(across * across + down * down);
			// A vertex the shader puts nowhere at all counts as far off, not as none.
			if (!(off <= drawn.worst_pixels))
				drawn.worst_pixels = off == off ? off : 1e9;
			drawn.in_frame++;
		}
	}

	// As the console does, a part of the mesh whose box the view has none of isn't drawn, nor a part of trees
	// all too far from the place looked at to stand. No vertex of a part out of the view may be in the frame,
	// and none of a part too far may be in it and stand at all: a part left out wrongly would be a hole in the
	// city, or in a wood.
	const float forward[3] = { camera.forward.x, camera.forward.y, camera.forward.z };
	const float right[3] = { camera.right.x, camera.right.y, camera.right.z };
	const float up[3] = { camera.up.x, camera.up.y, camera.up.z };
	std::vector<uint8_t> shown(mesh.index_count / 3, 0);
	for (uint32_t p = 0; p < mesh.part_count; p++) {
		const CityPart &part = mesh.parts[p];
		const bool in_view =
			city_part_shows(&part, place, forward, right, up, camera.tan_half_fov_x, camera.tan_half_fov_y);
		const bool shows = in_view && (!part.trees || city_part_near(&part, place));
		drawn.parts_shown += shows;
		for (uint32_t i = 0; i < part.index_count / 3; i++)
			shown[part.first_index / 3 + i] = shows;
		for (uint32_t i = 0; i < part.vertex_count && !shows; i++) {
			const vec4 &clip = corners[part.first_vertex + i].clip;
			const bool in_frame = clip.w > 0.0f && std::fabs(clip.x) <= clip.w && std::fabs(clip.y) <= clip.w;
			drawn.hidden_in_frame += in_frame && (!in_view || stand[part.first_vertex + i] > 0.0f);
		}
	}

	// Each thread draws a band of rows, of every triangle, so no two write the same pixel.
	const int32_t bands = 24;
#pragma omp parallel for schedule(dynamic, 1)
	for (int32_t band = 0; band < bands; band++) {
		memcpy(&glsl::city_frag::pc, light, sizeof light);
		const uint32_t row_from = (uint32_t)band * HEIGHT / (uint32_t)bands;
		const uint32_t row_to = ((uint32_t)band + 1) * HEIGHT / (uint32_t)bands;
		for (uint32_t i = 0; i + 2 < mesh.index_count; i += 3) {
			if (!shown[i / 3])
				continue;
			const Corner *const triangle[3] = {
				&corners[mesh.indices[i]], &corners[mesh.indices[i + 1]], &corners[mesh.indices[i + 2]] };
			// What is nearer than the near plane is cut off: a triangle becomes none, one or two.
			Corner kept[4];
			int count = 0;
			for (int k = 0; k < 3; k++) {
				const Corner &a = *triangle[k];
				const Corner &b = *triangle[(k + 1) % 3];
				if (a.clip.z >= 0.0f)
					kept[count++] = a;
				if ((a.clip.z >= 0.0f) != (b.clip.z >= 0.0f))
					kept[count++] = between(a, b, a.clip.z / (a.clip.z - b.clip.z));
			}
			for (int k = 1; k + 1 < count; k++) {
				const Corner fan[3] = { kept[0], kept[k], kept[k + 1] };
				fill(fan, row_from, row_to, colour, depth);
			}
		}
	}
	size_t covered = 0;
	for (size_t i = 0; i < depth.size(); i++)
		covered += depth[i] < 2.0f;
	drawn.cover = (double)covered / (double)depth.size();
	return drawn;
}

enum { SAMPLE_X = 8937, SAMPLE_Y = 5681 };

// The land's heights for the frames that show it: the whole Earth's, built into the app, and the tiles the build
// fetched for these views, each a file `<zoom>_<x>_<y>.png` in a folder.
struct Land {
	Terrain terrain;
	std::string folder;
};

// Holds those of the tiles that are in the folder and aren't yet held. Returns whether any was added; the rest go
// to `missing`, if there is one, each once.
static bool land_load(Land &land, const TerrainKey *keys, uint32_t count, std::vector<TerrainKey> *missing)
{
	bool added = false;
	for (uint32_t i = 0; i < count; i++) {
		if (terrain_holds(&land.terrain, keys[i]))
			continue;
		char path[640];
		snprintf(path, sizeof path, "%s/%u_%u_%u.png", land.folder.c_str(), (unsigned)terrain_zoom(keys[i]),
			(unsigned)terrain_x(keys[i]), (unsigned)terrain_y(keys[i]));
		const std::vector<uint8_t> bytes = read_file(path);
		Image picture;
		int16_t *heights = NULL;
		if (!bytes.empty() && image_decode(&picture, bytes.data(), bytes.size(), path)) {
			heights = terrain_decode(picture.argb, picture.width, picture.height);
			image_free(&picture);
		}
		if (heights && terrain_put(&land.terrain, keys[i], heights))
			added = true;
		else if (missing && std::find(missing->begin(), missing->end(), keys[i]) == missing->end())
			missing->push_back(keys[i]);
	}
	return added;
}

// What the ground's tiles are chosen with: how low and how high a tile's land is, as the app's reliefs say.
static bool land_between(void *context, TileKey key, float *low, float *high)
{
	static thread_local uint32_t words[TERRAIN_RELIEF_WORDS];
	TerrainPatch made;
	terrain_relief((Terrain *)context, key, words, &made);
	*low = made.low;
	*high = made.high;
	return true;
}

// Stands the camera on the land as src/main.c does, once it has settled, and chooses the ground's tiles for it,
// with the heights they want held where the folder has them. Those it hasn't go to `missing`.
static std::vector<TileSeen> ground_for(Land &land, Camera &camera, std::vector<TerrainKey> *missing)
{
	const float metre = 1.0f / (float)TERRAIN_EARTH_RADIUS_M;
	const float aspect = (float)WIDTH / (float)HEIGHT;
	std::vector<TileSeen> seen(TILE_PATCHES_MAX);
	uint32_t count = 0;
	for (int pass = 0; pass < 8; pass++) {
		for (int settle = 0; settle < 4; settle++) {
			camera_update(&camera, aspect);
			const double *const eye = camera.eye_exact;
			const double distance = sqrt(eye[0] * eye[0] + eye[1] * eye[1] + eye[2] * eye[2]);
			const float looked_at =
				terrain_height(&land.terrain, camera.lat, camera.lon, TERRAIN_ZOOM_MAX, NULL) * metre;
			const float under = terrain_height(
				&land.terrain, asin(eye[1] / distance), atan2(eye[0], eye[2]), TERRAIN_ZOOM_MAX, NULL) * metre;
			camera.ground = std::fmax(looked_at, under + 6.3e-6f - camera.altitude * std::cos(camera.tilt));
			camera.under = under;
		}
		camera_update(&camera, aspect);
		count = tiles_select(&camera, (float)HEIGHT, TERRAIN_HIGHEST, land_between, &land.terrain, seen.data(),
			TILE_PATCHES_MAX, NULL);
		std::vector<TileKey> keys(count);
		for (uint32_t i = 0; i < count; i++)
			keys[i] = seen[i].key;
		TerrainKey wanted[TERRAIN_HELD - 8];
		const uint32_t wanted_count = terrain_wanted(keys.data(), count, wanted, TERRAIN_HELD - 8);
		terrain_touch(&land.terrain, wanted, wanted_count);
		if (!land_load(land, wanted, wanted_count, missing))
			break;
	}
	seen.resize(count);
	return seen;
}

// A corner of a triangle of the ground as tile.vert leaves it.
struct GroundCorner {
	vec4 clip;
	vec2 uv;
	vec3 normal;
	vec4 day_uv;
	vec2 relief;
};

static GroundCorner between(const GroundCorner &a, const GroundCorner &b, float t)
{
	GroundCorner c;
	c.clip = a.clip + (b.clip - a.clip) * t;
	c.uv = a.uv + (b.uv - a.uv) * t;
	c.normal = a.normal + (b.normal - a.normal) * t;
	c.day_uv = a.day_uv + (b.day_uv - a.day_uv) * t;
	c.relief = a.relief + (b.relief - a.relief) * t;
	return c;
}

// Draws the triangle's part in rows row_from to row_to with globe.frag, where it is no further than what `depth`
// holds.
static void fill_ground(const GroundCorner corner[3], uint32_t row_from, uint32_t row_to, std::vector<vec3> &colour,
	std::vector<float> &depth)
{
	using namespace glsl::globe_frag;
	float x[3];
	float y[3];
	float z[3];
	float over_w[3];
	for (int i = 0; i < 3; i++) {
		over_w[i] = 1.0f / corner[i].clip.w;
		x[i] = (corner[i].clip.x * over_w[i] * 0.5f + 0.5f) * (float)WIDTH;
		y[i] = (0.5f - corner[i].clip.y * over_w[i] * 0.5f) * (float)HEIGHT;
		z[i] = corner[i].clip.z * over_w[i];
	}
	const float area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
	if (std::fabs(area) < 1e-6f)
		return;
	const float left = std::fmin(x[0], std::fmin(x[1], x[2]));
	const float right = std::fmax(x[0], std::fmax(x[1], x[2]));
	const float top = std::fmin(y[0], std::fmin(y[1], y[2]));
	const float bottom = std::fmax(y[0], std::fmax(y[1], y[2]));
	if (right < 0.0f || left > (float)WIDTH || bottom < (float)row_from || top > (float)row_to)
		return;
	const uint32_t x_from = (uint32_t)std::fmax(std::floor(left), 0.0f);
	const uint32_t x_to = (uint32_t)std::fmin(std::ceil(right), (float)WIDTH);
	const uint32_t y_from = (uint32_t)std::fmax(std::floor(top), (float)row_from);
	const uint32_t y_to = (uint32_t)std::fmin(std::ceil(bottom), (float)row_to);
	for (uint32_t row = y_from; row < y_to; row++) {
		for (uint32_t column = x_from; column < x_to; column++) {
			const float px = (float)column + 0.5f;
			const float py = (float)row + 0.5f;
			const float b0 = ((x[1] - px) * (y[2] - py) - (x[2] - px) * (y[1] - py)) / area;
			const float b1 = ((x[2] - px) * (y[0] - py) - (x[0] - px) * (y[2] - py)) / area;
			const float b2 = 1.0f - b0 - b1;
			if (b0 < 0.0f || b1 < 0.0f || b2 < 0.0f)
				continue;
			const size_t at = (size_t)row * WIDTH + column;
			const float far = b0 * z[0] + b1 * z[1] + b2 * z[2];
			if (far > depth[at])
				continue;
			const float q0 = b0 * over_w[0];
			const float q1 = b1 * over_w[1];
			const float q2 = b2 * over_w[2];
			const float q = 1.0f / (q0 + q1 + q2);
			v_uv = (corner[0].uv * q0 + corner[1].uv * q1 + corner[2].uv * q2) * q;
			v_normal = (corner[0].normal * q0 + corner[1].normal * q1 + corner[2].normal * q2) * q;
			v_day_uv = (corner[0].day_uv * q0 + corner[1].day_uv * q1 + corner[2].day_uv * q2) * q;
			v_relief = (corner[0].relief * q0 + corner[1].relief * q1 + corner[2].relief * q2) * q;
			glsl::gl_FragCoord = vec4(px, py, 0.0f, 1.0f);
			glsl::globe_frag::main();
			depth[at] = far;
			colour[at] = vec3(o_color.r, o_color.g, o_color.b);
		}
	}
}

// What comes of drawing the ground: how far, in pixels, the worst of its vertices in the frame is from where the
// land has it, how many were in it, how many patches there were, and the highest land among them, metres.
struct GroundDrawn {
	double worst_pixels;
	uint32_t in_frame;
	uint32_t patches;
	float highest_m;
	// How many patches took any height of their relief from a coarser zoom than theirs, and the patches' levels.
	uint32_t short_of;
	uint32_t coarsest_level;
	uint32_t finest_level;
};

// Draws the ground's patches as the console does: tile.vert for every vertex, with the constants src/globe.c gives
// it and the patch's relief in a second stream, each triangle cut at the near plane, and globe.frag for every
// pixel of it that is nearest. The satellites' tiles aren't here, so each patch shows the map of the whole Earth.
// `inputs` gives a thread globe.frag's constants and textures. `depth` is left under 2 where the ground is.
static GroundDrawn draw_ground(Land &land, const std::vector<TileSeen> &seen, const Camera &camera, Vec3 sun,
	const std::function<void()> &inputs, std::vector<vec3> &colour, std::vector<float> &depth)
{
	static uint16_t indices[TILE_INDICES];
	tile_grid_indices(indices);
	static float vertices[TILE_VERTICES][TILE_VERTEX_FLOATS];
	static uint32_t words[TERRAIN_RELIEF_WORDS];
	GroundDrawn drawn = { 0.0, 0, (uint32_t)seen.size(), 0.0f };
	drawn.coarsest_level = 99;
	std::vector<GroundCorner> corners(seen.size() * (size_t)TILE_VERTICES);
	const float *const m = camera.ground_projection.m;
	const float to_sun[3] = { sun.x, sun.y, sun.z };
	for (size_t p = 0; p < seen.size(); p++) {
		using namespace glsl::tile_vert;
		const TileKey key = seen[p].key;
		tile_grid_vertices(tile_z(key), vertices);
		TerrainPatch made;
		terrain_relief(&land.terrain, key, words, &made);
		drawn.short_of += terrain_coarsest(&land.terrain, key) < terrain_zoom_for(key);
		drawn.coarsest_level = std::min(drawn.coarsest_level, (uint32_t)tile_z(key));
		drawn.finest_level = std::max(drawn.finest_level, (uint32_t)tile_z(key));
		drawn.highest_m = std::fmax(drawn.highest_m, made.high * (float)TERRAIN_EARTH_RADIUS_M);
		TilePlace place;
		tile_place_exact(key, camera.eye_exact, &place);
		const TileRect in_map = tile_rect_in_map(key);
		float lit[TERRAIN_LIT_CONSTANTS];
		terrain_lit(to_sun, false, lit);
		static_assert(sizeof pc == sizeof camera.ground_projection.m + 7 * 4 * sizeof(float), "tile.vert's constants");
		memcpy(&pc.ground_projection, m, sizeof camera.ground_projection.m);
		memcpy(&pc.centre, &place, sizeof place);
		pc.map_rect = pc.own_rect = pc.under_rect = vec4(in_map.x, in_map.y, in_map.w, in_map.h);
		memcpy(&pc.sun, lit, sizeof lit);
		for (uint32_t i = 0; i < TILE_VERTICES; i++) {
			const float *const v = vertices[i];
			const uint32_t *const relief = words + (size_t)i * TERRAIN_VERTEX_WORDS;
			a_place = vec3(v[0], v[1], v[2]);
			a_angles = vec4(v[3], v[4], v[5], v[6]);
			// As the console unpacks the second stream: four signed 16-bit numbers.
			a_relief = vec4((float)(int16_t)(relief[0] & 0xFFFFu), (float)(int16_t)(relief[0] >> 16),
				(float)(int16_t)(relief[1] & 0xFFFFu), (float)(int16_t)(relief[1] >> 16));
			glsl::tile_vert::main();
			GroundCorner &corner = corners[p * TILE_VERTICES + i];
			corner.clip = glsl::gl_Position;
			corner.uv = v_uv;
			corner.normal = v_normal;
			corner.day_uv = v_day_uv;
			corner.relief = v_relief;

			// Where the land has that vertex, by src/tiles.c's arithmetic, which the build's checks hold to the
			// sphere: so many Earth radii above the sphere's place for it.
			float lift = 0.0f;
			float slope_east = 0.0f;
			float slope_north = 0.0f;
			terrain_relief_vertex(relief, &lift, &slope_east, &slope_north);
			const Vec3 from_eye = tile_vertex_from_eye(&place, v, lift);
			const double clip_x = (double)m[0] * from_eye.x + (double)m[4] * from_eye.y + (double)m[8] * from_eye.z + m[12];
			const double clip_y = (double)m[1] * from_eye.x + (double)m[5] * from_eye.y + (double)m[9] * from_eye.z + m[13];
			const double clip_w = (double)m[3] * from_eye.x + (double)m[7] * from_eye.y + (double)m[11] * from_eye.z + m[15];
			if (clip_w <= 0.0 || std::fabs(clip_x) > clip_w || std::fabs(clip_y) > clip_w)
				continue;
			const double across = ((double)corner.clip.x / (double)corner.clip.w - clip_x / clip_w) * 0.5 * (double)WIDTH;
			const double down = ((double)corner.clip.y / (double)corner.clip.w - clip_y / clip_w) * 0.5 * (double)HEIGHT;
			const double off = sqrt(across * across + down * down);
			if (!(off <= drawn.worst_pixels))
				drawn.worst_pixels = off == off ? off : 1e9;
			drawn.in_frame++;
		}
	}

	const int32_t bands = 24;
#pragma omp parallel for schedule(dynamic, 1)
	for (int32_t band = 0; band < bands; band++) {
		inputs();
		const uint32_t row_from = (uint32_t)band * HEIGHT / (uint32_t)bands;
		const uint32_t row_to = ((uint32_t)band + 1) * HEIGHT / (uint32_t)bands;
		for (size_t p = 0; p < seen.size(); p++) {
			const GroundCorner *const patch = &corners[p * TILE_VERTICES];
			for (uint32_t i = 0; i + 2 < TILE_INDICES; i += 3) {
				const GroundCorner *const triangle[3] = {
					&patch[indices[i]], &patch[indices[i + 1]], &patch[indices[i + 2]] };
				GroundCorner kept[4];
				int count = 0;
				for (int k = 0; k < 3; k++) {
					const GroundCorner &a = *triangle[k];
					const GroundCorner &b = *triangle[(k + 1) % 3];
					if (a.clip.z >= 0.0f)
						kept[count++] = a;
					if ((a.clip.z >= 0.0f) != (b.clip.z >= 0.0f))
						kept[count++] = between(a, b, a.clip.z / (a.clip.z - b.clip.z));
				}
				for (int k = 1; k + 1 < count; k++) {
					const GroundCorner fan[3] = { kept[0], kept[k], kept[k + 1] };
					fill_ground(fan, row_from, row_to, colour, depth);
				}
			}
		}
	}
	return drawn;
}

struct View {
	const char *name;
	// Where the camera looks, in degrees, from how far, in Earth radii, tipped up and turned by how many degrees.
	float lat;
	float lon;
	float altitude;
	float tilt;
	float heading;
	// The moment, as hours after 2026 December 22, 12:00 UTC, when the sun is over longitude 0.
	float hours;
	// Whether it is over the buildings' tile, low enough to show them.
	bool city;
	// Whether the land shows as it stands, drawn as the app draws the ground.
	bool terrain;
	// Whether the sky is clear, to show the land: no clouds, nor their shadows.
	bool clear;
	// Whether the borders and the names of places are drawn over it.
	bool borders;
};

struct Scene {
	std::vector<Level> day;
	std::vector<Level> night;
	std::vector<Level> none;
	CloudsCube cube;
	// The forecast model's clouds, while the frames drawn are of those.
	const CloudcastCube *cast = nullptr;
	std::vector<uint8_t> noise;
	City city;
	// The borders and the names, and the file they are read from where it lies.
	Atlas atlas = {};
	std::vector<uint8_t> atlas_file;
	// The aircraft drawn over the frame, or none, and the moment they are drawn at, seconds from their list's start.
	const AircraftShown *aircraft = nullptr;
	float aircraft_seconds = 0.0f;
};

static vec3 to_glsl(Vec3 v)
{
	return vec3(v.x, v.y, v.z);
}

// The level of a texture `texels` across the whole Earth's 360 degrees whose texels a pixel at the ground under the
// camera covers one of.
static float level_for(const Camera &camera, float texels_round, float frame_height)
{
	const float pixel = 2.0f * camera.tan_half_fov_y / frame_height * fmaxf(camera.height, 1e-5f);
	const float texel = 2.0f * APP_PI / texels_round;
	return fmaxf(log2f(pixel / texel), 0.0f);
}

// A view's camera, before anything is worked out for it.
static Camera camera_for(const View &view)
{
	Camera camera = {};
	camera.lat = view.lat * APP_DEGREES;
	camera.lon = view.lon * APP_DEGREES;
	camera.altitude = view.altitude;
	camera.tilt = view.tilt * APP_DEGREES;
	camera.heading = view.heading * APP_DEGREES;
	return camera;
}

// What came of drawing the borders: the ribbons with their first corner in the frame, the pixels they covered,
// and the furthest a ribbon was from its line and from its width, in pixels.
struct BordersDrawn {
	uint32_t ribbons = 0;
	uint32_t pixels = 0;
	double worst_pixels = 0.0;
	double worst_width = 0.0;
	// How many ribbons were chosen for the view and gone through, of the level's.
	uint32_t chosen = 0;
	// The ends of ribbons left out that lie in the frame: there should be none.
	uint32_t missed = 0;
};

// Where a place given from the camera lands in the frame, in pixels; false behind the camera.
static bool frame_place(const Camera &camera, const double from_eye[3], double *x, double *y)
{
	const float *const m = camera.ground_projection.m;
	const float fx = (float)from_eye[0];
	const float fy = (float)from_eye[1];
	const float fz = (float)from_eye[2];
	const float w = m[3] * fx + m[7] * fy + m[11] * fz + m[15];
	if (w <= 0.0f)
		return false;
	*x = ((double)((m[0] * fx + m[4] * fy + m[8] * fz + m[12]) / w) * 0.5 + 0.5) * (double)WIDTH;
	*y = (0.5 - (double)((m[1] * fx + m[5] * fy + m[9] * fz + m[13]) / w) * 0.5) * (double)HEIGHT;
	return true;
}

// What came of drawing the aircraft: those the shader drew with their middle in the frame, the pixels they
// covered, the furthest a picture's middle was from where its aircraft is, in pixels, the furthest its nose was
// turned from the way the aircraft goes, in degrees, and those the shader and the app's own sums disagree about
// the Earth hiding.
struct AircraftDrawn {
	uint32_t in_frame = 0;
	uint32_t pixels = 0;
	uint32_t put_away = 0;
	uint32_t disagreed = 0;
	double worst_pixels = 0.0;
	double worst_turn = 0.0;
	double largest = 0.0;
};
static AircraftDrawn aircraft_last;

// Draws the aircraft as the console does: plane.vert for the four corners of each one's picture, with the
// constants src/aircraft.c makes for the app, and plane.frag for every pixel of it. A test too: the picture's
// middle is where the aircraft has flown on to, worked out here in doubles and by none of the shader's steps.
static AircraftDrawn draw_aircraft(const AircraftShown &shown, const Camera &camera, float seconds,
	std::vector<uint8_t> *frame)
{
	AircraftDrawn drawn;
	float vertex_constants[AIRCRAFT_VERTEX_CONSTANTS];
	float pixel_constants[AIRCRAFT_PIXEL_CONSTANTS];
	aircraft_vertex_constants(&camera, seconds, (float)WIDTH, (float)HEIGHT, 0.0f, vertex_constants);
	aircraft_pixel_constants(1.0f, pixel_constants);
	static_assert(sizeof glsl::plane_vert::pc == sizeof vertex_constants, "plane.vert takes a mat4 and four vec4");
	static_assert(sizeof glsl::plane_frag::pc == sizeof pixel_constants, "plane.frag takes two vec4");
	memcpy(&glsl::plane_vert::pc, vertex_constants, sizeof vertex_constants);
	memcpy(&glsl::plane_frag::pc, pixel_constants, sizeof pixel_constants);
	const float eye[3] = { camera.eye.x, camera.eye.y, camera.eye.z };
	for (uint32_t index = 0; index < shown.count; index++) {
		const float *const fix = shown.fix[index];
		float vertices[4 * AIRCRAFT_VERTEX_FLOATS];
		aircraft_vertices(fix, vertices);
		vec4 clip[4];
		vec3 at[4];
		for (uint32_t i = 0; i < 4; i++) {
			const float *const v = vertices + (size_t)i * AIRCRAFT_VERTEX_FLOATS;
			glsl::plane_vert::a_place = vec3(v[0], v[1], v[2]);
			glsl::plane_vert::a_rate = vec3(v[3], v[4], v[5]);
			glsl::plane_vert::a_more = vec4(v[6], v[7], v[8], v[9]);
			glsl::plane_vert::main();
			clip[i] = glsl::gl_Position;
			at[i] = glsl::plane_vert::v_at;
		}
		// Where it is, and where 200 s on, in doubles.
		const double age = (double)seconds - (double)fix[7];
		double place[2][3];
		double from_eye[2][3];
		for (int later = 0; later < 2; later++) {
			double moved[3];
			for (int axis = 0; axis < 3; axis++)
				moved[axis] = (double)fix[axis] + (double)fix[3 + axis] * (age + (double)later * 200.0);
			const double reach = std::sqrt(moved[0] * moved[0] + moved[1] * moved[1] + moved[2] * moved[2]);
			const double up = (1.0 + (double)fix[6]) / reach;
			for (int axis = 0; axis < 3; axis++) {
				place[later][axis] = moved[axis] * up;
				from_eye[later][axis] = place[later][axis] - camera.eye_exact[axis];
			}
		}
		const float place_now[3] = { (float)place[0][0], (float)place[0][1], (float)place[0][2] };
		const bool hidden = aircraft_hidden(eye, place_now);
		// The same for it 6 km lower and 6 km higher: at the Earth's very edge the shader and these sums may
		// differ by a float's last digit, which is no matter.
		const float lower[3] = { place_now[0] * 0.999f, place_now[1] * 0.999f, place_now[2] * 0.999f };
		const float higher[3] = { place_now[0] * 1.001f, place_now[1] * 1.001f, place_now[2] * 1.001f };
		const bool away = clip[0].x == 2.0f && clip[1].x == 2.0f && clip[2].x == 2.0f && clip[3].x == 2.0f &&
			clip[0].w == 1.0f;
		double place_x = 0.0;
		double place_y = 0.0;
		const bool placed = frame_place(camera, from_eye[0], &place_x, &place_y) && place_x >= 0.0 &&
			place_x < (double)WIDTH && place_y >= 0.0 && place_y < (double)HEIGHT;
		if (away) {
			drawn.put_away++;
			// One in the frame that the app's own sums say shows should have been drawn.
			if (placed && !hidden && !aircraft_hidden(eye, lower) && age <= AIRCRAFT_BELIEVED_S)
				drawn.disagreed++;
			continue;
		}
		if (hidden && placed && aircraft_hidden(eye, higher))
			drawn.disagreed++;
		float x[4];
		float y[4];
		for (uint32_t i = 0; i < 4; i++) {
			x[i] = (clip[i].x / clip[i].w * 0.5f + 0.5f) * (float)WIDTH;
			y[i] = (0.5f - clip[i].y / clip[i].w * 0.5f) * (float)HEIGHT;
		}
		const double middle_x = ((double)x[0] + (double)x[1] + (double)x[2] + (double)x[3]) * 0.25;
		const double middle_y = ((double)y[0] + (double)y[1] + (double)y[2] + (double)y[3]) * 0.25;
		if (placed) {
			drawn.in_frame++;
			drawn.worst_pixels = std::max(drawn.worst_pixels, std::hypot(place_x - middle_x, place_y - middle_y));
			drawn.largest =
				std::max(drawn.largest, std::hypot((double)x[1] - (double)x[0], (double)y[1] - (double)y[0]));
			// The picture's nose is the way from its lower two corners to its upper two.
			const double nose_x = ((double)x[2] + (double)x[3]) * 0.5 - ((double)x[0] + (double)x[1]) * 0.5;
			const double nose_y = ((double)y[2] + (double)y[3]) * 0.5 - ((double)y[0] + (double)y[1]) * 0.5;
			double later_x = 0.0;
			double later_y = 0.0;
			if (frame_place(camera, from_eye[1], &later_x, &later_y) &&
				std::hypot(later_x - place_x, later_y - place_y) > 0.5) {
				const double turn = std::atan2(nose_x * (later_y - place_y) - nose_y * (later_x - place_x),
					nose_x * (later_x - place_x) + nose_y * (later_y - place_y));
				drawn.worst_turn = std::max(drawn.worst_turn, std::fabs(turn) * 180.0 / 3.14159265358979323846);
			}
		}
		if (!frame)
			continue;
		const float left = std::min(std::min(x[0], x[1]), std::min(x[2], x[3]));
		const float right = std::max(std::max(x[0], x[1]), std::max(x[2], x[3]));
		const float top = std::min(std::min(y[0], y[1]), std::min(y[2], y[3]));
		const float bottom = std::max(std::max(y[0], y[1]), std::max(y[2], y[3]));
		if (right < 0.0f || left >= (float)WIDTH || bottom < 0.0f || top >= (float)HEIGHT)
			continue;
		const uint32_t x_from = (uint32_t)std::fmax(std::floor(left), 0.0f);
		const uint32_t x_to = (uint32_t)std::fmin(std::ceil(right) + 1.0f, (float)WIDTH);
		const uint32_t y_from = (uint32_t)std::fmax(std::floor(top), 0.0f);
		const uint32_t y_to = (uint32_t)std::fmin(std::ceil(bottom) + 1.0f, (float)HEIGHT);
		static const int corners[2][3] = { { 0, 1, 2 }, { 2, 1, 3 } };
		for (uint32_t row = y_from; row < y_to; row++) {
			for (uint32_t column = x_from; column < x_to; column++) {
				const float px = (float)column + 0.5f;
				const float py = (float)row + 0.5f;
				for (int triangle = 0; triangle < 2; triangle++) {
					const int a = corners[triangle][0];
					const int b = corners[triangle][1];
					const int c = corners[triangle][2];
					const float area = (x[b] - x[a]) * (y[c] - y[a]) - (x[c] - x[a]) * (y[b] - y[a]);
					if (std::fabs(area) < 1e-9f)
						continue;
					const float b0 = ((x[b] - px) * (y[c] - py) - (x[c] - px) * (y[b] - py)) / area;
					const float b1 = ((x[c] - px) * (y[a] - py) - (x[a] - px) * (y[c] - py)) / area;
					const float b2 = 1.0f - b0 - b1;
					if (b0 < 0.0f || b1 < 0.0f || b2 < 0.0f)
						continue;
					// The four corners have one depth, so nothing is to be divided by it.
					glsl::plane_frag::v_at = at[a] * b0 + at[b] * b1 + at[c] * b2;
					glsl::plane_frag::main();
					const vec4 over = glsl::plane_frag::o_color;
					uint8_t *const pixel = &(*frame)[((size_t)row * WIDTH + column) * 3];
					const float colour[3] = { over.r, over.g, over.b };
					for (int channel = 0; channel < 3; channel++) {
						const float under = (float)pixel[channel] / 255.0f;
						pixel[channel] = (uint8_t)(glsl::clamp(under * (1.0f - over.a) + colour[channel], 0.0f, 1.0f) *
							255.0f + 0.5f);
					}
					drawn.pixels += over.a > 0.5f;
					break;
				}
			}
		}
	}
	return drawn;
}

// A sky of aircraft for the frames, made up: along the ways between some of the world's great airports, more of
// them near an end than in the middle of an ocean, each going the way its route does.
static void made_up_aircraft(AircraftTable *table, uint32_t count)
{
	static const float hubs[][2] = {
		{ 51.47f, -0.45f }, { 49.01f, 2.55f }, { 50.03f, 8.57f }, { 40.64f, -73.78f }, { 33.94f, -118.41f },
		{ 41.98f, -87.90f }, { 33.64f, -84.43f }, { 25.25f, 55.36f }, { 1.36f, 103.99f }, { 22.31f, 113.91f },
		{ 35.55f, 139.78f }, { 40.08f, 116.58f }, { 31.14f, 121.81f }, { -33.95f, 151.18f }, { -37.67f, 144.84f },
		{ -27.38f, 153.12f }, { -31.94f, 115.97f }, { -23.43f, -46.47f }, { -26.14f, 28.25f }, { 19.44f, -99.07f },
		{ 28.57f, 77.10f }, { 41.28f, 28.75f }, { 55.97f, 37.41f }, { 43.68f, -79.63f }, { 47.45f, -122.31f },
		{ 37.62f, -122.38f }, { 32.90f, -97.04f }, { 39.86f, -104.67f }, { 52.31f, 4.76f }, { 40.47f, -3.56f },
		{ -36.85f, 174.76f }, { -12.41f, 130.88f }, { -34.94f, 138.53f }, { 13.69f, 100.75f }, { 37.46f, 126.44f },
	};
	const uint32_t hub_count = sizeof hubs / sizeof hubs[0];
	uint32_t seed = 0x2F6E2B1u;
	auto chance = [&seed]() {
		seed = seed * 1664525u + 1013904223u;
		return (float)(seed >> 8) / 16777216.0f;
	};
	table->count = 0;
	for (uint32_t i = 0; i < count && i < AIRCRAFT_MAX; i++) {
		const uint32_t from = (uint32_t)(chance() * (float)hub_count) % hub_count;
		// Most fly to a hub near in the list, which is often one near on the Earth; some to any.
		const uint32_t step = chance() < 0.6f ? 1 + (uint32_t)(chance() * 4.0f) :
			1 + (uint32_t)(chance() * (float)(hub_count - 1));
		const uint32_t to = (from + step) % hub_count;
		const Vec3 a = sphere_point(hubs[from][0] * APP_DEGREES, hubs[from][1] * APP_DEGREES);
		const Vec3 b = sphere_point(hubs[to][0] * APP_DEGREES, hubs[to][1] * APP_DEGREES);
		// Nearer an end than the middle, and a little off the line.
		float along = chance();
		along = along * along * (3.0f - 2.0f * along);
		along = chance() < 0.5f ? along * 0.5f : 1.0f - along * 0.5f;
		Vec3 at = vec3_normalize(vec3_add(vec3_scale(a, 1.0f - along), vec3_scale(b, along)));
		const Vec3 on = vec3_normalize(vec3_sub(b, vec3_scale(at, vec3_dot(at, b))));
		const Vec3 side = vec3_cross(at, on);
		at = vec3_normalize(vec3_add(at, vec3_scale(side, (chance() - 0.5f) * 0.03f)));
		const float lat = asinf(at.y);
		const float lon = atan2f(at.x, at.z);
		const Vec3 east = { cosf(lon), 0.0f, -sinf(lon) };
		const Vec3 north = { -sinf(lat) * sinf(lon), cosf(lat), -sinf(lat) * cosf(lon) };
		Aircraft *const one = &table->list[table->count++];
		*one = {};
		one->id = i + 1;
		snprintf(one->call, sizeof one->call, "TST%u", (unsigned)(i % 9000 + 100));
		one->lat = lat;
		one->lon = lon;
		const float ends = fminf(along, 1.0f - along);
		one->altitude_m = fminf(1500.0f + ends * 90000.0f, 11000.0f + chance() * 1500.0f);
		one->speed_ms = 120.0f + fminf(ends * 2000.0f, 130.0f);
		one->track = atan2f(vec3_dot(on, east), vec3_dot(on, north));
		one->seen = 1000.0 - (double)(chance() * 60.0f);
	}
}

// Draws the borders as the console does: line.vert for the four corners of every ribbon, with the constants
// src/atlas.c makes for the app, and line.frag for every pixel of it, laid over the frame as the console's blend
// lays it. With no frame it draws nothing and only measures. `squashed` is for the sphere under Google's tiles.
static BordersDrawn draw_borders(const Atlas &atlas, const Camera &camera, bool squashed, std::vector<uint8_t> *frame)
{
	BordersDrawn drawn;
	std::vector<float> vertices((size_t)atlas.ribbon_count * ATLAS_RIBBON_VERTICES * ATLAS_VERTEX_FLOATS);
	atlas_ribbons(&atlas, reinterpret_cast<float (*)[ATLAS_VERTEX_FLOATS]>(vertices.data()));
	float vertex_constants[ATLAS_VERTEX_CONSTANTS];
	atlas_vertex_constants(&camera, squashed, (float)WIDTH, (float)HEIGHT, vertex_constants);
	static_assert(sizeof glsl::line_vert::pc == sizeof vertex_constants, "line.vert takes a mat4 and four vec4");
	memcpy(&glsl::line_vert::pc, vertex_constants, sizeof vertex_constants);
	const float shown = atlas_borders_shown(camera.clear);
	const double lift = 1.0 + (double)camera.ground;
	const double width_wanted = 2.0 * (double)atlas_ribbon_half_width();
	// The level of detail the app draws from this height.
	const uint32_t level = atlas_level(camera.clear);
	const uint32_t agreed_end = atlas.level_first[level] + atlas.level_agreed[level];
	std::vector<uint32_t> chosen;
	for (uint32_t kind = 0; kind < ATLAS_LINE_KINDS; kind++) {
		static AtlasRun runs[ATLAS_RUNS_MAX];
		const uint32_t run_count = atlas_runs(&atlas, &camera, level, kind, runs, ATLAS_RUNS_MAX);
		for (uint32_t run = 0; run < run_count; run++) {
			for (uint32_t i = 0; i < runs[run].count; i++)
				chosen.push_back(runs[run].first + i);
		}
	}
	drawn.chosen = (uint32_t)chosen.size();
	uint32_t kind_set = ATLAS_LINE_KINDS;
	for (const uint32_t ribbon : chosen) {
		const uint32_t kind = ribbon < agreed_end ? ATLAS_LINE_AGREED : ATLAS_LINE_OTHER;
		if (kind != kind_set) {
			kind_set = kind;
			float pixel_constants[ATLAS_PIXEL_CONSTANTS];
			atlas_pixel_constants(kind, shown, pixel_constants);
			static_assert(sizeof glsl::line_frag::pc == sizeof pixel_constants, "line.frag takes two vec4");
			memcpy(&glsl::line_frag::pc, pixel_constants, sizeof pixel_constants);
		}
		const float *const first = &vertices[(size_t)ribbon * ATLAS_RIBBON_VERTICES * ATLAS_VERTEX_FLOATS];
		vec4 clip[ATLAS_RIBBON_VERTICES];
		vec2 look[ATLAS_RIBBON_VERTICES];
		for (uint32_t i = 0; i < ATLAS_RIBBON_VERTICES; i++) {
			const float *const v = first + (size_t)i * ATLAS_VERTEX_FLOATS;
			glsl::line_vert::a_from = vec3(v[0], v[1], v[2]);
			glsl::line_vert::a_to = vec4(v[3], v[4], v[5], v[6]);
			glsl::line_vert::main();
			clip[i] = glsl::gl_Position;
			look[i] = glsl::line_vert::v_look;
		}
		// A ribbon the shader put away has all its corners at one point outside the frame.
		if (clip[0].x == 2.0f && clip[1].x == 2.0f && clip[2].x == 2.0f && clip[3].x == 2.0f && clip[0].w == 1.0f)
			continue;
		float x[ATLAS_RIBBON_VERTICES];
		float y[ATLAS_RIBBON_VERTICES];
		float over_w[ATLAS_RIBBON_VERTICES];
		for (uint32_t i = 0; i < ATLAS_RIBBON_VERTICES; i++) {
			over_w[i] = 1.0f / clip[i].w;
			x[i] = (clip[i].x * over_w[i] * 0.5f + 0.5f) * (float)WIDTH;
			y[i] = (0.5f - clip[i].y * over_w[i] * 0.5f) * (float)HEIGHT;
		}
		// The test: the ribbon's first two corners lie either side of where the sphere has the line's first
		// corner, worked out here in doubles and by none of the shader's steps, the ribbon's width apart.
		double towards[3] = { (double)first[0], (double)first[1], (double)first[2] };
		if (squashed)
			atlas_squash(towards);
		const double from_eye[3] = { towards[0] * lift - camera.eye_exact[0], towards[1] * lift - camera.eye_exact[1],
			towards[2] * lift - camera.eye_exact[2] };
		const double middle_x = ((double)x[0] + (double)x[1]) * 0.5;
		const double middle_y = ((double)y[0] + (double)y[1]) * 0.5;
		double place_x = 0.0;
		double place_y = 0.0;
		if (middle_x >= 0.0 && middle_x < (double)WIDTH && middle_y >= 0.0 && middle_y < (double)HEIGHT &&
			frame_place(camera, from_eye, &place_x, &place_y)) {
			drawn.ribbons++;
			drawn.worst_pixels = std::max(drawn.worst_pixels, std::hypot(place_x - middle_x, place_y - middle_y));
			// A ribbon too short on the screen to have a direction is drawn narrower, and is no matter.
			const double long_x = ((double)x[2] + (double)x[3]) * 0.5 - middle_x;
			const double long_y = ((double)y[2] + (double)y[3]) * 0.5 - middle_y;
			if (std::hypot(long_x, long_y) > 0.01)
				drawn.worst_width = std::max(drawn.worst_width,
					std::fabs(std::hypot((double)x[0] - (double)x[1], (double)y[0] - (double)y[1]) - width_wanted));
		}
		if (!frame)
			continue;
		const float left = std::min(std::min(x[0], x[1]), std::min(x[2], x[3]));
		const float right = std::max(std::max(x[0], x[1]), std::max(x[2], x[3]));
		const float top = std::min(std::min(y[0], y[1]), std::min(y[2], y[3]));
		const float bottom = std::max(std::max(y[0], y[1]), std::max(y[2], y[3]));
		if (right < 0.0f || left >= (float)WIDTH || bottom < 0.0f || top >= (float)HEIGHT)
			continue;
		const uint32_t x_from = (uint32_t)std::fmax(std::floor(left), 0.0f);
		const uint32_t x_to = (uint32_t)std::fmin(std::ceil(right) + 1.0f, (float)WIDTH);
		const uint32_t y_from = (uint32_t)std::fmax(std::floor(top), 0.0f);
		const uint32_t y_to = (uint32_t)std::fmin(std::ceil(bottom) + 1.0f, (float)HEIGHT);
		// The ribbon's two triangles, as the app's indices have them; a pixel in both is drawn once.
		static const int corners[2][3] = { { 0, 1, 2 }, { 2, 1, 3 } };
		for (uint32_t row = y_from; row < y_to; row++) {
			for (uint32_t column = x_from; column < x_to; column++) {
				const float px = (float)column + 0.5f;
				const float py = (float)row + 0.5f;
				for (int triangle = 0; triangle < 2; triangle++) {
					const int a = corners[triangle][0];
					const int b = corners[triangle][1];
					const int c = corners[triangle][2];
					const float area = (x[b] - x[a]) * (y[c] - y[a]) - (x[c] - x[a]) * (y[b] - y[a]);
					if (std::fabs(area) < 1e-9f)
						continue;
					const float b0 = ((x[b] - px) * (y[c] - py) - (x[c] - px) * (y[b] - py)) / area;
					const float b1 = ((x[c] - px) * (y[a] - py) - (x[a] - px) * (y[c] - py)) / area;
					const float b2 = 1.0f - b0 - b1;
					if (b0 < 0.0f || b1 < 0.0f || b2 < 0.0f)
						continue;
					const float q0 = b0 * over_w[a];
					const float q1 = b1 * over_w[b];
					const float q2 = b2 * over_w[c];
					const float q = 1.0f / (q0 + q1 + q2);
					glsl::line_frag::v_look = (look[a] * q0 + look[b] * q1 + look[c] * q2) * q;
					glsl::line_frag::main();
					const vec4 over = glsl::line_frag::o_color;
					uint8_t *const pixel = &(*frame)[((size_t)row * WIDTH + column) * 3];
					const float colour[3] = { over.r, over.g, over.b };
					for (int channel = 0; channel < 3; channel++) {
						const float under = (float)pixel[channel] / 255.0f;
						pixel[channel] = (uint8_t)(glsl::clamp(under * (1.0f - over.a) + colour[channel], 0.0f, 1.0f) *
							255.0f + 0.5f);
					}
					drawn.pixels++;
					break;
				}
			}
		}
	}
	// A test of the choice: no ribbon left out of the runs has an end in the frame, on this side of the Earth.
	std::vector<bool> is_chosen(atlas.ribbon_count, false);
	for (const uint32_t ribbon : chosen)
		is_chosen[ribbon] = true;
	for (uint32_t ribbon = atlas.level_first[level]; ribbon < atlas.level_first[level + 1]; ribbon++) {
		if (is_chosen[ribbon])
			continue;
		const float *const first = &vertices[(size_t)ribbon * ATLAS_RIBBON_VERTICES * ATLAS_VERTEX_FLOATS];
		for (int end = 0; end < 2; end++) {
			double towards[3] = { (double)first[end * 3], (double)first[end * 3 + 1], (double)first[end * 3 + 2] };
			if (squashed)
				atlas_squash(towards);
			const double from_eye[3] = { towards[0] * lift - camera.eye_exact[0],
				towards[1] * lift - camera.eye_exact[1], towards[2] * lift - camera.eye_exact[2] };
			const double over = towards[0] * from_eye[0] + towards[1] * from_eye[1] + towards[2] * from_eye[2];
			double x = 0.0;
			double y = 0.0;
			if (over < 0.0 && frame_place(camera, from_eye, &x, &y) && x >= 0.0 && x < (double)WIDTH && y >= 0.0 &&
				y < (double)HEIGHT)
				drawn.missed++;
		}
	}
	return drawn;
}

#ifdef PREVIEW_FONT
// A line of text in the font xsdk draws with, its first letter's top left at (x, y): the app's names of places.
static void draw_text(std::vector<uint8_t> &frame, int32_t x, int32_t y, const char *utf8, uint32_t argb)
{
	const float cover = (float)(argb >> 24) / 255.0f;
	const float colour[3] = { (float)(argb >> 16 & 0xFF), (float)(argb >> 8 & 0xFF), (float)(argb & 0xFF) };
	for (const unsigned char *at = (const unsigned char *)utf8; *at;) {
		uint32_t point = *at;
		uint32_t bytes = point >= 0xF0 ? 4 : point >= 0xE0 ? 3 : point >= 0xC0 ? 2 : 1;
		if (bytes > 1)
			point &= 0xFFu >> (bytes + 1);
		uint32_t taken = 1;
		for (; taken < bytes && (at[taken] & 0xC0) == 0x80; taken++)
			point = point << 6 | (at[taken] & 0x3Fu);
		at += taken;
		const uint16_t *const end = text_font_code_points + TEXT_FONT_GLYPHS;
		const uint16_t *const found = std::lower_bound(text_font_code_points, end, (uint16_t)point);
		const size_t glyph = point <= 0xFFFF && found != end && *found == point ?
			(size_t)(found - text_font_code_points) : 0;
		for (int32_t row = 0; row < TEXT_FONT_ROWS; row++) {
			for (int32_t column = 0; column < 10; column++) {
				const int32_t px = x + column;
				const int32_t py = y + row;
				if (!(text_font_rows[glyph][row] & (0x8000u >> column)) || px < 0 || py < 0 || px >= (int32_t)WIDTH ||
					py >= (int32_t)HEIGHT)
					continue;
				uint8_t *const pixel = &frame[((size_t)py * WIDTH + (size_t)px) * 3];
				for (int channel = 0; channel < 3; channel++)
					pixel[channel] = (uint8_t)((float)pixel[channel] * (1.0f - cover) + colour[channel] * cover + 0.5f);
			}
		}
		x += 10;
	}
}
#endif

// The names the app would write over a view, as it writes them: each over a shadow of itself.
static uint32_t draw_names(const Atlas &atlas, const Camera &camera, std::vector<uint8_t> &frame, const char *path)
{
	AtlasView view = {};
	view.width = (float)WIDTH;
	view.height = (float)HEIGHT;
	view.cell_width = 10.0f;
	view.cell_height = 20.0f;
	static AtlasLabel labels[ATLAS_LABELS_MAX];
	const uint32_t count = atlas_labels(&atlas, &camera, &view, labels, ATLAS_LABELS_MAX);
	printf("%s: %u names:", path, (unsigned)count);
	for (uint32_t i = 0; i < count; i++) {
		printf("%s %s", i ? "," : "", labels[i].text);
#ifdef PREVIEW_FONT
		draw_text(frame, labels[i].x + 1, labels[i].y + 1, labels[i].text, 0xE0000000u);
		draw_text(frame, labels[i].x, labels[i].y, labels[i].text, atlas_label_argb(labels[i].kind));
#else
		(void)frame;
#endif
	}
	printf("\n");
	return count;
}

// The car (src/car.h), drawn as the console draws it: car.vert for every vertex, with the constants src/car.c
// makes for the app, and car.frag for every pixel, the shadow first, then what is solid, then the glass.
struct CarCorner {
	vec4 clip;
	vec3 normal;
	vec3 from_eye;
	vec4 colour;
	vec4 look;
};

static CarCorner between(const CarCorner &a, const CarCorner &b, float t)
{
	CarCorner c;
	c.clip = a.clip + (b.clip - a.clip) * t;
	c.normal = a.normal + (b.normal - a.normal) * t;
	c.from_eye = a.from_eye + (b.from_eye - a.from_eye) * t;
	c.colour = a.colour + (b.colour - a.colour) * t;
	c.look = a.look + (b.look - a.look) * t;
	return c;
}

// What came of drawing the car: how far, in pixels, the worst of its vertices in the frame is from where the
// car's place and its axes have it, worked out another way; how many were in the frame; the pixels the solid
// car covers, the sum of their colours, and the brightest of them.
struct CarDrawn {
	double worst_pixels;
	uint32_t in_frame;
	uint32_t pixels;
	double red;
	double green;
	double blue;
	float brightest;
};

// Draws the triangle's part in rows row_from to row_to with car.frag, where it is no further than what `depth`
// holds. What is solid takes the pixel and its depth; the shadow and the glass are laid over what is there, as
// the console's blend has it: their colour is multiplied by their cover already.
static void fill_car(const CarCorner corner[3], uint32_t row_from, uint32_t row_to, bool solid,
	std::vector<vec3> &colour, std::vector<float> &depth, std::vector<uint8_t> &car)
{
	float x[3];
	float y[3];
	float z[3];
	float over_w[3];
	for (int i = 0; i < 3; i++) {
		over_w[i] = 1.0f / corner[i].clip.w;
		x[i] = (corner[i].clip.x * over_w[i] * 0.5f + 0.5f) * (float)WIDTH;
		y[i] = (0.5f - corner[i].clip.y * over_w[i] * 0.5f) * (float)HEIGHT;
		z[i] = corner[i].clip.z * over_w[i];
	}
	const float area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
	if (std::fabs(area) < 1e-6f)
		return;
	const float left = std::fmin(x[0], std::fmin(x[1], x[2]));
	const float right = std::fmax(x[0], std::fmax(x[1], x[2]));
	const float top = std::fmin(y[0], std::fmin(y[1], y[2]));
	const float bottom = std::fmax(y[0], std::fmax(y[1], y[2]));
	if (right < 0.0f || left >= (float)WIDTH || bottom < (float)row_from || top >= (float)row_to)
		return;
	const uint32_t x_from = (uint32_t)std::fmax(std::floor(left), 0.0f);
	const uint32_t x_to = (uint32_t)std::fmin(std::ceil(right) + 1.0f, (float)WIDTH);
	const uint32_t y_from = (uint32_t)std::fmax(std::floor(top), (float)row_from);
	const uint32_t y_to = (uint32_t)std::fmin(std::ceil(bottom) + 1.0f, (float)row_to);
	using namespace glsl::car_frag;
	for (uint32_t row = y_from; row < y_to; row++) {
		for (uint32_t column = x_from; column < x_to; column++) {
			const float px = (float)column + 0.5f;
			const float py = (float)row + 0.5f;
			const float b0 = ((x[1] - px) * (y[2] - py) - (x[2] - px) * (y[1] - py)) / area;
			const float b1 = ((x[2] - px) * (y[0] - py) - (x[0] - px) * (y[2] - py)) / area;
			const float b2 = 1.0f - b0 - b1;
			if (b0 < 0.0f || b1 < 0.0f || b2 < 0.0f)
				continue;
			const size_t at = (size_t)row * WIDTH + column;
			const float far = b0 * z[0] + b1 * z[1] + b2 * z[2];
			if (far > depth[at])
				continue;
			const float q0 = b0 * over_w[0];
			const float q1 = b1 * over_w[1];
			const float q2 = b2 * over_w[2];
			const float q = 1.0f / (q0 + q1 + q2);
			v_normal = (corner[0].normal * q0 + corner[1].normal * q1 + corner[2].normal * q2) * q;
			v_from_eye = (corner[0].from_eye * q0 + corner[1].from_eye * q1 + corner[2].from_eye * q2) * q;
			v_colour = (corner[0].colour * q0 + corner[1].colour * q1 + corner[2].colour * q2) * q;
			v_look = (corner[0].look * q0 + corner[1].look * q1 + corner[2].look * q2) * q;
			glsl::car_frag::main();
			const vec3 drawn = vec3(o_color.r, o_color.g, o_color.b);
			if (solid) {
				depth[at] = far;
				colour[at] = drawn;
				car[at] = 1;
			} else {
				colour[at] = drawn + colour[at] * (1.0f - o_color.a);
			}
		}
	}
}

// A vertex's five words as the console unpacks them for car.vert: four signed 16-bit numbers as -1 to 1, four
// signed bytes as -1 to 1, and two words of four bytes as 0 to 1, each component after the first in the bits
// above it.
static CarCorner car_corner(const uint32_t words[CAR_VERTEX_WORDS])
{
	using namespace glsl::car_vert;
	a_place = vec4((float)(int16_t)(words[0] & 0xFFFFu) / 32767.0f, (float)(int16_t)(words[0] >> 16) / 32767.0f,
		(float)(int16_t)(words[1] & 0xFFFFu) / 32767.0f, (float)(int16_t)(words[1] >> 16) / 32767.0f);
	a_normal = vec4((float)(int8_t)(words[2] & 0xFFu) / 127.0f, (float)(int8_t)((words[2] >> 8) & 0xFFu) / 127.0f,
		(float)(int8_t)((words[2] >> 16) & 0xFFu) / 127.0f, (float)(int8_t)(words[2] >> 24) / 127.0f);
	a_colour = vec4((float)(words[3] & 0xFFu) / 255.0f, (float)((words[3] >> 8) & 0xFFu) / 255.0f,
		(float)((words[3] >> 16) & 0xFFu) / 255.0f, (float)(words[3] >> 24) / 255.0f);
	a_look = vec4((float)(words[4] & 0xFFu) / 255.0f, (float)((words[4] >> 8) & 0xFFu) / 255.0f,
		(float)((words[4] >> 16) & 0xFFu) / 255.0f, (float)(words[4] >> 24) / 255.0f);
	glsl::car_vert::main();
	CarCorner corner;
	corner.clip = glsl::gl_Position;
	corner.normal = v_normal;
	corner.from_eye = v_from_eye;
	corner.colour = v_colour;
	corner.look = v_look;
	return corner;
}

// Draws triangles of corners, each cut at the near plane, a band of rows to a thread.
static void fill_car_triangles(const std::vector<CarCorner> &corners, const std::vector<uint32_t> &indices,
	const float light[CAR_PIXEL_CONSTANTS], bool solid, std::vector<vec3> &colour, std::vector<float> &depth,
	std::vector<uint8_t> &car)
{
	const int32_t bands = 24;
#pragma omp parallel for schedule(dynamic, 1)
	for (int32_t band = 0; band < bands; band++) {
		static_assert(sizeof glsl::car_frag::pc == sizeof(float) * CAR_PIXEL_CONSTANTS, "car.frag's constants");
		memcpy(&glsl::car_frag::pc, light, sizeof glsl::car_frag::pc);
		const uint32_t row_from = (uint32_t)band * HEIGHT / (uint32_t)bands;
		const uint32_t row_to = ((uint32_t)band + 1) * HEIGHT / (uint32_t)bands;
		for (size_t i = 0; i + 2 < indices.size(); i += 3) {
			const CarCorner *const triangle[3] = {
				&corners[indices[i]], &corners[indices[i + 1]], &corners[indices[i + 2]] };
			CarCorner kept[4];
			int count = 0;
			for (int k = 0; k < 3; k++) {
				const CarCorner &a = *triangle[k];
				const CarCorner &b = *triangle[(k + 1) % 3];
				if (a.clip.z >= 0.0f)
					kept[count++] = a;
				if ((a.clip.z >= 0.0f) != (b.clip.z >= 0.0f))
					kept[count++] = between(a, b, a.clip.z / (a.clip.z - b.clip.z));
			}
			for (int k = 1; k + 1 < count; k++) {
				const CarCorner fan[3] = { kept[0], kept[k], kept[k + 1] };
				fill_car(fan, row_from, row_to, solid, colour, depth, car);
			}
		}
	}
}

// Where a vertex of the car is from the camera, worked out apart from src/car.c's constants, in doubles: its
// place in its group's own axes, a wheel's turned about its axle by how far it has rolled and then steered
// about its upright, then along the car's axes from the car's place on its ground.
static void car_from_eye(const Car &car, const CarModel &model, uint32_t group, const float place_m[3],
	const double eye[3], double from_eye[3])
{
	double in_car[3] = { (double)place_m[0], (double)place_m[1], (double)place_m[2] };
	if (group >= CAR_GROUP_WHEEL) {
		const uint32_t wheel = group - CAR_GROUP_WHEEL;
		const double spin = car.rolled / (double)model.wheel_radius;
		const double steer = wheel < 2 ? (double)car.steer : 0.0;
		// Rolling forwards, the top of the wheel goes forwards.
		const double up = in_car[1] * cos(spin) - in_car[2] * sin(spin);
		const double ahead = in_car[1] * sin(spin) + in_car[2] * cos(spin);
		// Steered to the left, the front of the wheel goes left.
		in_car[0] = (double)place_m[0] * cos(steer) + ahead * sin(steer) + (double)model.wheels[wheel][0];
		in_car[1] = up + (double)model.wheels[wheel][1];
		in_car[2] = ahead * cos(steer) - (double)place_m[0] * sin(steer) + (double)model.wheels[wheel][2];
	}
	float left[3];
	float up[3];
	float ahead[3];
	car_axes(&car, left, up, ahead);
	const double lift = 1.0 + (double)car.height / car.radius_m;
	for (int axis = 0; axis < 3; axis++)
		from_eye[axis] = car.towards[axis] * lift - eye[axis] + ((double)left[axis] * in_car[0] +
			(double)up[axis] * in_car[1] + (double)ahead[axis] * in_car[2]) / car.radius_m;
}

static CarDrawn draw_car(const Car &car, const CarModel &model, const Camera &camera, Vec3 sun,
	std::vector<vec3> &colour, std::vector<float> &depth)
{
	CarDrawn drawn = { 0.0, 0, 0, 0.0, 0.0, 0.0, 0.0f };
	const float to_sun[3] = { sun.x, sun.y, sun.z };
	std::vector<uint8_t> covered(colour.size(), 0);
	const float *const m = camera.ground_projection.m;
	const auto set_group = [&](uint32_t group) {
		using namespace glsl::car_vert;
		float constants[CAR_VERTEX_CONSTANTS];
		car_group_constants(&car, &model, group, camera.eye_exact, constants);
		static_assert(sizeof pc == sizeof camera.ground_projection.m + sizeof constants, "car.vert's constants");
		memcpy(&pc, camera.ground_projection.m, sizeof camera.ground_projection.m);
		memcpy((char *)&pc + sizeof camera.ground_projection.m, constants, sizeof constants);
	};

	// The shadow, with the body's constants.
	{
		static uint32_t words[CAR_SHADOW_VERTICES][CAR_VERTEX_WORDS];
		static uint16_t shadow_indices[CAR_SHADOW_INDICES];
		car_shadow(&model, words, shadow_indices);
		set_group(CAR_GROUP_BODY);
		std::vector<CarCorner> corners(CAR_SHADOW_VERTICES);
		for (uint32_t i = 0; i < CAR_SHADOW_VERTICES; i++)
			corners[i] = car_corner(words[i]);
		const std::vector<uint32_t> indices(shadow_indices, shadow_indices + CAR_SHADOW_INDICES);
		float light[CAR_PIXEL_CONSTANTS];
		car_pixel_constants(&car, to_sun, true, light);
		fill_car_triangles(corners, indices, light, false, colour, depth, covered);
	}

	float light[CAR_PIXEL_CONSTANTS];
	car_pixel_constants(&car, to_sun, false, light);
	for (int glass = 0; glass < 2; glass++) {
		for (uint32_t p = 0; p < model.part_count; p++) {
			const CarPart &part = model.parts[p];
			if ((int)part.glass != glass)
				continue;
			set_group(part.group);
			std::vector<CarCorner> corners(part.vertex_count);
			for (uint32_t i = 0; i < part.vertex_count; i++) {
				uint32_t words[CAR_VERTEX_WORDS];
				for (uint32_t word = 0; word < CAR_VERTEX_WORDS; word++)
					words[word] = car_model_word(&model, part.first_vertex + i, word);
				corners[i] = car_corner(words);

				float place_m[3];
				float normal[3];
				car_vertex_place(words, place_m, normal);
				double from_eye[3];
				car_from_eye(car, model, part.group, place_m, camera.eye_exact, from_eye);
				const double clip_x = m[0] * from_eye[0] + m[4] * from_eye[1] + m[8] * from_eye[2] + m[12];
				const double clip_y = m[1] * from_eye[0] + m[5] * from_eye[1] + m[9] * from_eye[2] + m[13];
				const double clip_w = m[3] * from_eye[0] + m[7] * from_eye[1] + m[11] * from_eye[2] + m[15];
				if (clip_w <= 0.0 || std::fabs(clip_x) > clip_w || std::fabs(clip_y) > clip_w)
					continue;
				const vec4 &clip = corners[i].clip;
				const double across = ((double)clip.x / (double)clip.w - clip_x / clip_w) * 0.5 * (double)WIDTH;
				const double down = ((double)clip.y / (double)clip.w - clip_y / clip_w) * 0.5 * (double)HEIGHT;
				const double off = sqrt(across * across + down * down);
				if (!(off <= drawn.worst_pixels))
					drawn.worst_pixels = off == off ? off : 1e9;
				drawn.in_frame++;
			}
			std::vector<uint32_t> indices(part.index_count);
			for (uint32_t i = 0; i < part.index_count; i++)
				indices[i] = car_model_index(&model, part.first_index + i);
			fill_car_triangles(corners, indices, light, glass == 0, colour, depth, covered);
		}
		// What the solid car looks like, before the glass is over it.
		for (size_t at = 0; glass == 0 && at < covered.size(); at++) {
			if (!covered[at])
				continue;
			drawn.pixels++;
			drawn.red += (double)colour[at].r;
			drawn.green += (double)colour[at].g;
			drawn.blue += (double)colour[at].b;
			drawn.brightest = std::fmax(drawn.brightest, std::fmax(colour[at].r, std::fmax(colour[at].g, colour[at].b)));
		}
	}
	return drawn;
}

// The street (src/street.h): Mapillary's photographs of a place, each on the mesh Mapillary made of what it
// saw, through street.vert and street.frag as the console runs them.
struct StreetCorner {
	vec4 clip;
	vec3 camera;
	vec2 uv;
};

static StreetCorner between(const StreetCorner &a, const StreetCorner &b, float t)
{
	StreetCorner c;
	c.clip = a.clip + (b.clip - a.clip) * t;
	c.camera = a.camera + (b.camera - a.camera) * t;
	c.uv = vec2(a.uv.x + (b.uv.x - a.uv.x) * t, a.uv.y + (b.uv.y - a.uv.y) * t);
	return c;
}

// A photograph as the frames hold it: what the server said of it, its mesh and its picture.
struct StreetShown {
	StreetPhoto photo;
	StreetMesh mesh;
	std::vector<Level> picture;
};

// Draws the triangle's part in rows row_from to row_to with street.frag, where no nearer group of photographs
// has drawn (`owner`, as the console's stencil has it) and it is no further than what this group has there.
static void fill_street(const StreetCorner corner[3], uint32_t row_from, uint32_t row_to, uint8_t mark, float slice,
	std::vector<vec3> &colour, std::vector<float> &depth, std::vector<uint8_t> &owner)
{
	float x[3];
	float y[3];
	float z[3];
	float over_w[3];
	for (int i = 0; i < 3; i++) {
		over_w[i] = 1.0f / corner[i].clip.w;
		x[i] = (corner[i].clip.x * over_w[i] * 0.5f + 0.5f) * (float)WIDTH;
		y[i] = (0.5f - corner[i].clip.y * over_w[i] * 0.5f) * (float)HEIGHT;
		z[i] = corner[i].clip.z * over_w[i];
	}
	const float area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
	if (std::fabs(area) < 1e-6f)
		return;
	const float left = std::fmin(x[0], std::fmin(x[1], x[2]));
	const float right = std::fmax(x[0], std::fmax(x[1], x[2]));
	const float top = std::fmin(y[0], std::fmin(y[1], y[2]));
	const float bottom = std::fmax(y[0], std::fmax(y[1], y[2]));
	if (right < 0.0f || left >= (float)WIDTH || bottom < (float)row_from || top >= (float)row_to)
		return;
	const uint32_t x_from = (uint32_t)std::fmax(std::floor(left), 0.0f);
	const uint32_t x_to = (uint32_t)std::fmin(std::ceil(right) + 1.0f, (float)WIDTH);
	const uint32_t y_from = (uint32_t)std::fmax(std::floor(top), (float)row_from);
	const uint32_t y_to = (uint32_t)std::fmin(std::ceil(bottom) + 1.0f, (float)row_to);
	using namespace glsl::street_frag;
	for (uint32_t row = y_from; row < y_to; row++) {
		for (uint32_t column = x_from; column < x_to; column++) {
			const float px = (float)column + 0.5f;
			const float py = (float)row + 0.5f;
			const float b0 = ((x[1] - px) * (y[2] - py) - (x[2] - px) * (y[1] - py)) / area;
			const float b1 = ((x[2] - px) * (y[0] - py) - (x[0] - px) * (y[2] - py)) / area;
			const float b2 = 1.0f - b0 - b1;
			if (b0 < 0.0f || b1 < 0.0f || b2 < 0.0f)
				continue;
			const size_t at = (size_t)row * WIDTH + column;
			const float far = b0 * z[0] + b1 * z[1] + b2 * z[2];
			if (far > depth[at])
				continue;
			const float q0 = b0 * over_w[0];
			const float q1 = b1 * over_w[1];
			const float q2 = b2 * over_w[2];
			const float q = 1.0f / (q0 + q1 + q2);
			v_camera = (corner[0].camera * q0 + corner[1].camera * q1 + corner[2].camera * q2) * q;
			v_uv = vec2((corner[0].uv.x * q0 + corner[1].uv.x * q1 + corner[2].uv.x * q2) * q,
				(corner[0].uv.y * q0 + corner[1].uv.y * q1 + corner[2].uv.y * q2) * q);
			glsl::street_frag::main();
			owner[at] = mark;
			depth[at] = far;
			colour[at] = vec3(o_color.r, o_color.g, o_color.b) + colour[at] * (1.0f - o_color.a);
		}
	}
}

// Draws a photograph's mesh for a camera, as one of a group that nearer groups hide: the greater the group,
// the nearer.
static void draw_street(const StreetShown &shown, const Camera &camera, float daylight, uint8_t mark, float slice,
	float cover,
	std::vector<vec3> &colour, std::vector<float> &depth, std::vector<uint8_t> &owner)
{
	float constants[STREET_VERTEX_CONSTANTS];
	street_vertex_constants(shown.mesh.origin, camera.eye_exact, slice, constants);
	float lens[STREET_PIXEL_CONSTANTS];
	street_pixel_constants(&shown.photo, daylight, 1.0f, 1.0f, cover, lens);
	std::vector<StreetCorner> corners(shown.mesh.vertex_count);
	{
		using namespace glsl::street_vert;
		static_assert(sizeof pc == sizeof camera.ground_projection.m + sizeof constants, "street.vert's constants");
		memcpy(&pc, camera.ground_projection.m, sizeof camera.ground_projection.m);
		memcpy((char *)&pc + sizeof camera.ground_projection.m, constants, sizeof constants);
		for (uint32_t i = 0; i < shown.mesh.vertex_count; i++) {
			const float *const v = &shown.mesh.vertices[(size_t)i * STREET_VERTEX_FLOATS];
			a_place = vec3(v[0], v[1], v[2]);
			a_camera = vec3(v[3], v[4], v[5]);
			a_uv = vec2(v[6], v[7]);
			glsl::street_vert::main();
			corners[i].clip = glsl::gl_Position;
			corners[i].camera = v_camera;
			corners[i].uv = v_uv;
		}
	}
	// The near plane is where the depth was 0 before it was put in its part of the frame's.
	const auto near = [slice](const StreetCorner &c) { return c.clip.z - c.clip.w * slice; };
	const int32_t bands = 24;
#pragma omp parallel for schedule(dynamic, 1)
	for (int32_t band = 0; band < bands; band++) {
		static_assert(sizeof glsl::street_frag::pc == sizeof lens, "street.frag's constants");
		memcpy(&glsl::street_frag::pc, lens, sizeof lens);
		glsl::street_frag::u_photo.levels = &shown.picture;
		const uint32_t row_from = (uint32_t)band * HEIGHT / (uint32_t)bands;
		const uint32_t row_to = ((uint32_t)band + 1) * HEIGHT / (uint32_t)bands;
		for (uint32_t i = 0; i + 2 < shown.mesh.index_count; i += 3) {
			const StreetCorner *const triangle[3] = { &corners[shown.mesh.indices[i]],
				&corners[shown.mesh.indices[i + 1]], &corners[shown.mesh.indices[i + 2]] };
			StreetCorner kept[4];
			int count = 0;
			for (int k = 0; k < 3; k++) {
				const StreetCorner &a = *triangle[k];
				const StreetCorner &b = *triangle[(k + 1) % 3];
				if (near(a) >= 0.0f)
					kept[count++] = a;
				if ((near(a) >= 0.0f) != (near(b) >= 0.0f))
					kept[count++] = between(a, b, near(a) / (near(a) - near(b)));
			}
			for (int k = 1; k + 1 < count; k++) {
				const StreetCorner fan[3] = { kept[0], kept[k], kept[k + 1] };
				fill_street(fan, row_from, row_to, mark, slice, colour, depth, owner);
			}
		}
	}
}

// A view of the street: from where, by how many metres back along the way it looks, to its right and up from
// the first photograph's camera; which way it looks, degrees from north; and how far from straight down.
struct StreetView {
	const char *name;
	float back_m;
	float right_m;
	float up_m;
	float heading;
	float tilt;
	// How far in the next spot's photograph is, 0 for not drawn, to 1.
	float arrived;
};

struct StreetDrawn {
	// The share of the frame the photographs cover; and, of the pixels the first photograph drew, how far their
	// colours are on average from the photograph's own where its lens saw that pixel's ray, 0 to 1.
	double cover;
	double off;
	uint32_t compared;
};

static StreetDrawn draw_street_frame(const std::vector<StreetShown> &shown, const StreetView &view, float ground_m,
	const char *path)
{
	const double pi = 3.14159265358979323846;
	const double radius_m = 6378137.0;
	// The photograph the view is from: the first, or the next spot's once the camera has arrived there.
	const size_t spot = view.arrived >= 1.0f && shown.size() > 4 ? 4 : 0;
	const StreetPhoto &first = shown[spot].photo;
	// The camera looks, from `altitude` back, at a place on the ground's sphere lifted to the eye's height:
	// that place is found so that the eye is where the view asks.
	const double heading = (double)view.heading * pi / 180.0;
	const double tilt = (double)view.tilt * pi / 180.0;
	const double altitude_m = 0.5;
	// The eye from the first photograph's camera, east and north, metres.
	const double ahead_m = altitude_m * sin(tilt) - (double)view.back_m;
	const double east_m = sin(heading) * ahead_m + cos(heading) * (double)view.right_m;
	const double north_m = cos(heading) * ahead_m - sin(heading) * (double)view.right_m;
	Camera camera = {};
	camera.lat = first.lat + north_m / radius_m;
	camera.lon = first.lon + east_m / (radius_m * cos(first.lat));
	camera.heading = (float)heading;
	camera.tilt = (float)tilt;
	camera.altitude = (float)(altitude_m / radius_m);
	const double eye_m = (double)ground_m + (double)shown[spot].mesh.camera_m + (double)view.up_m;
	camera.ground = (float)((eye_m - altitude_m * cos(tilt)) / radius_m);
	camera.under = (float)((double)ground_m / radius_m);
	camera_update(&camera, (float)WIDTH / (float)HEIGHT);

	std::vector<vec3> colour((size_t)WIDTH * HEIGHT);
	std::vector<float> depth((size_t)WIDTH * HEIGHT, 2.0f);
	std::vector<uint8_t> owner((size_t)WIDTH * HEIGHT, 0);
	const vec3 up = glsl::normalize(to_glsl(camera.eye));
	for (uint32_t y = 0; y < HEIGHT; y++) {
		for (uint32_t x = 0; x < WIDTH; x++) {
			const float cx = ((float)x + 0.5f) / (float)WIDTH * 2.0f - 1.0f;
			const float cy = 1.0f - ((float)y + 0.5f) / (float)HEIGHT * 2.0f;
			const vec3 ray = glsl::normalize(to_glsl(camera.forward) +
				to_glsl(camera.right) * (camera.tan_half_fov_x * cx) + to_glsl(camera.up) * (camera.tan_half_fov_y * cy));
			const float lift = glsl::dot(ray, up);
			colour[(size_t)y * WIDTH + x] = lift < 0.0f ? vec3(0.16f, 0.16f, 0.17f) :
				glsl::mix(vec3(0.62f, 0.72f, 0.86f), vec3(0.25f, 0.42f, 0.74f), glsl::clamp(lift * 1.4f, 0.0f, 1.0f));
		}
	}
	const double first_at[3] = { cos(first.lat) * sin(first.lon), sin(first.lat), cos(first.lat) * cos(first.lon) };
	// The four photographs of the first one's spot under, and the next spot's over them as far as it is in.
	for (size_t i = 0; i < 4 && i < shown.size(); i++)
		draw_street(shown[i], camera, 1.0f, i == 0 ? 200 : 100, STREET_DEPTH_UNDER, 1.0f, colour, depth, owner);
	if (view.arrived > 0.0f && shown.size() > 4)
		draw_street(shown[4], camera, 1.0f, 50, STREET_DEPTH_OVER, view.arrived, colour, depth, owner);

	// What the first photograph's own lens saw along each pixel's ray, worked out here in doubles, apart from
	// the mesh and the shaders: from the photograph's own camera the mesh's shape doesn't matter, and the frame
	// must be the photograph.
	StreetDrawn drawn = { 0.0, 0.0, 0 };
	{
		const double *const r = first.rotation;
		const double angle = sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
		const double k[3] = { r[0] / angle, r[1] / angle, r[2] / angle };
		const double east[3] = { cos(first.lon), 0.0, -sin(first.lon) };
		const double north[3] = { -sin(first.lat) * sin(first.lon), cos(first.lat), -sin(first.lat) * cos(first.lon) };
		glsl::sampler2D photo;
		photo.levels = &shown[spot].picture;
		size_t covered = 0;
		for (uint32_t y = 0; y < HEIGHT; y++) {
			for (uint32_t x = 0; x < WIDTH; x++) {
				const size_t at = (size_t)y * WIDTH + x;
				covered += owner[at] != 0;
				if (owner[at] != (spot == 0 ? 200 : 50))
					continue;
				const double cx = ((double)x + 0.5) / (double)WIDTH * 2.0 - 1.0;
				const double cy = 1.0 - ((double)y + 0.5) / (double)HEIGHT * 2.0;
				double ray[3];
				const float *const f = &camera.forward.x;
				const float *const s = &camera.right.x;
				const float *const u = &camera.up.x;
				for (int axis = 0; axis < 3; axis++)
					ray[axis] = (double)f[axis] + (double)s[axis] * (double)camera.tan_half_fov_x * cx +
						(double)u[axis] * (double)camera.tan_half_fov_y * cy;
				// The ray in the place's east, north and up, then turned about the photograph's axis (Rodrigues).
				const double w[3] = { ray[0] * east[0] + ray[1] * east[1] + ray[2] * east[2],
					ray[0] * north[0] + ray[1] * north[1] + ray[2] * north[2],
					ray[0] * first_at[0] + ray[1] * first_at[1] + ray[2] * first_at[2] };
				const double cross[3] = { k[1] * w[2] - k[2] * w[1], k[2] * w[0] - k[0] * w[2], k[0] * w[1] - k[1] * w[0] };
				const double along = k[0] * w[0] + k[1] * w[1] + k[2] * w[2];
				double c[3];
				for (int axis = 0; axis < 3; axis++)
					c[axis] = w[axis] * cos(angle) + cross[axis] * sin(angle) + k[axis] * along * (1.0 - cos(angle));
				if (c[2] <= 0.0)
					continue;
				const double px = c[0] / c[2];
				const double py = c[1] / c[2];
				const double r2 = px * px + py * py;
				const double bend = 1.0 + r2 * ((double)first.k1 + r2 * (double)first.k2);
				const double pu = 0.5 + px * (double)first.focal * (double)first.across * bend;
				const double pv = 0.5 + py * (double)first.focal * (double)first.down * bend;
				// Off the photograph's edge the mesh shows the edge's pixels; nothing to hold those to.
				if (pu < 0.01 || pu > 0.99 || pv < 0.01 || pv > 0.99)
					continue;
				const vec4 seen = glsl::texture(photo, vec2((float)pu, (float)pv));
				drawn.off += (std::fabs((double)seen.r - (double)colour[at].r) + std::fabs((double)seen.g -
					(double)colour[at].g) + std::fabs((double)seen.b - (double)colour[at].b)) / 3.0;
				drawn.compared++;
			}
		}
		drawn.cover = (double)covered / (double)colour.size();
		drawn.off = drawn.compared ? drawn.off / (double)drawn.compared : 1.0;
	}

	std::vector<uint8_t> frame((size_t)WIDTH * HEIGHT * 3);
	for (size_t at = 0; at < colour.size(); at++) {
		frame[at * 3 + 0] = (uint8_t)(glsl::clamp(colour[at].r, 0.0f, 1.0f) * 255.0f + 0.5f);
		frame[at * 3 + 1] = (uint8_t)(glsl::clamp(colour[at].g, 0.0f, 1.0f) * 255.0f + 0.5f);
		frame[at * 3 + 2] = (uint8_t)(glsl::clamp(colour[at].b, 0.0f, 1.0f) * 255.0f + 0.5f);
	}
	FILE *const file = fopen(path, "wb");
	if (!file || !stbi_write_jpg_to_func(write_bytes, file, (int)WIDTH, (int)HEIGHT, 3, frame.data(), 90)) {
		fprintf(stderr, "preview: couldn't write %s\n", path);
		exit(1);
	}
	fclose(file);
	printf("%s: %s: the photographs cover %.1f%% of the frame; %u pixels of the first are %.4f from the photograph "
		"itself on average\n", path, view.name, drawn.cover * 100.0, (unsigned)drawn.compared, drawn.off);
	return drawn;
}

// A view of the car by itself: where the camera is about it, the car's own state, and the moment.
struct CarView {
	const char *name;
	// How far the camera is turned from behind the car, degrees clockwise seen from above; how far it looks
	// from straight down; and from how many metres.
	float about;
	float tilt;
	float metres;
	// How far the front wheels are steered, radians, and how far the car has rolled, metres.
	float steer;
	float rolled;
	// How far its nose and its left side are up, radians.
	float pitch;
	float roll;
	float hours;
	bool braking;
	// Whether the sun is up, so that the paint shows as it is; and whether it is night, with the lamps lit.
	bool by_day;
	bool lamps;
};

// The ground the car's frames stand it on: level, so many metres up.
static const float CAR_GROUND_M = 120.0f;

static bool car_level_ground(void *, const double *, float *metres)
{
	*metres = CAR_GROUND_M;
	return true;
}

// A frame of the car on level ground under an empty sky, both the colours car.frag has the car mirror, so
// the picture shows the surroundings the shader takes there to be.
static CarDrawn draw_car_frame(const CarModel &model, const CarView &view, const char *path)
{
	const double pi = 3.14159265358979323846;
	const double lat = -33.9 * pi / 180.0;
	const double lon = 18.4 * pi / 180.0;
	const double radius_m = 6378137.0;
	Car car = {};
	const double towards[3] = { cos(lat) * sin(lon), sin(lat), cos(lat) * cos(lon) };
	const float heading = 40.0f * APP_DEGREES;
	car_place(&car, &model, towards, heading, radius_m, car_level_ground, nullptr);
	car.steer = view.steer;
	car.rolled = (double)view.rolled;
	car.pitch = view.pitch;
	car.roll = view.roll;
	car.braking = view.braking;

	Camera camera = {};
	camera.lat = lat;
	camera.lon = lon;
	camera.heading = heading + view.about * APP_DEGREES;
	camera.tilt = view.tilt * APP_DEGREES;
	camera.altitude = (float)((double)view.metres / radius_m);
	camera.ground = (float)(((double)CAR_GROUND_M + 0.7) / radius_m);
	camera.under = (float)((double)CAR_GROUND_M / radius_m);
	camera_update(&camera, (float)WIDTH / (float)HEIGHT);
	const time_t utc = (time_t)(1797940800.0 + (double)view.hours * 3600.0);
	const Vec3 sun = sun_direction(utc);
	const float to_sun[3] = { sun.x, sun.y, sun.z };
	float light[CAR_PIXEL_CONSTANTS];
	car_pixel_constants(&car, to_sun, false, light);

	std::vector<vec3> colour((size_t)WIDTH * HEIGHT);
	std::vector<float> depth((size_t)WIDTH * HEIGHT, 2.0f);
	const vec3 up = vec3((float)towards[0], (float)towards[1], (float)towards[2]);
	const vec3 high = vec3(light[8], light[9], light[10]);
	const vec3 low = vec3(light[12], light[13], light[14]);
	const vec3 ground = vec3(light[16], light[17], light[18]);
	for (uint32_t y = 0; y < HEIGHT; y++) {
		for (uint32_t x = 0; x < WIDTH; x++) {
			const float cx = ((float)x + 0.5f) / (float)WIDTH * 2.0f - 1.0f;
			const float cy = 1.0f - ((float)y + 0.5f) / (float)HEIGHT * 2.0f;
			const vec3 ray = glsl::normalize(to_glsl(camera.forward) +
				to_glsl(camera.right) * (camera.tan_half_fov_x * cx) + to_glsl(camera.up) * (camera.tan_half_fov_y * cy));
			const float lift = glsl::dot(ray, up);
			colour[(size_t)y * WIDTH + x] = lift < 0.0f ? ground : glsl::mix(low, high, glsl::clamp(lift, 0.0f, 1.0f));
		}
	}
	const CarDrawn drawn = draw_car(car, model, camera, sun, colour, depth);

	std::vector<uint8_t> frame((size_t)WIDTH * HEIGHT * 3);
	for (size_t at = 0; at < colour.size(); at++) {
		frame[at * 3 + 0] = (uint8_t)(glsl::clamp(colour[at].r, 0.0f, 1.0f) * 255.0f + 0.5f);
		frame[at * 3 + 1] = (uint8_t)(glsl::clamp(colour[at].g, 0.0f, 1.0f) * 255.0f + 0.5f);
		frame[at * 3 + 2] = (uint8_t)(glsl::clamp(colour[at].b, 0.0f, 1.0f) * 255.0f + 0.5f);
	}
	FILE *const file = fopen(path, "wb");
	if (!file || !stbi_write_jpg_to_func(write_bytes, file, (int)WIDTH, (int)HEIGHT, 3, frame.data(), 90)) {
		fprintf(stderr, "preview: couldn't write %s\n", path);
		exit(1);
	}
	fclose(file);
	const double pixels = drawn.pixels > 0 ? (double)drawn.pixels : 1.0;
	printf("%s: %s: the car covers %.1f%% of the frame, its colour %.2f %.2f %.2f on average and %.2f at the "
		"brightest, %u of its vertices in the frame, the worst %.3f pixels from its place\n", path, view.name,
		(double)drawn.pixels / (double)colour.size() * 100.0, drawn.red / pixels, drawn.green / pixels,
		drawn.blue / pixels, (double)drawn.brightest, (unsigned)drawn.in_frame, drawn.worst_pixels);
	return drawn;
}

// The traffic's vehicles (src/fleet.h), drawn as the console draws them (src/traffic_draw.c): fleet.vert for
// every vertex, with the constants src/fleet.c makes, and fleet.frag for every pixel, with a model's picture
// and its marks; the shadows first, then each vehicle's body and its wheels.
struct FleetCorner {
	vec4 clip;
	vec3 normal;
	vec3 from_eye;
	vec4 coords;
};

static FleetCorner between(const FleetCorner &a, const FleetCorner &b, float t)
{
	FleetCorner c;
	c.clip = a.clip + (b.clip - a.clip) * t;
	c.normal = a.normal + (b.normal - a.normal) * t;
	c.from_eye = a.from_eye + (b.from_eye - a.from_eye) * t;
	c.coords = a.coords + (b.coords - a.coords) * t;
	return c;
}

// A vehicle of a frame: which model, which of the traffic's paints, and how it stands.
struct FleetPlaced {
	uint32_t model;
	uint32_t colour;
	FleetStand stand;
	bool braking;
};

// Somebody on foot in a frame: which look, how far through a stride, and where they stand and which way they
// walk.
struct WalkerPlaced {
	uint32_t look;
	float stride;
	FleetStand stand;
};

// What came of drawing them: how far, in pixels, the worst of their vertices in the frame is from where its
// vehicle's place and axes have it, worked out another way; how many were in the frame; the pixels the first
// vehicle covers and the sum of their colours; the brightest pixel of any; and the same of the people on foot:
// the worst of their vertices, how many were in the frame, and the pixels they cover.
struct FleetDrawn {
	double worst_pixels;
	uint32_t in_frame;
	uint32_t pixels;
	double red;
	double green;
	double blue;
	float brightest;
	double walker_worst;
	uint32_t walker_in_frame;
	uint32_t walker_pixels;
};

// A picture of the fleet's as the GPU shows it, level by level.
static std::vector<Level> fleet_levels(const Fleet &fleet, uint32_t index)
{
	const FleetPicture &picture = fleet.pictures[index];
	std::vector<Level> levels(picture.levels);
	uint32_t word = picture.first_word;
	for (uint32_t l = 0; l < picture.levels; l++) {
		Level &level = levels[l];
		level.width = picture.width >> l;
		level.height = picture.height >> l;
		level.texels.resize((size_t)level.width * level.height * 4);
		for (uint32_t block_y = 0; block_y < level.height / 4; block_y++) {
			for (uint32_t block_x = 0; block_x < level.width / 4; block_x++) {
				uint16_t block[4];
				for (int k = 0; k < 4; k++)
					block[k] = fleet_picture_word(&fleet, word++);
				for (uint32_t y = 0; y < 4; y++) {
					for (uint32_t x = 0; x < 4; x++) {
						const uint32_t rgb = image_dxt1_pixel(block, x, y);
						uint8_t *const to =
							&level.texels[(((size_t)block_y * 4 + y) * level.width + block_x * 4 + x) * 4];
						to[0] = (uint8_t)(rgb >> 16);
						to[1] = (uint8_t)(rgb >> 8);
						to[2] = (uint8_t)rgb;
						to[3] = 255;
					}
				}
			}
		}
	}
	return levels;
}

// Draws the triangle's part in rows row_from to row_to with fleet.frag, where it is no further than what
// `depth` holds, laid over what is there as the console's blend has it: its colour is multiplied by its cover
// already. What is solid takes the pixel's depth, and marks the pixel as its vehicle's.
static void fill_fleet(const FleetCorner corner[3], uint32_t row_from, uint32_t row_to, bool solid, uint8_t mark,
	std::vector<vec3> &colour, std::vector<float> &depth, std::vector<uint8_t> &covered)
{
	float x[3];
	float y[3];
	float z[3];
	float over_w[3];
	for (int i = 0; i < 3; i++) {
		over_w[i] = 1.0f / corner[i].clip.w;
		x[i] = (corner[i].clip.x * over_w[i] * 0.5f + 0.5f) * (float)WIDTH;
		y[i] = (0.5f - corner[i].clip.y * over_w[i] * 0.5f) * (float)HEIGHT;
		z[i] = corner[i].clip.z * over_w[i];
	}
	const float area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
	if (std::fabs(area) < 1e-6f)
		return;
	const float left = std::fmin(x[0], std::fmin(x[1], x[2]));
	const float right = std::fmax(x[0], std::fmax(x[1], x[2]));
	const float top = std::fmin(y[0], std::fmin(y[1], y[2]));
	const float bottom = std::fmax(y[0], std::fmax(y[1], y[2]));
	if (right < 0.0f || left >= (float)WIDTH || bottom < (float)row_from || top >= (float)row_to)
		return;
	const uint32_t x_from = (uint32_t)std::fmax(std::floor(left), 0.0f);
	const uint32_t x_to = (uint32_t)std::fmin(std::ceil(right) + 1.0f, (float)WIDTH);
	const uint32_t y_from = (uint32_t)std::fmax(std::floor(top), (float)row_from);
	const uint32_t y_to = (uint32_t)std::fmin(std::ceil(bottom) + 1.0f, (float)row_to);
	using namespace glsl::fleet_frag;
	for (uint32_t row = y_from; row < y_to; row++) {
		for (uint32_t column = x_from; column < x_to; column++) {
			const float px = (float)column + 0.5f;
			const float py = (float)row + 0.5f;
			const float b0 = ((x[1] - px) * (y[2] - py) - (x[2] - px) * (y[1] - py)) / area;
			const float b1 = ((x[2] - px) * (y[0] - py) - (x[0] - px) * (y[2] - py)) / area;
			const float b2 = 1.0f - b0 - b1;
			if (b0 < 0.0f || b1 < 0.0f || b2 < 0.0f)
				continue;
			const size_t at = (size_t)row * WIDTH + column;
			const float far = b0 * z[0] + b1 * z[1] + b2 * z[2];
			if (far > depth[at])
				continue;
			const float q0 = b0 * over_w[0];
			const float q1 = b1 * over_w[1];
			const float q2 = b2 * over_w[2];
			const float q = 1.0f / (q0 + q1 + q2);
			v_normal = (corner[0].normal * q0 + corner[1].normal * q1 + corner[2].normal * q2) * q;
			v_from_eye = (corner[0].from_eye * q0 + corner[1].from_eye * q1 + corner[2].from_eye * q2) * q;
			v_coords = (corner[0].coords * q0 + corner[1].coords * q1 + corner[2].coords * q2) * q;
			glsl::fleet_frag::main();
			colour[at] = vec3(o_color.r, o_color.g, o_color.b) + colour[at] * (1.0f - o_color.a);
			if (solid) {
				depth[at] = far;
				covered[at] = mark;
			}
		}
	}
}

// A vertex's five words as the console unpacks them for fleet.vert: two of four signed 16-bit numbers as -1
// to 1, twice, and four signed bytes as -1 to 1, each component after the first in the bits above it.
static FleetCorner fleet_corner(const uint32_t words[FLEET_VERTEX_WORDS])
{
	using namespace glsl::fleet_vert;
	a_place = vec4((float)(int16_t)(words[0] & 0xFFFFu) / 32767.0f, (float)(int16_t)(words[0] >> 16) / 32767.0f,
		(float)(int16_t)(words[1] & 0xFFFFu) / 32767.0f, (float)(int16_t)(words[1] >> 16) / 32767.0f);
	a_coords = vec4((float)(int16_t)(words[2] & 0xFFFFu) / 32767.0f, (float)(int16_t)(words[2] >> 16) / 32767.0f,
		(float)(int16_t)(words[3] & 0xFFFFu) / 32767.0f, (float)(int16_t)(words[3] >> 16) / 32767.0f);
	a_normal = vec4((float)(int8_t)(words[4] & 0xFFu) / 127.0f, (float)(int8_t)((words[4] >> 8) & 0xFFu) / 127.0f,
		(float)(int8_t)((words[4] >> 16) & 0xFFu) / 127.0f, (float)(int8_t)(words[4] >> 24) / 127.0f);
	glsl::fleet_vert::main();
	FleetCorner corner;
	corner.clip = glsl::gl_Position;
	corner.normal = v_normal;
	corner.from_eye = v_from_eye;
	corner.coords = v_coords;
	return corner;
}

// Draws triangles of corners, each cut at the near plane, a band of rows to a thread, with a picture and its
// marks at the level of each that the vehicle's distance calls for.
static void fill_fleet_triangles(const std::vector<FleetCorner> &corners, const std::vector<uint32_t> &indices,
	const float light[FLEET_PIXEL_CONSTANTS], const std::vector<Level> &picture, const std::vector<Level> &marks,
	float level, bool solid, uint8_t mark, std::vector<vec3> &colour, std::vector<float> &depth,
	std::vector<uint8_t> &covered)
{
	const int32_t bands = 24;
#pragma omp parallel for schedule(dynamic, 1)
	for (int32_t band = 0; band < bands; band++) {
		static_assert(sizeof glsl::fleet_frag::pc == sizeof(float) * FLEET_PIXEL_CONSTANTS, "fleet.frag's constants");
		memcpy(&glsl::fleet_frag::pc, light, sizeof glsl::fleet_frag::pc);
		glsl::fleet_frag::u_picture.levels = &picture;
		glsl::fleet_frag::u_picture.channels = 4;
		glsl::fleet_frag::u_picture.wraps = false;
		glsl::fleet_frag::u_picture.level = level;
		glsl::fleet_frag::u_marks.levels = &marks;
		glsl::fleet_frag::u_marks.channels = 4;
		glsl::fleet_frag::u_marks.wraps = false;
		// The marks are half the picture's size a side.
		glsl::fleet_frag::u_marks.level = level - 1.0f;
		const uint32_t row_from = (uint32_t)band * HEIGHT / (uint32_t)bands;
		const uint32_t row_to = ((uint32_t)band + 1) * HEIGHT / (uint32_t)bands;
		for (size_t i = 0; i + 2 < indices.size(); i += 3) {
			const FleetCorner *const triangle[3] = {
				&corners[indices[i]], &corners[indices[i + 1]], &corners[indices[i + 2]] };
			FleetCorner kept[4];
			int count = 0;
			for (int k = 0; k < 3; k++) {
				const FleetCorner &a = *triangle[k];
				const FleetCorner &b = *triangle[(k + 1) % 3];
				if (a.clip.z >= 0.0f)
					kept[count++] = a;
				if ((a.clip.z >= 0.0f) != (b.clip.z >= 0.0f))
					kept[count++] = between(a, b, a.clip.z / (a.clip.z - b.clip.z));
			}
			for (int k = 1; k + 1 < count; k++) {
				const FleetCorner fan[3] = { kept[0], kept[k], kept[k + 1] };
				fill_fleet(fan, row_from, row_to, solid, mark, colour, depth, covered);
			}
		}
	}
}

// Where a vertex of a vehicle is from the camera, worked out apart from src/fleet.c's constants, in doubles:
// its place in the vehicle's axes, a turned wheel's taken about its wheel's middle, rolled and then steered,
// then along the vehicle's axes from its place on its road.
static void fleet_from_eye(const FleetGround &ground, const FleetModel &model, uint32_t part, bool turned,
	const FleetStand &stand, const float place_m[3], const double eye[3], double from_eye[3])
{
	double in_car[3] = { (double)place_m[0], (double)place_m[1], (double)place_m[2] };
	if (turned && part != FLEET_BODY) {
		const float *const middle = model.parts[part].middle;
		const double from[3] = { in_car[0] - (double)middle[0], in_car[1] - (double)middle[1],
			in_car[2] - (double)middle[2] };
		const double spin = (double)stand.rolled / (double)model.wheel_radius;
		// To the right over 0: the front of a front wheel then goes right, which is against the vehicle's x.
		const double steer = part == FLEET_WHEELS_REAR ? 0.0 : (double)stand.steer;
		// Rolling forwards, the top of the wheel goes forwards.
		const double up = from[1] * cos(spin) - from[2] * sin(spin);
		const double ahead = from[1] * sin(spin) + from[2] * cos(spin);
		in_car[0] = from[0] * cos(steer) - ahead * sin(steer) + (double)middle[0];
		in_car[1] = up + (double)middle[1];
		in_car[2] = ahead * cos(steer) + from[0] * sin(steer) + (double)middle[2];
	}
	double towards[3];
	float left[3];
	float up[3];
	float ahead[3];
	fleet_axes(&ground, &stand, towards, left, up, ahead);
	const double lift = 1.0 + (double)stand.height / ground.radius_m;
	for (int axis = 0; axis < 3; axis++)
		from_eye[axis] = towards[axis] * lift - eye[axis] + ((double)left[axis] * in_car[0] +
			(double)up[axis] * in_car[1] + (double)ahead[axis] * in_car[2]) / ground.radius_m;
}

static FleetDrawn draw_fleet(const Fleet &fleet, const std::vector<std::vector<Level>> &pictures,
	const FleetGround &ground, const std::vector<FleetPlaced> &placed, const std::vector<WalkerPlaced> &walkers,
	const Camera &camera, Vec3 sun, std::vector<vec3> &colour, std::vector<float> &depth)
{
	FleetDrawn drawn = { 0.0, 0, 0, 0.0, 0.0, 0.0, 0.0f, 0.0, 0, 0 };
	const float to_sun[3] = { sun.x, sun.y, sun.z };
	const float no_paint[3] = { 0.93f, 0.93f, 0.92f };
	std::vector<uint8_t> covered(colour.size(), 0);
	const float *const m = camera.ground_projection.m;
	const auto set_part = [&](const FleetPlaced &one, uint32_t part, bool turned) {
		using namespace glsl::fleet_vert;
		float constants[FLEET_VERTEX_CONSTANTS];
		fleet_part_constants(&ground, &fleet.models[one.model], part, &one.stand, turned, camera.eye_exact, constants);
		static_assert(sizeof pc == sizeof camera.ground_projection.m + sizeof constants, "fleet.vert's constants");
		memcpy(&pc, camera.ground_projection.m, sizeof camera.ground_projection.m);
		memcpy((char *)&pc + sizeof camera.ground_projection.m, constants, sizeof constants);
	};

	// The shadows, each a sheet with its vehicle's body's constants.
	for (const FleetPlaced &one : placed) {
		const FleetModel &model = fleet.models[one.model];
		static uint32_t words[FLEET_SHADOW_VERTICES][FLEET_VERTEX_WORDS];
		static uint16_t sheet[FLEET_SHADOW_INDICES];
		fleet_shadow(&model, words, sheet);
		set_part(one, FLEET_BODY, false);
		std::vector<FleetCorner> corners(FLEET_SHADOW_VERTICES);
		for (uint32_t i = 0; i < FLEET_SHADOW_VERTICES; i++)
			corners[i] = fleet_corner(words[i]);
		const std::vector<uint32_t> indices(sheet, sheet + FLEET_SHADOW_INDICES);
		double towards[3];
		fleet_towards(&ground, one.stand.east, one.stand.north, towards);
		float light[FLEET_PIXEL_CONSTANTS];
		fleet_pixel_constants(towards, to_sun, no_paint, 1.0f, false, true, light);
		fill_fleet_triangles(corners, indices, light, pictures[model.parts[FLEET_BODY].picture],
			pictures[model.parts[FLEET_BODY].marks], 0.0f, false, 0, colour, depth, covered);
	}

	for (size_t v = 0; v < placed.size(); v++) {
		const FleetPlaced &one = placed[v];
		const FleetModel &model = fleet.models[one.model];
		double towards[3];
		fleet_towards(&ground, one.stand.east, one.stand.north, towards);
		float paint[3];
		if (model.painted)
			traffic_colour(one.colour, paint);
		else
			memcpy(paint, no_paint, sizeof paint);
		float light[FLEET_PIXEL_CONSTANTS];
		fleet_pixel_constants(towards, to_sun, paint, 1.0f, one.braking, false, light);
		// How far it is, for whether its wheels are turned, as the console decides it, and for which level of
		// its pictures a pixel is about a texel of: a picture is laid over a vehicle a centimetre or so a texel.
		const double lift = 1.0 + (double)one.stand.height / ground.radius_m;
		double away = 0.0;
		for (int axis = 0; axis < 3; axis++) {
			const double step = towards[axis] * lift - camera.eye_exact[axis];
			away += step * step;
		}
		const double away_m = sqrt(away) * ground.radius_m;
		const bool near = away_m < 90.0;
		const double pixel_m = away_m * 2.0 * (double)camera.tan_half_fov_y / (double)HEIGHT;
		for (uint32_t p = 0; p < FLEET_PARTS; p++) {
			const FleetPart &part = model.parts[p];
			if (part.index_count == 0)
				continue;
			const bool turned = near && p != FLEET_BODY;
			set_part(one, p, turned);
			const std::vector<Level> &picture = pictures[part.picture];
			const double texel_m = (double)model.length_m * (p == FLEET_BODY ? 1.2 : 0.3) / (double)picture[0].width;
			const float level = glsl::clamp((float)std::log2(pixel_m / texel_m), 0.0f, (float)(picture.size() - 1));
			// The part's vertices, each once, in the order its triangles first name them.
			std::vector<int32_t> made(model.vertex_count, -1);
			std::vector<FleetCorner> corners;
			std::vector<uint32_t> indices(part.index_count);
			for (uint32_t i = 0; i < part.index_count; i++) {
				const uint32_t index = fleet_index(&fleet, part.first_index + i);
				if (made[index] < 0) {
					made[index] = (int32_t)corners.size();
					uint32_t words[FLEET_VERTEX_WORDS];
					for (uint32_t word = 0; word < FLEET_VERTEX_WORDS; word++)
						words[word] = fleet_word(&fleet, model.first_vertex + index, word);
					corners.push_back(fleet_corner(words));

					float place_m[3];
					float normal[3];
					float coords[2];
					fleet_vertex_place(&model, words, place_m, normal, coords);
					double from_eye[3];
					fleet_from_eye(ground, model, p, turned, one.stand, place_m, camera.eye_exact, from_eye);
					const double clip_x = m[0] * from_eye[0] + m[4] * from_eye[1] + m[8] * from_eye[2] + m[12];
					const double clip_y = m[1] * from_eye[0] + m[5] * from_eye[1] + m[9] * from_eye[2] + m[13];
					const double clip_w = m[3] * from_eye[0] + m[7] * from_eye[1] + m[11] * from_eye[2] + m[15];
					if (clip_w > 0.0 && std::fabs(clip_x) <= clip_w && std::fabs(clip_y) <= clip_w) {
						const vec4 &clip = corners.back().clip;
						const double across = ((double)clip.x / (double)clip.w - clip_x / clip_w) * 0.5 * (double)WIDTH;
						const double down = ((double)clip.y / (double)clip.w - clip_y / clip_w) * 0.5 * (double)HEIGHT;
						const double off = sqrt(across * across + down * down);
						if (!(off <= drawn.worst_pixels))
							drawn.worst_pixels = off == off ? off : 1e9;
						drawn.in_frame++;
					}
				}
				indices[i] = (uint32_t)made[index];
			}
			fill_fleet_triangles(corners, indices, light, picture, pictures[part.marks], level, true, (uint8_t)(v + 1),
				colour, depth, covered);
		}
	}

	// The people on foot, as the console draws them: the dark under each, then the pose their stride has come
	// to, in their own colours and at their own height.
	const FleetWalker &walker = fleet.walker;
	for (size_t w = 0; w < walkers.size() && walker.pose_count > 0; w++) {
		const WalkerPlaced &one = walkers[w];
		FleetLook look;
		fleet_walker_look(one.look, &look);
		{
			using namespace glsl::fleet_vert;
			float constants[FLEET_VERTEX_CONSTANTS];
			fleet_walker_constants(&ground, &walker, &one.stand, look.scale, camera.eye_exact, constants);
			memcpy(&pc, camera.ground_projection.m, sizeof camera.ground_projection.m);
			memcpy((char *)&pc + sizeof camera.ground_projection.m, constants, sizeof constants);
		}
		double towards[3];
		fleet_towards(&ground, one.stand.east, one.stand.north, towards);
		float light[FLEET_PIXEL_CONSTANTS];
		const std::vector<Level> &picture = pictures[walker.picture];
		{
			static uint32_t words[FLEET_SHADOW_VERTICES][FLEET_VERTEX_WORDS];
			static uint16_t sheet[FLEET_SHADOW_INDICES];
			fleet_walker_shadow(&walker, words, sheet);
			std::vector<FleetCorner> corners(FLEET_SHADOW_VERTICES);
			for (uint32_t i = 0; i < FLEET_SHADOW_VERTICES; i++)
				corners[i] = fleet_corner(words[i]);
			const std::vector<uint32_t> indices(sheet, sheet + FLEET_SHADOW_INDICES);
			fleet_walker_pixel_constants(towards, to_sun, &look, 1.0f, true, light);
			fill_fleet_triangles(corners, indices, light, picture, pictures[walker.marks], 0.0f, false, 0, colour, depth,
				covered);
		}
		fleet_walker_pixel_constants(towards, to_sun, &look, 1.0f, false, light);
		const double lift = 1.0 + (double)one.stand.height / ground.radius_m;
		double away = 0.0;
		for (int axis = 0; axis < 3; axis++) {
			const double step = towards[axis] * lift - camera.eye_exact[axis];
			away += step * step;
		}
		// The picture is laid over somebody at a third of a centimetre a texel or so.
		const double pixel_m = sqrt(away) * ground.radius_m * 2.0 * (double)camera.tan_half_fov_y / (double)HEIGHT;
		const double texel_m = (double)walker.height_m * 1.0 / (double)picture[0].width;
		const float level = glsl::clamp((float)std::log2(pixel_m / texel_m), 0.0f, (float)(picture.size() - 1));
		const uint32_t pose = fleet_walker_pose(&walker, one.stride);
		std::vector<FleetCorner> corners(walker.vertex_count);
		for (uint32_t i = 0; i < walker.vertex_count; i++) {
			uint32_t words[FLEET_VERTEX_WORDS];
			for (uint32_t word = 0; word < FLEET_VERTEX_WORDS; word++)
				words[word] = fleet_word(&fleet, walker.first_vertex[pose] + i, word);
			corners[i] = fleet_corner(words);

			// Where the vertex is, worked out apart: its place in metres, as much larger as the walker is, along
			// the axes of somebody who stands upright where they are and faces the way they walk.
			float place_m[3];
			float normal[3];
			float coords[2];
			fleet_walker_place(&walker, words, place_m, normal, coords);
			for (int axis = 0; axis < 3; axis++)
				place_m[axis] *= look.scale;
			FleetStand upright = {};
			upright.east = one.stand.east;
			upright.north = one.stand.north;
			upright.height = one.stand.height;
			upright.heading = one.stand.heading;
			double from_eye[3];
			fleet_from_eye(ground, fleet.models[0], FLEET_BODY, false, upright, place_m, camera.eye_exact, from_eye);
			const double clip_x = m[0] * from_eye[0] + m[4] * from_eye[1] + m[8] * from_eye[2] + m[12];
			const double clip_y = m[1] * from_eye[0] + m[5] * from_eye[1] + m[9] * from_eye[2] + m[13];
			const double clip_w = m[3] * from_eye[0] + m[7] * from_eye[1] + m[11] * from_eye[2] + m[15];
			if (clip_w > 0.0 && std::fabs(clip_x) <= clip_w && std::fabs(clip_y) <= clip_w) {
				const vec4 &clip = corners[i].clip;
				const double across = ((double)clip.x / (double)clip.w - clip_x / clip_w) * 0.5 * (double)WIDTH;
				const double down = ((double)clip.y / (double)clip.w - clip_y / clip_w) * 0.5 * (double)HEIGHT;
				const double off = sqrt(across * across + down * down);
				if (!(off <= drawn.walker_worst))
					drawn.walker_worst = off == off ? off : 1e9;
				drawn.walker_in_frame++;
			}
		}
		std::vector<uint32_t> indices(walker.index_count);
		for (uint32_t i = 0; i < walker.index_count; i++)
			indices[i] = fleet_index(&fleet, walker.first_index + i);
		fill_fleet_triangles(corners, indices, light, picture, pictures[walker.marks], level, true, (uint8_t)(100 + w),
			colour, depth, covered);
	}
	for (size_t at = 0; at < covered.size(); at++) {
		if (!covered[at])
			continue;
		const vec3 &pixel = colour[at];
		if (covered[at] >= 100) {
			drawn.walker_pixels++;
			continue;
		}
		drawn.brightest = std::fmax(drawn.brightest, std::fmax(pixel.r, std::fmax(pixel.g, pixel.b)));
		if (covered[at] != 1)
			continue;
		drawn.pixels++;
		drawn.red += pixel.r;
		drawn.green += pixel.g;
		drawn.blue += pixel.b;
	}
	return drawn;
}

struct FleetView {
	const char *name;
	// Which way the camera looks along the ground, degrees clockwise from north; how far from straight down;
	// from how many metres; and the place it looks at, metres east and north of the street's middle.
	float about;
	float tilt;
	float metres;
	float east;
	float north;
	float hours;
	// Whether the sun is up, so that paint shows as it is; whether it is night, with the lamps lit; and whether
	// it is a view of the people on foot, which need show no vehicle.
	bool by_day;
	bool lamps;
	bool people;
};

// A frame of a street of the traffic's vehicles on level ground under an empty sky, both the colours
// fleet.frag has them mirror. They keep left: those that go north are to the west of the street's middle. The
// first is a red hatchback, by which a frame's paint is judged.
static FleetDrawn draw_fleet_frame(const Fleet &fleet, const std::vector<std::vector<Level>> &pictures,
	const FleetView &view, const char *path)
{
	const double pi = 3.14159265358979323846;
	const double lat = -33.9 * pi / 180.0;
	const double lon = 18.4 * pi / 180.0;
	const double radius_m = 6378137.0;
	FleetGround ground = {};
	const double middle[3] = { cos(lat) * sin(lon), sin(lat), cos(lat) * cos(lon) };
	const double east[3] = { cos(lon), 0.0, -sin(lon) };
	const double north[3] = { -sin(lat) * sin(lon), cos(lat), -sin(lat) * cos(lon) };
	for (int axis = 0; axis < 3; axis++) {
		ground.middle[axis] = middle[axis];
		ground.east[axis] = east[axis] / radius_m;
		ground.north[axis] = north[axis] / radius_m;
	}
	ground.radius_m = radius_m;

	const float back = (float)pi;
	const auto stand = [](float at_east, float at_north, float heading, float steer, float rolled) {
		FleetStand one = {};
		one.east = at_east;
		one.north = at_north;
		one.height = CAR_GROUND_M;
		one.heading = heading;
		one.steer = steer;
		one.rolled = rolled;
		return one;
	};
	// The models as tools/fleet.c has them: a hatchback, an SUV, a box van, a box truck and a coach.
	const std::vector<FleetPlaced> placed = {
		{ 0, 8, stand(-1.8f, 0.0f, 0.0f, 0.0f, 0.3f), false },
		{ 1, 9, stand(-1.8f, 8.5f, 0.0f, 0.25f, 1.1f), false },
		{ 0, 0, stand(1.8f, 4.5f, back, 0.0f, 0.7f), true },
		{ 2, 1, stand(1.9f, -5.5f, back, 0.0f, 0.2f), false },
		{ 3, 0, stand(-1.9f, -11.0f, 0.0f, 0.0f, 0.5f), false },
		{ 4, 0, stand(2.0f, 19.0f, back, 0.0f, 0.9f), false },
		{ 1, 5, stand(-1.8f, 19.0f, 0.0f, 0.0f, 1.9f), true },
		{ 0, 7, stand(-1.8f, 28.0f, 0.0f, -0.2f, 2.4f), false },
		{ 2, 10, stand(-1.9f, 37.0f, 0.0f, 0.0f, 0.1f), false },
		{ 1, 2, stand(1.8f, 34.0f, back, 0.0f, 1.3f), false },
		{ 0, 11, stand(5.6f, 1.0f, back, 0.0f, 0.0f), false },
	};
	// And people on the footpaths either side, some toward the camera and some away, one crossing.
	const auto on_foot = [](float at_east, float at_north, float heading) {
		FleetStand one = {};
		one.east = at_east;
		one.north = at_north;
		one.height = CAR_GROUND_M;
		one.heading = heading;
		return one;
	};
	const std::vector<WalkerPlaced> walkers = {
		{ 3, 0.00f, on_foot(-5.6f, 2.0f, 0.0f) },
		{ 17, 0.21f, on_foot(-6.3f, 4.2f, back) },
		{ 42, 0.47f, on_foot(-5.4f, 7.5f, 0.0f) },
		{ 77, 0.63f, on_foot(-6.0f, 11.0f, 0.0f) },
		{ 101, 0.85f, on_foot(-5.7f, -3.0f, back) },
		{ 128, 0.33f, on_foot(-6.4f, -6.5f, 0.0f) },
		{ 150, 0.10f, on_foot(8.2f, 3.0f, back) },
		{ 173, 0.55f, on_foot(8.8f, 9.0f, 0.0f) },
		{ 199, 0.75f, on_foot(8.0f, 15.0f, back) },
		{ 222, 0.92f, on_foot(-5.8f, 16.0f, 0.4f) },
		{ 9, 0.40f, on_foot(-4.6f, 21.0f, 1.57f) },
	};

	Camera camera = {};
	camera.lat = lat + (double)view.north / radius_m;
	camera.lon = lon + (double)view.east / (radius_m * cos(lat));
	camera.heading = view.about * APP_DEGREES;
	camera.tilt = view.tilt * APP_DEGREES;
	camera.altitude = (float)((double)view.metres / radius_m);
	camera.ground = (float)(((double)CAR_GROUND_M + 0.9) / radius_m);
	camera.under = (float)((double)CAR_GROUND_M / radius_m);
	camera_update(&camera, (float)WIDTH / (float)HEIGHT);
	const time_t utc = (time_t)(1797940800.0 + (double)view.hours * 3600.0);
	const Vec3 sun = sun_direction(utc);
	const float to_sun[3] = { sun.x, sun.y, sun.z };
	const float white[3] = { 1.0f, 1.0f, 1.0f };
	float light[FLEET_PIXEL_CONSTANTS];
	fleet_pixel_constants(middle, to_sun, white, 1.0f, false, false, light);

	std::vector<vec3> colour((size_t)WIDTH * HEIGHT);
	std::vector<float> depth((size_t)WIDTH * HEIGHT, 2.0f);
	const vec3 up = vec3((float)middle[0], (float)middle[1], (float)middle[2]);
	const vec3 high = vec3(light[8], light[9], light[10]);
	const vec3 low = vec3(light[12], light[13], light[14]);
	const vec3 floor = vec3(light[16], light[17], light[18]);
	for (uint32_t y = 0; y < HEIGHT; y++) {
		for (uint32_t x = 0; x < WIDTH; x++) {
			const float cx = ((float)x + 0.5f) / (float)WIDTH * 2.0f - 1.0f;
			const float cy = 1.0f - ((float)y + 0.5f) / (float)HEIGHT * 2.0f;
			const vec3 ray = glsl::normalize(to_glsl(camera.forward) +
				to_glsl(camera.right) * (camera.tan_half_fov_x * cx) + to_glsl(camera.up) * (camera.tan_half_fov_y * cy));
			const float lift = glsl::dot(ray, up);
			colour[(size_t)y * WIDTH + x] = lift < 0.0f ? floor : glsl::mix(low, high, glsl::clamp(lift, 0.0f, 1.0f));
		}
	}
	const FleetDrawn drawn = draw_fleet(fleet, pictures, ground, placed, walkers, camera, sun, colour, depth);

	std::vector<uint8_t> frame((size_t)WIDTH * HEIGHT * 3);
	for (size_t at = 0; at < colour.size(); at++) {
		frame[at * 3 + 0] = (uint8_t)(glsl::clamp(colour[at].r, 0.0f, 1.0f) * 255.0f + 0.5f);
		frame[at * 3 + 1] = (uint8_t)(glsl::clamp(colour[at].g, 0.0f, 1.0f) * 255.0f + 0.5f);
		frame[at * 3 + 2] = (uint8_t)(glsl::clamp(colour[at].b, 0.0f, 1.0f) * 255.0f + 0.5f);
	}
	FILE *const file = fopen(path, "wb");
	if (!file || !stbi_write_jpg_to_func(write_bytes, file, (int)WIDTH, (int)HEIGHT, 3, frame.data(), 90)) {
		fprintf(stderr, "preview: couldn't write %s\n", path);
		exit(1);
	}
	fclose(file);
	const double pixels = drawn.pixels > 0 ? (double)drawn.pixels : 1.0;
	printf("%s: %s: the red hatchback covers %u pixels, its colour %.2f %.2f %.2f on average; the brightest pixel "
		"of any vehicle is %.2f; %u of their vertices are in the frame, the worst %.3f pixels from its place; of "
		"the people on foot %u vertices, the worst %.3f pixels from its place, and they cover %u pixels\n", path,
		view.name, (unsigned)drawn.pixels, drawn.red / pixels, drawn.green / pixels, drawn.blue / pixels,
		(double)drawn.brightest, (unsigned)drawn.in_frame, drawn.worst_pixels, (unsigned)drawn.walker_in_frame,
		drawn.walker_worst, (unsigned)drawn.walker_pixels);
	return drawn;
}

// The aircraft as models (src/hangar.h), drawn as the console draws them (src/hangar_draw.c): the furthest
// first, each a sheet that puts the depth behind it at the far end of its slice and then its triangles through
// fleet.vert and fleet.frag, with the constants src/hangar.c makes.
static std::vector<Level> hangar_levels(const Hangar &hangar, uint32_t index)
{
	const HangarPicture &picture = hangar.pictures[index];
	std::vector<Level> levels(picture.levels);
	uint32_t word = picture.first_word;
	for (uint32_t l = 0; l < picture.levels; l++) {
		Level &level = levels[l];
		level.width = picture.width >> l;
		level.height = picture.height >> l;
		level.texels.resize((size_t)level.width * level.height * 4);
		for (uint32_t block_y = 0; block_y < level.height / 4; block_y++) {
			for (uint32_t block_x = 0; block_x < level.width / 4; block_x++) {
				uint16_t block[4];
				for (int k = 0; k < 4; k++)
					block[k] = (uint16_t)hangar_picture_word(&hangar, word++);
				for (uint32_t y = 0; y < 4; y++) {
					for (uint32_t x = 0; x < 4; x++) {
						const uint32_t rgb = image_dxt1_pixel(block, x, y);
						uint8_t *const to =
							&level.texels[(((size_t)block_y * 4 + y) * level.width + block_x * 4 + x) * 4];
						to[0] = (uint8_t)(rgb >> 16);
						to[1] = (uint8_t)(rgb >> 8);
						to[2] = (uint8_t)rgb;
						to[3] = 255;
					}
				}
			}
		}
	}
	return levels;
}

// One of a frame: which model, how it stands, and where it is from the Earth's centre, for its light.
struct HangarPlaced {
	HangarKind model;
	HangarStand stand;
	float place[3];
};

// What came of drawing them: how far, in pixels, the worst of their vertices in the frame is from where its
// aircraft's place and axes have it, worked out another way; how many vertices were in the frame; the fewest
// pixels any one of them covers; and how light the pixels they cover are on average.
struct HangarDrawn {
	double worst_pixels = 0.0;
	uint32_t in_frame = 0;
	uint32_t fewest_pixels = 0;
	uint32_t pixels = 0;
	double light = 0.0;
};

static HangarDrawn draw_hangar(const Hangar &hangar, const std::vector<std::vector<Level>> &pictures,
	const std::vector<HangarPlaced> &placed, const Camera &camera, Vec3 sun, std::vector<vec3> &colour,
	std::vector<float> &depth)
{
	HangarDrawn drawn;
	const float to_sun[3] = { sun.x, sun.y, sun.z };
	std::vector<uint8_t> covered(colour.size(), 0);
	for (size_t k = 0; k < placed.size(); k++) {
		const HangarPlaced &one = placed[k];
		const HangarModel &model = hangar.models[one.model];
		float nearest = 0.0f;
		float furthest = 1.0f;
		hangar_slice((uint32_t)k, (uint32_t)placed.size(), &nearest, &furthest);
		float matrix[HANGAR_MATRIX_FLOATS];
		float constants[HANGAR_VERTEX_CONSTANTS];
		float sheet[HANGAR_VERTEX_CONSTANTS];
		hangar_constants(&model, &one.stand, &camera, (float)WIDTH / (float)HEIGHT, nearest, furthest, matrix, constants);
		hangar_cover(&model, &one.stand, &camera, sheet);
		static_assert(sizeof glsl::fleet_vert::pc == sizeof matrix + sizeof constants, "fleet.vert's constants");
		memcpy(&glsl::fleet_vert::pc, matrix, sizeof matrix);

		// The sheet: four corners at 1 and -1 across and up, square to the way the camera looks, so one depth
		// over a box of the frame. Nothing is tested and no colour is drawn.
		memcpy((char *)&glsl::fleet_vert::pc + sizeof matrix, sheet, sizeof sheet);
		float box[4] = { 1e9f, 1e9f, -1e9f, -1e9f };
		float sheet_depth = 0.0f;
		for (uint32_t corner = 0; corner < 4; corner++) {
			const uint32_t across = corner & 1 ? 32767u : (uint32_t)(uint16_t)-32767;
			const uint32_t upward = corner & 2 ? 32767u : (uint32_t)(uint16_t)-32767;
			const uint32_t words[FLEET_VERTEX_WORDS] = { across | upward << 16, 0, 0, 0, 127u << 8 };
			const FleetCorner at = fleet_corner(words);
			const float x = (at.clip.x / at.clip.w * 0.5f + 0.5f) * (float)WIDTH;
			const float y = (0.5f - at.clip.y / at.clip.w * 0.5f) * (float)HEIGHT;
			box[0] = std::fmin(box[0], x);
			box[1] = std::fmin(box[1], y);
			box[2] = std::fmax(box[2], x);
			box[3] = std::fmax(box[3], y);
			sheet_depth = std::fmax(sheet_depth, at.clip.z / at.clip.w);
		}
		const uint32_t x_from = (uint32_t)glsl::clamp(std::floor(box[0]), 0.0f, (float)WIDTH);
		const uint32_t x_to = (uint32_t)glsl::clamp(std::ceil(box[2]), 0.0f, (float)WIDTH);
		const uint32_t y_from = (uint32_t)glsl::clamp(std::floor(box[1]), 0.0f, (float)HEIGHT);
		const uint32_t y_to = (uint32_t)glsl::clamp(std::ceil(box[3]), 0.0f, (float)HEIGHT);
		for (uint32_t row = y_from; row < y_to; row++)
			for (uint32_t column = x_from; column < x_to; column++)
				depth[(size_t)row * WIDTH + column] = sheet_depth;

		// The model.
		memcpy((char *)&glsl::fleet_vert::pc + sizeof matrix, constants, sizeof constants);
		float light[FLEET_PIXEL_CONSTANTS];
		hangar_pixel_constants(one.place, to_sun, 1.0f, light);
		std::vector<FleetCorner> corners(model.vertex_count);
		for (uint32_t i = 0; i < model.vertex_count; i++) {
			uint32_t words[HANGAR_VERTEX_WORDS];
			for (uint32_t word = 0; word < HANGAR_VERTEX_WORDS; word++)
				words[word] = hangar_word(&hangar, model.first_vertex + i, word);
			corners[i] = fleet_corner(words);
			float place_m[3];
			float normal[3];
			hangar_vertex_place(&model, words, place_m, normal);
			double from_eye[3];
			for (int axis = 0; axis < 3; axis++)
				from_eye[axis] = (double)one.stand.from_eye[axis] + ((double)one.stand.left[axis] * (double)place_m[0] +
					(double)one.stand.up[axis] * (double)place_m[1] + (double)one.stand.nose[axis] * (double)place_m[2]) *
					(double)one.stand.scale / EARTH_RADIUS_M;
			double x = 0.0;
			double y = 0.0;
			const vec4 clip = corners[i].clip;
			if (!frame_place(camera, from_eye, &x, &y) || clip.w <= 0.0f || x < 0.0 || x >= (double)WIDTH || y < 0.0 ||
				y >= (double)HEIGHT)
				continue;
			drawn.in_frame++;
			const double shader_x = ((double)(clip.x / clip.w) * 0.5 + 0.5) * (double)WIDTH;
			const double shader_y = (0.5 - (double)(clip.y / clip.w) * 0.5) * (double)HEIGHT;
			drawn.worst_pixels = std::max(drawn.worst_pixels, std::hypot(shader_x - x, shader_y - y));
		}
		std::vector<uint32_t> indices(model.index_count);
		for (uint32_t i = 0; i < model.index_count; i++)
			indices[i] = hangar_index(&hangar, model.first_index + i);
		// Which level of its picture: a picture is laid about a model twice its length or so.
		const double pixel_m = (double)one.stand.away * EARTH_RADIUS_M * 2.0 * (double)camera.tan_half_fov_y /
			(double)HEIGHT / (double)one.stand.scale;
		const std::vector<Level> &picture = pictures[model.picture];
		const double texel_m = (double)model.length_m * 2.0 / (double)picture[0].width;
		const float level = glsl::clamp((float)std::log2(pixel_m / texel_m), 0.0f, (float)(picture.size() - 1));
		fill_fleet_triangles(corners, indices, light, picture, pictures[model.marks], level, true, (uint8_t)(k + 1),
			colour, depth, covered);
	}
	std::vector<uint32_t> each(placed.size() + 1, 0);
	for (size_t at = 0; at < covered.size(); at++) {
		if (covered[at] == 0)
			continue;
		each[covered[at]]++;
		drawn.pixels++;
		drawn.light += (double)(colour[at].r * 0.3f + colour[at].g * 0.59f + colour[at].b * 0.11f);
	}
	drawn.fewest_pixels = placed.empty() ? 0 : 0xFFFFFFFFu;
	for (size_t k = 0; k < placed.size(); k++)
		drawn.fewest_pixels = std::min(drawn.fewest_pixels, each[k + 1]);
	drawn.light = drawn.pixels > 0 ? drawn.light / (double)drawn.pixels : 0.0;
	return drawn;
}

struct HangarView {
	const char *name;
	// Which of the frames' three kinds: the models each drawn a length of the frame's own choosing, in rows;
	// one alone; or a sky of made-up aircraft as the app chooses and sizes them.
	int kind;
	// For the rows: the first model and how many, and how many to a row. For one alone: which.
	uint32_t first;
	uint32_t count;
	uint32_t across;
	// How long each is drawn, metres, where the frame chooses; from how many metres the camera looks, how far
	// from straight down, and which way along the ground, degrees clockwise from north.
	float drawn_m;
	float metres;
	float tilt;
	float about;
	// Which way the aircraft go, degrees clockwise from the way the camera looks.
	float turned;
	float hours;
	bool by_day;
};

// A frame of the aircraft's models over the sea, under an empty sky, both the colours fleet.frag has them
// mirror.
static HangarDrawn draw_hangar_frame(const Hangar &hangar, const std::vector<std::vector<Level>> &pictures,
	const HangarView &view, const char *path, uint32_t *wanted)
{
	const double pi = 3.14159265358979323846;
	const double lat = 20.0 * pi / 180.0;
	const double lon = -30.0 * pi / 180.0;
	Camera camera = {};
	camera.lat = lat;
	camera.lon = lon;
	camera.heading = view.about * APP_DEGREES;
	camera.tilt = view.tilt * APP_DEGREES;
	camera.altitude = (float)((double)view.metres / EARTH_RADIUS_M);
	camera_update(&camera, (float)WIDTH / (float)HEIGHT);
	const time_t utc = (time_t)(1797940800.0 + (double)view.hours * 3600.0);
	const Vec3 sun = sun_direction(utc);
	const float to_sun[3] = { sun.x, sun.y, sun.z };
	const float seconds = 20.0f;

	// The aircraft: each a made-up one of a type its model is drawn for, about the place looked at.
	static const char *const types[HANGAR_MODELS] = { "A320", "B738", "B788", "A359", "A388", "B744", "AT76", "B350",
		"C208", "GLF6", "C172", "EC35", "F16" };
	static AircraftShown shown;
	memset(&shown, 0, sizeof shown);
	shown.base = 1800000000.0;
	std::vector<HangarPlaced> placed;
	const auto add = [&](uint32_t which, double east_m, double north_m, float altitude_m, float track, float roll,
		float climb_ms) {
		Aircraft *const one = &shown.list[shown.count];
		*one = Aircraft{};
		one->id = 0x500000u + shown.count;
		snprintf(one->type, sizeof one->type, "%s", types[which % HANGAR_MODELS]);
		one->lat = (float)(lat + north_m / EARTH_RADIUS_M);
		one->lon = (float)(lon + east_m / (EARTH_RADIUS_M * cos(lat)));
		one->altitude_m = altitude_m;
		one->speed_ms = 120.0f;
		one->track = track * APP_DEGREES;
		one->roll = roll * APP_DEGREES;
		one->climb_ms = climb_ms;
		one->seen = shown.base + (double)seconds;
		one->near = true;
		aircraft_fix(one, false, shown.base, shown.fix[shown.count]);
		shown.count++;
	};
	if (view.kind == 2) {
		// A sky as the app has it: every model's type, at the heights and ways of aircraft about an airport, in
		// rows across the view so that every one is in the frame.
		for (uint32_t i = 0; i < HANGAR_MODELS; i++) {
			const double across_m = ((double)(i % 5) - 2.0) * 1100.0 + ((double)(i / 5) - 1.0) * 260.0;
			const double along_m = (1.0 - (double)(i / 5)) * 900.0 + ((double)(i % 5) - 2.0) * 90.0;
			add(i, across_m, along_m, 250.0f + 65.0f * (float)i, 37.0f * (float)i,
				i % 4 == 1 ? 22.0f : i % 4 == 3 ? -18.0f : 0.0f, i % 3 == 0 ? 8.0f : i % 3 == 1 ? -5.0f : 0.0f);
		}
		static HangarChosen chosen[HANGAR_SHOWN_MAX];
		float within = 0.0f;
		const uint32_t count = hangar_choose(&hangar, &shown, &camera, seconds, (float)HEIGHT, chosen, &within);
		for (uint32_t k = 0; k < count; k++) {
			HangarPlaced one;
			one.model = chosen[k].model;
			one.stand = chosen[k].stand;
			aircraft_place(shown.fix[chosen[k].index], seconds, one.place);
			placed.push_back(one);
		}
		*wanted = 0;
		// Those of the sky whose middles are in the frame, by sums of this file's own.
		for (uint32_t i = 0; i < shown.count; i++) {
			float at[3];
			aircraft_place(shown.fix[i], seconds, at);
			const double from_eye[3] = { (double)at[0] - camera.eye_exact[0], (double)at[1] - camera.eye_exact[1],
				(double)at[2] - camera.eye_exact[2] };
			double x = 0.0;
			double y = 0.0;
			*wanted += frame_place(camera, from_eye, &x, &y) && x >= 0.0 && x < (double)WIDTH && y >= 0.0 &&
				y < (double)HEIGHT;
		}
	} else {
		const uint32_t rows = (view.count + view.across - 1) / view.across;
		for (uint32_t i = 0; i < view.count; i++) {
			const uint32_t which = view.first + i;
			const double column = (double)(i % view.across) - ((double)view.across - 1.0) * 0.5;
			const double row = ((double)rows - 1.0) * 0.5 - (double)(i / view.across);
			const double apart = (double)view.drawn_m * 1.45;
			// The view's own axes along the ground, so the rows lie across the frame whichever way it looks.
			const double about = (double)view.about * pi / 180.0;
			const double east_m = (column * cos(about) + row * 1.25 * sin(about)) * apart;
			const double north_m = (-column * sin(about) + row * 1.25 * cos(about)) * apart;
			add(which, east_m, north_m, 0.0f, view.about + view.turned,
				view.kind == 1 ? -14.0f : i % 5 == 2 ? 16.0f : 0.0f, 0.0f);
		}
		for (uint32_t i = 0; i < shown.count; i++) {
			HangarPlaced one;
			float length_m = 0.0f;
			one.model = hangar_model_for(&shown.list[i], &length_m);
			const HangarModel &model = hangar.models[one.model];
			hangar_stand(&model, &shown.list[i], shown.fix[i], seconds, &camera, length_m, (float)HEIGHT, &one.stand);
			if (view.drawn_m > 0.0f)
				one.stand.scale = view.drawn_m / model.length_m;
			aircraft_place(shown.fix[i], seconds, one.place);
			placed.push_back(one);
		}
		// The furthest first, as the console has them.
		std::sort(placed.begin(), placed.end(), [](const HangarPlaced &a, const HangarPlaced &b) {
			return a.stand.away > b.stand.away; });
		*wanted = view.count;
	}

	float light[FLEET_PIXEL_CONSTANTS];
	const float middle[3] = { (float)(cos(lat) * sin(lon)), (float)sin(lat), (float)(cos(lat) * cos(lon)) };
	hangar_pixel_constants(middle, to_sun, 1.0f, light);
	std::vector<vec3> colour((size_t)WIDTH * HEIGHT);
	std::vector<float> depth((size_t)WIDTH * HEIGHT, 2.0f);
	const vec3 up = vec3(middle[0], middle[1], middle[2]);
	const vec3 high = vec3(light[8], light[9], light[10]);
	const vec3 low = vec3(light[12], light[13], light[14]);
	// The sea, as dark a blue as the hour's sky leaves it.
	const vec3 sea = vec3(light[8] * 0.22f + 0.01f, light[9] * 0.30f + 0.015f, light[10] * 0.42f + 0.03f);
	for (uint32_t y = 0; y < HEIGHT; y++) {
		for (uint32_t x = 0; x < WIDTH; x++) {
			const float cx = ((float)x + 0.5f) / (float)WIDTH * 2.0f - 1.0f;
			const float cy = 1.0f - ((float)y + 0.5f) / (float)HEIGHT * 2.0f;
			const vec3 ray = glsl::normalize(to_glsl(camera.forward) +
				to_glsl(camera.right) * (camera.tan_half_fov_x * cx) + to_glsl(camera.up) * (camera.tan_half_fov_y * cy));
			const float lift = glsl::dot(ray, up);
			colour[(size_t)y * WIDTH + x] = lift < 0.0f ? sea : glsl::mix(low, high, glsl::clamp(lift, 0.0f, 1.0f));
		}
	}
	const HangarDrawn drawn = draw_hangar(hangar, pictures, placed, camera, sun, colour, depth);

	std::vector<uint8_t> frame((size_t)WIDTH * HEIGHT * 3);
	for (size_t at = 0; at < colour.size(); at++) {
		frame[at * 3 + 0] = (uint8_t)(glsl::clamp(colour[at].r, 0.0f, 1.0f) * 255.0f + 0.5f);
		frame[at * 3 + 1] = (uint8_t)(glsl::clamp(colour[at].g, 0.0f, 1.0f) * 255.0f + 0.5f);
		frame[at * 3 + 2] = (uint8_t)(glsl::clamp(colour[at].b, 0.0f, 1.0f) * 255.0f + 0.5f);
	}
	FILE *const file = fopen(path, "wb");
	if (!file || !stbi_write_jpg_to_func(write_bytes, file, (int)WIDTH, (int)HEIGHT, 3, frame.data(), 90)) {
		fprintf(stderr, "preview: couldn't write %s\n", path);
		exit(1);
	}
	fclose(file);
	printf("%s: %s: %u aircraft drawn as models of %u wanted, the one that covers the fewest pixels %u, all of them "
		"%u, as light as %.3f on average; %u of their vertices are in the frame, the worst %.3f pixels from its "
		"place\n", path, view.name, (unsigned)placed.size(), (unsigned)*wanted, (unsigned)drawn.fewest_pixels,
		(unsigned)drawn.pixels, drawn.light, (unsigned)drawn.in_frame, drawn.worst_pixels);
	*wanted = *wanted == (uint32_t)placed.size() ? 1 : 0;
	return drawn;
}

// Draws a view into a file. With `land`, a view of the land has the ground as the app draws it, standing at the
// land's heights, the camera on it, and `ground` says what came of that; `on_land` is then the buildings
// it shows, made on that land.
static CityDrawn draw(const Scene &scene, const View &view, const char *path, Land *land = nullptr,
	const City *on_land = nullptr, GroundDrawn *ground = nullptr, BordersDrawn *borders = nullptr)
{
	Camera camera = camera_for(view);
	camera_update(&camera, (float)WIDTH / (float)HEIGHT);
	const bool stands = view.terrain && land;
	std::vector<TileSeen> seen;
	if (stands)
		seen = ground_for(*land, camera, nullptr);
	const time_t utc = (time_t)(1797940800.0 + (double)view.hours * 3600.0);
	const Vec3 sun = sun_direction(utc);
	CloudsLayer layer;
	clouds_layer(camera.height, &layer);
	if (scene.cast)
		layer.face = (float)CLOUDCAST_FACE_SIZE;
	float cloud_constants[CLOUDS_CONSTANTS];
	clouds_constants(&layer, &camera, sun, view.clear ? 0.0f : 1.0f, CLOUDS_HEIGHT, cloud_constants);
	// The part of their frame the app draws the clouds in: the rest stays clear, as on the console.
	uint32_t part[4] = { 0, 0, 0, 0 };
	if (view.clear || !clouds_bounds(&layer, &camera, CLOUDS_WIDTH, CLOUDS_HEIGHT, part))
		part[2] = part[3] = 0;

	const vec3 forward = to_glsl(camera.forward);
	const vec3 right = to_glsl(camera.right) * camera.tan_half_fov_x;
	const vec3 up = to_glsl(camera.up) * camera.tan_half_fov_y;
	const vec3 eye = to_glsl(camera.eye);

	// The clouds, in their own smaller frame: colour times cover, and cover.
	std::vector<vec4> clouds((size_t)CLOUDS_WIDTH * CLOUDS_HEIGHT);
	double cover_sum = 0.0;
#pragma omp parallel for schedule(dynamic, 8) reduction(+ : cover_sum)
	for (int32_t y = 0; y < (int32_t)CLOUDS_HEIGHT; y++) {
		using namespace glsl::cloud_frag;
		static_assert(sizeof pc == sizeof cloud_constants, "cloud.frag's constants are nine vec4");
		memcpy(&pc, cloud_constants, sizeof cloud_constants);
		u_cover.cube = &scene.cube;
		u_cover.cast = scene.cast;
		u_noise.values = scene.noise.data();
		u_noise.side = CLOUDS_NOISE_SIZE;
		for (uint32_t x = 0; x < CLOUDS_WIDTH; x++) {
			if (x < part[0] || x >= part[0] + part[2] || (uint32_t)y < part[1] || (uint32_t)y >= part[1] + part[3]) {
				clouds[(size_t)y * CLOUDS_WIDTH + x] = vec4(0.0f, 0.0f, 0.0f, 0.0f);
				continue;
			}
			const float cx = ((float)x + 0.5f) / (float)CLOUDS_WIDTH * 2.0f - 1.0f;
			const float cy = 1.0f - ((float)y + 0.5f) / (float)CLOUDS_HEIGHT * 2.0f;
			v_ray = forward + right * cx + up * cy;
			glsl::gl_FragCoord = vec4((float)x + 0.5f, (float)y + 0.5f, 0.0f, 1.0f);
			glsl::cloud_frag::main();
			clouds[(size_t)y * CLOUDS_WIDTH + x] = o_color;
			cover_sum += o_color.a;
		}
	}

	std::vector<Level> clouds_picture(1);
	clouds_picture[0].width = CLOUDS_WIDTH;
	clouds_picture[0].height = CLOUDS_HEIGHT;
	clouds_picture[0].texels.resize(clouds.size() * 4);
	for (size_t i = 0; i < clouds.size(); i++) {
		const float channels[4] = { clouds[i].r, clouds[i].g, clouds[i].b, clouds[i].a };
		for (int c = 0; c < 4; c++)
			clouds_picture[0].texels[i * 4 + (size_t)c] = (uint8_t)(glsl::clamp(channels[c], 0.0f, 1.0f) * 255.0f + 0.5f);
	}

	// The buildings, into a frame of their own, which goes under the clouds or over them as on the console.
	std::vector<vec3> city_colour;
	std::vector<float> city_depth;
	CityDrawn city_drawn = { 0.0, 0, 0.0 };
	if (view.city) {
		city_colour.resize((size_t)WIDTH * HEIGHT);
		city_depth.assign((size_t)WIDTH * HEIGHT, 2.0f);
		city_drawn = draw_city(on_land ? *on_land : scene.city, camera, sun, 1.0f, city_colour, city_depth);
	}
	const bool under_clouds = camera.height < layer.base;

	// What globe.frag is given, for each thread that draws with it.
	const auto globe_inputs = [&]() {
		using namespace glsl::globe_frag;
		pc.sun = vec4(to_glsl(sun), 0.0f);
		pc.eye = vec4(eye, 0.0f);
		pc.clouds = vec4(view.clear ? 0.0f : CLOUDS_SHADOW, clouds_shadow_height(&layer), CLOUDS_CLEAR,
			1.0f / (CLOUDS_FULL - CLOUDS_CLEAR));
		pc.fade = vec4(1.0f, camera_low(&camera), 0.0f, 0.0f);
		pc.field = vec4(0.0f, 0.0f, 0.0f, 0.0f);
		u_day.levels = u_under.levels = &scene.day;
		u_day.wraps = u_under.wraps = true;
		u_day.level = u_under.level = level_for(camera, (float)scene.day[0].width, (float)HEIGHT);
		u_night.levels = &scene.night;
		u_night.wraps = true;
		u_night.level = level_for(camera, (float)scene.night[0].width, (float)HEIGHT);
		u_cover.cube = &scene.cube;
		u_cover.cast = scene.cast;
		u_cover.level = level_for(camera, 4.0f * (scene.cast ? (float)CLOUDCAST_FACE_SIZE : (float)CLOUDS_FACE_SIZE),
			(float)HEIGHT);
		u_field_before.levels = u_field_after.levels = u_ramp.levels = &scene.none;
	};
	// The ground as it stands, into a frame of its own, nearest first by its depth.
	std::vector<vec3> ground_colour;
	std::vector<float> ground_depth;
	if (stands) {
		ground_colour.resize((size_t)WIDTH * HEIGHT);
		ground_depth.assign((size_t)WIDTH * HEIGHT, 2.0f);
		const GroundDrawn drawn = draw_ground(*land, seen, camera, sun, globe_inputs, ground_colour, ground_depth);
		if (ground)
			*ground = drawn;
	}
	// A building shows where it is nearer than the land.
	const auto city_shows = [&](size_t at) {
		return city_depth[at] < 2.0f && (!stands || city_depth[at] <= ground_depth[at]);
	};
	std::vector<uint8_t> frame((size_t)WIDTH * HEIGHT * 3);
#pragma omp parallel for schedule(dynamic, 8)
	for (int32_t y = 0; y < (int32_t)HEIGHT; y++) {
		globe_inputs();
		{
			using namespace glsl::atmo_frag;
			pc.eye = vec4(eye, camera.height * (2.0f + camera.height));
			pc.sun = vec4(to_glsl(sun), 0.95f);
			pc.clouds = vec4(1.0f / (float)WIDTH, 1.0f / (float)HEIGHT,
				view.clear ? 0.0f : clouds_hide_air(&layer, camera.height), 0.5f * (float)WIDTH / (float)CLOUDS_WIDTH);
			u_clouds.levels = &clouds_picture;
		}
		glsl::over_frag::u_picture.levels = &clouds_picture;
		glsl::over_frag::pc.reach =
			vec4(0.5f / (float)CLOUDS_WIDTH, 0.5f / (float)CLOUDS_HEIGHT, 0.5f / (float)CLOUDS_WIDTH,
				-0.5f / (float)CLOUDS_HEIGHT);
		for (uint32_t x = 0; x < WIDTH; x++) {
			const float cx = ((float)x + 0.5f) / (float)WIDTH * 2.0f - 1.0f;
			const float cy = 1.0f - ((float)y + 0.5f) / (float)HEIGHT * 2.0f;
			const vec3 ray = forward + right * cx + up * cy;
			glsl::gl_FragCoord = vec4((float)x + 0.5f, (float)y + 0.5f, 0.0f, 1.0f);
			const vec3 unit = glsl::normalize(ray);
			// Space, or the ground where the ray meets the sphere.
			vec3 colour = vec3(0.0f, 0.0f, 0.0f);
			const float toward = glsl::dot(eye, unit);
			const float miss = glsl::dot(eye, eye) - toward * toward;
			if (stands) {
				if (ground_depth[(size_t)y * WIDTH + x] < 2.0f)
					colour = ground_colour[(size_t)y * WIDTH + x];
			} else if (toward < 0.0f && miss < 1.0f) {
				using namespace glsl::globe_frag;
				const vec3 ground = eye + unit * (-toward - std::sqrt(1.0f - miss));
				const float lat = std::asin(glsl::clamp(ground.y, -1.0f, 1.0f));
				const float lon = std::atan2(ground.x, ground.z);
				v_normal = ground;
				v_uv = vec2((lon + APP_PI) / (2.0f * APP_PI), (APP_PI / 2.0f - lat) / APP_PI);
				v_day_uv = vec4(v_uv.x, v_uv.y, v_uv.x, v_uv.y);
				glsl::globe_frag::main();
				colour = o_color.rgb;
			}
			const size_t at = (size_t)y * WIDTH + x;
			if (view.city && !under_clouds && city_shows(at))
				colour = city_colour[at];
			{
				// The clouds over it: their colour is already multiplied by their cover.
				using namespace glsl::over_frag;
				v_along = vec2(cx * 0.5f + 0.5f, cy * 0.5f + 0.5f);
				glsl::over_frag::main();
				colour = colour * (1.0f - o_color.a) + o_color.rgb;
			}
			if (view.city && under_clouds && city_shows(at))
				colour = city_colour[at];
			{
				using namespace glsl::atmo_frag;
				v_ray = ray;
				glsl::atmo_frag::main();
				colour = colour + o_color.rgb;
			}
			uint8_t *const pixel = &frame[((size_t)y * WIDTH + x) * 3];
			pixel[0] = (uint8_t)(glsl::clamp(colour.r, 0.0f, 1.0f) * 255.0f + 0.5f);
			pixel[1] = (uint8_t)(glsl::clamp(colour.g, 0.0f, 1.0f) * 255.0f + 0.5f);
			pixel[2] = (uint8_t)(glsl::clamp(colour.b, 0.0f, 1.0f) * 255.0f + 0.5f);
		}
	}

	// The borders and the names go over everything, as on the console.
	if (view.borders && scene.atlas.ribbon_count > 0) {
		const BordersDrawn drawn = draw_borders(scene.atlas, camera, false, &frame);
		if (borders)
			*borders = drawn;
		draw_names(scene.atlas, camera, frame, path);
	}

	if (scene.aircraft)
		aircraft_last = draw_aircraft(*scene.aircraft, camera, scene.aircraft_seconds, &frame);

	FILE *const file = fopen(path, "wb");
	if (!file || !stbi_write_jpg_to_func(write_bytes, file, (int)WIDTH, (int)HEIGHT, 3, frame.data(), 90)) {
		fprintf(stderr, "preview: couldn't write %s\n", path);
		exit(1);
	}
	fclose(file);
	printf("%s: %s, %.1f km up, the layer %.1f to %.1f km, the clouds cover %.0f%% of the frame\n", path, view.name,
		(double)camera.height * 6371.0, (double)layer.base * 6371.0, (double)layer.top * 6371.0,
		cover_sum / (double)clouds.size() * 100.0);
	if (view.city)
		printf("%s: the buildings cover %.0f%% of the frame, %u of their vertices in it, the worst %.2f pixels "
			"from its place on the sphere; %u of the mesh's %u parts drawn\n",
			path, city_drawn.cover * 100.0, (unsigned)city_drawn.in_frame, city_drawn.worst_pixels,
			(unsigned)city_drawn.parts_shown, (unsigned)scene.city.mesh.part_count);
	return city_drawn;
}

// The views of the land as it stands: mountains by a low sun, and the buildings' tile on its own land.
static std::vector<View> land_views(float city_lat, float city_lon)
{
	const float km = 1000.0f / (float)TERRAIN_EARTH_RADIUS_M;
	return {
		{ "the Alps from 60 km, looking north, the afternoon sun low", 46.0f, 8.0f, 60.0f * km, 60.0f, 0.0f, 2.5f,
			false, true },
		{ "Mont Blanc from 9 km, toward the north-east, in the morning", 45.83f, 6.86f, 9.0f * km, 70.0f, 20.0f,
			-2.5f, false, true, true },
		{ "the Himalaya from 300 km, in the morning", 28.5f, 86.0f, 300.0f * km, 50.0f, 0.0f, -8.5f, false, true,
			true },
		{ "Vienna on its own land from 1,200 m", city_lat, city_lon, 1.2f * km, 60.0f, 300.0f, -1.0f, true, true },
	};
}

// preview <folder> [<heights>] draws the frames into a folder, the land's from the tiles of heights in another.
// preview --wants <heights> draws nothing, and says which tiles of heights the frames want that the folder hasn't,
// as a file of options for curl: run again once they are fetched, as tiles that arrive can ask for finer ones.
// The lines of where the street's photographs are (src/roads.h): road.vert as the console runs it, with the
// constants and the ribbons src/roads.c makes for the app, from a camera 12 m behind the place it looks at, near
// level, as the car's is. A test: every corner of a ribbon is where its piece's end is in the frame, half the
// width across the line from it; a piece that goes behind the camera is cut off in front of it and its rest is
// where it should be; one wholly behind is put away; and every depth is nearer than the ground's at that place,
// by no more than a twentieth of the way.
static bool check_roads()
{
	const double radius_m = 6371000.0;
	Camera camera = {};
	camera.lat = 48.2 * (double)APP_DEGREES;
	camera.lon = 16.37 * (double)APP_DEGREES;
	camera.altitude = (float)(12.0 / radius_m);
	camera.tilt = 75.0f * APP_DEGREES;
	camera.heading = 0.3f;
	camera.ground = (float)(180.0 / radius_m);
	camera.under = camera.ground;
	camera_update(&camera, (float)WIDTH / (float)HEIGHT);
	const float half_width = 3.2f;
	const float nearer = 0.03f;
	const float height = camera.ground;

	bool all = true;
	double worst = 0.0;
	uint32_t whole = 0;
	uint32_t cut_off = 0;
	uint32_t put_away = 0;
	// The corner furthest from where it should be, for the line a failure prints.
	int worst_piece = -1;
	int worst_corner = -1;
	double worst_got[2] = { 0.0, 0.0 };
	double worst_wanted[2] = { 0.0, 0.0 };
	bool looks = true;
	bool depths = true;
	bool aways = true;
	for (int squashed = 0; squashed < 2; squashed++) {
		// On the sphere under Google's tiles the camera's latitude is that sphere's, and a tile's are a map's.
		const double map_lat = squashed ? earth_latitude(camera.lat) : camera.lat;
		const RoadsTile tile = roads_tile(map_lat, camera.lon);
		static RoadsGrid grid;
		roads_grid(tile, squashed != 0, &grid);
		float constants[ROADS_VERTEX_CONSTANTS];
		roads_vertex_constants(&camera, &grid, (float)WIDTH, (float)HEIGHT, half_width, nearer, constants);
		static_assert(sizeof glsl::road_vert::pc == sizeof constants, "road.vert takes a mat4 and two vec4");
		memcpy(&glsl::road_vert::pc, constants, sizeof constants);
		const double cut = (double)constants[19];
		// Where the place looked at is in the tile, in its units, and how many metres a unit is.
		double north = 0.0;
		double west = 0.0;
		double south = 0.0;
		double east = 0.0;
		roads_place(tile, 0.0, 0.0, &north, &west);
		roads_place(tile, ROADS_EXTENT, ROADS_EXTENT, &south, &east);
		const int32_t x = (int32_t)((camera.lon - west) / (east - west) * ROADS_EXTENT);
		// A tile's rows are even in a map of the web's own measure of a latitude, not in the latitude.
		const auto row = [](double lat) { return log(tan(lat) + 1.0 / cos(lat)); };
		const int32_t y = (int32_t)((row(north) - row(map_lat)) / (row(north) - row(south)) * ROADS_EXTENT);
		const double unit_m = (east - west) * cos(map_lat) * radius_m / ROADS_EXTENT;
		// Pieces ahead of the camera and beside it, one from the place looked at to 40 m behind the camera, one
		// that starts 5 m behind the camera and goes ahead, and one wholly behind it.
		const double back_x = -sin((double)camera.heading) / unit_m;
		const double back_y = cos((double)camera.heading) / unit_m;
		const int32_t pieces[][4] = {
			{ x + 2, y - 5, x + 30, y - 40 },
			{ x - 60, y - 20, x - 20, y - 22 },
			{ x + 10, y - 90, x + 70, y - 60 },
			{ x - 3, y - 2, x + 4, y - 3 },
			{ x + 40, y - 10, x + 45, y - 70 },
			{ x, y, x + (int32_t)lround(back_x * 52.0), y + (int32_t)lround(back_y * 52.0) },
			{ x + (int32_t)lround(back_x * 17.0), y + (int32_t)lround(back_y * 17.0), x + 6, y - 30 },
			{ x + (int32_t)lround(back_x * 30.0), y + (int32_t)lround(back_y * 30.0),
				x + (int32_t)lround(back_x * 60.0) + 8, y + (int32_t)lround(back_y * 60.0) },
		};
		int piece_number = squashed * 100 - 1;
		for (const auto &piece : pieces) {
			piece_number++;
			double ends[2][3];
			double lat = 0.0;
			double lon = 0.0;
			roads_towards(&grid, piece[0], piece[1], ends[0], &lat, &lon);
			roads_towards(&grid, piece[2], piece[3], ends[1], &lat, &lon);
			float vertices[ROADS_RIBBON_VERTICES][ROADS_VERTEX_FLOATS];
			// Every other piece is of panoramas, which has its corners numbered 3 and 4.
			const bool all_round = (piece_number & 1) != 0;
			roads_ribbon(&grid, ends[0], height, ends[1], height, all_round, vertices);
			// Each end as the camera has it, in doubles, with the camera's own projection: the nearer depths
			// are only the lines'.
			double clip[2][4];
			for (int end = 0; end < 2; end++) {
				double from_eye[3];
				for (int axis = 0; axis < 3; axis++)
					from_eye[axis] = ends[end][axis] * (1.0 + (double)height) - camera.eye_exact[axis];
				for (int row = 0; row < 4; row++) {
					const float *const m = camera.ground_projection.m;
					clip[end][row] = (double)m[row] * from_eye[0] + (double)m[4 + row] * from_eye[1] +
						(double)m[8 + row] * from_eye[2] + (double)m[12 + row];
				}
			}
			const bool behind[2] = { clip[0][3] < cut, clip[1][3] < cut };
			// An end behind the cut is moved along the piece to it.
			double shown[2][4];
			for (int end = 0; end < 2; end++) {
				const double share = behind[end] && !behind[1 - end] ?
					(cut - clip[end][3]) / (clip[1 - end][3] - clip[end][3]) : 0.0;
				for (int row = 0; row < 4; row++)
					shown[end][row] = clip[end][row] + (clip[1 - end][row] - clip[end][row]) * share;
			}
			double pixel[2][2];
			for (int end = 0; end < 2; end++) {
				pixel[end][0] = shown[end][0] / shown[end][3] * WIDTH / 2.0;
				pixel[end][1] = shown[end][1] / shown[end][3] * HEIGHT / 2.0;
			}
			const double along[2] = { pixel[1][0] - pixel[0][0], pixel[1][1] - pixel[0][1] };
			const double length = sqrt(along[0] * along[0] + along[1] * along[1]);
			for (uint32_t i = 0; i < ROADS_RIBBON_VERTICES; i++) {
				const float *const v = vertices[i];
				glsl::road_vert::a_from = vec3(v[0], v[1], v[2]);
				glsl::road_vert::a_to = vec4(v[3], v[4], v[5], v[6]);
				glsl::road_vert::main();
				const vec4 at = glsl::gl_Position;
				const vec3 look = glsl::road_vert::v_look;
				if (behind[0] && behind[1]) {
					aways = aways && at.x == 2.0f && at.y == 2.0f && at.w == 1.0f && look.y == 0.0f;
					continue;
				}
				const int end = fabsf(v[6]) - (all_round ? 2.0f : 0.0f) > 1.5f ? 1 : 0;
				const double side = v[6] > 0.0f ? 1.0 : -1.0;
				const double wanted_x = pixel[end][0] - along[1] / length * side * (double)half_width;
				const double wanted_y = pixel[end][1] + along[0] / length * side * (double)half_width;
				const double off_x = (double)at.x / (double)at.w * WIDTH / 2.0 - wanted_x;
				const double off_y = (double)at.y / (double)at.w * HEIGHT / 2.0 - wanted_y;
				if (sqrt(off_x * off_x + off_y * off_y) > worst) {
					worst = sqrt(off_x * off_x + off_y * off_y);
					worst_piece = piece_number;
					worst_corner = (int)i;
					worst_got[0] = (double)at.x / (double)at.w * WIDTH / 2.0;
					worst_got[1] = (double)at.y / (double)at.w * HEIGHT / 2.0;
					worst_wanted[0] = wanted_x;
					worst_wanted[1] = wanted_y;
				}
				// The depth: nearer than the ground's there, and no nearer than a place a twentieth of the way
				// closer along the same look would have.
				const double ground_depth = shown[end][2] / shown[end][3];
				const double m14 = (double)camera.ground_projection.m[14];
				const double closer_depth = ((shown[end][2] - m14) * 0.95 + m14) / (shown[end][3] * 0.95);
				const double depth = (double)at.z / (double)at.w;
				looks = looks && look.y == 1.0f && (double)look.x == side && (double)at.w >= cut * 0.999 &&
					look.z == (all_round ? 1.0f : 0.0f);
				depths = depths && depth < ground_depth && depth > closer_depth;
			}
			whole += !behind[0] && !behind[1];
			cut_off += behind[0] != behind[1];
			put_away += behind[0] && behind[1];
		}
	}
	// The floats a ribbon is given in are good to a third of a millimetre, which a metre from the camera is a
	// fifth of a pixel.
	all = looks && depths && aways;
	const bool placed = all && worst < 0.5 && whole == 10 && cut_off == 4 && put_away == 2;
	if (!placed)
		printf("preview: road.vert: the worst corner is %d of piece %d, at (%.2f, %.2f) for (%.2f, %.2f); the looks "
			"%s, the depths %s, those put away %s\n", worst_corner, worst_piece, worst_got[0], worst_got[1],
			worst_wanted[0], worst_wanted[1], looks ? "are right" : "are wrong", depths ? "are right" : "are wrong",
			aways ? "are right" : "are wrong");
	printf("%s: preview: road.vert puts the ribbons of the lines of where photographs are on their pieces, their "
		"width across, cuts off the pieces that go behind the camera and puts away those wholly behind it, each "
		"depth a little nearer than the ground's: %u whole, %u cut off, %u put away, to %.4f pixels\n",
		placed ? "PASS" : "FAIL", (unsigned)whole, (unsigned)cut_off, (unsigned)put_away, worst);
	return placed;
}

int main(int argc, char **argv)
{
	const bool wants = argc > 2 && strcmp(argv[1], "--wants") == 0;
	Land land;
	terrain_init(&land.terrain);
	land.folder = argc > 2 ? argv[2] : "dem";
	{
		const std::vector<uint8_t> bytes = read_file("assets/land_0.png");
		Image picture;
		int16_t *heights = NULL;
		if (!bytes.empty() && image_decode(&picture, bytes.data(), bytes.size(), "assets/land_0.png")) {
			heights = terrain_decode(picture.argb, picture.width, picture.height);
			image_free(&picture);
		}
		if (!heights || !terrain_put(&land.terrain, terrain_key(0, 0, 0), heights)) {
			fprintf(stderr, "preview: assets/land_0.png isn't the whole Earth's heights\n");
			return 1;
		}
	}
	const double pi = 3.14159265358979323846;
	double sample_lat = 0.0;
	double sample_lon = 0.0;
	double sample_width_m = 0.0;
	city_tile_middle(SAMPLE_X, SAMPLE_Y, &sample_lat, &sample_lon, &sample_width_m);
	const std::vector<View> lands = land_views((float)(sample_lat * 180.0 / pi), (float)(sample_lon * 180.0 / pi));
	// The land under the buildings' tile: the ground's own heights at the corners of its finest cells.
	const double cell = tile_span(TILE_Z_MAX) / TILE_SEGMENTS;
	int64_t first_row = 0;
	int64_t first_column = 0;
	uint32_t ground_rows = 0;
	uint32_t ground_columns = 0;
	city_ground_cells(SAMPLE_X, SAMPLE_Y, cell, &first_row, &first_column, &ground_rows, &ground_columns);
	TerrainKey under[4];
	const uint32_t under_count =
		terrain_ground_tiles(first_row, first_column, ground_rows, ground_columns, under, 4);
	if (wants) {
		std::vector<TerrainKey> missing;
		land_load(land, under, under_count, &missing);
		for (const View &view : lands) {
			Camera camera = camera_for(view);
			ground_for(land, camera, &missing);
		}
		for (const TerrainKey key : missing) {
			char url[TERRAIN_NAME_MAX];
			terrain_url(key, url);
			printf("url = \"%s\"\noutput = \"%s/%u_%u_%u.png\"\n", url, land.folder.c_str(),
				(unsigned)terrain_zoom(key), (unsigned)terrain_x(key), (unsigned)terrain_y(key));
		}
		return 0;
	}
	const char *const folder = argc > 1 ? argv[1] : ".";
	Scene scene;
	if (!load_map("assets/earth_day.jpg", scene.day) || !load_map("assets/earth_night.jpg", scene.night)) {
		fprintf(stderr, "preview: the maps in assets/ didn't load\n");
		return 1;
	}
	{
		const char *const atlas_folder = getenv("APP_ATLAS");
		const std::string atlas_path = std::string(atlas_folder ? atlas_folder : ".") + "/atlas.bin";
		scene.atlas_file = read_file(atlas_path.c_str());
		if (scene.atlas_file.empty() || !atlas_open(&scene.atlas, scene.atlas_file.data(), scene.atlas_file.size())) {
			fprintf(stderr, "preview: %s isn't the atlas the build makes (tools/atlas.c)\n", atlas_path.c_str());
			return 1;
		}
	}
	scene.none.resize(1);
	scene.none[0].width = scene.none[0].height = 1;
	scene.none[0].texels.assign(4, 0);

	const std::vector<uint8_t> sample = read_file("tests/clouds_sample.jpg");
	Gray map;
	if (sample.empty() || !gray_decode(&map, sample.data(), sample.size(), "tests/clouds_sample.jpg")) {
		fprintf(stderr, "preview: tests/clouds_sample.jpg didn't load\n");
		return 1;
	}
	// As src/net.c does.
	clouds_clean_map(&map);
	clouds_lift_map(&map);
	if (!clouds_cube_make(&scene.cube, &map)) {
		fprintf(stderr, "preview: no memory for the clouds\n");
		return 1;
	}
	gray_free(&map);
	scene.noise.resize((size_t)CLOUDS_NOISE_SIZE * CLOUDS_NOISE_SIZE * CLOUDS_NOISE_SIZE);
	clouds_noise(scene.noise.data());

	// The buildings: the tile of them the build's checks use, made into a mesh as the app makes one.
	const std::vector<uint8_t> packed = read_file("tests/osm_sample.pbf.gz");
	uint8_t *tile = NULL;
	size_t tile_bytes = 0;
	char why[CITY_WHY_MAX] = "";
	if (packed.empty() || !gzip_unpack(packed.data(), packed.size(), &tile, &tile_bytes) ||
		!city_mesh_make(&scene.city.mesh, tile, tile_bytes, SAMPLE_X, SAMPLE_Y, NULL, why) ||
		scene.city.mesh.vertex_count == 0) {
		fprintf(stderr, "preview: tests/osm_sample.pbf.gz made no buildings: %s\n", why);
		return 1;
	}
	double width_m = 0.0;
	city_tile_middle(SAMPLE_X, SAMPLE_Y, &scene.city.lat, &scene.city.lon, &width_m);

	static const View views[] = {
		{ "the whole Earth at noon over Africa", 5.0f, 15.0f, 2.3f, 0.0f, 0.0f, 0.0f },
		{ "the day's edge over the Atlantic", -20.0f, -75.0f, 0.9f, 0.0f, 0.0f, 0.0f },
		{ "a storm off South America from 1,900 km", -33.0f, -52.0f, 0.3f, 35.0f, 20.0f, 3.0f },
		{ "the storm's edge from 400 km, tipped, in the morning", -27.0f, -49.0f, 0.12f, 62.0f, 30.0f, 0.0f },
		{ "over the storm's tops at 14 km, toward the horizon", -29.0f, -50.0f, 0.012f, 80.0f, 70.0f, 2.0f },
		{ "inside the layer at 6 km, by the storm", -27.5f, -48.5f, 0.0055f, 80.0f, 250.0f, 2.0f },
		{ "under the storm at 2 km, late in the day", -30.0f, -53.0f, 0.0018f, 80.0f, 270.0f, 8.0f },
		{ "the Pacific's storms from 3,000 km at dusk", 38.0f, -165.0f, 0.47f, 40.0f, 300.0f, 14.0f },
		{ "the storm from 150 km, straight down", -31.0f, -51.5f, 0.024f, 0.0f, 0.0f, 1.0f },
		{ "the storm's side from 60 km, the sun low", -26.5f, -49.5f, 0.045f, 76.0f, 150.0f, 9.0f },
	};
	for (size_t i = 0; i < sizeof views / sizeof views[0]; i++) {
		char path[512];
		snprintf(path, sizeof path, "%s/preview_%u.jpg", folder, (unsigned)i);
		draw(scene, views[i], path);
	}
	// Over the buildings' tile, from as low as the app shows them.
	const float city_lat = (float)(scene.city.lat * 180.0 / 3.14159265358979323846);
	const float city_lon = (float)(scene.city.lon * 180.0 / 3.14159265358979323846);
	const float metre = 1.0f / (float)CITY_EARTH_RADIUS_M;
	const View city_views[] = {
		{ "Vienna's middle from 1,500 m, tipped, at noon", city_lat, city_lon, 1500.0f * metre, 55.0f, 30.0f, -1.0f,
			true },
		{ "over Vienna's roofs from 400 m, the afternoon sun behind", city_lat, city_lon, 400.0f * metre, 74.0f,
			45.0f, 1.5f, true },
		{ "Vienna at night from 900 m", city_lat, city_lon, 900.0f * metre, 62.0f, 120.0f, 8.0f, true },
		{ "Vienna's middle from 3 km, straight down", city_lat, city_lon, 3000.0f * metre, 0.0f, 0.0f, -1.0f, true },
	};
	bool failed = false;
	for (size_t i = 0; i < sizeof city_views / sizeof city_views[0]; i++) {
		char path[512];
		snprintf(path, sizeof path, "%s/preview_%u.jpg", folder, (unsigned)(i + sizeof views / sizeof views[0]));
		const CityDrawn drawn = draw(scene, city_views[i], path);
		// The one thing here that is a test: city.vert, with the constants the app gives it, puts every vertex where
		// the sphere has its place, and the tile's buildings are in the frame.
		const bool placed = drawn.in_frame > 1000 && drawn.worst_pixels < 1.0 && drawn.cover > 0.02;
		printf("%s: preview: city.vert puts the buildings where the sphere has them, to a pixel: %s\n",
			placed ? "PASS" : "FAIL", city_views[i].name);
		failed = failed || !placed;
		// And the other: leaving out the parts of the mesh the view has none of leaves out nothing it has.
		const bool all_shown = drawn.parts_shown > 0 && drawn.hidden_in_frame == 0;
		printf("%s: preview: no part of the buildings left undrawn has a vertex in the frame: %s\n",
			all_shown ? "PASS" : "FAIL", city_views[i].name);
		failed = failed || !all_shown;
	}
	// The same tile on land: 800 m high at its middle and rising a metre in five to the north-east, as steep as
	// a city is built on, its buildings half risen, seen by a camera that stands on that land. city.vert has to
	// put each vertex on its own building's ground, and sink it by its own height over that.
	{
		const double pi = 3.14159265358979323846;
		const double cell = pi / (8192.0 * 32.0);
		static float heights[CITY_GROUND_SIDE * CITY_GROUND_SIDE];
		int64_t first_row = 0;
		int64_t first_column = 0;
		CityGround ground = {};
		ground.heights = heights;
		ground.cell = cell;
		city_ground_cells(SAMPLE_X, SAMPLE_Y, cell, &first_row, &first_column, &ground.rows, &ground.columns);
		ground.north = pi / 2.0 - (double)first_row * cell;
		ground.west = -pi + (double)first_column * cell;
		for (uint32_t j = 0; j < ground.rows; j++) {
			for (uint32_t i = 0; i < ground.columns; i++) {
				const double east_m =
					(ground.west + (double)i * cell - scene.city.lon) * CITY_EARTH_RADIUS_M * cos(scene.city.lat);
				const double north_m = (ground.north - (double)j * cell - scene.city.lat) * CITY_EARTH_RADIUS_M;
				heights[j * ground.columns + i] = (float)(800.0 + 0.2 * (east_m + north_m));
			}
		}
		City sloped = {};
		sloped.lat = scene.city.lat;
		sloped.lon = scene.city.lon;
		const bool made = city_mesh_make(&sloped.mesh, tile, tile_bytes, SAMPLE_X, SAMPLE_Y, &ground, why);
		Camera camera = {};
		camera.lat = scene.city.lat;
		camera.lon = scene.city.lon;
		camera.altitude = 900.0f * metre;
		camera.tilt = 62.0f * APP_DEGREES;
		camera.heading = 120.0f * APP_DEGREES;
		camera.ground = made ? sloped.mesh.ground_m * metre : 0.0f;
		camera.under = camera.ground;
		camera_update(&camera, (float)WIDTH / (float)HEIGHT);
		std::vector<vec3> colour((size_t)WIDTH * HEIGHT);
		std::vector<float> depth((size_t)WIDTH * HEIGHT, 2.0f);
		CityDrawn drawn = { 1e9, 0, 0.0, 0, 1 };
		if (made)
			drawn = draw_city(sloped, camera, sun_direction((time_t)1797940800), 0.5f, colour, depth);
		const bool placed = made && drawn.in_frame > 1000 && drawn.worst_pixels < 1.0 &&
			std::fabs(sloped.mesh.ground_m - 800.0f) < 1.0f;
		printf("%s: preview: on sloping land, half risen, city.vert puts %u vertices where the land has their "
			"buildings, to %.2f pixels\n", placed ? "PASS" : "FAIL", (unsigned)drawn.in_frame, drawn.worst_pixels);
		failed = failed || !placed;
		const bool all_shown = drawn.parts_shown > 0 && drawn.hidden_in_frame == 0;
		printf("%s: preview: on sloping land no part of the buildings left undrawn has a vertex in the frame\n",
			all_shown ? "PASS" : "FAIL");
		failed = failed || !all_shown;
		city_mesh_free(&sloped.mesh);
	}
	// The land as it stands, drawn as the app draws the ground, and the buildings' tile made on its own land.
	{
		City on_land = {};
		on_land.lat = scene.city.lat;
		on_land.lon = scene.city.lon;
		land_load(land, under, under_count, nullptr);
		static float heights[CITY_GROUND_SIDE * CITY_GROUND_SIDE];
		const uint32_t land_zoom =
			terrain_ground(&land.terrain, first_row, first_column, ground_rows, ground_columns, heights);
		CityGround city_ground = {};
		city_ground.heights = heights;
		city_ground.rows = ground_rows;
		city_ground.columns = ground_columns;
		city_ground.north = pi / 2.0 - (double)first_row * cell;
		city_ground.west = -pi + (double)first_column * cell;
		city_ground.cell = cell;
		const bool made = city_mesh_make(&on_land.mesh, tile, tile_bytes, SAMPLE_X, SAMPLE_Y, &city_ground, why);
		printf("preview: Vienna's buildings stand on land %.0f m high at their tile's middle, from %.0f m to %.0f m "
			"about it, by heights of zoom %u\n", made ? (double)on_land.mesh.ground_m : 0.0,
			made ? (double)on_land.mesh.lowest_m : 0.0, made ? (double)on_land.mesh.highest_m : 0.0,
			(unsigned)land_zoom);
		const size_t before = sizeof views / sizeof views[0] + sizeof city_views / sizeof city_views[0];
		for (size_t i = 0; i < lands.size(); i++) {
			char path[512];
			snprintf(path, sizeof path, "%s/preview_%u.jpg", folder, (unsigned)(i + before));
			GroundDrawn ground = { 1e9, 0, 0, 0.0f };
			const CityDrawn drawn = draw(scene, lands[i], path, &land, made ? &on_land : nullptr, &ground);
			printf("%s: the ground's patches are of levels %u to %u, %u of them with heights coarser than theirs\n",
				path, (unsigned)ground.coarsest_level, (unsigned)ground.finest_level, (unsigned)ground.short_of);
			// A test: tile.vert, with the constants the app gives it and a relief in its second stream, puts
			// every vertex of the ground where the land has it.
			const bool placed = ground.in_frame > 1000 && ground.worst_pixels < 0.5;
			printf("%s: preview: tile.vert puts the ground's vertices where the land has them: %s: %u of them in "
				"%u patches, to %.2f pixels, the land up to %.0f m\n", placed ? "PASS" : "FAIL", lands[i].name,
				(unsigned)ground.in_frame, (unsigned)ground.patches, ground.worst_pixels, (double)ground.highest_m);
			failed = failed || !placed;
			if (lands[i].city) {
				const bool stood = made && drawn.in_frame > 1000 && drawn.worst_pixels < 1.0;
				printf("%s: preview: city.vert puts the buildings where their own land has them, to a pixel: %s\n",
					stood ? "PASS" : "FAIL", lands[i].name);
				failed = failed || !stood;
			}
		}
		city_mesh_free(&on_land.mesh);
	}
	// How many frames are drawn before the car's.
	size_t frames_so_far = 0;
	// The borders and the names over the globe (src/atlas.h), from the file the build makes of Natural Earth's:
	// line.vert and line.frag as the console runs them. A test too: line.vert, with the constants the app gives
	// it, puts every ribbon on its line, its width across, on a map's sphere and on the one under Google's tiles.
	{
		const float km = 1.0f / 6371.0f;
		const View border_views[] = {
			{ "Europe's borders and names from 2,500 km", 48.0f, 12.0f, 0.4f, 0.0f, 0.0f, 0.0f, false, false, true,
				true },
			{ "the borders about the Alps from 380 km, tipped", 46.6f, 9.6f, 0.06f, 55.0f, 20.0f, 1.0f, false, false,
				true, true },
			{ "the whole Earth with its borders, under the day's clouds", 5.0f, 15.0f, 2.3f, 0.0f, 0.0f, 0.0f, false,
				false, false, true },
			{ "where three countries meet at Basel, from 14 km", 47.59f, 7.59f, 14.0f * km, 35.0f, 0.0f, 0.0f, false,
				false, true, true },
			{ "North America's straight borders from 3,800 km", 47.0f, -100.0f, 0.6f, 20.0f, 0.0f, 6.0f, false, false,
				true, true },
		};
		const size_t before = sizeof views / sizeof views[0] + sizeof city_views / sizeof city_views[0] + lands.size();
		frames_so_far = before + sizeof border_views / sizeof border_views[0];
		for (size_t i = 0; i < sizeof border_views / sizeof border_views[0]; i++) {
			char path[512];
			snprintf(path, sizeof path, "%s/preview_%u.jpg", folder, (unsigned)(i + before));
			BordersDrawn drawn;
			draw(scene, border_views[i], path, nullptr, nullptr, nullptr, &drawn);
			Camera camera = camera_for(border_views[i]);
			camera_update(&camera, (float)WIDTH / (float)HEIGHT);
			const BordersDrawn squashed = draw_borders(scene.atlas, camera, true, nullptr);
			const bool placed = drawn.ribbons > 5 && drawn.pixels > 500 && drawn.worst_pixels < 0.5 &&
				drawn.worst_width < 0.25 && squashed.ribbons > 5 && squashed.worst_pixels < 0.5 &&
				squashed.worst_width < 0.25 && drawn.missed == 0 && squashed.missed == 0;
			printf("%s: preview: line.vert puts the borders' ribbons on their lines, their width across, and none "
				"in the frame is left undrawn: %s: %u ribbons chosen of the level's %u, %u "
				"ribbons in the frame over %u pixels, to %.3f pixels and %.3f of width; on the sphere under Google's "
				"tiles %u, to %.3f and %.3f\n", placed ? "PASS" : "FAIL", border_views[i].name, (unsigned)drawn.chosen,
				(unsigned)(scene.atlas.level_first[atlas_level(camera.clear) + 1] -
					scene.atlas.level_first[atlas_level(camera.clear)]), (unsigned)drawn.ribbons,
				(unsigned)drawn.pixels, drawn.worst_pixels, drawn.worst_width, (unsigned)squashed.ribbons,
				squashed.worst_pixels, squashed.worst_width);
			failed = failed || !placed;
		}
	}
	// The car (src/car.h), from the file the build makes of Khronos's model (tools/car.c), through car.vert and
	// car.frag as the console runs them, on level ground under an empty sky. A test too: car.vert, with the
	// constants the app gives it, puts every vertex where the car's place and its axes have it, a wheel's as it
	// has rolled and is steered; by day the car is the red its paint is; and by night its lamps are lit.
	{
		const char *const car_folder = getenv("APP_ATLAS");
		const std::string car_path = std::string(car_folder ? car_folder : ".") + "/car.bin";
		const std::vector<uint8_t> car_file = read_file(car_path.c_str());
		CarModel model;
		if (car_file.empty() || !car_model_open(&model, car_file.data(), car_file.size())) {
			fprintf(stderr, "preview: %s isn't the car the build makes (tools/car.c)\n", car_path.c_str());
			return 1;
		}
		const CarView car_views[] = {
			{ "from behind, as it is driven, by day", 0.0f, 78.0f, 7.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.5f, false, true, false },
			{ "its front and its left, the wheels steered, by day", 150.0f, 74.0f, 7.0f, 0.4f, 0.6f, 0.0f, 0.0f, 1.5f,
				false, true, false },
			{ "its right side at dusk, nose up on a slope", -90.0f, 78.0f, 8.0f, 0.0f, 1.3f, 0.12f, 0.0f, 5.6f, false,
				false, false },
			{ "from above, by day", 60.0f, 25.0f, 10.0f, -0.3f, 2.0f, 0.0f, 0.05f, -1.0f, false, true, false },
			{ "its front by night, the lamps lit", 180.0f, 76.0f, 8.0f, 0.0f, 0.0f, 0.0f, 0.0f, 10.0f, false, false, true },
			{ "its rear by night, braking", 20.0f, 72.0f, 7.0f, 0.2f, 0.4f, 0.0f, 0.0f, 10.0f, true, false, true },
		};
		for (size_t i = 0; i < sizeof car_views / sizeof car_views[0]; i++) {
			char path[512];
			snprintf(path, sizeof path, "%s/preview_%u.jpg", folder, (unsigned)(frames_so_far + i));
			const CarView &view = car_views[i];
			const CarDrawn drawn = draw_car_frame(model, view, path);
			const double cover = (double)drawn.pixels / ((double)WIDTH * (double)HEIGHT);
			const bool placed = drawn.in_frame > 20000 && drawn.worst_pixels < 0.5 && cover > 0.02 && cover < 0.7;
			printf("%s: preview: car.vert puts the car's vertices where its place and its axes have them, a wheel's "
				"as it has rolled and is steered: %s\n", placed ? "PASS" : "FAIL", view.name);
			failed = failed || !placed;
			if (view.by_day) {
				const bool red = drawn.red > drawn.green * 1.1 && drawn.red > drawn.blue * 1.1;
				printf("%s: preview: by day the car is the red its paint is: %s\n", red ? "PASS" : "FAIL", view.name);
				failed = failed || !red;
			}
			if (view.lamps) {
				const bool lit = drawn.brightest > 0.9f;
				printf("%s: preview: by night the car's lamps are lit: %s\n", lit ? "PASS" : "FAIL", view.name);
				failed = failed || !lit;
			}
		}
	}
	// The traffic's vehicles (src/fleet.h), from the file the build makes of the Open Source Robotics
	// Foundation's models (tools/fleet.c), through fleet.vert and fleet.frag as the console runs them: a street
	// of them on level ground, in frames of their own. A test too: fleet.vert, with the constants the app gives
	// it, puts every vertex where its vehicle's place and axes have it, a turned wheel's as it has rolled and is
	// steered; by day a red car is red; and by night the lamps are lit.
	{
		const char *const fleet_folder = getenv("APP_ATLAS");
		const std::string fleet_path = std::string(fleet_folder ? fleet_folder : ".") + "/fleet.bin";
		const std::vector<uint8_t> fleet_file = read_file(fleet_path.c_str());
		static Fleet fleet;
		if (fleet_file.empty() || !fleet_open(&fleet, fleet_file.data(), fleet_file.size())) {
			fprintf(stderr, "preview: %s isn't the fleet the build makes (tools/fleet.c)\n", fleet_path.c_str());
			return 1;
		}
		std::vector<std::vector<Level>> pictures(fleet.picture_count);
		for (uint32_t i = 0; i < fleet.picture_count; i++)
			pictures[i] = fleet_levels(fleet, i);
		const FleetView fleet_views[] = {
			{ "a street of them by day, from behind", 0.0f, 74.0f, 17.0f, 0.0f, 6.0f, 1.5f, true, false, false },
			{ "from above, as a driven car's camera has it", 20.0f, 28.0f, 48.0f, 0.0f, 10.0f, 1.5f, true, false, false },
			{ "the red hatchback and the SUV from their left, close", 78.0f, 80.0f, 9.0f, -1.8f, 4.0f, 1.5f, true, false,
				false },
			{ "the truck, the van and the cars from the front, low", 205.0f, 82.0f, 15.0f, 0.0f, -2.0f, -1.0f, true,
				false, false },
			{ "the coach's side at dusk", 250.0f, 80.0f, 15.0f, 2.0f, 19.0f, 5.6f, false, false, false },
			{ "by night, from behind: rear lights, and a brake's", 0.0f, 74.0f, 17.0f, 0.0f, 6.0f, 10.0f, false, true, false },
			{ "by night, from the front: headlights", 180.0f, 78.0f, 18.0f, 0.0f, 14.0f, 10.0f, false, true, false },
			{ "from 160 m up", 0.0f, 12.0f, 160.0f, 0.0f, 12.0f, 1.5f, true, false, false },
			{ "people on the footpath by day, from beside them", 100.0f, 80.0f, 6.0f, -5.8f, 3.5f, 1.5f, true, false, true },
			{ "people walking toward the camera", 180.0f, 80.0f, 7.0f, -5.8f, 6.0f, 1.5f, true, false, true },
			{ "people from above, as a driven car's camera has them", 20.0f, 28.0f, 30.0f, -4.0f, 5.0f, 1.5f, true, false,
				true },
			{ "people on the other footpath at dusk", 260.0f, 80.0f, 6.0f, 8.3f, 6.0f, 5.6f, false, false, true },
		};
		for (size_t i = 0; i < sizeof fleet_views / sizeof fleet_views[0]; i++) {
			char path[512];
			snprintf(path, sizeof path, "%s/preview_traffic_%u.jpg", folder, (unsigned)i);
			const FleetView &view = fleet_views[i];
			const FleetDrawn drawn = draw_fleet_frame(fleet, pictures, view, path);
			// The people on foot, in every frame that has any of them, and enough of them in a frame that is of them.
			const bool walking = drawn.walker_worst < 0.5 &&
				(!view.people || (drawn.walker_in_frame > 1500 && drawn.walker_pixels > 1200));
			printf("%s: preview: fleet.vert puts the vertices of the people on foot where they stand, as tall as each "
				"is, and a frame of them shows them: %s\n", walking ? "PASS" : "FAIL", view.name);
			failed = failed || !walking;
			if (view.people)
				continue;
			const bool placed = drawn.in_frame > 1500 && drawn.worst_pixels < 0.5;
			printf("%s: preview: fleet.vert puts the vehicles' vertices where their places and their axes have them, "
				"a turned wheel's as it has rolled and is steered: %s\n", placed ? "PASS" : "FAIL", view.name);
			failed = failed || !placed;
			if (view.by_day) {
				const bool red = drawn.pixels > 150 && drawn.red > drawn.green * 1.3 && drawn.red > drawn.blue * 1.3;
				printf("%s: preview: by day the red hatchback is red: %s\n", red ? "PASS" : "FAIL", view.name);
				failed = failed || !red;
			}
			if (view.lamps) {
				const bool lit = drawn.brightest > 0.9f;
				printf("%s: preview: by night the vehicles' lamps are lit: %s\n", lit ? "PASS" : "FAIL", view.name);
				failed = failed || !lit;
			}
		}
	}
	// The aircraft's models (src/hangar.h), which tools/hangar.c makes of others' models, through fleet.vert and
	// fleet.frag as the console runs them, in frames of their own. A test too: fleet.vert, with the constants
	// the app gives it, puts every vertex where its aircraft's place and axes have it; every model shows; and
	// by night they are lit at the least as a bright moon lights them.
	{
		const char *const hangar_folder = getenv("APP_ATLAS");
		const std::string hangar_path = std::string(hangar_folder ? hangar_folder : ".") + "/hangar.bin";
		const std::vector<uint8_t> hangar_file = read_file(hangar_path.c_str());
		static Hangar hangar;
		if (hangar_file.empty() || !hangar_open(&hangar, hangar_file.data(), hangar_file.size())) {
			fprintf(stderr, "preview: %s isn't the aircraft the build makes (tools/hangar.c)\n", hangar_path.c_str());
			return 1;
		}
		std::vector<std::vector<Level>> pictures(hangar.picture_count);
		for (uint32_t i = 0; i < hangar.picture_count; i++)
			pictures[i] = hangar_levels(hangar, i);
		const HangarView hangar_views[] = {
			{ "the thirteen, each drawn 150 m long, from above and behind by day", 0, 0, HANGAR_MODELS, 5, 150.0f,
				1100.0f, 52.0f, 0.0f, 28.0f, 1.0f, true },
			{ "the six airliners, each drawn 300 m long, from their left", 0, 0, 6, 3, 300.0f, 1500.0f, 62.0f, 70.0f,
				260.0f, 1.0f, true },
			{ "the seven smaller, each drawn 240 m long, from ahead of them", 0, 6, 7, 4, 240.0f, 1500.0f, 60.0f, 200.0f,
				205.0f, 1.0f, true },
			{ "an Airbus A320 as large as it is, from 130 m, leaning to its left", 1, HANGAR_A320, 1, 1, 0.0f, 130.0f,
				64.0f, 300.0f, 60.0f, 1.0f, true },
			{ "a light aircraft as large as it is, from 28 m", 1, HANGAR_LIGHT, 1, 1, 0.0f, 28.0f, 66.0f, 250.0f, 150.0f,
				1.0f, true },
			{ "a sky about an airport from 6 km, as the app chooses and sizes them", 2, 0, 0, 0, 0.0f, 6000.0f, 48.0f,
				0.0f, 0.0f, 1.0f, true },
			{ "the thirteen by night", 0, 0, HANGAR_MODELS, 5, 150.0f, 1100.0f, 52.0f, 0.0f, 28.0f, 11.0f, false },
		};
		double by_day = 0.0;
		for (size_t i = 0; i < sizeof hangar_views / sizeof hangar_views[0]; i++) {
			char path[512];
			snprintf(path, sizeof path, "%s/preview_models_%u.jpg", folder, (unsigned)i);
			const HangarView &view = hangar_views[i];
			uint32_t all = 0;
			const HangarDrawn drawn = draw_hangar_frame(hangar, pictures, view, path, &all);
			const bool placed = drawn.in_frame > 1000 && drawn.worst_pixels < 0.5;
			printf("%s: preview: fleet.vert puts the aircraft's vertices where their places and their axes have "
				"them: %s\n", placed ? "PASS" : "FAIL", view.name);
			// One of a sky is 40 pixels long at the least; one of the rows far more.
			const bool shows = all == 1 && drawn.fewest_pixels >= (view.kind == 2 ? 40u : 300u);
			printf("%s: preview: every aircraft wanted is drawn as its model, and shows: %s\n", shows ? "PASS" : "FAIL",
				view.name);
			const bool lit = view.by_day ? drawn.light > 0.12 : drawn.light > 0.03 && drawn.light < by_day * 0.9;
			printf("%s: preview: the models are lit by the day, and by night less, and at the least as a bright moon "
				"lights them: %s\n", lit ? "PASS" : "FAIL", view.name);
			failed = failed || !placed || !shows || !lit;
			if (i == 0)
				by_day = drawn.light;
		}
	}
	// The street (src/street.h), from four of Mapillary's photographs of one spot, taken by one camera looking
	// four ways, and their meshes (tests/street/, credited in assets/README.md), through street.vert and
	// street.frag as the console runs them. A test too: seen from a photograph's own camera, the frame is the
	// photograph, whatever its mesh's shape; and from a few metres off the photographs still cover the view.
	{
		const size_t before = frames_so_far + 6;
		const std::vector<uint8_t> answer = read_file("tests/street_sample.json");
		static StreetPhoto photos[64];
		const uint32_t count = answer.empty() ? 0 : street_read((const char *)answer.data(), answer.size(), photos, 64);
		const char *const ids[] = { "1068009682756880", "1377839174489819", "1542896784301765", "2185371035361404",
			"1685678609168815" };
		const float ground_m = 171.0f;
		std::vector<StreetShown> shown(sizeof ids / sizeof ids[0]);
		for (size_t i = 0; i < shown.size(); i++) {
			bool made = false;
			for (uint32_t k = 0; k < count && !made; k++) {
				if (strcmp(photos[k].id, ids[i]) != 0)
					continue;
				shown[i].photo = photos[k];
				const std::string name = std::string("tests/street/") + ids[i];
				const std::vector<uint8_t> mesh = read_file((name + ".mesh").c_str());
				made = !mesh.empty() && load_map((name + ".jpg").c_str(), shown[i].picture) &&
					street_mesh_make(&shown[i].mesh, &photos[k], mesh.data(), mesh.size(), ground_m, 6378137.0);
			}
			if (!made) {
				fprintf(stderr, "preview: the street's sample photograph %s couldn't be made ready\n", ids[i]);
				return 1;
			}
		}
		const StreetView street_views[] = {
			{ "from a photograph's own camera, the way it looked", 0.0f, 0.0f, 0.0f, 212.2f, 80.0f, 0.0f },
			{ "from the same place, between two photographs", 0.0f, 0.0f, 0.0f, 257.0f, 80.0f, 0.0f },
			{ "from 5 m back and 1.5 m to the right, as from behind a car", 5.0f, 1.5f, 0.5f, 212.2f, 78.0f, 0.0f },
			{ "from 4 m to the left, looking across the square", 0.0f, -4.0f, 0.0f, 150.0f, 80.0f, 0.0f },
			{ "from 12 m over the camera, looking down the street", 6.0f, 0.0f, 12.0f, 212.2f, 55.0f, 0.0f },
			{ "the way the car drove, from the spot itself", 0.0f, 0.0f, 0.0f, 32.5f, 80.0f, 0.0f },
			{ "a third of the way to the next spot, its photograph a third in", -2.0f, 0.0f, 0.0f, 32.5f, 80.0f, 0.33f },
			{ "two thirds of the way, two thirds in", -4.0f, 0.0f, 0.0f, 32.5f, 80.0f, 0.67f },
			{ "at the next spot, its photograph all there is", 0.0f, 0.0f, 0.0f, 32.5f, 80.0f, 1.0f },
			{ "at the next spot, level as the car's view is", 0.0f, 0.0f, 0.0f, 32.5f, 90.0f, 1.0f },
			{ "at the next spot, looking to its right, where those taken behind fill the view", 0.0f, 0.0f, 0.0f, 122.5f,
				90.0f, 1.0f },
		};
		for (size_t i = 0; i < sizeof street_views / sizeof street_views[0]; i++) {
			char path[512];
			snprintf(path, sizeof path, "%s/preview_%u.jpg", folder, (unsigned)(before + i));
			const StreetDrawn drawn = draw_street_frame(shown, street_views[i], ground_m, path);
			// Looking aside, the spot's own photograph is too little of the frame to hold it to.
			const bool aside = street_views[i].heading > 100.0f && street_views[i].arrived >= 1.0f;
			if (i < 2 || (street_views[i].arrived >= 1.0f && !aside)) {
				const bool same = drawn.compared > (uint32_t)(WIDTH * HEIGHT / 5) && drawn.off < 0.02;
				printf("%s: preview: from a photograph's own camera, street.vert and street.frag show the photograph as "
					"its lens saw it: %s\n", same ? "PASS" : "FAIL", street_views[i].name);
				failed = failed || !same;
			}
			const bool covered = drawn.cover > (i == 4 || aside ? 0.3 : 0.55);
			printf("%s: preview: the photographs of a spot cover the view from about it: %s\n",
				covered ? "PASS" : "FAIL", street_views[i].name);
			failed = failed || !covered;
		}
		for (StreetShown &one : shown)
			street_mesh_free(&one.mesh);
	}
	free(tile);
	atlas_close(&scene.atlas);
	city_mesh_free(&scene.city.mesh);
	// The forecast model's clouds, as the app shows them for an hour the satellites have no picture of: the three
	// layers of a step as UCAR's server sent them, made into a map and wrapped onto the smaller cube, as the app
	// does.
	{
		static const char *const paths[CLOUDCAST_LAYERS] = {
			"tests/gfs/low.dods.gz", "tests/gfs/middle.dods.gz", "tests/gfs/high.dods.gz",
		};
		const std::vector<uint8_t> about = read_file("tests/gfs/about.das.gz");
		uint8_t *text = NULL;
		size_t text_bytes = 0;
		double reference = 0.0;
		char cast_why[CLOUDCAST_WHY_MAX] = "what its times count from isn't in tests/gfs/about.das.gz";
		bool made = !about.empty() && gzip_unpack(about.data(), about.size(), &text, &text_bytes) &&
			cloudcast_reference((const char *)text, text_bytes, &reference);
		free(text);
		CloudcastLayer layers[CLOUDCAST_LAYERS] = {};
		for (uint32_t layer = 0; layer < CLOUDCAST_LAYERS && made; layer++) {
			const std::vector<uint8_t> packed_layer = read_file(paths[layer]);
			uint8_t *answer = NULL;
			size_t answer_bytes = 0;
			snprintf(cast_why, sizeof cast_why, "%s didn't unpack", paths[layer]);
			made = !packed_layer.empty() &&
				gzip_unpack(packed_layer.data(), packed_layer.size(), &answer, &answer_bytes) &&
				cloudcast_layer_parse(&layers[layer], reference, answer, answer_bytes, cast_why);
			free(answer);
		}
		Cloudcast cast = {};
		CloudcastWrap wrap = {};
		CloudcastCube cast_cube = {};
		made = made && cloudcast_make(&cast, layers, cast_why) && cloudcast_wrap_make(&wrap) &&
			cloudcast_cube_make(&cast_cube) && cloudcast_cube_fill(&cast, &wrap, cast.times[0], &cast_cube);
		for (uint32_t layer = 0; layer < CLOUDCAST_LAYERS; layer++)
			cloudcast_layer_free(&layers[layer]);
		if (!made) {
			fprintf(stderr, "preview: tests/gfs made no clouds: %s\n", cast_why);
			return 1;
		}
		scene.cast = &cast_cube;
		static const View model_views[] = {
			{ "the forecast model's clouds: the whole Earth at noon over Africa", 5.0f, 15.0f, 2.3f, 0.0f, 0.0f, 0.0f },
			{ "the model's clouds: the day's edge over the Atlantic", -20.0f, -75.0f, 0.9f, 0.0f, 0.0f, 0.0f },
			{ "the model's clouds: the Southern Ocean from 1,900 km", -48.0f, 20.0f, 0.3f, 35.0f, 20.0f, 0.0f },
			{ "the model's clouds: from 400 km, tipped", -48.0f, 20.0f, 0.12f, 62.0f, 30.0f, 0.0f },
			{ "the model's clouds: from 150 km, straight down", -48.0f, 20.0f, 0.024f, 0.0f, 0.0f, 0.0f },
			{ "the model's clouds: over their tops at 14 km, toward the horizon", -48.0f, 20.0f, 0.012f, 80.0f, 70.0f, 0.0f },
			{ "the model's clouds: inside the layer at 6 km", -48.0f, 20.0f, 0.0055f, 80.0f, 250.0f, 0.0f },
			{ "the model's clouds: from under them at 1 km", -48.0f, 20.0f, 0.0010f, 80.0f, 270.0f, 0.0f },
		};
		for (size_t i = 0; i < sizeof model_views / sizeof model_views[0]; i++) {
			char path[512];
			snprintf(path, sizeof path, "%s/preview_model_%u.jpg", folder, (unsigned)i);
			draw(scene, model_views[i], path);
		}
		scene.cast = nullptr;
		cloudcast_cube_free(&cast_cube);
		cloudcast_wrap_free(&wrap);
		cloudcast_free(&cast);
	}
	// The aircraft (src/aircraft.h), a made-up sky of them: plane.vert and plane.frag as the console runs them.
	// A test too: plane.vert, with the constants the app gives it, puts each picture where its aircraft has
	// flown on to, its nose the way it goes, and puts away those the Earth hides and no others.
	{
		static AircraftTable sky;
		static AircraftShown shown;
		made_up_aircraft(&sky, 7000);
		// One over the place the last frames look at, going north-east at 11 km.
		Aircraft *const over = &sky.list[sky.count++];
		*over = {};
		over->id = 0xFFFFFF;
		over->lat = -33.80f * APP_DEGREES;
		over->lon = 151.00f * APP_DEGREES;
		over->altitude_m = 11000.0f;
		over->speed_ms = 240.0f;
		over->track = 45.0f * APP_DEGREES;
		over->seen = 1030.0;
		const float km = 1.0f / 6371.0f;
		const View air_views[] = {
			{ "aircraft: the whole Earth's, from over the Atlantic", 35.0f, -30.0f, 2.3f, 0.0f, 0.0f, 3.0f, false,
				false, true, true },
			{ "aircraft: Europe's from 2,500 km", 48.0f, 12.0f, 0.4f, 0.0f, 0.0f, 0.0f, false, false, true, true },
			{ "aircraft: Australia's east from 1,200 km, under the day's clouds", -33.0f, 149.0f, 0.19f, 30.0f, 10.0f,
				-10.0f, false, false, false, true },
			{ "aircraft: about a great airport from 150 km, tipped", -33.8f, 151.0f, 150.0f * km, 60.0f, 40.0f, -10.0f,
				false, false, true, false },
			{ "aircraft: one from 1.5 km over it, as large as it is", -33.8f, 151.0f, 12.5f * km, 0.0f, 0.0f, -10.0f,
				false, false, true, false },
		};
		scene.aircraft = &shown;
		scene.aircraft_seconds = 30.0f;
		for (size_t i = 0; i < sizeof air_views / sizeof air_views[0]; i++) {
			// On a map's sphere, and for the first on the one under Google's tiles too.
			aircraft_show(&sky, false, 1000.0, &shown);
			char path[512];
			snprintf(path, sizeof path, "%s/preview_air_%u.jpg", folder, (unsigned)i);
			draw(scene, air_views[i], path);
			const AircraftDrawn drawn = aircraft_last;
			Camera camera = camera_for(air_views[i]);
			camera_update(&camera, (float)WIDTH / (float)HEIGHT);
			AircraftSpot spots[AIRCRAFT_SPOTS_MAX];
			const uint32_t spot_count = aircraft_spots(&shown, &camera, scene.aircraft_seconds, (float)WIDTH,
				(float)HEIGHT, spots, AIRCRAFT_SPOTS_MAX);
			const bool last = i + 1 == sizeof air_views / sizeof air_views[0];
			// From 1.5 km over one its picture is as large as it is, which is larger than the least it is drawn.
			const bool placed = drawn.in_frame >= (last ? 1u : 5u) && drawn.pixels > 30 && drawn.worst_pixels < 0.75 &&
				drawn.worst_turn < 3.0 && drawn.disagreed == 0 && spot_count > 0 &&
				(!last || (drawn.largest > 30.0 && shown.list[spots[0].index].id == 0xFFFFFF &&
					spots[0].away < 2.0f));
			printf("%s: preview: plane.vert puts the aircraft's pictures where they have flown on to, their noses the "
				"way they go, and puts away only those the Earth hides: %s: %u in the frame over %u pixels, to %.3f "
				"pixels and %.2f degrees, %u put away, %u the shader and the app disagree about, the largest %.0f "
				"pixels across, %u found about the frame's middle\n", placed ? "PASS" : "FAIL", air_views[i].name,
				(unsigned)drawn.in_frame, (unsigned)drawn.pixels, drawn.worst_pixels, drawn.worst_turn,
				(unsigned)drawn.put_away, (unsigned)drawn.disagreed, drawn.largest, (unsigned)spot_count);
			failed = failed || !placed;
		}
		scene.aircraft = nullptr;
	}
	clouds_cube_free(&scene.cube);
	failed = failed || !check_roads();
	return failed ? 1 : 0;
}
