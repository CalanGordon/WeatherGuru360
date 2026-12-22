#version 450
// The clouds, drawn over the whole of a frame of their own: a layer of the air with depth to it, between two
// heights, which each pixel's ray is followed through a step at a time. How much cloud a place of the layer holds
// comes from the satellites' map, on a cube and looked up by direction: the brighter the map, the higher the cloud
// stands; noise gives it billows wherever a step is short enough to show them. Each step is lit by the sun, less
// where there is cloud between it and the sun, and the colour comes out multiplied by its cover, to lie over the
// ground.
//
// tests/preview.cc compiles this file as C++ and draws with it, so it keeps to what GLSL and C++ both take: no
// swizzles but .xy, .zw, .xyz and .rgb to read from, and no stores to a part of a vector.
layout(location = 0) in vec3 v_ray;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 0) uniform samplerCube u_cover;
layout(set = 0, binding = 1) uniform sampler3D u_noise;
layout(push_constant) uniform Push {
	// xyz: where the camera is. w: how much of the clouds shows, 0 to 1.
	vec4 eye;
	// xyz: the unit vector to the sun.
	vec4 sun;
	// The layer: x, y: the squares of its base's and its top's distances from the Earth's centre. z: its base's
	// distance. w: 1 over its thickness.
	vec4 shell;
	// x, y: the map's value where the sky is clear, and 1 over the span from there to full cloud.
	// z: how far toward the sun a step looks for cloud that shades it. w: how many of the map's finest texels a
	// pixel of this frame covers at a distance of one Earth radius.
	vec4 cover;
	// x, y: how many times the noise repeats along an Earth radius, for the large billows and the small. z, w: how
	// much of the map's value each adds or takes away.
	vec4 noise;
	// How cloud is made of the map's value, where a step is short enough to show billows and where it is too long
	// to. x: the value under which there is none. y: how much more of it each layer's height of cloud takes.
	// z: how soon past that the cloud is at its thickest. w: the optical depth of a ray straight down through a
	// layer full of the thickest.
	vec4 crisp;
	vec4 soft;
} pc;

// The map's finest texels along an Earth radius: 1024 to a quarter of the way round.
const float TEXELS = 652.0;
// What a step can show, by its length in Earth radii, or a pixel's width there if that is more: the small billows
// under 1 km and none of them past 2.5; the large ones under 6 km and none past 15; and from 2 km to 12 the cloud
// goes from crisp to soft.
const float SMALL_GONE = 1.67;
const float SMALL_PER_LENGTH = 4246.0;
const float LARGE_GONE = 1.67;
const float LARGE_PER_LENGTH = 708.0;
const float SOFT_PER_LENGTH = 637.0;
const float SOFT_FROM = 0.2;

// How much cloud the map has toward a place, 0 to 1, read at a level of the map.
float cover_at(vec3 place, float level)
{
	return clamp((textureLod(u_cover, place, level).r - pc.cover.x) * pc.cover.y, 0.0, 1.0);
}

