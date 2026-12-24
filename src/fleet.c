// The traffic's vehicles (fleet.h): the file's reader, the shadow's sheet, and the constants a vehicle is drawn
// with.

#include "fleet.h"

#include <math.h>
#include <string.h>

#include "car.h"

// The shadow's sheet: how far past the vehicle's outline it reaches and how far inside it is at its darkest,
// how high over the road it lies, metres, and how dark it is, of 1.
static const float SHADOW_PAST = 0.8f;
static const float SHADOW_IN = 0.4f;
static const float SHADOW_LIFT = 0.05f;
static const float SHADOW_DARK = 0.62f;
// The same of the sheet under somebody on foot: half as wide as it is at its darkest, and how far past that.
static const float WALKER_SHADOW_HALF = 0.24f;
static const float WALKER_SHADOW_PAST = 0.30f;
static const float WALKER_SHADOW_DARK = 0.50f;

static uint32_t u32_at(const uint8_t *at)
{
	return (uint32_t)at[0] << 24 | (uint32_t)at[1] << 16 | (uint32_t)at[2] << 8 | at[3];
}

static float metres_at(const uint8_t *at)
{
	return (float)(int32_t)u32_at(at) / 100000.0f;
}

bool fleet_open(Fleet *fleet, const void *file, size_t size_bytes)
{
	memset(fleet, 0, sizeof *fleet);
	const uint8_t *const bytes = file;
	if (!bytes || size_bytes < FLEET_HEADER_BYTES || memcmp(bytes, FLEET_MAGIC, 4) != 0)
		return false;
	const uint32_t models = u32_at(bytes + 4);
	const uint32_t pictures = u32_at(bytes + 8);
	const uint32_t vertices = u32_at(bytes + 12);
	const uint32_t indices = u32_at(bytes + 16);
	const uint32_t words = u32_at(bytes + 20);
	const uint32_t poses = u32_at(bytes + 24);
	if (models == 0 || models > FLEET_MODELS_MAX || pictures == 0 || pictures > FLEET_PICTURES_MAX ||
		vertices > 1u << 22 || indices > 1u << 24 || words > 1u << 26 || poses > FLEET_POSES_MAX)
		return false;
	const size_t tables = FLEET_HEADER_BYTES + (size_t)models * FLEET_MODEL_BYTES + FLEET_WALKER_BYTES +
		(size_t)poses * 4 + (size_t)pictures * FLEET_PICTURE_BYTES;
	const size_t whole = tables + (size_t)vertices * FLEET_VERTEX_BYTES + (size_t)indices * 2 + (size_t)words * 2;
	if (size_bytes < whole)
		return false;
	const uint8_t *at = bytes + FLEET_HEADER_BYTES;
	for (uint32_t i = 0; i < models; i++) {
		FleetModel *const model = &fleet->models[i];
		model->kind = u32_at(at);
		model->painted = u32_at(at + 4) != 0;
		model->first_vertex = u32_at(at + 8);
		model->vertex_count = u32_at(at + 12);
		model->length_m = metres_at(at + 16);
		model->width_m = metres_at(at + 20);
		model->height_m = metres_at(at + 24);
		model->reach_m = metres_at(at + 28);
		model->wheel_radius = metres_at(at + 32);
		model->share = (float)u32_at(at + 36) / 1000.0f;
		at += 10 * 4;
		if (model->kind >= TRAFFIC_CLASSES || model->vertex_count > 65535 || model->first_vertex > vertices ||
			model->vertex_count > vertices - model->first_vertex || !(model->reach_m > 0.5f) ||
			!(model->length_m > 1.0f) || !(model->width_m > 0.5f))
			return false;
		for (uint32_t part = 0; part < FLEET_PARTS; part++) {
			FleetPart *const to = &model->parts[part];
			to->first_index = u32_at(at);
			to->index_count = u32_at(at + 4);
			to->picture = u32_at(at + 8);
			to->marks = u32_at(at + 12);
			for (int axis = 0; axis < 3; axis++)
				to->middle[axis] = metres_at(at + 16 + axis * 4);
			at += FLEET_PART_BYTES;
			if (to->first_index > indices || to->index_count > indices - to->first_index || to->index_count % 3 != 0 ||
				to->picture >= pictures || to->marks >= pictures)
				return false;
		}
		// A vehicle with no body is none.
		if (model->parts[FLEET_BODY].index_count == 0)
			return false;
	}
	// Somebody on foot: every pose with as many vertices as any other, all within the file's.
	FleetWalker *const walker = &fleet->walker;
	walker->first_index = u32_at(at);
	walker->index_count = u32_at(at + 4);
	walker->picture = u32_at(at + 8);
	walker->marks = u32_at(at + 12);
	walker->vertex_count = u32_at(at + 16);
	walker->height_m = metres_at(at + 20);
	walker->width_m = metres_at(at + 24);
	walker->reach_m = metres_at(at + 28);
	walker->stride_m = metres_at(at + 32);
	at += FLEET_WALKER_BYTES;
	for (uint32_t pose = 0; pose < poses; pose++) {
		walker->first_vertex[pose] = u32_at(at);
		at += 4;
		if (walker->first_vertex[pose] > vertices || walker->vertex_count > vertices - walker->first_vertex[pose])
			return false;
	}
	if (poses > 0 && (walker->vertex_count == 0 || walker->vertex_count > 65535 || walker->index_count == 0 ||
		walker->index_count % 3 != 0 || walker->first_index > indices ||
		walker->index_count > indices - walker->first_index || walker->picture >= pictures ||
		walker->marks >= pictures || !(walker->reach_m > 0.5f) || !(walker->height_m > 0.5f) ||
		!(walker->reach_m >= walker->height_m) || !(walker->stride_m > 0.3f)))
		return false;
	for (uint32_t i = 0; i < pictures; i++) {
		FleetPicture *const picture = &fleet->pictures[i];
		picture->width = u32_at(at);
		picture->height = u32_at(at + 4);
		picture->levels = u32_at(at + 8);
		picture->first_word = u32_at(at + 12);
		picture->word_count = u32_at(at + 16);
		at += FLEET_PICTURE_BYTES;
		if (picture->width < 4 || picture->height < 4 || picture->width % 4 != 0 || picture->height % 4 != 0 ||
			picture->width > 2048 || picture->height > 2048 || picture->levels == 0 || picture->levels > 3 ||
			picture->first_word > words || picture->word_count > words - picture->first_word)
			return false;
		// Its levels, each a quarter of the one before, must be all there.
		size_t wanted = 0;
		for (uint32_t level = 0; level < picture->levels; level++)
			wanted += (size_t)(picture->width >> level) * (picture->height >> level) / 4;
		if (wanted != picture->word_count)
			return false;
	}
	fleet->model_count = models;
	fleet->picture_count = pictures;
	fleet->vertex_count = vertices;
	fleet->index_count = indices;
	fleet->word_count = words;
	fleet->vertices = at;
	fleet->indices = fleet->vertices + (size_t)vertices * FLEET_VERTEX_BYTES;
	fleet->words = fleet->indices + (size_t)indices * 2;
	// No index may point past its model's vertices, nor past a pose's.
	for (uint32_t k = 0; k < (poses ? walker->index_count : 0); k++)
		if (fleet_index(fleet, walker->first_index + k) >= walker->vertex_count)
			return false;
	walker->pose_count = poses;
	for (uint32_t i = 0; i < models; i++) {
		const FleetModel *const model = &fleet->models[i];
		for (uint32_t part = 0; part < FLEET_PARTS; part++)
			for (uint32_t k = 0; k < model->parts[part].index_count; k++)
				if (fleet_index(fleet, model->parts[part].first_index + k) >= model->vertex_count)
					return false;
	}
	return true;
}

