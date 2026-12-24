#include "clouds.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

// The clouds' true base and top, about 1.9 and 12.7 km, in Earth radii.
static const float TRUE_BASE = 0.00030f;
static const float TRUE_TOP = 0.00200f;
// The layer is drawn at its true heights from under this height, and from above it as many times higher as the
// camera is, to no more than this many times.
static const float TRUE_UNDER = 0.06f;
static const float TALLEST = 4.0f;
// A camera in the layer would see nothing but the cloud about it, and what is looked at from there is the
// ground: so no cloud is drawn within this many times the camera's height over the base, which is the way
// straight down through the layer and some to spare. From over this height that falls away, to nothing
// from this high, where the clouds are whole again.
static const float CLEAR_TIMES = 1.4f;
static const float CLEAR_WHOLE_UNDER = 0.0020f;
static const float CLEAR_NONE_OVER = 0.0063f;
// The room is for a camera that looks straight down; one that looks along the ground has as much more of it as
// its way down through the layer is longer, to no more than 1 over this.
static const float CLEAR_SLANT_LEAST = 0.3f;
// Cloud stands over the land as it does over the sea, so for a camera within this of the land under it the
// layer is that land's height higher, and from this far over it not at all: a city on a plateau is under
// the clouds, not in them.
static const float LIFT_WHOLE_UNDER = 0.00094f;
static const float LIFT_NONE_OVER = 0.0025f;
// From this near the ground the clouds' shadows are this much of what they are from far out, which is from
// this high: a street in the whole of a shadow is hard to see, and the shape of the weather is seen from far.
static const float SHADOW_NEAR = 0.0005f;
static const float SHADOW_FAR = 0.0050f;
static const float SHADOW_NEAR_SHARE = 0.55f;
// The noise repeats every 100 km, and its billows are 25, 12 and 6 km across: what the satellites' map, 10 km to a
// texel, is too coarse to hold. They add or take away this much of the map's value.
static const float NOISE_FREQUENCY = 64.0f;
static const float NOISE_AMOUNT = 0.60f;
// The two forms of cloud (CloudsLayer in clouds.h): none under a value, the rise, the sharpness, the depth.
static const float CRISP[4] = { 0.26f, 0.62f, 8.0f, 40.0f };
static const float SOFT[4] = { 0.0f, 0.85f, 4.0f, 9.0f };
// From the ground, cloud fades into the air between: to a third in this far, in Earth radii, 40 km. The air thins
// with the camera's height, by a third each this much more of it, 8 km, so from orbit nothing fades.
static const float HAZE_REACH = 0.00628f;
static const float HAZE_HEIGHT = 0.001256f;
// Where no satellite sees, the mosaic is white: past about 72 degrees of latitude, and at times a sector short of
// that. Cloud tops that cold aren't found so far from the equator, so white poleward of this latitude and at
// least this bright is dropped, with the pixels within this many of it, which the JPEG smeared.
enum {
	UNSEEN_FROM_LAT = 55,
	UNSEEN_WHITE = 247,
	UNSEEN_REACH = 4,
	// The map's first columns hold a white line, and what a JPEG smears of it.
	EDGE_COLUMNS = 3,
};
// The map is infrared, so it shows the ground and the sea too, the brighter the colder they are. The ground is
// judged in cells of 10 degrees: a cell that no satellite saw this much of says nothing; of what a cell holds,
// this share is taken as no brighter than its ground; and a value must be this far over the ground, of 255, to
// be any cloud.
enum {
	LIFT_CELLS_ACROSS = 36,
	LIFT_CELLS_DOWN = 18,
	LIFT_SEEN_LEAST_PERCENT = 25,
	LIFT_SHARE_PERCENT = 15,
	LIFT_MARGIN = 12,
};
// The brightest the ground is taken to be, at the equator and at the poles: brighter is cloud, however much of
// it there is about.
static const float LIFT_GROUND_MOST_EQUATOR = 0.38f;
static const float LIFT_GROUND_MOST_POLE = 0.58f;
// Cloud half as far over the ground as the coldest tops are is well over half as thick: the satellites' pictures
// by daylight show it as white as those.
static const float LIFT_POWER = 0.7f;

