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
	// xyz: the unit vector to the sun. w: 1 if the camera is under the layer's top, 0 from over it.
	vec4 sun;
	// The layer: x, y: the squares of its base's and its top's distances from the Earth's centre. z: its base's
	// distance. w: 1 over its thickness.
	vec4 shell;
	// x, y: the map's value where the sky is clear, and 1 over the span from there to full cloud.
	// z: how far toward the sun a step looks for cloud that shades it. w: how many of the map's finest texels a
	// pixel of this frame covers at a distance of one Earth radius.
	vec4 cover;
	// x: how many times the noise repeats along an Earth radius. y: how much of the map's value its billows add or
	// take away. z: how far toward the sun a step looks, in the layer's thicknesses. w: how fast cloud fades into
	// the air between it and the camera, by the way to where the ray meets the layer, in Earth radii.
	vec4 noise;
	// xyz: from a place to where it looks toward the sun, in the noise's repeats. w: how far about the camera
	// no cloud is drawn, in Earth radii.
	vec4 shade;
	// How cloud is made of the map's value, where a step is short enough to show billows and where it is too long
	// to. x: the value under which there is none. y: how much more of it each layer's height of cloud takes.
	// z: how soon past that the cloud is at its thickest. w: the optical depth of a ray straight down through a
	// layer full of the thickest.
	vec4 crisp;
	vec4 soft;
	// x: half the texels of the map's finest level along an Earth radius of the ground. y: 1 over those texels.
	// The satellites' map has 1,024 to a quarter of the way round, the forecast model's an eighth of that.
	vec4 map;
} pc;

// What a step can show, by its length in Earth radii, or a pixel's width there if that is more: all of the
// billows under 2 km and none of them past 7, and from 3 km to 14 the cloud goes from crisp to soft.
const float SHOWS_ALL = 1.4;
const float SHOWS_PER_LENGTH = 1274.0;
const float SOFT_PER_LENGTH = 579.0;
const float SOFT_FROM = 0.27;

// How much cloud the map has toward a place, 0 to 1, read at a level of the map.
float cover_at(vec3 place, float level)
{
	return clamp((textureLod(u_cover, place, level).r - pc.cover.x) * pc.cover.y, 0.0, 1.0);
}

