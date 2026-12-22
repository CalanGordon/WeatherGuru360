#include "camera.h"

// The sky is drawn as directions from the camera, a unit away.
static const float SKY_NEAR = 0.1f;
static const float SKY_FAR = 10.0f;
// The near plane as a share of the height: the ground straight below is the nearest thing there is.
static const float NEAR_SHARE = 0.5f;
// Past the far limb, which is never further than the Earth's centre.
static const float FAR_MARGIN = 1.5f;

void camera_update(Camera *camera, float aspect)
{
	const Vec3 ground = sphere_point(camera->lat, camera->lon);
	const float distance = 1.0f + camera->altitude;
	camera->eye = vec3_scale(ground, distance);
	camera->forward = vec3_scale(ground, -1.0f);
	const Vec3 north = { 0, 1, 0 };
	camera->right = vec3_normalize(vec3_cross(camera->forward, north));
	camera->up = vec3_cross(camera->right, camera->forward);
	camera->tan_half_fov_y = tanf(CAMERA_FOV_Y / 2.0f);
	camera->tan_half_fov_x = camera->tan_half_fov_y * aspect;

	const Mat4 view = mat4_view(camera->eye, camera->right, camera->up, camera->forward);
	const Mat4 projection =
		mat4_perspective(CAMERA_FOV_Y, aspect, camera->altitude * NEAR_SHARE, distance + FAR_MARGIN);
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