Vec3 clouds_face_direction(uint32_t face, float s, float t)
{
	switch (face) {
	case 0:
		return (Vec3){ 1.0f, -t, -s };
	case 1:
		return (Vec3){ -1.0f, -t, s };
	case 2:
		return (Vec3){ s, 1.0f, t };
	case 3:
		return (Vec3){ s, -1.0f, -t };
	case 4:
		return (Vec3){ s, -t, 1.0f };
	default:
		return (Vec3){ -s, -t, -1.0f };
	}
}

uint32_t clouds_face_of(Vec3 direction, float *s, float *t)
{
	const float ax = fabsf(direction.x);
	const float ay = fabsf(direction.y);
	const float az = fabsf(direction.z);
	if (ax >= ay && ax >= az) {
		*s = (direction.x > 0.0f ? -direction.z : direction.z) / ax;
		*t = -direction.y / ax;
		return direction.x > 0.0f ? 0 : 1;
	}
	if (ay >= az) {
		*s = direction.x / ay;
		*t = (direction.y > 0.0f ? direction.z : -direction.z) / ay;
		return direction.y > 0.0f ? 2 : 3;
	}
	*s = (direction.z > 0.0f ? direction.x : -direction.x) / az;
	*t = -direction.y / az;
	return direction.z > 0.0f ? 4 : 5;
}

// The map's value toward a direction, 0 to 255, between the four pixels around it; across wraps round the Earth.
static float map_toward(const Gray *map, Vec3 direction)
{
	const float length = sqrtf(vec3_dot(direction, direction));
	const float lat = asinf(fminf(fmaxf(direction.y / length, -1.0f), 1.0f));
	const float lon = atan2f(direction.x, direction.z);
	const float x = (lon + APP_PI) / (2.0f * APP_PI) * (float)map->width - 0.5f;
	const float y = fminf(fmaxf((APP_PI / 2.0f - lat) / APP_PI * (float)map->height - 0.5f, 0.0f),
		(float)(map->height - 1));
	const float x_floor = floorf(x);
	const uint32_t y0 = (uint32_t)y;
	const uint32_t y1 = y0 + 1 < map->height ? y0 + 1 : y0;
	const uint32_t x0 = (uint32_t)((int32_t)x_floor + (int32_t)map->width) % map->width;
	const uint32_t x1 = (x0 + 1) % map->width;
	const float fx = x - x_floor;
	const float fy = y - (float)y0;
	const uint8_t *const top = map->pixels + (size_t)y0 * map->width;
	const uint8_t *const bottom = map->pixels + (size_t)y1 * map->width;
	const float above = (float)top[x0] + ((float)top[x1] - (float)top[x0]) * fx;
	const float below = (float)bottom[x0] + ((float)bottom[x1] - (float)bottom[x0]) * fx;
	return above + (below - above) * fy;
}

bool clouds_cube_make(CloudsCube *cube, const Gray *map)
{
	memset(cube, 0, sizeof *cube);
	bool got = true;
	for (uint32_t level = 0; level < CLOUDS_FACE_LEVELS && got; level++) {
		const size_t side = CLOUDS_FACE_SIZE >> level;
		cube->levels[level] = malloc(CLOUDS_FACES * side * side);
		got = cube->levels[level] != NULL;
	}
	if (!got) {
		clouds_cube_free(cube);
		return false;
	}

	const uint32_t side = CLOUDS_FACE_SIZE;
	for (uint32_t face = 0; face < CLOUDS_FACES; face++) {
		uint8_t *const texels = cube->levels[0] + (size_t)face * side * side;
		for (uint32_t j = 0; j < side; j++) {
			const float t = (2.0f * (float)j + 1.0f) / (float)side - 1.0f;
			for (uint32_t i = 0; i < side; i++) {
				const float s = (2.0f * (float)i + 1.0f) / (float)side - 1.0f;
				texels[(size_t)j * side + i] = (uint8_t)(map_toward(map, clouds_face_direction(face, s, t)) + 0.5f);
			}
		}
	}
	// Each smaller level's texel is the average of the four it covers, a face at a time.
	for (uint32_t level = 1; level < CLOUDS_FACE_LEVELS; level++) {
		const uint32_t fine = CLOUDS_FACE_SIZE >> (level - 1);
		const uint32_t coarse = fine / 2;
		for (uint32_t face = 0; face < CLOUDS_FACES; face++) {
			const uint8_t *const from = cube->levels[level - 1] + (size_t)face * fine * fine;
			uint8_t *const to = cube->levels[level] + (size_t)face * coarse * coarse;
			for (uint32_t j = 0; j < coarse; j++) {
				const uint8_t *const upper = from + (size_t)(2 * j) * fine;
				const uint8_t *const lower = upper + fine;
				for (uint32_t i = 0; i < coarse; i++)
					to[(size_t)j * coarse + i] =
						(uint8_t)((upper[2 * i] + upper[2 * i + 1] + lower[2 * i] + lower[2 * i + 1] + 2) / 4);
			}
		}
	}
	return true;
}

