#version 450
// The leaves of a tree in one of Google's meshes (src/earth.h, EarthCrown): the crown's own triangles again,
// stood out of the crown a little, a few times over and each time further. leaf.frag keeps of each layer what
// a noise says is leaf and leaves holes for the rest, so a crown that was a lump with a photograph on it has
// leaves about it, with the lump for the dark inside of the tree.
// A vertex sways as the mesh's own does (earth.vert), and a layer goes further with the gust the further out
// it is, as leaves do on their twigs.
layout(location = 0) in vec3 a_place;
layout(location = 2) in vec2 a_uv;
// The unit vector leaves stand out of the crown along, here.
layout(location = 3) in vec3 a_out;
layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec3 v_from_eye;
// Where the leaf is in the noise, in repeats of the ground's grain.
layout(location = 2) out vec3 v_grain;
// How much of the layer is left this far from the camera, 1 to 0: the leaves thin out to none, so they
// neither come all at once nor lie in the crown's own surface.
layout(location = 3) out float v_left;
// The way out of the crown here, which says from which side the leaves' picture is laid on (leaf.frag); and
// the level of that picture this far off, so a leaf isn't read finer than the frame can show it.
layout(location = 4) out vec3 v_out;
layout(location = 5) out float v_level;
layout(push_constant) uniform Push {
	// What earth.vert has: positions from the camera into clip space; the mesh's middle from the camera, in
	// Earth radii; where that middle is in the grain, and how many times the grain repeats in an Earth radius;
	// the wind and the gust.
	mat4 ground_projection;
	vec4 centre;
	vec4 grain;
	vec4 wind;
	vec4 gust;
	// x: how far out of the crown this layer stands, in Earth radii. y: how many times further than the crown
	// it goes with the gust. z, w: what is left of it at a distance d, in Earth radii, is z - d * w, kept to 0..1.
	vec4 layer;
	// x: how many texels of the leaves' picture a pixel is, at a distance of an Earth radius.
	vec4 detail;
} pc;

void main()
{
	float level = floor(a_uv.x * 0.5);
	float leaf = level * 0.142857;
	vec3 grain = pc.grain.xyz + a_place * pc.grain.w;
	float slow = fract(grain.x + grain.y + grain.z + pc.wind.w) * 6.2831853 - 3.1415927;
	float quick = fract(grain.x * 3.0 - grain.y * 2.0 + grain.z * 3.0 + pc.gust.w) * 6.2831853 - 3.1415927;
	vec3 sway = (pc.wind.xyz * sin(slow) + pc.gust.xyz * (sin(quick) * pc.layer.y)) * leaf;
	// A crown's foot has shorter twigs than its top.
	vec3 out_by = a_out * (pc.layer.x * (0.4 + 0.6 * leaf));
	vec3 from_eye = pc.centre.xyz + a_place + sway + out_by;
	gl_Position = pc.ground_projection * vec4(from_eye, 1.0);
	v_uv = vec2(a_uv.x - level * 2.0, a_uv.y);
	v_from_eye = from_eye;
	// The noise goes with the crown as it sways, and half as far again, which is the leaves' flutter.
	v_grain = grain + (out_by + sway * 0.5) * pc.grain.w;
	float away = sqrt(dot(from_eye, from_eye));
	v_left = clamp(pc.layer.z - away * pc.layer.w, 0.0, 1.0);
	v_out = a_out;
	v_level = log2(max(away * pc.detail.x, 1.0));
}
