#version 450
// The legend's bar: a rectangle of the frame, given in clip space, with how far along it each pixel is.
layout(location = 0) in vec2 a_corner;
layout(location = 0) out vec2 v_along;
layout(push_constant) uniform Push {
	// xy: the bar's middle. zw: half its width and height.
	vec4 bar;
} pc;

void main()
{
	v_along = a_corner * 0.5 + 0.5;
	gl_Position = vec4(pc.bar.xy + a_corner * pc.bar.zw, 0.0, 1.0);
}