uint32_t fleet_word(const Fleet *fleet, uint32_t vertex, uint32_t word)
{
	return u32_at(fleet->vertices + ((size_t)vertex * FLEET_VERTEX_WORDS + word) * 4);
}

uint32_t fleet_index(const Fleet *fleet, uint32_t index)
{
	const uint8_t *const at = fleet->indices + (size_t)index * 2;
	return (uint32_t)at[0] << 8 | at[1];
}

uint16_t fleet_picture_word(const Fleet *fleet, uint32_t word)
{
	const uint8_t *const at = fleet->words + (size_t)word * 2;
	return (uint16_t)((uint32_t)at[0] << 8 | at[1]);
}

void fleet_vertex_place(const FleetModel *model, const uint32_t words[FLEET_VERTEX_WORDS], float place[3],
	float normal[3], float coords[2])
{
	place[0] = (float)(int16_t)(words[0] & 0xFFFFu) / 32767.0f * model->reach_m;
	place[1] = (float)(int16_t)(words[0] >> 16) / 32767.0f * model->reach_m;
	place[2] = (float)(int16_t)(words[1] & 0xFFFFu) / 32767.0f * model->reach_m;
	coords[0] = (float)(int16_t)(words[2] & 0xFFFFu) / 32767.0f;
	coords[1] = (float)(int16_t)(words[2] >> 16) / 32767.0f;
	for (int axis = 0; axis < 3; axis++)
		normal[axis] = (float)(int8_t)((words[4] >> (axis * 8)) & 0xFFu) / 127.0f;
}