void clouds_cube_free(CloudsCube *cube)
{
	for (uint32_t level = 0; level < CLOUDS_FACE_LEVELS; level++)
		free(cube->levels[level]);
	memset(cube, 0, sizeof *cube);
}

float clouds_cube_at(const CloudsCube *cube, Vec3 direction, uint32_t level)
{
	float s = 0.0f;
	float t = 0.0f;
	const uint32_t face = clouds_face_of(direction, &s, &t);
	const uint32_t side = CLOUDS_FACE_SIZE >> level;
	const uint32_t i = (uint32_t)fminf(fmaxf((s + 1.0f) / 2.0f * (float)side, 0.0f), (float)(side - 1));
	const uint32_t j = (uint32_t)fminf(fmaxf((t + 1.0f) / 2.0f * (float)side, 0.0f), (float)(side - 1));
	return (float)cube->levels[level][((size_t)face * side + j) * side + i] / 255.0f;
}

// A number from three, well mixed.
static uint32_t mix3(uint32_t x, uint32_t y, uint32_t z)
{
	uint32_t h = x * 0x8DA6B343u ^ y * 0xD8163841u ^ z * 0xCB1AB31Fu;
	h ^= h >> 15;
	h *= 0x2C1B3C6Du;
	h ^= h >> 12;
	h *= 0x297A2D39u;
	h ^= h >> 15;
	return h;
}

// How far a point of the unit cube is from the nearest of the points scattered one to a cell, `cells` cells a side,
// in cells: 0 at a point, up to about 1 between them. The cells repeat from each face to the one opposite.
static float nearest_point(float x, float y, float z, uint32_t cells, uint32_t seed)
{
	const float fx = x * (float)cells;
	const float fy = y * (float)cells;
	const float fz = z * (float)cells;
	const int32_t cx = (int32_t)fx;
	const int32_t cy = (int32_t)fy;
	const int32_t cz = (int32_t)fz;
	float nearest = 4.0f;
	for (int32_t k = -1; k <= 1; k++) {
		for (int32_t j = -1; j <= 1; j++) {
			for (int32_t i = -1; i <= 1; i++) {
				const uint32_t wx = (uint32_t)(cx + i + (int32_t)cells) % cells;
				const uint32_t wy = (uint32_t)(cy + j + (int32_t)cells) % cells;
				const uint32_t wz = (uint32_t)(cz + k + (int32_t)cells) % cells;
				const uint32_t h = mix3(wx + seed, wy + seed * 7, wz + seed * 13);
				const float px = (float)(cx + i) + (float)(h & 0x3FF) / 1024.0f;
				const float py = (float)(cy + j) + (float)(h >> 10 & 0x3FF) / 1024.0f;
				const float pz = (float)(cz + k) + (float)(h >> 20 & 0x3FF) / 1024.0f;
				const float d = (px - fx) * (px - fx) + (py - fy) * (py - fy) + (pz - fz) * (pz - fz);
				nearest = d < nearest ? d : nearest;
			}
		}
	}
	return sqrtf(nearest);
}