// xsdk's compiler gives a pixel shader 64 registers, and ten steps of four fetches each needed 72: so there are
// eight steps of three, and few of main's values have a name of their own.
void main()
{
	vec3 ray = normalize(v_ray);
	// Along the ray, the point nearest the Earth's centre is at -toward; the layer's top, its base and the ground are
	// each met half a chord before and after it, where the ray's line meets them at all.
	float toward = dot(pc.eye.xyz, ray);
	float from_centre = dot(pc.eye.xyz, pc.eye.xyz);
	float miss = from_centre - toward * toward;
	float top = sqrt(max(pc.shell.y - miss, 0.0));
	float base = sqrt(max(pc.shell.x - miss, 0.0));
	// From over the base, the ray is in the layer from where it comes in through the top, or from the camera, and
	// leaves by the base if it comes down onto it, else by the top again. From under the base, it is in the layer
	// from the base to the top, unless it meets the ground first.
	float under = step(from_centre, pc.shell.x);
	float falling = step(toward, 0.0);
	float lands = step(miss, pc.shell.x) * falling * (1.0 - under);
	// A camera in the layer has none of it within a way of itself (pc.shade.w), so the ground under it shows.
	float first = max(mix(max(-toward - top, 0.0), base - toward, under), pc.shade.w);
	float span = max(mix(top - toward, -toward - base, lands) - first, 0.0) * (1.0 - under * step(miss, 1.0) * falling);

	// Where the ray first meets the layer, the sun's height in the sky says how light the clouds are: they catch
	// the sun a little after the ground under them has lost it, and redden as it goes. Looking toward the sun
	// through cloud, its edges shine.
	vec3 came_in = pc.eye.xyz + ray * first;
	vec3 upward = normalize(came_in);
	float sun_height = dot(upward, pc.sun.xyz);
	float daylight = smoothstep(-0.16, 0.20, sun_height);
	float dusk = smoothstep(-0.16, -0.02, sun_height) * (1.0 - smoothstep(0.00, 0.30, sun_height));
	float facing = max(dot(ray, pc.sun.xyz), 0.0);
	facing = facing * facing;
	vec3 sunlight = mix(vec3(1.0, 0.97, 0.92), vec3(1.0, 0.50, 0.26), dusk) *
		(0.70 * daylight * (1.0 + 1.4 * facing * facing * facing));
	vec3 skylight = mix(vec3(0.016, 0.020, 0.032), vec3(0.50, 0.60, 0.76), daylight);

	// The map is read at the level whose texels are as large as a pixel is there, or as half a step's way over the
	// ground if that is more, so neither the pixels nor the steps skip any of it.
	const int STEPS = 8;
	float stride = span * (1.0 / float(STEPS));
	float middle = first + 0.5 * span;
	float steep = dot(ray, upward);
	float level = log2(max(
		max(middle * pc.cover.w, stride * sqrt(max(1.0 - steep * steep, 0.0)) * pc.map.x), 1.0));
	// What is smaller than a step is long, or than a pixel is wide, a step can't show.
	float coarse = max(stride, middle * pc.cover.w * pc.map.y);

	// The cloud between a place and the sun is taken as what the layer holds a little way toward the sun: higher by
	// the sun's height in the sky, with as much more of the map's value as the map gains that way from where the
	// ray came in, and with the billows as they are there.
	float gains = cover_at(came_in + pc.sun.xyz * pc.cover.z, level) - cover_at(came_in, level);
	float rises = sun_height * pc.noise.z;

	// Each pixel of a square of four starts a different quarter of a step in, and over.frag reads four of them at a
	// time, so the steps show neither as bands nor as grain.
	float across = fract(floor(gl_FragCoord.x) * 0.5) * 2.0;
	float down = fract(floor(gl_FragCoord.y) * 0.5) * 2.0;
	float grain = (2.0 * across + 3.0 * down - 4.0 * across * down + 0.5) * 0.25;
	// How much of the layer's thickness a step of the average length goes through.
	float through = stride * pc.shell.w;
	vec3 colour = vec3(0.0, 0.0, 0.0);
	float clear = 1.0;
	for (int i = 0; i < STEPS; i++) {
		// From inside the layer the steps start short and lengthen, as what is near shows the most; from outside
		// they are all alike.
		float part = (float(i) + grain) * (1.0 / float(STEPS));
		float longer = mix(1.0, 2.0 * part, pc.sun.w);
		vec3 place = pc.eye.xyz + ray * (first + mix(part, part * part, pc.sun.w) * span);
		float height = (length(place) - pc.shell.z) * pc.shell.w;
		float blur = coarse * longer;
		vec4 form = mix(pc.crisp, pc.soft, clamp(blur * SOFT_PER_LENGTH - SOFT_FROM, 0.0, 1.0));
		// A step too long to show the billows reads them all at one place, which the GPU has at hand: read at places
		// many texels apart, as from far out, they took it five times as long a pixel as from inside the layer.
		float fine = clamp(SHOWS_ALL - blur * SHOWS_PER_LENGTH, 0.0, 1.0);
		vec3 at = place * (pc.noise.x * step(0.001, fine));
		float billow = texture(u_noise, at).r;
		float sunward = texture(u_noise, at + pc.shade.xyz).r;
		// The noise shapes the cloud the map has, and makes none where the map has none.
		float mapped = cover_at(place, level);
		float shows = fine * clamp(mapped * 4.0, 0.0, 1.0) * pc.noise.y;
		float shape = mapped + (billow - 0.5) * shows;
		// How far inside the cloud's surface the place is: the more the map holds, the higher the cloud stands.
		float deep = shape - form.x - form.y * height;
		float cloud = clamp(deep * form.z, 0.0, 1.0) * min(shape, 1.0) * clamp(height * 12.0, 0.0, 1.0) *
			clamp((1.0 - height) * 6.0, 0.0, 1.0);
		// Less of the sun reaches a place the deeper inside the cloud it is, as the sun sees it.
		float lit = 0.25 +
			0.75 * exp(-6.5 * clamp(deep + gains + (sunward - billow) * shows - form.y * rises, 0.0, 0.4));
		float covers = 1.0 - exp(-cloud * through * longer * form.w);
		// A cloud is lighter toward its top, and its billows' crowns lighter than the folds between them.
		colour += (sunlight * (lit * (0.5 + 0.5 * height + 0.5 * (billow - 0.5) * shows)) +
			skylight * (0.18 + 0.25 * height)) * (covers * clear);
		clear *= 1.0 - covers;
	}
	// Cloud a long way off through the low air is lost in it, so from the ground the layer has no edge at the
	// horizon.
	o_color = vec4(colour, 1.0 - clear) * (pc.eye.w * exp(-first * pc.noise.w));
}