uint32_t fleet_traffic_models(const Fleet *fleet, TrafficModel models[FLEET_MODELS_MAX])
{
	for (uint32_t i = 0; i < fleet->model_count; i++) {
		const FleetModel *const from = &fleet->models[i];
		models[i] = (TrafficModel){ .type = (uint8_t)from->kind, .painted = from->painted, .length_m = from->length_m,
			.width_m = from->width_m, .share = from->share };
	}
	return fleet->model_count;
}

static uint32_t share_of(float value, float whole)
{
	const float share = fminf(fmaxf(value / whole, -1.0f), 1.0f);
	return (uint32_t)(uint16_t)(int16_t)lroundf(share * 32767.0f);
}

// A sheet: what its vertices' shares are of, half the outline it is the shadow of, how far past that it
// reaches, how far inside it is at its darkest, and how dark that is.
typedef struct {
	float reach_m;
	float half_x;
	float half_z;
	float past;
	float in;
	float dark;
} Sheet;

static void shadow_sheet(const Sheet *sheet, uint32_t words[FLEET_SHADOW_VERTICES][FLEET_VERTEX_WORDS],
	uint16_t indices[FLEET_SHADOW_INDICES])
{
	// The sheet may reach no further than a vertex can say.
	const float most = sheet->reach_m * 0.99f;
	const float half_x = sheet->half_x;
	const float half_z = sheet->half_z;
	const float reach_x = fminf(half_x + sheet->past, most);
	const float reach_z = fminf(half_z + sheet->past, most);
	for (uint32_t along = 0; along < FLEET_SHADOW_ALONG; along++) {
		for (uint32_t across = 0; across < FLEET_SHADOW_ACROSS; across++) {
			const float x = -reach_x + 2.0f * reach_x * (float)across / (float)(FLEET_SHADOW_ACROSS - 1);
			const float z = -reach_z + 2.0f * reach_z * (float)along / (float)(FLEET_SHADOW_ALONG - 1);
			// How far outside the vehicle's own outline, drawn in a little: darkest within it, gone at the edge.
			const float out_x = fmaxf(fabsf(x) - (half_x - sheet->in), 0.0f);
			const float out_z = fmaxf(fabsf(z) - (half_z - sheet->in), 0.0f);
			const float out = sqrtf(out_x * out_x + out_z * out_z) / (sheet->past + sheet->in);
			const float left = fmaxf(1.0f - out, 0.0f);
			const bool edge = across == 0 || along == 0 || across == FLEET_SHADOW_ACROSS - 1 ||
				along == FLEET_SHADOW_ALONG - 1;
			const float dark = edge ? 0.0f : sheet->dark * left * left * (3.0f - 2.0f * left);
			uint32_t *const vertex = words[along * FLEET_SHADOW_ACROSS + across];
			vertex[0] = share_of(x, sheet->reach_m) | share_of(SHADOW_LIFT, sheet->reach_m) << 16;
			vertex[1] = share_of(z, sheet->reach_m);
			vertex[2] = 0;
			vertex[3] = share_of(dark, 1.0f) << 16;
			vertex[4] = 127u << 8;
		}
	}
	uint32_t count = 0;
	for (uint32_t along = 0; along + 1 < FLEET_SHADOW_ALONG; along++) {
		for (uint32_t across = 0; across + 1 < FLEET_SHADOW_ACROSS; across++) {
			const uint16_t corner = (uint16_t)(along * FLEET_SHADOW_ACROSS + across);
			indices[count++] = corner;
			indices[count++] = (uint16_t)(corner + 1);
			indices[count++] = (uint16_t)(corner + FLEET_SHADOW_ACROSS);
			indices[count++] = (uint16_t)(corner + 1);
			indices[count++] = (uint16_t)(corner + FLEET_SHADOW_ACROSS + 1);
			indices[count++] = (uint16_t)(corner + FLEET_SHADOW_ACROSS);
		}
	}
}

