#version 450
// A picture laid over the frame: the clouds, drawn smaller in a frame of their own, their colour already multiplied
// by their cover. The blend adds it to what the cover leaves of the frame. Four readings of the picture about the
// pixel are averaged, which smooths the grain the clouds' steps leave.
//
// tests/preview.cc compiles this file as C++ and draws with it, so it keeps to what GLSL and C++ both take.
layout(location = 0) in vec2 v_along;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 0) uniform sampler2D u_picture;
layout(push_constant) uniform Push {
	// xy: from the pixel to a reading down and to the right of it, in the picture's widths and heights. zw: to one up
	// and to the right.
	vec4 reach;
} pc;

void main()
{
	// v_along counts up the frame from its bottom; the picture's rows count down from its top.
	vec2 at = vec2(v_along.x, 1.0 - v_along.y);
	vec4 sum = texture(u_picture, at + pc.reach.xy) + texture(u_picture, at - pc.reach.xy);
	sum = sum + texture(u_picture, at + pc.reach.zw) + texture(u_picture, at - pc.reach.zw);
	o_color = sum * 0.25;
}
