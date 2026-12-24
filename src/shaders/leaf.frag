#version 450
// A layer of a tree's leaves (leaf.vert): the photograph of the crown under it, kept where the app's own
// picture of leaves (src/leaves.h) has a leaf and a noise of blobs says there is a clump of them, and
// left out elsewhere, less of it kept the further out the layer is; what in the
// photograph isn't green, a branch or the road beside the tree, has no leaf. A leaf is lit as the ground is
// (earth.frag): by day as the photograph has it, under the clouds' shadows, and dimmed to moonlight by night.
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec3 v_from_eye;
layout(location = 2) in vec3 v_grain;
layout(location = 3) in float v_left;
layout(location = 4) in vec3 v_out;
layout(location = 5) in float v_level;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 0) uniform sampler2D u_picture;
layout(set = 0, binding = 1) uniform samplerCube u_cover;
// The noise the clouds have their billows of, which repeats: blobs of three sizes.
layout(set = 0, binding = 2) uniform sampler3D u_grain;
// The picture of leaves: in its alpha how far into a leaf a place is, in its colour how light the leaf is
// there, half for as light as the photograph.
layout(set = 0, binding = 3) uniform sampler2D u_leaves;
layout(push_constant) uniform Push {
	// What earth.frag has: the unit vector to the sun; where the camera is; the clouds' shadows.
	vec4 sun;
	vec4 eye;
	vec4 clouds;
	// x: how many times the leaves' picture repeats in a repeat of the ground's grain. y: how many times
	// finer than that grain the clumps are that leaves come
	// in. z: how much of the noise the layer leaves out. w: how light the layer is, the outer ones lighter.
	vec4 leaves;
} pc;

void main()
{
	vec3 photo = texture(u_picture, v_uv).rgb;
	// The picture is laid on from whichever of the three sides the crown faces most here, at the level the
	// vertex shader worked out: where the side changes the picture jumps, which among leaves nobody sees,
	// and the GPU's own choice of level would be wrong along the jump. Each layer has it from another
	// place, or the layers' leaves would lie over one another.
	vec3 way = abs(v_out);
	float by_x = step(max(way.y, way.z), way.x);
	float by_y = (1.0 - by_x) * step(way.z, way.y);
	float by_z = 1.0 - by_x - by_y;
	vec2 spot = vec2(v_grain.y * by_x + v_grain.x * (by_y + by_z), v_grain.z * (by_x + by_y) + v_grain.y * by_z);
	vec4 leaves = textureLod(u_leaves, spot * pc.leaves.x + pc.leaves.w * 7.3, v_level);
	float clump = texture(u_grain, v_grain * pc.leaves.y).r;
	float leafy = clamp((photo.g - max(photo.r, photo.b)) * 6.0, 0.0, 1.0);
	// Kept: only within a leaf of the picture, and of those the ones the noise has in a clump, fewer the
	// further out the layer and the further off, and fewer still on what isn't green.
	float kept = min(leaves.a - 0.5, clump - pc.leaves.z + leafy * 0.6 + v_left - 1.25);
	if (kept < 0.0)
		discard;

	vec3 normal = normalize(pc.eye.xyz + v_from_eye);
	float height = dot(normal, pc.sun.xyz);
	// A leaf has the photograph's colour there, a little yellower, each leaf as light as the picture has it,
	// its rib lighter and its edge darker.
	vec3 day = photo * vec3(1.05, 1.07, 0.90) * (leaves.rgb * 2.0) * (pc.leaves.w + kept * 0.6);

	float daylight = smoothstep(-0.10, 0.22, height);
	float dusk = smoothstep(-0.10, 0.02, height) * (1.0 - smoothstep(0.02, 0.30, height));
	vec3 tint = mix(vec3(1.0, 1.0, 1.0), vec3(1.0, 0.62, 0.38), dusk);
	vec3 slant = (pc.sun.xyz - normal * height) * (pc.clouds.y / max(height, 0.25));
	float over = clamp((texture(u_cover, normal + slant).r - pc.clouds.z) * pc.clouds.w, 0.0, 1.0);
	float shadow = over * over * (3.0 - 2.0 * over) * pc.clouds.x;

	float grey = dot(day, vec3(0.30, 0.50, 0.20));
	vec3 night = vec3(0.050, 0.068, 0.120) * (grey * 0.8 + 0.05);
	vec3 color = day * tint * ((1.0 - shadow) * (0.02 + 1.02 * daylight)) + night * (1.0 - daylight);
	// The grade the ground has (earth.frag).
	float light = dot(color, vec3(0.30, 0.50, 0.20));
	color = (light + (color - light) * 1.14) * (0.84 + 0.20 * light);
	color = color * vec3(1.0 + 0.035 * daylight, 1.0, 1.0 - 0.06 * daylight);
	o_color = vec4(max(color, 0.0), 1.0);
}
