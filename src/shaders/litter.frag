#version 450
// A fallen leaf (litter.vert): its outline cut out of its four corners, pointed at both ends and wider
// toward its stalk, with a lighter rib, in one of a few colours of leaves that have fallen: yellow through
// rust, and a few still green. Lit as the ground is by the hour, which the app works out for the place.
layout(location = 0) in vec3 v_leaf;
layout(location = 0) out vec4 o_color;
layout(push_constant) uniform Push {
	// rgb: the day's light on the ground there, with dusk's red in it.
	vec4 day;
	// rgb: the night's, which a leaf has by how light it is.
	vec4 night;
} pc;

void main()
{
	float across = (1.0 - v_leaf.x * v_leaf.x) * (1.0 - 0.3 * v_leaf.x);
	float inside = across - abs(v_leaf.y);
	if (inside < 0.0)
		discard;
	vec3 shade = mix(vec3(0.56, 0.44, 0.12), vec3(0.36, 0.17, 0.06), clamp(v_leaf.z * 0.25, 0.0, 1.0));
	shade = mix(shade, vec3(0.26, 0.32, 0.10), clamp(v_leaf.z - 5.0, 0.0, 1.0));
	float rib = clamp(1.0 - abs(v_leaf.y) * 9.0, 0.0, 1.0);
	shade = shade * (0.78 + 0.34 * clamp(inside * 2.0, 0.0, 1.0) + 0.22 * rib);
	vec3 color = shade * pc.day.rgb + pc.night.rgb * dot(shade, vec3(0.30, 0.50, 0.20));
	o_color = vec4(color, 1.0);
}