void fleet_shadow(const FleetModel *model, uint32_t words[FLEET_SHADOW_VERTICES][FLEET_VERTEX_WORDS],
	uint16_t indices[FLEET_SHADOW_INDICES])
{
	const Sheet sheet = { .reach_m = model->reach_m, .half_x = model->width_m * 0.5f,
		.half_z = model->length_m * 0.5f, .past = SHADOW_PAST, .in = SHADOW_IN, .dark = SHADOW_DARK };
	shadow_sheet(&sheet, words, indices);
}

void fleet_walker_shadow(const FleetWalker *walker, uint32_t words[FLEET_SHADOW_VERTICES][FLEET_VERTEX_WORDS],
	uint16_t indices[FLEET_SHADOW_INDICES])
{
	// As wide as their shoulders and a stride's half long: the sun's own shadow of them isn't drawn, only the
	// dark under them that says they stand on the ground.
	const Sheet sheet = { .reach_m = walker->reach_m, .half_x = WALKER_SHADOW_HALF, .half_z = WALKER_SHADOW_HALF * 1.2f,
		.past = WALKER_SHADOW_PAST, .in = WALKER_SHADOW_HALF * 0.7f, .dark = WALKER_SHADOW_DARK };
	shadow_sheet(&sheet, words, indices);
}

void fleet_walker_place(const FleetWalker *walker, const uint32_t words[FLEET_VERTEX_WORDS], float place[3],
	float normal[3], float coords[2])
{
	const FleetModel as_model = { .reach_m = walker->reach_m };
	fleet_vertex_place(&as_model, words, place, normal, coords);
}

uint32_t fleet_walker_pose(const FleetWalker *walker, float stride)
{
	if (walker->pose_count == 0)
		return 0;
	const float through = stride - floorf(stride);
	const uint32_t pose = (uint32_t)(through * (float)walker->pose_count);
	return pose < walker->pose_count ? pose : walker->pose_count - 1;
}

// A number's bits stirred, so that looks one after another have nothing in common.
static uint32_t stirred(uint32_t value)
{
	value ^= value >> 16;
	value *= 0x7FEB352Du;
	value ^= value >> 15;
	value *= 0x846CA68Bu;
	value ^= value >> 16;
	return value;
}

void fleet_walker_look(uint32_t look, FleetLook *out)
{
	// Shirts are every colour, shorts are mostly dark or khaki; hair from black to grey, and skin from the
	// picture's own, which is light, to dark.
	static const float SHIRTS[][3] = {
		{ 0.86f, 0.86f, 0.84f }, { 0.07f, 0.07f, 0.08f }, { 0.09f, 0.13f, 0.32f }, { 0.56f, 0.07f, 0.07f },
		{ 0.42f, 0.43f, 0.45f }, { 0.36f, 0.56f, 0.76f }, { 0.13f, 0.36f, 0.19f }, { 0.82f, 0.66f, 0.16f },
		{ 0.80f, 0.36f, 0.09f }, { 0.80f, 0.46f, 0.56f }, { 0.34f, 0.23f, 0.52f }, { 0.11f, 0.42f, 0.42f },
	};
	static const float SHORTS[][3] = {
		{ 0.52f, 0.43f, 0.30f }, { 0.08f, 0.10f, 0.20f }, { 0.07f, 0.07f, 0.08f }, { 0.35f, 0.36f, 0.38f },
		{ 0.22f, 0.32f, 0.48f }, { 0.27f, 0.30f, 0.16f },
	};
	static const float HAIR[][3] = {
		{ 0.06f, 0.05f, 0.05f }, { 0.17f, 0.11f, 0.07f }, { 0.30f, 0.19f, 0.11f }, { 0.66f, 0.52f, 0.30f },
		{ 0.52f, 0.52f, 0.53f }, { 0.38f, 0.16f, 0.08f }, { 0.10f, 0.08f, 0.07f },
	};
	static const float SKIN[][3] = {
		{ 1.00f, 1.00f, 1.00f }, { 0.94f, 0.90f, 0.86f }, { 0.80f, 0.72f, 0.64f }, { 0.60f, 0.50f, 0.44f },
		{ 0.42f, 0.34f, 0.30f },
	};
	const uint32_t bits = stirred(look * 2u + 1u);
	memcpy(out->shirt, SHIRTS[bits % (sizeof SHIRTS / sizeof SHIRTS[0])], sizeof out->shirt);
	memcpy(out->shorts, SHORTS[(bits >> 8) % (sizeof SHORTS / sizeof SHORTS[0])], sizeof out->shorts);
	memcpy(out->hair, HAIR[(bits >> 14) % (sizeof HAIR / sizeof HAIR[0])], sizeof out->hair);
	memcpy(out->skin, SKIN[(bits >> 20) % (sizeof SKIN / sizeof SKIN[0])], sizeof out->skin);
	// From a little shorter than the model to a little taller.
	out->scale = 0.90f + 0.16f * (float)(bits >> 26) / 63.0f;
}

