#version 450
// A star: the way it lies from the camera, its colour, and in the colour's alpha its width in pixels.
layout(location = 0) in vec3 a_position;
layout(location = 1) in vec4 a_color;
layout(location = 0) out vec4 v_color;
layout(push_constant) uniform Push { mat4 sky_projection; } pc;

void main()
{
	gl_Position = pc.sky_projection * vec4(a_position, 1.0);
	gl_PointSize = a_color.a;
	v_color = vec4(a_color.rgb, 1.0);
}
