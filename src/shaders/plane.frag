#version 450
// An aircraft's picture: an airliner seen from over it, its nose up the picture, worked out and not looked up,
// so it is as sharp at 8 pixels as at 80. A dark edge about it keeps it in sight over cloud and snow.
layout(location = 0) in vec3 v_at;
layout(location = 0) out vec4 o_color;
layout(push_constant) uniform Push {
	// The aircraft's colour and its edge's, each times how much of it shows, and that amount.
	vec4 body;
	vec4 edge;
} pc;

void main()
{
	float across = abs(v_at.x);
	float along = v_at.y;
	// How far outside each part the pixel is, less than none inside: the body, a rod with round ends; the wings,
	// swept back and narrower toward their tips; and the tail's two, the same and smaller.
	float past = max(abs(along - 0.03) - 0.82, 0.0);
	float rod = sqrt(across * across + past * past) - 0.105;
	float wings = max(abs(along - 0.16 + 0.52 * across) - 0.22 + 0.16 * across, across - 0.97);
	float tail = max(abs(along + 0.70 + 0.42 * across) - 0.115 + 0.15 * across, across - 0.37);
	float outside = min(rod, min(wings, tail));
	// In pixels.
	float away = outside / v_at.z;
	float inside = clamp(0.5 - away, 0.0, 1.0);
	float edged = clamp(2.0 - away, 0.0, 1.0);
	o_color = pc.edge * (edged - inside) + pc.body * inside;
}