void fleet_towards(const FleetGround *ground, float east, float north, double towards[3])
{
	double length = 0.0;
	for (int axis = 0; axis < 3; axis++) {
		towards[axis] = ground->middle[axis] + ground->east[axis] * (double)east + ground->north[axis] * (double)north;
		length += towards[axis] * towards[axis];
	}
	length = sqrt(length);
	for (int axis = 0; axis < 3; axis++)
		towards[axis] /= length;
}

void fleet_axes(const FleetGround *ground, const FleetStand *stand, double towards[3], float left[3], float up[3],
	float ahead[3])
{
	fleet_towards(ground, stand->east, stand->north, towards);
	// The way it faces along the ground: east and north as the window has them there, with whatever of them
	// isn't level taken off.
	const double sin_heading = sin((double)stand->heading);
	const double cos_heading = cos((double)stand->heading);
	double level[3];
	double along = 0.0;
	for (int axis = 0; axis < 3; axis++) {
		level[axis] = ground->east[axis] * sin_heading + ground->north[axis] * cos_heading;
		along += level[axis] * towards[axis];
	}
	double length = 0.0;
	for (int axis = 0; axis < 3; axis++) {
		level[axis] -= towards[axis] * along;
		length += level[axis] * level[axis];
	}
	length = sqrt(length);
	for (int axis = 0; axis < 3; axis++)
		level[axis] = length > 0.0 ? level[axis] / length : 0.0;
	const double sin_pitch = sin((double)stand->pitch);
	const double cos_pitch = cos((double)stand->pitch);
	double faces[3];
	double over[3];
	for (int axis = 0; axis < 3; axis++) {
		faces[axis] = level[axis] * cos_pitch + towards[axis] * sin_pitch;
		over[axis] = towards[axis] * cos_pitch - level[axis] * sin_pitch;
	}
	// Its left is its up crossed with the way it faces.
	left[0] = (float)(over[1] * faces[2] - over[2] * faces[1]);
	left[1] = (float)(over[2] * faces[0] - over[0] * faces[2]);
	left[2] = (float)(over[0] * faces[1] - over[1] * faces[0]);
	for (int axis = 0; axis < 3; axis++) {
		up[axis] = (float)over[axis];
		ahead[axis] = (float)faces[axis];
	}
}

