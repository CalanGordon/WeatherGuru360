#version 450
// A street-level photograph's mesh (src/street.h): what the camera saw, as Mapillary made it of the photographs.
// Each vertex is a step from where the camera stood, in Earth radii, and the app gives where that is from the
// view's camera, worked out in doubles, as with the ground (earth.vert).
layout(location = 0) in vec3 a_place;
// Where the vertex is in the photograph's own camera's frame: x right, y down, z ahead, metres.
layout(location = 2) in vec3 a_camera;
// Where on the photograph it is, for a panorama.
layout(location = 3) in vec2 a_uv;
layout(location = 0) out vec3 v_camera;
layout(location = 1) out vec2 v_uv;
layout(push_constant) uniform Push {
	// Positions from the camera into clip space.
	mat4 ground_projection;
	// xyz: where the photograph's camera stood, from the view's camera, in Earth radii.
	vec4 centre;
} pc;

void main()
{
	vec3 from_eye = pc.centre.xyz + a_place;
	gl_Position = pc.ground_projection * vec4(from_eye, 1.0);
	v_camera = a_camera;
	v_uv = a_uv;
}
