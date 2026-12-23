#version 450
// Google's photographs of the Earth, on the meshes they were taken of. A photograph has its own day's light in it,
// so by day it shows as it is, under the clouds' shadows; toward night it dims, reddens at the terminator as the
// ground does (globe.frag), and is left by night as the land by moonlight, dark and blue.
// The sea mirrors the sun as the globe's own does: a photograph has no water marked in it, so what is dark and
// far bluer than it is red is taken for sea, from far enough off that a shadow or a roof isn't.
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec3 v_from_eye;
layout(location = 2) in vec3 v_grain;
// How much of a tree's crown this is, 0 to 1 (earth.vert).
layout(location = 3) in float v_leaf;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 0) uniform sampler2D u_picture;
// The satellites' map of the clouds on a cube, looked up by direction from the Earth's centre.
layout(set = 0, binding = 1) uniform samplerCube u_cover;
// The noise that gives the clouds their billows, which repeats: the ground's grain from close by.
layout(set = 0, binding = 2) uniform sampler3D u_grain;
layout(push_constant) uniform Push {
	// xyz: the unit vector to the sun.
	vec4 sun;
	// xyz: where the camera is, from the Earth's centre.
	vec4 eye;
	// x: how dark the clouds' shadows are, 0 for none. y: how high the clouds are, in Earth radii, which says how far
	// from a cloud its shadow falls. z, w: the clouds map's value where the sky is clear, and 1 over the span from
	// there to full cloud.
	vec4 clouds;
	// The grain. x: 1 over the distance it is gone by, in Earth radii. y: the same for the fine grain. z: how many
	// times finer the fine grain is. w: how strong both are.
	vec4 grain;
	// x: the noise's middle value, which leaves the ground as light as it was. y: 1 over the distance the sea's
	// glint is whole from, in Earth radii; it is gone at a quarter of that.
	vec4 grain_middle;
} pc;

void main()
{
	vec3 normal = normalize(pc.eye.xyz + v_from_eye);
	float height = dot(normal, pc.sun.xyz);
	vec3 photo = texture(u_picture, v_uv).rgb;

	// A photograph has a texel for every 10 cm of the ground or more, and from close by that is a smear. So
	// what is green there, where leaves and grass would be, is given a grain of two sizes, which is no detail
	// of the place, only a texture for the eye to rest on. A road and a wall get an eighth of it: on their
	// plain greys the whole of it was a mottle that looked like noise, the first build that had it showed.
	float away = sqrt(dot(v_from_eye, v_from_eye));
	// Past where a grain is gone, every pixel looks the noise up at the one place. Left to look it up where it
	// lies, far ground has each pixel many texels from the next, all over the noise, which a GPU is slow at.
	float near = clamp(1.0 - away * pc.grain.x, 0.0, 1.0);
	float nearer = clamp(1.0 - away * pc.grain.y, 0.0, 1.0);
	float coarse = (texture(u_grain, v_grain * step(0.001, near)).r - pc.grain_middle.x) * near;
	float fine = (texture(u_grain, v_grain * (pc.grain.z * step(0.001, nearer))).r - pc.grain_middle.x) * nearer;
	float leafy = clamp((photo.g - max(photo.r, photo.b)) * 6.0, 0.0, 1.0);
	// A tree's crown, which is green and stands over the ground, has more of the fine grain, as leaves in
	// light and shade, and is lighter at its top than under it, as a crown is.
	float tree = v_leaf * leafy;
	vec3 day = photo * (1.0 + (coarse + fine) * pc.grain.w * (0.12 + 1.88 * leafy) +
		tree * (fine * 0.7 + v_leaf * 0.3 - 0.08));

	float daylight = smoothstep(-0.10, 0.22, height);
	float dusk = smoothstep(-0.10, 0.02, height) * (1.0 - smoothstep(0.02, 0.30, height));
	vec3 tint = mix(vec3(1.0, 1.0, 1.0), vec3(1.0, 0.62, 0.38), dusk);

	// The cloud that shades this ground is toward the sun from it, further the lower the sun.
	vec3 slant = (pc.sun.xyz - normal * height) * (pc.clouds.y / max(height, 0.25));
	float over = clamp((texture(u_cover, normal + slant).r - pc.clouds.z) * pc.clouds.w, 0.0, 1.0);
	float shadow = over * over * (3.0 - 2.0 * over) * pc.clouds.x;

	// The sums are globe.frag's, with a sea that has to be bluer to count, as a city's shadows are bluish too.
	float water = clamp((photo.b - photo.r) / max(photo.b, 0.04) * 2.5 - 0.75, 0.0, 1.0) *
		clamp(away * pc.grain_middle.y * 1.3333 - 0.3333, 0.0, 1.0);
	vec3 look = v_from_eye * (-1.0 / max(away, 0.0000001));
	float mirror = max(dot(normal, normalize(look + pc.sun.xyz)), 0.0001);
	float glint = pow(mirror, 120.0) * 0.9 + pow(mirror, 12.0) * 0.12;

	float grey = dot(day, vec3(0.30, 0.50, 0.20));
	vec3 night = vec3(0.050, 0.068, 0.120) * (grey * 0.8 + 0.05);
	vec3 color = day * tint * ((1.0 - shadow) * (0.02 + 1.02 * daylight)) + night * (1.0 - daylight);
	color += vec3(1.0, 0.93, 0.80) * (glint * water * daylight * (1.0 - shadow));
	o_color = vec4(color, 1.0);
}
