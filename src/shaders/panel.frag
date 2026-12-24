#version 450
// A panel of the app's own over the frame, under its text: a rectangle with rounded corners, filled with one
// colour, with an edge of another. Drawn with bar.vert.
layout(location = 0) in vec2 v_along;
layout(location = 0) out vec4 o_color;
layout(push_constant) uniform Push {
	// x, y: half the panel's width and height, in pixels. z: its corners' radius. w: its edge's width.
	vec4 size;
	// What fills it and what its edge is, each a colour times how much of it shows, and that amount.
	vec4 fill;
	vec4 edge;
} pc;

void main()
{
	// How far the pixel is from the panel's middle, and from the middle of the circle its corner is of.
	vec2 from = abs(v_along - vec2(0.5)) * 2.0 * pc.size.xy;
	vec2 corner = from - (pc.size.xy - vec2(pc.size.z));
	// How far outside the panel it is, pixels, less than none inside.
	float outside = length(max(corner, vec2(0.0))) + min(max(corner.x, corner.y), 0.0) - pc.size.z;
	float covered = clamp(0.5 - outside, 0.0, 1.0);
	float on_edge = clamp(outside + pc.size.w + 0.5, 0.0, 1.0);
	o_color = mix(pc.fill, pc.edge, on_edge) * covered;
}
