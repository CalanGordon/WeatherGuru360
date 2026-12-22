#version 450
// The air, drawn over the whole frame: each corner of the frame, and the ray from the camera through it.
layout(location = 0) in vec2 a_position;
layout(location = 0) out vec3 v_ray;
layout(push_constant) uniform Push {
	// The way the camera looks, and its right and up, each as long as the tangent of half its field of view.
	vec4 forward;
	vec4 right;
	vec4 up;
} pc;

void main()
{
	gl_Position = vec4(a_position, 0.5, 1.0);
	v_ray = pc.forward.xyz + pc.right.xyz * a_position.x + pc.up.xyz * a_position.y;
}
