#include "camera.h"

// The sky is drawn as directions from the camera, a unit away.
static const float SKY_NEAR = 0.1f;
static const float SKY_FAR = 10.0f;
// The near plane as a share of the height above the land under the camera: the ground straight below is the
// nearest thing there is, but for a slope beside it, and it is never in a corner of the frame. The height is
// taken as no less than a few metres.
static const float NEAR_SHARE = 0.4f;
static const float CLEAR_LEAST = 8e-7f;
// The far plane is a little past the furthest land there can be: the sea's horizon, and as far past it again as
// a mountain 9 km high shows from.
static const float FAR_MARGIN = 1.05f;
static const float PEAKS_PAST = 0.0532f;

void camera_update(Camera *camera, float aspect)
{
	// The ground's own axes at the place looked at, then the two along the ground the heading picks.
	const double cos_lat = cos(camera->lat);
	const double place[3] = { cos_lat * sin(camera->lon), sin(camera->lat), cos_lat * cos(camera->lon) };
	const Vec3 ground = { (float)place[0], (float)place[1], (float)place[2] };
	const Vec3 east = vec3_normalize(vec3_cross((Vec3){ 0, 1, 0 }, ground));
	const Vec3 north = vec3_cross(ground, east);
	const float sin_heading = sinf(camera->heading);
	const float cos_heading = cosf(camera->heading);
	const Vec3 ahead = vec3_add(vec3_scale(north, cos_heading), vec3_scale(east, sin_heading));
	const float sin_tilt = sinf(camera->tilt);
	const float cos_tilt = cosf(camera->tilt);
	camera->right = vec3_sub(vec3_scale(east, cos_heading), vec3_scale(north, sin_heading));
	camera->forward = vec3_sub(vec3_scale(ahead, sin_tilt), vec3_scale(ground, cos_tilt));
	camera->up = vec3_add(vec3_scale(ahead, cos_tilt), vec3_scale(ground, sin_tilt));
	// The place looked at is on the land, which stands above the sphere.
	const double lift = 1.0 + (double)camera->ground;
	camera->eye_exact[0] = place[0] * lift - (double)camera->forward.x * (double)camera->altitude;
	camera->eye_exact[1] = place[1] * lift - (double)camera->forward.y * (double)camera->altitude;
	camera->eye_exact[2] = place[2] * lift - (double)camera->forward.z * (double)camera->altitude;
	camera->eye = (Vec3){ (float)camera->eye_exact[0], (float)camera->eye_exact[1], (float)camera->eye_exact[2] };
	// The eye's distance from the centre, less 1: sqrt(1 + x) - 1 as x / (sqrt(1 + x) + 1), which keeps its digits
	// where the height is a thousandth of the radius.
	const double past = camera->eye_exact[0] * camera->eye_exact[0] + camera->eye_exact[1] * camera->eye_exact[1] +
		camera->eye_exact[2] * camera->eye_exact[2] - 1.0;
	camera->height = (float)(past / (sqrt(1.0 + past) + 1.0));
	camera->clear = fmaxf(camera->height - camera->under, CLEAR_LEAST);
	camera->tan_half_fov_y = tanf(CAMERA_FOV_Y / 2.0f);
	camera->tan_half_fov_x = camera->tan_half_fov_y * aspect;

	const Mat4 view = mat4_view(camera->eye, camera->right, camera->up, camera->forward);
	const float horizon = sqrtf(camera->height * (2.0f + camera->height));
	const Mat4 projection =
		mat4_perspective(CAMERA_FOV_Y, aspect, camera->clear * NEAR_SHARE, (horizon + PEAKS_PAST) * FAR_MARGIN);
	camera->view_projection = mat4_multiply(&projection, &view);

	const Mat4 turn = mat4_view((Vec3){ 0, 0, 0 }, camera->right, camera->up, camera->forward);
	camera->ground_projection = mat4_multiply(&projection, &turn);
	const Mat4 sky = mat4_perspective(CAMERA_FOV_Y, aspect, SKY_NEAR, SKY_FAR);
	camera->sky_projection = mat4_multiply(&sky, &turn);
}

bool camera_project(const Camera *camera, Vec3 point, float width, float height, float *x, float *y)
{
	const float *const m = camera->view_projection.m;
	const float clip_x = m[0] * point.x + m[4] * point.y + m[8] * point.z + m[12];
	const float clip_y = m[1] * point.x + m[5] * point.y + m[9] * point.z + m[13];
	const float clip_w = m[3] * point.x + m[7] * point.y + m[11] * point.z + m[15];
	if (clip_w <= 0.0f)
		return false;
	// Clip space has y up; rows count down from the top.
	*x = (clip_x / clip_w * 0.5f + 0.5f) * width;
	*y = (0.5f - clip_y / clip_w * 0.5f) * height;
	return true;
}

float camera_low(const Camera *camera)
{
	// In Earth radii: 8 km and 60 km.
	const float low = 0.001254f;
	const float high = 0.0094f;
	const float t = fminf(fmaxf((high - camera->clear) / (high - low), 0.0f), 1.0f);
	return t * t * (3.0f - 2.0f * t);
}
