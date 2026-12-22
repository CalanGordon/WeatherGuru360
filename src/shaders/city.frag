#version 450
// A building's walls and roof, with no picture of either: walls of plaster, stone or brick by the building's tint,
// with a window to every few metres along and every storey up, which mirrors the sky and the sun by day and is
// lit, some of them, by night. And a tree's crown, in the same mesh: green, darker toward its foot.
layout(location = 0) in vec4 v_look;
layout(location = 1) in vec3 v_normal;
layout(location = 2) in vec3 v_from_eye;
layout(location = 0) out vec4 o_color;
layout(push_constant) uniform Push {
	// xyz: the unit vector to the sun. w: how much daylight there is here, 0 to 1.
	vec4 sun;
	// xyz: up from the ground here. w: how much of the night shows, 0 to 1: the lit windows.
	vec4 up;
	// rgb: the sunlight's colour, white or a low sun's red. w: 1 over the distance, in Earth radii, at which windows
	// are too small to show.
	vec4 light;
} pc;

// A storey's height and a window's share of the wall along it, metres.
const float STOREY = 3.2;
const float BAY = 2.7;

void main()
{
	vec3 normal = normalize(v_normal);
	float roof = v_look.w;
	// A tree has its height, under 0, where a wall has how far along it the pixel is.
	float tree = step(v_look.x, -0.06);
	float far = length(v_from_eye);
	vec3 ray = v_from_eye * (1.0 / far);

	vec3 pale = mix(vec3(0.66, 0.65, 0.62), vec3(0.80, 0.74, 0.63), clamp(v_look.z * 2.0, 0.0, 1.0));
	vec3 wall = mix(pale, vec3(0.58, 0.40, 0.33), clamp(v_look.z * 4.0 - 2.8, 0.0, 1.0));
	// A roof is of slate, of tile or of concrete, which of them by the tint again, but not as the walls go by it.
	float kind = fract(v_look.z * 5.3);
	vec3 top = mix(mix(vec3(0.33, 0.34, 0.37), vec3(0.55, 0.31, 0.23), clamp(kind * 8.0 - 2.0, 0.0, 1.0)),
		vec3(0.58, 0.57, 0.54), clamp(kind * 8.0 - 5.6, 0.0, 1.0));

	// The window this pixel is in, and how far into its pane: none on a roof, nor from further than they show.
	vec2 cell = vec2(v_look.x * (1.0 / BAY), v_look.y * (1.0 / STOREY));
	vec2 which = floor(cell);
	vec2 within = cell - which;
	float window = clamp((0.33 - abs(within.x - 0.5)) * 14.0, 0.0, 1.0) *
		clamp((0.29 - abs(within.y - 0.56)) * 14.0, 0.0, 1.0) * (1.0 - roof) * (1.0 - tree);
	float shows = clamp(1.6 - far * pc.light.w, 0.0, 1.0);
	float pane = window * shows;
	// A number from 0 to 1 for each window of each building, with no pattern to it.
	vec2 mixed = fract(which * vec2(0.1031, 0.1030) + v_look.z * 7.0);
	float sum = dot(mixed, vec2(mixed.y + 33.33, mixed.x + 33.33));
	float chance = fract((mixed.x + mixed.y + 2.0 * sum) * (mixed.x + sum));

	// By day a pane mirrors the sky, more of it the flatter it is looked along, and the sun where the sun is.
	float along = 1.0 - abs(dot(ray, normal));
	vec3 mirrored = ray - normal * (2.0 * dot(ray, normal));
	float glint = max(dot(mirrored, pc.sun.xyz), 0.0);
	glint = glint * glint;
	glint = glint * glint;
	glint = glint * glint;
	glint = glint * glint * glint;
	vec3 glass = mix(vec3(0.07, 0.10, 0.15), vec3(0.40, 0.55, 0.78), 0.15 + 0.75 * along * along);
	// A wall too far off to show its windows is the darker for them.
	vec3 built = mix(mix(wall * (0.86 + 0.14 * shows), top, roof), glass, pane);
	// A crown is a conifer's dark green or a lighter leaf's by its tint.
	vec3 leaf = mix(vec3(0.045, 0.115, 0.060), vec3(0.205, 0.300, 0.085), v_look.z);
	vec3 surface = mix(built, leaf, tree);

	float facing = max(dot(normal, pc.sun.xyz), 0.0);
	float open = 0.62 + 0.38 * dot(normal, pc.up.xyz);
	// A wall is darker toward the street, where its neighbours keep the sky from it.
	float by_wall = mix(0.70 + 0.30 * clamp(v_look.y * (1.0 / 9.0), 0.0, 1.0), 1.0, roof);
	// And a crown toward its foot, where its own leaves do: how far up the tree the pixel is.
	float up_tree = clamp(v_look.y / max(-v_look.x, 0.5), 0.0, 1.0);
	float foot = mix(by_wall, 0.40 + 0.60 * up_tree, tree);
	// The sun, the sky, and by night what a city's own lights give back from its sky.
	vec3 lit = pc.light.rgb * (facing * 0.92 * pc.sun.w) + vec3(0.36, 0.41, 0.48) * (open * pc.sun.w) +
		vec3(0.010, 0.013, 0.022) + vec3(0.046, 0.040, 0.036) * pc.up.w;
	vec3 color = surface * lit * foot + pc.light.rgb * (glint * pane * pc.sun.w * 1.6);
	// By night four windows in ten are lit, and show from three times as far as a dark one does, as points of
	// light; and the street's lamps reach a little way up the walls.
	float lamp = clamp((chance - 0.6) * 30.0, 0.0, 1.0) * clamp(1.6 - far * pc.light.w * 0.3, 0.0, 1.0);
	color += vec3(1.0, 0.80, 0.50) * (window * lamp * pc.up.w * 0.85);
	float lamps = (1.0 - roof) * (1.0 - tree) * pc.up.w * 0.30 * (1.0 - clamp(v_look.y * 0.06, 0.0, 1.0));
	color += wall * vec3(1.0, 0.74, 0.44) * lamps;
	o_color = vec4(color, 1.0);
}