void clouds_clean_map(Gray *map)
{
	const uint32_t rows = map->height * (90 - UNSEEN_FROM_LAT) / 180;
	(void)gray_drop_near_white(map, 0, rows, UNSEEN_WHITE, UNSEEN_REACH);
	(void)gray_drop_near_white(map, map->height - rows, rows, UNSEEN_WHITE, UNSEEN_REACH);
	if (map->width <= 2 * EDGE_COLUMNS)
		return;
	// The first columns go evenly from the last column, their neighbour round the Earth, to the first one past
	// them.
	for (uint32_t y = 0; y < map->height; y++) {
		uint8_t *const row = map->pixels + (size_t)y * map->width;
		const float from = (float)row[map->width - 1];
		const float to = (float)row[EDGE_COLUMNS];
		for (uint32_t x = 0; x < EDGE_COLUMNS; x++)
			row[x] = (uint8_t)(from + (to - from) * (float)(x + 1) / (float)(EDGE_COLUMNS + 1) + 0.5f);
	}
}

// The brightest the ground is taken to be at a latitude, of 255.
static float ground_most(float lat)
{
	const float sin_lat = sinf(lat);
	const float past_equator = (LIFT_GROUND_MOST_POLE - LIFT_GROUND_MOST_EQUATOR) * sin_lat * sin_lat;
	return 255.0f * (LIFT_GROUND_MOST_EQUATOR + past_equator);
}

void clouds_lift_map(Gray *map)
{
	const uint32_t width = map->width;
	const uint32_t height = map->height;
	// What each cell holds at its darkest, leaving out what no satellite saw: under 0 for a cell hardly seen.
	float low[LIFT_CELLS_DOWN][LIFT_CELLS_ACROSS];
	for (uint32_t cy = 0; cy < LIFT_CELLS_DOWN; cy++) {
		for (uint32_t cx = 0; cx < LIFT_CELLS_ACROSS; cx++) {
			uint32_t counts[256] = { 0 };
			uint32_t all = 0;
			for (uint32_t y = cy * height / LIFT_CELLS_DOWN; y < (cy + 1) * height / LIFT_CELLS_DOWN; y++) {
				const uint8_t *const row = map->pixels + (size_t)y * width;
				for (uint32_t x = cx * width / LIFT_CELLS_ACROSS; x < (cx + 1) * width / LIFT_CELLS_ACROSS; x++) {
					counts[row[x]]++;
					all++;
				}
			}
			const uint32_t seen = all - counts[0];
			low[cy][cx] = -1.0f;
			if (seen == 0 || seen * 100 < all * LIFT_SEEN_LEAST_PERCENT)
				continue;
			uint32_t under = 0;
			for (uint32_t value = 1; value < 256 && low[cy][cx] < 0.0f; value++) {
				under += counts[value];
				if (under * 100 >= seen * LIFT_SHARE_PERCENT)
					low[cy][cx] = (float)value;
			}
		}
	}
	// The ground in a cell: as dark as it and the cells round it are at their darkest, and no brighter than ground
	// is at its latitude, so a storm wider than its surroundings is still cloud.
	float ground[LIFT_CELLS_DOWN][LIFT_CELLS_ACROSS];
	for (int32_t cy = 0; cy < LIFT_CELLS_DOWN; cy++) {
		const float most = ground_most((0.5f - ((float)cy + 0.5f) / LIFT_CELLS_DOWN) * APP_PI);
		for (int32_t cx = 0; cx < LIFT_CELLS_ACROSS; cx++) {
			float sum = 0.0f;
			uint32_t cells = 0;
			for (int32_t down = -1; down <= 1; down++) {
				for (int32_t across = -1; across <= 1; across++) {
					const int32_t y = cy + down;
					const int32_t x = (cx + across + LIFT_CELLS_ACROSS) % LIFT_CELLS_ACROSS;
					if (y < 0 || y >= LIFT_CELLS_DOWN || low[y][x] < 0.0f)
						continue;
					sum += low[y][x];
					cells++;
				}
			}
			ground[cy][cx] = cells > 0 ? fminf(sum / (float)cells, most) : most;
		}
	}
	uint8_t shown[256];
	for (uint32_t i = 0; i < 256; i++)
		shown[i] = (uint8_t)(255.0f * powf((float)i / 255.0f, LIFT_POWER) + 0.5f);
	for (uint32_t y = 0; y < height; y++) {
		// Between the cells' middles, the ground goes evenly from one cell's to the next's.
		const float fy = fminf(fmaxf(((float)y + 0.5f) * LIFT_CELLS_DOWN / (float)height - 0.5f, 0.0f),
			(float)(LIFT_CELLS_DOWN - 1));
		const uint32_t y0 = (uint32_t)fy;
		const uint32_t y1 = y0 + 1 < LIFT_CELLS_DOWN ? y0 + 1 : y0;
		const float ty = fy - (float)y0;
		uint8_t *const row = map->pixels + (size_t)y * width;
		for (uint32_t x = 0; x < width; x++) {
			const float fx = ((float)x + 0.5f) * LIFT_CELLS_ACROSS / (float)width - 0.5f + LIFT_CELLS_ACROSS;
			const uint32_t x0 = (uint32_t)fx % LIFT_CELLS_ACROSS;
			const uint32_t x1 = (x0 + 1) % LIFT_CELLS_ACROSS;
			const float tx = fx - floorf(fx);
			const float upper = ground[y0][x0] + (ground[y0][x1] - ground[y0][x0]) * tx;
			const float lower = ground[y1][x0] + (ground[y1][x1] - ground[y1][x0]) * tx;
			const float under = upper + (lower - upper) * ty + LIFT_MARGIN;
			const float cloud = ((float)row[x] - under) / (255.0f - under);
			row[x] = shown[(uint32_t)(fminf(fmaxf(cloud, 0.0f), 1.0f) * 255.0f + 0.5f)];
		}
	}
}

