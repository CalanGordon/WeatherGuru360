#version 450
// The clouds, drawn over the whole of a frame of their own: a layer of the air with depth to it, between two
// heights, which each pixel's ray is followed through a step at a time. How much cloud a place of the layer holds
// comes from the satellites' map, on a cube and looked up by direction: the brighter the map, the higher the cloud
// stands; noise gives it billows. Each step is lit by the sun, less where there is cloud between it and the sun,
// and the colour comes out multiplied by its cover, to lie over the ground.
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
	// xyz: the unit vector to the sun. w: the optical depth of a ray straight down through a layer full of cloud.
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
} pc;

// The map's finest texels along an Earth radius: 1024 to a quarter of the way round.
const float TEXELS = 652.0;

// How much cloud the map has toward a place, 0 to 1, read at a level of the map.
float cover_at(vec3 place, float level)
{
	float amount = clamp((textureLod(u_cover, place, level).r - pc.cover.x) * pc.cover.y, 0.0, 1.0);
	return amount * amount * (3.0 - 2.0 * amount);
}

// How thick the cloud is at a height of the layer, 0 at its base to 1 at its top, where the map, with the noise's
// billows on it, has `amount`: none below the base or above the top, a little cloud low and thin, a lot of it
// reaching the top.
float cloud_of(float amount, float height)
{
	float inside = clamp(height * 12.0, 0.0, 1.0) * clamp((1.0 - height) * 6.0, 0.0, 1.0);
	return clamp((amount - 0.16 - 0.74 * height) * 7.0, 0.0, 1.0) * inside;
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
	vec3 sunlight = mix(vec3(1.0, 0.97, 0.92), vec3(1.0, 0.50, 0.26), dusk) * daylight;
	vec3 skylight = mix(vec3(0.016, 0.020, 0.032), vec3(0.50, 0.60, 0.76), daylight);
	// Looking toward the sun through cloud, its edges shine.
	float facing = max(dot(ray, sun), 0.0);
	float facing2 = facing * facing;
	float shine = 1.0 + 1.4 * facing2 * facing2 * facing2;

	// The map is read at the level whose texels are as large as a pixel is there, or as half a step's way over the
	// ground if that is more, so neither the pixels nor the steps skip any of it.
	const int STEPS = 12;
	float stride = span * (1.0 / float(STEPS));
	float steep = dot(ray, upward);
	float sideways = sqrt(max(1.0 - steep * steep, 0.0));
	float texels = max((first + 0.5 * span) * pc.cover.w, stride * sideways * (0.5 * TEXELS));
	float level = log2(max(texels, 1.0));

	// The cloud between a place and the sun is taken as what the layer holds a little way toward the sun: higher by
	// the sun's height in the sky, and with as much more of the map's value as the map gains that way from where
	// the ray came in.
	float gains = cover_at(came_in + sun * pc.cover.z, level) - cover_at(came_in, level);
	float rises = sun_height * pc.cover.z * pc.shell.w;

	// Each pixel starts a different part of a step in, so the steps show as grain and not as bands.
	float grain = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
	// The optical depth of a step of the average length through full cloud.
	float thickness = stride * pc.shell.w * pc.sun.w;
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
		float large = texture(u_noise, place * pc.noise.x).r - 0.5;
		float small = texture(u_noise, place * pc.noise.y).r - 0.5;
		// The noise shapes the cloud the map has, and makes none where the map has none.
		float mapped = cover_at(place, level);
		float amount = mapped + (large * pc.noise.z + small * pc.noise.w) * clamp(mapped * 4.0, 0.0, 1.0);
		float cloud = cloud_of(amount, height);
		// Less of the sun reaches a place with cloud toward the sun from it, and the deeper under the layer's top
		// it is.
		float shade = cloud_of(amount + gains, height + rises);
		float lit = exp(-2.2 * shade) * (0.45 + 0.55 * height);
		vec3 light = sunlight * (lit * shine) + skylight * (0.35 + 0.65 * height);
		float covers = 1.0 - exp(-cloud * thickness * longer);
		colour += light * (covers * clear);
		clear *= 1.0 - covers;
	}
	o_color = vec4(colour, 1.0 - clear) * pc.eye.w;
}
