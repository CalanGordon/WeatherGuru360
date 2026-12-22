// Draws frames of the globe on GitHub's machine with the app's own pixel shaders, compiled here as C++, and writes
// them as JPEGs, which the build publishes beside the .xex (mac/previews.sh fetches them). Nothing can run the app
// but the console, so this is how a change to how the clouds, the ground or the air look is seen before it goes
// there. It is a stand-in for the GPU, not a test: it draws the ground as a plain sphere under the day map, with no
// tiles, stars or text, and it knows nothing of what xost makes of a shader.
//
//   sed 1d src/shaders/cloud.frag > cloud.frag.h   (and atmo, globe and over: each without its #version line)
//   c++ -std=gnu++20 -O2 -fopenmp -I. -isystem third_party/stb tests/preview.cc app_log.o camera.o clouds.o image.o
//     sun.o stb_impl.o -o preview && ./preview out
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
#include <cstring>
#include <ctime>
#include <vector>

extern "C" {
#include "../src/camera.h"
#include "../src/clouds.h"
#include "../src/image.h"
#include "../src/sun.h"
#include "stb_image_write.h"
}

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

inline float sqrt(float x) { return std::sqrt(x); }
inline float exp(float x) { return std::exp(x); }
inline float log2(float x) { return std::log2(x); }
inline float pow(float x, float y) { return std::pow(x, y); }
inline float abs(float x) { return std::fabs(x); }
inline float floor(float x) { return std::floor(x); }
inline float fract(float x) { return x - std::floor(x); }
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
};

static float cube_level(const CloudsCube *cube, vec3 direction, uint32_t index)
{
	float s = 0.0f;
	float t = 0.0f;
	const uint32_t face = clouds_face_of(Vec3{ direction.x, direction.y, direction.z }, &s, &t);
	const int32_t side = (int32_t)(CLOUDS_FACE_SIZE >> index);
	const uint8_t *const texels = cube->levels[index] + (size_t)face * (size_t)side * (size_t)side;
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
	const float held = clamp(level, 0.0f, (float)(CLOUDS_FACE_LEVELS - 1));
	const uint32_t finer = (uint32_t)held;
	const uint32_t coarser = finer + 1 < CLOUDS_FACE_LEVELS ? finer + 1 : finer;
	const float value = mix(cube_level(sampler.cube, direction, finer), cube_level(sampler.cube, direction, coarser),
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
};

struct Scene {
	std::vector<Level> day;
	std::vector<Level> night;
	std::vector<Level> none;
	CloudsCube cube;
	std::vector<uint8_t> noise;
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

static void draw(const Scene &scene, const View &view, const char *path)
{
	Camera camera = {};
	camera.lat = view.lat * APP_DEGREES;
	camera.lon = view.lon * APP_DEGREES;
	camera.altitude = view.altitude;
	camera.tilt = view.tilt * APP_DEGREES;
	camera.heading = view.heading * APP_DEGREES;
	camera_update(&camera, (float)WIDTH / (float)HEIGHT);
	const time_t utc = (time_t)(1797940800.0 + (double)view.hours * 3600.0);
	const Vec3 sun = sun_direction(utc);
	CloudsLayer layer;
	clouds_layer(camera.height, &layer);
	float cloud_constants[CLOUDS_CONSTANTS];
	clouds_constants(&layer, &camera, sun, 1.0f, CLOUDS_HEIGHT, cloud_constants);
	// The part of their frame the app draws the clouds in: the rest stays clear, as on the console.
	uint32_t part[4] = { 0, 0, 0, 0 };
	if (!clouds_bounds(&layer, &camera, CLOUDS_WIDTH, CLOUDS_HEIGHT, part))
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
		static_assert(sizeof pc == sizeof cloud_constants, "cloud.frag's constants are eight vec4");
		memcpy(&pc, cloud_constants, sizeof cloud_constants);
		u_cover.cube = &scene.cube;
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

	std::vector<uint8_t> frame((size_t)WIDTH * HEIGHT * 3);
#pragma omp parallel for schedule(dynamic, 8)
	for (int32_t y = 0; y < (int32_t)HEIGHT; y++) {
		{
			using namespace glsl::globe_frag;
			pc.sun = vec4(to_glsl(sun), 0.0f);
			pc.eye = vec4(eye, 0.0f);
			pc.clouds = vec4(CLOUDS_SHADOW, clouds_shadow_height(&layer), CLOUDS_CLEAR, 1.0f / (CLOUDS_FULL - CLOUDS_CLEAR));
			pc.fade = vec4(1.0f, 0.0f, 0.0f, 0.0f);
			pc.field = vec4(0.0f, 0.0f, 0.0f, 0.0f);
			u_day.levels = u_under.levels = &scene.day;
			u_day.wraps = u_under.wraps = true;
			u_day.level = u_under.level = level_for(camera, (float)scene.day[0].width, (float)HEIGHT);
			u_night.levels = &scene.night;
			u_night.wraps = true;
			u_night.level = level_for(camera, (float)scene.night[0].width, (float)HEIGHT);
			u_cover.cube = &scene.cube;
			u_cover.level = level_for(camera, 4.0f * (float)CLOUDS_FACE_SIZE, (float)HEIGHT);
			u_field_before.levels = u_field_after.levels = u_ramp.levels = &scene.none;
		}
		{
			using namespace glsl::atmo_frag;
			pc.eye = vec4(eye, 0.0f);
			pc.sun = vec4(to_glsl(sun), 0.95f);
			pc.clouds = vec4(1.0f / (float)WIDTH, 1.0f / (float)HEIGHT, clouds_hide_air(&layer, camera.height), 0.0f);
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
			if (toward < 0.0f && miss < 1.0f) {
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
			{
				// The clouds over it: their colour is already multiplied by their cover.
				using namespace glsl::over_frag;
				v_along = vec2(cx * 0.5f + 0.5f, cy * 0.5f + 0.5f);
				glsl::over_frag::main();
				colour = colour * (1.0f - o_color.a) + o_color.rgb;
			}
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

	FILE *const file = fopen(path, "wb");
	if (!file || !stbi_write_jpg_to_func(write_bytes, file, (int)WIDTH, (int)HEIGHT, 3, frame.data(), 90)) {
		fprintf(stderr, "preview: couldn't write %s\n", path);
		exit(1);
	}
	fclose(file);
	printf("%s: %s, %.0f km up, the layer %.1f to %.1f km, the clouds cover %.0f%% of the frame\n", path, view.name,
		(double)camera.height * 6371.0, (double)layer.base * 6371.0, (double)layer.top * 6371.0,
		cover_sum / (double)clouds.size() * 100.0);
}

int main(int argc, char **argv)
{
	const char *const folder = argc > 1 ? argv[1] : ".";
	Scene scene;
	if (!load_map("assets/earth_day.jpg", scene.day) || !load_map("assets/earth_night.jpg", scene.night)) {
		fprintf(stderr, "preview: the maps in assets/ didn't load\n");
		return 1;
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
	clouds_cube_free(&scene.cube);
	return 0;
}