void clouds_noise(uint8_t *values)
{
	static float billows[CLOUDS_NOISE_SIZE * CLOUDS_NOISE_SIZE * CLOUDS_NOISE_SIZE];
	const uint32_t side = CLOUDS_NOISE_SIZE;
	float least = 1e9f;
	float most = -1e9f;
	for (uint32_t k = 0; k < side; k++) {
		for (uint32_t j = 0; j < side; j++) {
			for (uint32_t i = 0; i < side; i++) {
				const float x = ((float)i + 0.5f) / (float)side;
				const float y = ((float)j + 0.5f) / (float)side;
				const float z = ((float)k + 0.5f) / (float)side;
				// A blob about each scattered point: large ones, with ones half their size on them, and half that.
				const float large = 1.0f - fminf(nearest_point(x, y, z, 4, 1), 1.0f);
				const float lesser = 1.0f - fminf(nearest_point(x, y, z, 8, 2), 1.0f);
				const float least_of = 1.0f - fminf(nearest_point(x, y, z, 16, 3), 1.0f);
				const float value = 0.58f * large + 0.30f * lesser + 0.12f * least_of;
				billows[(k * side + j) * side + i] = value;
				least = fminf(least, value);
				most = fmaxf(most, value);
			}
		}
	}
	for (uint32_t i = 0; i < side * side * side; i++)
		values[i] = (uint8_t)((billows[i] - least) / (most - least) * 255.0f + 0.5f);
}

void clouds_layer(float camera_height, CloudsLayer *layer)
{
	const float taller = fminf(fmaxf(camera_height / TRUE_UNDER, 1.0f), TALLEST);
	layer->base = TRUE_BASE * taller;
	layer->top = TRUE_TOP * taller;
	layer->frequency = NOISE_FREQUENCY;
	layer->amount = NOISE_AMOUNT;
	layer->light_reach = (layer->top - layer->base) * 0.30f;
	layer->face = (float)CLOUDS_FACE_SIZE;
	const float falls = fminf(fmaxf((camera_height - CLEAR_WHOLE_UNDER) / (CLEAR_NONE_OVER - CLEAR_WHOLE_UNDER),
		0.0f), 1.0f);
	layer->clear = CLEAR_TIMES * fmaxf(camera_height - layer->base, 0.0f) *
		(1.0f - falls * falls * (3.0f - 2.0f * falls));
	memcpy(layer->crisp, CRISP, sizeof layer->crisp);
	memcpy(layer->soft, SOFT, sizeof layer->soft);
}

