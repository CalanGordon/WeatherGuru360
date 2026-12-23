#version 450
// Google's photographs of the Earth, on the meshes they were taken of. A photograph has its own day's light in it,
// so by day it shows as it is, under the clouds' shadows; toward night it dims, reddens at the terminator as the
// ground does (globe.frag), and is left by night as the land by moonlight, dark and blue.
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec3 v_from_eye;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 0) uniform sampler2D u_picture;
// The satellites' map of the clouds on a cube, looked up by direction from the Earth's centre.
layout(set = 0, binding = 1) uniform samplerCube u_cover;
layout(push_constant) uniform Push {
	// xyz: the unit vector to the sun.
	vec4 sun;
	// xyz: where the camera is, from the Earth's centre.
	vec4 eye;
	// x: how dark the clouds' shadows are, 0 for none. y: how high the clouds are, in Earth radii, which says how far
	// from a cloud its shadow falls. z, w: the clouds map's value where the sky is clear, and 1 over the span from
	// there to full cloud.
	vec4 clouds;
} pc;

void main()
{
	vec3 normal = normalize(pc.eye.xyz + v_from_eye);
	float height = dot(normal, pc.sun.xyz);
	vec3 day = texture(u_picture, v_uv).rgb;

	float daylight = smoothstep(-0.10, 0.22, height);
	float dusk = smoothstep(-0.10, 0.02, height) * (1.0 - smoothstep(0.02, 0.30, height));
	vec3 tint = mix(vec3(1.0, 1.0, 1.0), vec3(1.0, 0.62, 0.38), dusk);

	// The cloud that shades this ground is toward the sun from it, further the lower the sun.
	vec3 slant = (pc.sun.xyz - normal * height) * (pc.clouds.y / max(height, 0.25));
	float over = clamp((texture(u_cover, normal + slant).r - pc.clouds.z) * pc.clouds.w, 0.0, 1.0);
	float shadow = over * over * (3.0 - 2.0 * over) * pc.clouds.x;

	float grey = dot(day, vec3(0.30, 0.50, 0.20));
	vec3 night = vec3(0.050, 0.068, 0.120) * (grey * 0.8 + 0.05);
	vec3 color = day * tint * ((1.0 - shadow) * (0.02 + 1.02 * daylight)) + night * (1.0 - daylight);
	o_color = vec4(color, 1.0);
}
