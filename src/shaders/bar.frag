#version 450
// The legend's bar: a forecast field's colours from the least value at its left end to the most at its right, over
// near black where a colour covers nothing.
layout(location = 0) in vec2 v_along;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 0) uniform sampler2D u_ramp;
layout(push_constant) uniform Push {
	// x: the field's row of u_ramp.
	vec4 row;
} pc;

void main()
{
	vec4 paint = texture(u_ramp, vec2(v_along.x, pc.row.x));
	o_color = vec4(mix(vec3(0.06, 0.08, 0.11), paint.rgb, clamp(paint.a * 2.0, 0.0, 1.0)), 1.0);
}