void clouds_layer_for(const Camera *camera, CloudsLayer *layer)
{
	const float far =
		fminf(fmaxf((camera->clear - LIFT_WHOLE_UNDER) / (LIFT_NONE_OVER - LIFT_WHOLE_UNDER), 0.0f), 1.0f);
	const float lift = fmaxf(camera->under, 0.0f) * (1.0f - far * far * (3.0f - 2.0f * far));
	clouds_layer(camera->height - lift, layer);
	layer->base += lift;
	layer->top += lift;
	const Vec3 up = vec3_normalize(camera->eye);
	layer->clear /= fminf(fmaxf(-vec3_dot(camera->forward, up), CLEAR_SLANT_LEAST), 1.0f);
}

float clouds_hide_air(const CloudsLayer *layer, float camera_height)
{
	return fminf(fmaxf(2.0f - camera_height / layer->top, 0.0f), 1.0f);
}

float clouds_shadow(float camera_height)
{
	const float far = fminf(fmaxf((camera_height - SHADOW_NEAR) / (SHADOW_FAR - SHADOW_NEAR), 0.0f), 1.0f);
	return CLOUDS_SHADOW * (SHADOW_NEAR_SHARE + (1.0f - SHADOW_NEAR_SHARE) * far * far * (3.0f - 2.0f * far));
}

float clouds_shadow_height(const CloudsLayer *layer)
{
	return layer->base + (layer->top - layer->base) * 0.4f;
}

// Whether the ray through a place of the frame, across and up from -1 to 1, meets the ground: a sphere a
// little under the unit one, for the land that lies under the sea's level.
static bool meets_ground(const Camera *camera, float across, float up)
{
	static const float GROUND_SPARE = 0.0001f;
	const float x = across * camera->tan_half_fov_x;
	const float y = up * camera->tan_half_fov_y;
	const Vec3 ray = {
		camera->forward.x + camera->right.x * x + camera->up.x * y,
		camera->forward.y + camera->right.y * x + camera->up.y * y,
		camera->forward.z + camera->right.z * x + camera->up.z * y,
	};
	const float along = -vec3_dot(camera->eye, ray);
	if (along <= 0.0f)
		return false;
	// The ray's nearest point to the centre is inside the sphere.
	const float long2 = vec3_dot(ray, ray);
	const float ground = 1.0f - GROUND_SPARE;
	return vec3_dot(camera->eye, camera->eye) * long2 - along * along < ground * ground * long2;
}

