#version 450
// A layer of a tree's leaves (leaf.vert): the photograph of the crown under it, kept where a noise of blobs
// says a leaf is and left out where it doesn't, less of it kept the further out the layer is; what in the
// photograph isn't green, a branch or the road beside the tree, has no leaf. A leaf is lit as the ground is
// (earth.frag): by day as the photograph has it, under the clouds' shadows, and dimmed to moonlight by night.
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec3 v_from_eye;
layout(location = 2) in vec3 v_grain;
layout(location = 3) in float v_left;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 0) uniform sampler2D u_picture;
layout(set = 0, binding = 1) uniform samplerCube u_cover;
// The noise the clouds have their billows of, which repeats: blobs of three sizes.
layout(set = 0, binding = 2) uniform sampler3D u_grain;
layout(push_constant) uniform Push {
	// What earth.frag has: the unit vector to the sun; where the camera is; the clouds' shadows.
	vec4 sun;
	vec4 eye;
	vec4 clouds;
	// x: how many times finer than the ground's grain the leaves are. y: the same for the clumps they come
	// in. z: how much of the noise the layer leaves out. w: how light the layer is, the outer ones lighter.
	vec4 leaves;
} pc;

void main()
{
	vec3 photo = texture(u_picture, v_uv).rgb;
	float leaf = texture(u_grain, v_grain * pc.leaves.x).r;
	float clump = texture(u_grain, v_grain * pc.leaves.y).r;
	float leafy = clamp((photo.g - max(photo.r, photo.b)) * 6.0, 0.0, 1.0);
	float kept = leaf * 0.7 + clump * 0.3 - pc.leaves.z + leafy * 0.3 + v_left - 1.3;
	if (kept < 0.0)
		discard;

	vec3 normal = normalize(pc.eye.xyz + v_from_eye);
	float height = dot(normal, pc.sun.xyz);
	// A leaf is lighter at its middle than at its edge, and a little yellower than the photograph's shade.
	vec3 day = photo * vec3(1.05, 1.07, 0.90) * (pc.leaves.w + kept * 1.1);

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
