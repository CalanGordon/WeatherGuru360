#version 450
// A line of where the street's photographs are (road.vert): a light line down its middle with a dark edge either
// side, as a border's is (line.frag), in one colour where the photographs look one way and in another where they
// are panoramas, which show all the way round.
layout(location = 0) in vec3 v_look;
layout(location = 0) out vec4 o_color;
layout(push_constant) uniform Push {
	// rgb: the line's colour. a: how much of it shows.
	vec4 color;
	// x: half the ribbon's width, in pixels. y: half the light line's. z: how dark the edge is.
	vec4 widths;
	// rgb: the colour of a line of panoramas.
	vec4 round_color;
} pc;

void main()
{
	float from_middle = abs(v_look.x) * pc.widths.x;
	float line = clamp(pc.widths.y + 0.5 - from_middle, 0.0, 1.0);
	float edge = clamp(pc.widths.x - from_middle, 0.0, 1.0) * pc.widths.z;
	float cover = (line + (1.0 - line) * edge) * v_look.y * pc.color.a;
	vec3 color = pc.color.rgb + (pc.round_color.rgb - pc.color.rgb) * v_look.z;
	// The colour multiplied by its cover, as the frame's blend takes it.
	o_color = vec4(color * (line * v_look.y * pc.color.a), cover);
}