bool clouds_bounds(const CloudsLayer *layer, const Camera *camera, uint32_t width, uint32_t height, uint32_t rect[4])
{
	// The layer's top is a sphere about the Earth's centre, which lies at -eye from the camera: across, up and ahead
	// of it by these.
	const float radius = 1.0f + layer->top;
	const float across[2] = { -vec3_dot(camera->eye, camera->right), -vec3_dot(camera->eye, camera->up) };
	const float ahead = -vec3_dot(camera->eye, camera->forward);
	const float tangents[2] = { camera->tan_half_fov_x, camera->tan_half_fov_y };
	// How far across and up the frame the sphere reaches, from -1 at the left and the bottom to 1.
	float low[2] = { -1.0f, -1.0f };
	float high[2] = { 1.0f, 1.0f };
	for (uint32_t axis = 0; axis < 2; axis++) {
		// Seen along the frame's other axis the sphere is a circle, and it ends where the two lines from the camera
		// that touch the circle go: the way to its centre turned by the angle of half the circle, either way. With
		// the camera inside the circle it has no end.
		const float a = across[axis];
		const float from_centre = a * a + ahead * ahead;
		if (from_centre <= radius * radius)
			continue;
		const float touch = sqrtf(from_centre - radius * radius);
		const float ahead_low = ahead * touch + a * radius;
		const float ahead_high = ahead * touch - a * radius;
		// Neither line goes ahead of the camera: the sphere is behind it.
		if (ahead_low <= 0.0f && ahead_high <= 0.0f)
			return false;
		// A line that goes behind the camera leaves that side of the frame open.
		if (ahead_low > 0.0f)
			low[axis] = fmaxf((a * touch - ahead * radius) / ahead_low / tangents[axis], -1.0f);
		if (ahead_high > 0.0f)
			high[axis] = fminf((a * touch + ahead * radius) / ahead_high / tangents[axis], 1.0f);
		if (low[axis] >= high[axis])
			return false;
	}
	// From under the layer's base a ray that meets the ground has no cloud before it, so only the rows of the
	// frame with a ray that clears the ground have any: from a street looking down, none. The rays that meet
	// the ground are a cone, and a row's rays lie between its corners', so a row whose corners all meet it has
	// no ray that doesn't.
	if (camera->height < layer->base && height > 0) {
		float lowest = 2.0f;
		for (uint32_t row = 0; row < height; row++) {
			const float top = 1.0f - 2.0f * (float)row / (float)height;
			const float bottom = 1.0f - 2.0f * (float)(row + 1) / (float)height;
			if (!meets_ground(camera, -1.0f, top) || !meets_ground(camera, 1.0f, top) ||
				!meets_ground(camera, -1.0f, bottom) || !meets_ground(camera, 1.0f, bottom))
				lowest = bottom;
		}
		if (lowest > 1.0f)
			return false;
		low[1] = fmaxf(low[1], lowest);
		if (low[1] >= high[1])
			return false;
	}
	// In pixels, with two to spare all round; the frame's rows count down from its top.
	const float spare = 2.0f;
	const float left = fmaxf(floorf((low[0] + 1.0f) / 2.0f * (float)width - spare), 0.0f);
	const float right = fminf(ceilf((high[0] + 1.0f) / 2.0f * (float)width + spare), (float)width);
	const float top = fmaxf(floorf((1.0f - high[1]) / 2.0f * (float)height - spare), 0.0f);
	const float bottom = fminf(ceilf((1.0f - low[1]) / 2.0f * (float)height + spare), (float)height);
	rect[0] = (uint32_t)left;
	rect[1] = (uint32_t)top;
	rect[2] = (uint32_t)(right - left);
	rect[3] = (uint32_t)(bottom - top);
	return true;
}

void clouds_constants(const CloudsLayer *layer, const Camera *camera, Vec3 sun, float amount, uint32_t height,
	float constants[CLOUDS_CONSTANTS])
{
	const float base = 1.0f + layer->base;
	const float top = 1.0f + layer->top;
	// The angle a pixel covers, and how many of the cube's finest texels an Earth radius away that is.
	const float pixel = 2.0f * camera->tan_half_fov_y / (float)height;
	const float along = layer->face / (APP_PI / 2.0f);
	const float texels = pixel * along;
	// Whether the camera is under the layer's top, and so inside the layer or below it.
	const float within = vec3_dot(camera->eye, camera->eye) <= top * top ? 1.0f : 0.0f;
	// From a place to where its shade is looked for, toward the sun, in the noise's repeats.
	const float reach = layer->light_reach * layer->frequency;
	const float haze = expf(-fmaxf(camera->height, 0.0f) / HAZE_HEIGHT) / HAZE_REACH;
	const float values[CLOUDS_CONSTANTS] = {
		camera->eye.x, camera->eye.y, camera->eye.z, amount,
		sun.x, sun.y, sun.z, within,
		base * base, top * top, base, 1.0f / (layer->top - layer->base),
		CLOUDS_CLEAR, 1.0f / (CLOUDS_FULL - CLOUDS_CLEAR), layer->light_reach, texels,
		layer->frequency, layer->amount, layer->light_reach / (layer->top - layer->base), haze,
		sun.x * reach, sun.y * reach, sun.z * reach, layer->clear,
		layer->crisp[0], layer->crisp[1], layer->crisp[2], layer->crisp[3],
		layer->soft[0], layer->soft[1], layer->soft[2], layer->soft[3],
		0.5f * along, 1.0f / along, 0.0f, 0.0f,
	};
	memcpy(constants, values, sizeof values);
}
