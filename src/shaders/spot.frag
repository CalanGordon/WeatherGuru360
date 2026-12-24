#version 450
// A camera's mark on the globe (src/cams.h): a disc with a lens in it, worked out and not looked up, so it is as
// sharp at 8 pixels as at 40, and the same whichever way it is turned, as plane.vert, which places it, turns
// what it draws. A dark edge about it keeps it in sight over cloud and snow.
layout(location = 0) in vec3 v_at;
layout(location = 0) out vec4 o_color;
layout(push_constant) uniform Push {
	// The disc's colour, its lens's and its edge's, each times how much of the mark shows, and that amount.
	vec4 body;
	vec4 lens;
	vec4 edge;
} pc;

void main()
{
	float out_from = sqrt(v_at.x * v_at.x + v_at.y * v_at.y);
	// In pixels: how far outside the disc, and outside the lens, and how far from the ring between them.
	float away = (out_from - 0.92) / v_at.z;
	float lens_away = (out_from - 0.40) / v_at.z;
	float inside = clamp(0.5 - away, 0.0, 1.0);
	float edged = clamp(2.0 - away, 0.0, 1.0);
	float in_lens = clamp(0.5 - lens_away, 0.0, 1.0);
	o_color = pc.edge * (edged - inside) + pc.body * (inside - in_lens) + pc.lens * in_lens;
}
