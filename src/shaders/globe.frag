#version 450
// The ground as the sun lights it: the day map in daylight, with the sea shining and the clouds' shadows on it, the
// night map with its city lights where it is night, and over both, when one is chosen, a field of the forecast in
// its colours. The clouds themselves are drawn after it, by cloud.frag.
//
// tests/preview.cc compiles this file as C++ and draws with it, so it keeps to what GLSL and C++ both take: no
// swizzles but .xy, .zw, .xyz and .rgb to read from, and no stores to a part of a vector.
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec3 v_normal;
// xy: where this is in the tile texture on the ground here. zw: where it is in the one under that.
layout(location = 2) in vec4 v_day_uv;
// The land's relief here (tile.vert): x, how much the ground leans away from the sun, and y, its slope squared,
// from far more than that.
layout(location = 3) in vec2 v_relief;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 0) uniform sampler2D u_day;
layout(set = 0, binding = 1) uniform sampler2D u_night;
// The satellites' map of the clouds on a cube, looked up by direction from the Earth's centre.
layout(set = 0, binding = 2) uniform samplerCube u_cover;
layout(set = 0, binding = 3) uniform sampler2D u_under;
// The forecast field's maps at the steps before and after the moment shown, a value 0 to 1 in red, and the
// colours for those values: a row of u_ramp for each field.
layout(set = 0, binding = 4) uniform sampler2D u_field_before;
layout(set = 0, binding = 5) uniform sampler2D u_field_after;
layout(set = 0, binding = 6) uniform sampler2D u_ramp;
layout(push_constant) uniform Push {
	// xyz: the unit vector to the sun. w: 1 shows the day map as it is, for the app's check of itself.
	vec4 sun;
	// xyz: where the camera is.
	vec4 eye;
	// x: how dark the clouds' shadows are, 0 for none. y: how high the clouds are, in Earth radii, which says how far
	// from a cloud its shadow falls. z, w: the clouds map's value where the sky is clear, and 1 over the span from
	// there to full cloud.
	vec4 clouds;
	// x: how much of u_day shows over u_under, 0 to 1, as a tile that has just arrived fades in.
	// y: how near the ground the camera is, 0 to 1 (camera_low): from far a city's lights are points, and from
	// near they are the ground lit by its lamps.
	vec4 fade;
	// x: how far the moment shown is from u_field_before's step toward u_field_after's, 0 to 1. y: the field's
	// row of u_ramp. z: how much of the field shows, 0 to 1.
	vec4 field;
} pc;

void main()
{
	vec3 normal = normalize(v_normal);
	float height = dot(normal, pc.sun.xyz);
	vec3 day = mix(texture(u_under, v_day_uv.zw).rgb, texture(u_day, v_day_uv.xy).rgb, pc.fade.x);
	vec3 dark = texture(u_night, v_uv).rgb;

	// Daylight fades over about 18 degrees at the terminator, as the air carries light past it, and the low sun
	// reddens what it lights.
	float daylight = smoothstep(-0.10, 0.22, height);
	float dusk = smoothstep(-0.10, 0.02, height) * (1.0 - smoothstep(0.02, 0.30, height));
	vec3 tint = mix(vec3(1.0, 1.0, 1.0), vec3(1.0, 0.62, 0.38), dusk);

	// The cloud that shades this ground is toward the sun from it, further the lower the sun.
	vec3 slant = (pc.sun.xyz - normal * height) * (pc.clouds.y / max(height, 0.25));
	float over = clamp((texture(u_cover, normal + slant).r - pc.clouds.z) * pc.clouds.w, 0.0, 1.0);
	float shadow = over * over * (3.0 - 2.0 * over) * pc.clouds.x;

	// The sea is the only thing in the day map much bluer than it is red, and it alone mirrors the sun.
	float water = clamp((day.b - day.r) / max(day.b, 0.04) * 2.5 - 0.25, 0.0, 1.0);
	vec3 look = normalize(pc.eye.xyz - normal);
	float mirror = max(dot(normal, normalize(look + pc.sun.xyz)), 0.0001);
	float glint = pow(mirror, 120.0) * 0.9 + pow(mirror, 12.0) * 0.12;

	// A slope toward the sun is brighter than flat ground and one away from it darker, as a map's hill shading
	// has it: by as much as it leans while it is gentle, and by a most that it nears as it steepens and never
	// meets, so steep land has shades between its lit side and its dark one. The most is half near the camera
	// and less from far, where mountains are stripes a pixel or two wide: lit as starkly as from among them,
	// those are a zebra's.
	float relief = 1.0 - v_relief.x / sqrt(1.0 + 4.0 * v_relief.y);
	vec3 ground = day * tint * ((1.0 - shadow) * (0.02 + 1.06 * daylight) * relief);
	ground += vec3(1.0, 0.93, 0.80) * (glint * water * daylight * (1.0 - shadow));
	// The night map is the land and ice by moonlight, dark blue, with the cities' lights far brighter on it: its red
	// stays under a fifth but for the lights.
	float lamps = max(dark.r - 0.2, 0.0) * 1.25;
	// From near the ground a city's lights are no points but the ground itself, as its lamps light it.
	float points = (1.0 - 0.94 * pc.fade.y) * (1.0 - daylight);
	ground += (dark * 0.45 + dark * vec3(1.0, 0.86, 0.62) * (lamps * 1.6)) * points;
	ground += day * vec3(1.0, 0.78, 0.50) * (lamps * pc.fade.y * 0.6 * (1.0 - daylight));

	// The forecast's colour for the value here, covering as much of the ground as the colour's alpha says. It
	// shows by night too, dimmer, with the cities' lights through it, and the sea a shade darker than the land so
	// the coasts can be made out.
	float value = mix(texture(u_field_before, v_uv).r, texture(u_field_after, v_uv).r, pc.field.x);
	vec4 paint = texture(u_ramp, vec2(value, pc.field.y));
	vec3 painted = paint.rgb * ((0.50 + 0.55 * daylight) * (1.0 - 0.14 * water) * mix(1.0, relief, 0.7 * daylight));
	painted += vec3(1.0, 0.86, 0.62) * (lamps * 1.2 * points);
	vec3 color = mix(ground, painted, paint.a * pc.field.z);
	o_color = vec4(mix(color, day, pc.sun.w), 1.0);
}
