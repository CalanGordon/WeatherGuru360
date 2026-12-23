#version 450
// A street-level photograph on its own mesh (src/street.h). Each pixel of the mesh shows the photograph where
// the photograph's camera saw that place: through its lens, which bends a little, or, of a panorama, where the
// vertices say. So the picture lies on the walls and the ground it is of, and they shift as the view moves.
layout(location = 0) in vec3 v_camera;
layout(location = 1) in vec2 v_uv;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 0) uniform sampler2D u_photo;
layout(push_constant) uniform Push {
	// x, y: the focal length as a share of the photograph's width and of its height. z, w: how the lens bends.
	vec4 lens;
	// x: 1 for a panorama. y: how much daylight there is, 0 to 1. z, w: the share of the texture the photograph
	// takes, across and down.
	vec4 light;
	// x: how much of what is under it the photograph covers, 0 to 1. y: 1 for the floor, which is no
	// photograph but a plain grey, z.
	vec4 cover;
} pc;

void main()
{
	// The place as the lens has it: across and down, at a depth of 1.
	float over = 1.0 / max(v_camera.z, 0.001);
	float across = v_camera.x * over;
	float down = v_camera.y * over;
	float out2 = across * across + down * down;
	float bend = 1.0 + out2 * (pc.lens.z + out2 * pc.lens.w);
	float u = mix(0.5 + across * pc.lens.x * bend, v_uv.x, pc.light.x);
	float v = mix(0.5 + down * pc.lens.y * bend, v_uv.y, pc.light.x);
	// A panorama comes round again at its sides. Past any other edge the mesh shows the edge.
	u = mix(u, u - floor(u), pc.light.x);
	u = clamp(u, 0.002, 0.998) * pc.light.z;
	v = clamp(v, 0.002, 0.998) * pc.light.w;
	vec3 photo = texture(u_photo, vec2(u, v)).rgb;
	photo = mix(photo, vec3(pc.cover.z, pc.cover.z, pc.cover.z), pc.cover.y);
	// A photograph has its own day's light in it: by night it is only dimmed.
	float lit = 0.12 + 0.88 * pc.light.y;
	// The colour is multiplied by its cover already, as the blend takes it.
	o_color = vec4(photo * (lit * pc.cover.x), pc.cover.x);
}