void main()
{
	vec3 eye = pc.eye.xyz;
	vec3 sun = pc.sun.xyz;
	vec3 ray = normalize(v_ray);
	// Along the ray, the point nearest the Earth's centre is at -toward; the layer's top, its base and the ground are
	// each met half a chord before and after it, where the ray's line meets them at all.
	float toward = dot(eye, ray);
	float from_centre = dot(eye, eye);
	float miss = from_centre - toward * toward;
	float top = sqrt(max(pc.shell.y - miss, 0.0));
	float base = sqrt(max(pc.shell.x - miss, 0.0));
	// From over the base, the ray is in the layer from where it comes in through the top, or from the camera, and
	// leaves by the base if it comes down onto it, else by the top again. From under the base, it is in the layer
	// from the base to the top, unless it meets the ground first.
	float under = step(from_centre, pc.shell.x);
	float within = step(from_centre, pc.shell.y);
	float falling = step(toward, 0.0);
	float lands = step(miss, pc.shell.x) * falling * (1.0 - under);
	float first = mix(max(-toward - top, 0.0), base - toward, under);
	float last = mix(top - toward, -toward - base, lands);
	float hidden = under * step(miss, 1.0) * falling;
	float span = max(last - first, 0.0) * (1.0 - hidden);

	// Where the ray first meets the layer, the sun's height in the sky says how light the clouds are: they catch
	// the sun a little after the ground under them has lost it, and redden as it goes.
	vec3 came_in = eye + ray * first;
	vec3 upward = normalize(came_in);
	float sun_height = dot(upward, sun);
	float daylight = smoothstep(-0.16, 0.20, sun_height);
	float dusk = smoothstep(-0.16, -0.02, sun_height) * (1.0 - smoothstep(0.00, 0.30, sun_height));
	vec3 sunlight = mix(vec3(1.0, 0.97, 0.92), vec3(1.0, 0.50, 0.26), dusk) * (0.78 * daylight);
	vec3 skylight = mix(vec3(0.016, 0.020, 0.032), vec3(0.50, 0.60, 0.76), daylight);
	// Looking toward the sun through cloud, its edges shine.
	float facing = max(dot(ray, sun), 0.0);
	float facing2 = facing * facing;
	float shine = 1.0 + 1.4 * facing2 * facing2 * facing2;

	// The map is read at the level whose texels are as large as a pixel is there, or as half a step's way over the
	// ground if that is more, so neither the pixels nor the steps skip any of it.
	const int STEPS = 10;
	float stride = span * (1.0 / float(STEPS));
	float middle = first + 0.5 * span;
	float steep = dot(ray, upward);
	float sideways = sqrt(max(1.0 - steep * steep, 0.0));
	float texels = max(middle * pc.cover.w, stride * sideways * (0.5 * TEXELS));
	float level = log2(max(texels, 1.0));
	// What is smaller than a step is long, or than a pixel is wide, a step can't show.
	float coarse = max(stride, middle * pc.cover.w * (1.0 / TEXELS));

	// The cloud between a place and the sun is taken as what the layer holds a little way toward the sun: higher by
	// the sun's height in the sky, with as much more of the map's value as the map gains that way from where the
	// ray came in, and with the large billows as they are there.
	float gains = cover_at(came_in + sun * pc.cover.z, level) - cover_at(came_in, level);
	float rises = sun_height * pc.cover.z * pc.shell.w;
	vec3 lit_from = sun * (pc.cover.z * pc.noise.x);

	// Each pixel of a square of four starts a different quarter of a step in, and over.frag reads four of them at a
	// time, so the steps show neither as bands nor as grain.
	float across = fract(floor(gl_FragCoord.x) * 0.5) * 2.0;
	float down = fract(floor(gl_FragCoord.y) * 0.5) * 2.0;
	float quarter = 2.0 * across + 3.0 * down - 4.0 * across * down;
	float fine = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
	float grain = (quarter + fine) * 0.25;
	// How much of the layer's thickness a step of the average length goes through.
	float through = stride * pc.shell.w;
	vec3 colour = vec3(0.0, 0.0, 0.0);
	float clear = 1.0;
	for (int i = 0; i < STEPS; i++) {
		// From inside the layer the steps start short and lengthen, as what is near shows the most; from outside
		// they are all alike.
		float part = (float(i) + grain) * (1.0 / float(STEPS));
		float along = mix(part, part * part, within);
		float longer = mix(1.0, 2.0 * part, within);
		vec3 place = eye + ray * (first + along * span);
		float height = (length(place) - pc.shell.z) * pc.shell.w;
		float blur = coarse * longer;
		float large_shows = clamp(LARGE_GONE - blur * LARGE_PER_LENGTH, 0.0, 1.0) * pc.noise.z;
		float small_shows = clamp(SMALL_GONE - blur * SMALL_PER_LENGTH, 0.0, 1.0) * pc.noise.w;
		vec4 form = mix(pc.crisp, pc.soft, clamp(blur * SOFT_PER_LENGTH - SOFT_FROM, 0.0, 1.0));
		vec3 at = place * pc.noise.x;
		float large = texture(u_noise, at).r;
		float sunward = texture(u_noise, at + lit_from).r;
		float small = texture(u_noise, place * pc.noise.y).r - 0.5;
		// The noise shapes the cloud the map has, and makes none where the map has none.
		float mapped = cover_at(place, level);
		float billows = clamp(mapped * 4.0, 0.0, 1.0);
		float shape = mapped + ((large - 0.5) * large_shows + small * small_shows) * billows;
		// How far inside the cloud's surface the place is: the more the map holds, the higher the cloud stands.
		float deep = shape - form.x - form.y * height;
		float inside = clamp(height * 12.0, 0.0, 1.0) * clamp((1.0 - height) * 6.0, 0.0, 1.0);
		float cloud = clamp(deep * form.z, 0.0, 1.0) * min(shape, 1.0) * inside;
		// Less of the sun reaches a place the deeper inside the cloud it is, as the sun sees it.
		float shaded = deep + gains + (sunward - large) * large_shows * billows - form.y * rises;
		float lit = 0.25 + 0.75 * exp(-6.5 * clamp(shaded, 0.0, 0.4));
		vec3 light = sunlight * (lit * shine * (0.5 + 0.5 * height)) + skylight * (0.30 + 0.45 * height);
		float covers = 1.0 - exp(-cloud * through * longer * form.w);
		colour += light * (covers * clear);
		clear *= 1.0 - covers;
	}
	o_color = vec4(colour, 1.0 - clear) * pc.eye.w;
}
