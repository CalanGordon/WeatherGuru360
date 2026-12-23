#version 450
// The frame's corners a little darker than its middle, as a lens leaves them: multiplied into the frame
// (bar.vert gives how far across and down a pixel is, 0 to 1).
layout(location = 0) in vec2 v_along;
layout(location = 0) out vec4 o_color;
layout(push_constant) uniform Push {
	// x: how much darker a corner is than the middle, 0 to 1.
	vec4 corner;
} pc;

void main()
{
	vec2 from = v_along - 0.5;
	float out_by = dot(from, from);
	float light = 1.0 - pc.corner.x * out_by * out_by * 4.0;
	o_color = vec4(light, light, light, 1.0);
}
