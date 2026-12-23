#version 450
// A border's ribbon (line.vert): a light line down its middle with a dark edge either side, so it reads over
// snow as over sea, both soft at their edges.
layout(location = 0) in vec2 v_look;
layout(location = 0) out vec4 o_color;
layout(push_constant) uniform Push {
	// rgb: the line's colour. a: how much of it shows.
	vec4 color;
	// x: half the ribbon's width, in pixels. y: half the light line's. z: how dark the edge is.
	vec4 widths;
} pc;

void main()
{
	float from_middle = abs(v_look.x) * pc.widths.x;
	float line = clamp(pc.widths.y + 0.5 - from_middle, 0.0, 1.0);
	float edge = clamp(pc.widths.x - from_middle, 0.0, 1.0) * pc.widths.z;
	float cover = (line + (1.0 - line) * edge) * v_look.y * pc.color.a;
	// The colour multiplied by its cover, as the frame's blend takes it.
	o_color = vec4(pc.color.rgb * (line * v_look.y * pc.color.a), cover);
}
