#version 450
// A point of the globe: where it is on the unit sphere, which is also the way the ground faces there, and where it is
// in the maps.
layout(location = 0) in vec3 a_position;
layout(location = 2) in vec2 a_uv;
layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec3 v_normal;
layout(push_constant) uniform Push { mat4 view_projection; } pc;

void main()
{
	gl_Position = pc.view_projection * vec4(a_position, 1.0);
	v_uv = a_uv;
	v_normal = a_position;
}
