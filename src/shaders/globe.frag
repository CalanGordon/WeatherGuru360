#version 450
// The ground as the sun lights it: the day map in daylight, with the sea shining and the clouds' shadows on it, the
// night map with its city lights where it is night, and the clouds over both.
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec3 v_normal;
// xy: where this is in the tile texture on the ground here. zw: where it is in the one under that.
layout(location = 2) in vec4 v_day_uv;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 0) uniform sampler2D u_day;
layout(set = 0, binding = 1) uniform sampler2D u_night;
layout(set = 0, binding = 2) uniform sampler2D u_clouds;
layout(set = 0, binding = 3) uniform sampler2D u_under;
layout(push_constant) uniform Push {
	// xyz: the unit vector to the sun. w: 1 shows the day map as it is, for the app's check of itself.
	vec4 sun;
	// xyz: where the camera is.
	vec4 eye;
	// x: how much of the clouds shows, 0 to 1. y: how high they are, in Earth radii, for their shadows. z, w: the
	// clouds map's value where the sky is clear, and 1 over the span from there to full cloud.
	vec4 clouds;
	// x: how much of u_day shows over u_under, 0 to 1, as a tile that has just arrived fades in.
	vec4 fade;
} pc;

// How much cloud is over a place of the maps, 0 to 1.
float cloud_at(vec2 uv)
{
	float amount = clamp((texture(u_clouds, uv).r - pc.clouds.z) * pc.clouds.w, 0.0, 1.0);
	return amount * amount * (3.0 - 2.0 * amount) * pc.clouds.x;
}

void main()
{
	vec3 normal = normalize(v_normal);
	float height = dot(normal, pc.sun.xyz);
	vec3 day = mix(texture(u_under, v_day_uv.zw).rgb, texture(u_day, v_day_uv.xy).rgb, pc.fade.x);
	vec3 dark = texture(u_night, v_uv).rgb;
	float cloud = cloud_at(v_uv);

	// Daylight fades over about 18 degrees at the terminator, as the air carries light past it, and the low sun
	// reddens what it lights.
	float daylight = smoothstep(-0.10, 0.22, height);
	float dusk = smoothstep(-0.10, 0.02, height) * (1.0 - smoothstep(0.02, 0.30, height));
	vec3 tint = mix(vec3(1.0), vec3(1.0, 0.62, 0.38), dusk);

	// East and north on the ground here, to move across the maps by a distance on the ground.
	float cos_lat = max(length(normal.xz), 0.05);
	vec3 east = vec3(normal.z, 0.0, -normal.x) / cos_lat;
	vec3 north = cross(normal, east);
	// The cloud that shades this ground is toward the sun from it, further the lower the sun.
	vec3 slant = (pc.sun.xyz - normal * height) * (pc.clouds.y / max(height, 0.25));
	vec2 toward = vec2(dot(slant, east) / (6.2831853 * cos_lat), -dot(slant, north) / 3.1415927);
	float shadow = cloud_at(v_uv + toward);

	// The sea is the only thing in the day map much bluer than it is red, and it alone mirrors the sun.
	float water = clamp((day.b - day.r) / max(day.b, 0.04) * 2.5 - 0.25, 0.0, 1.0);
	vec3 look = normalize(pc.eye.xyz - normal);
	float mirror = max(dot(normal, normalize(look + pc.sun.xyz)), 0.0001);
	float glint = pow(mirror, 120.0) * 0.9 + pow(mirror, 12.0) * 0.12;

	vec3 ground = day * tint * (1.0 - 0.55 * shadow) * (0.02 + 1.06 * daylight);
	ground += vec3(1.0, 0.93, 0.80) * (glint * water * daylight * (1.0 - shadow));
	// The night map is the land and ice by moonlight, dark blue, with the cities' lights far brighter on it: its red
	// stays under a fifth but for the lights.
	float lamps = max(dark.r - 0.2, 0.0) * 1.25;
	ground += (dark * 0.45 + dark * vec3(1.0, 0.86, 0.62) * (lamps * 1.6)) * (1.0 - daylight);

	// Thick cloud is whiter than thin, and by night the clouds are all but black over the lights.
	vec3 white = tint * (0.05 + 0.98 * daylight) * (0.78 + 0.22 * cloud);
	vec3 color = mix(ground, white, cloud);
	o_color = vec4(mix(color, day, pc.sun.w), 1.0);
}