void fleet_part_constants(const FleetGround *ground, const FleetModel *model, uint32_t part, const FleetStand *stand,
	bool turned, const double eye[3], float constants[FLEET_VERTEX_CONSTANTS])
{
	double towards[3];
	float left[3];
	float up[3];
	float ahead[3];
	fleet_axes(ground, stand, towards, left, up, ahead);
	// A part's own axes in the vehicle's: the body's are the vehicle's, and a wheel's are rolled about its axle,
	// then steered about its upright if it is a front one (as the car's are, src/car.c).
	float own[3][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
	float shift[3] = { 0, 0, 0 };
	if (turned && part != FLEET_BODY && part < FLEET_PARTS && model->wheel_radius > 0.05f) {
		const double around = 2.0 * 3.14159265358979 * (double)model->wheel_radius;
		const float spin = (float)(fmod((double)stand->rolled, around) / (double)model->wheel_radius);
		// To the left over 0 here, as the car's is.
		const float steer = part == FLEET_WHEELS_REAR ? 0.0f : -stand->steer;
		const float sin_spin = sinf(spin);
		const float cos_spin = cosf(spin);
		const float sin_steer = sinf(steer);
		const float cos_steer = cosf(steer);
		own[0][0] = cos_steer;
		own[0][1] = 0.0f;
		own[0][2] = -sin_steer;
		own[1][0] = sin_spin * sin_steer;
		own[1][1] = cos_spin;
		own[1][2] = sin_spin * cos_steer;
		own[2][0] = cos_spin * sin_steer;
		own[2][1] = -sin_spin;
		own[2][2] = cos_spin * cos_steer;
		// Its vertices are in the vehicle's axes, so what turns them about the wheel's middle also has to put
		// that middle back where it was.
		const float *const middle = model->parts[part].middle;
		for (int axis = 0; axis < 3; axis++)
			shift[axis] = middle[axis] -
				(own[0][axis] * middle[0] + own[1][axis] * middle[1] + own[2][axis] * middle[2]);
	}
	const double lift = 1.0 + (double)stand->height / ground->radius_m;
	const float reach = (float)((double)model->reach_m / ground->radius_m);
	for (int axis = 0; axis < 3; axis++) {
		const double at = towards[axis] * lift + ((double)left[axis] * (double)shift[0] +
			(double)up[axis] * (double)shift[1] + (double)ahead[axis] * (double)shift[2]) / ground->radius_m;
		constants[axis] = (float)(at - eye[axis]);
		for (int k = 0; k < 3; k++)
			constants[4 + k * 4 + axis] = (left[axis] * own[k][0] + up[axis] * own[k][1] + ahead[axis] * own[k][2]) * reach;
	}
	// 1 over the reach: the axes, each as long as the reach, are a unit long by it for the normal.
	constants[3] = 1.0f / reach;
	constants[7] = constants[11] = constants[15] = 0.0f;
}

void fleet_walker_constants(const FleetGround *ground, const FleetWalker *walker, const FleetStand *stand,
	float scale, const double eye[3], float constants[FLEET_VERTEX_CONSTANTS])
{
	// A vertex's shares are of the reach, so a taller walker is one of a longer reach.
	const FleetModel as_model = { .reach_m = walker->reach_m * scale };
	const FleetStand upright = { .east = stand->east, .north = stand->north, .height = stand->height,
		.heading = stand->heading };
	fleet_part_constants(ground, &as_model, FLEET_BODY, &upright, false, eye, constants);
}

void fleet_pixel_constants(const double towards[3], const float sun[3], const float paint[3], float shown,
	bool braking, bool shadow, float constants[FLEET_PIXEL_CONSTANTS])
{
	_Static_assert((int)FLEET_PIXEL_CONSTANTS == (int)CAR_PIXEL_CONSTANTS + 12,
		"a vehicle is lit as the car is, and a walker has three colours more");
	// The hour's light is the car's own sums: only where it stands and its brake matter to them.
	Car car;
	memset(&car, 0, sizeof car);
	memcpy(car.towards, towards, sizeof car.towards);
	car.braking = braking;
	car_pixel_constants(&car, sun, shadow, constants);
	constants[24] = paint[0];
	constants[25] = paint[1];
	constants[26] = paint[2];
	constants[27] = shown;
	// A vehicle is nobody: it has neither shorts nor hair, and its picture is as it is.
	for (int i = 28; i < 36; i++)
		constants[i] = 0.0f;
	constants[36] = constants[37] = constants[38] = 1.0f;
	constants[39] = 0.0f;
}

void fleet_walker_pixel_constants(const double towards[3], const float sun[3], const FleetLook *look,
	float shown, bool shadow, float constants[FLEET_PIXEL_CONSTANTS])
{
	fleet_pixel_constants(towards, sun, look->shirt, shown, false, shadow, constants);
	memcpy(constants + 28, look->shorts, sizeof look->shorts);
	constants[31] = 1.0f;
	memcpy(constants + 32, look->hair, sizeof look->hair);
	memcpy(constants + 36, look->skin, sizeof look->skin);
}
