#version 450
// A mesh of Google's Photorealistic 3D Tiles (src/earth.h): land, buildings and trees as they were photographed.
// Each vertex is a small step from its mesh's middle, in Earth radii, and the app gives where that middle is from
// the camera, worked out in doubles. So, as with the ground (tile.vert), a position is never a sum on the whole
// sphere, where a float is good to half a metre and no better.
// What of a mesh is a tree's crown sways a little: the app says how much each vertex is of one (earth_foliage).
layout(location = 0) in vec3 a_place;
layout(location = 2) in vec2 a_uv;
layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec3 v_from_eye;
// Where the vertex is in the grain the ground has from close by (earth.frag), in repeats of it.
layout(location = 2) out vec3 v_grain;
// How much the vertex is of a tree's crown, 0 to 1.
layout(location = 3) out float v_leaf;
// x: how much of a road the vertex is on, 0 to 1. y: how far it was pressed down onto the road, metres.
// Neither here: earth_road.vert, which is this shader and the road besides, draws the meshes about a car.
layout(location = 4) out vec2 v_road;
layout(push_constant) uniform Push {
	// Positions from the camera into clip space.
	mat4 ground_projection;
	// xyz: the mesh's middle from the camera, in Earth radii.
	vec4 centre;
	// xyz: where the mesh's middle is in the grain, less the whole repeats before it, so that meshes side by
	// side have one grain. w: how many times the grain repeats in an Earth radius.
	vec4 grain;
	// xyz: how far a crown's top goes with the wind, along the ground, in Earth radii. w: how far through its
	// swing the wind is, 0 to 1.
	vec4 wind;
	// The same for a quicker, smaller swing across the first.
	vec4 gust;
} pc;

void main()
{
	// The share rides in the whole twos of the first picture coordinate, which is itself within 0..1.
	float level = floor(a_uv.x * 0.5);
	float leaf = level * 0.142857;
	// And how far the vertex stands over the ground about it (earth_lumps) in those of the second, which
	// only earth_road.vert makes anything of.
	float lump = floor(a_uv.y * 0.5);
	vec3 grain = pc.grain.xyz + a_place * pc.grain.w;
	// Two waves that cross the ground, a whole number of each to a repeat of the grain, so that the meshes
	// side by side sway as one. An angle is kept within -pi..pi, which is what the console's sine takes.
	float slow = fract(grain.x + grain.y + grain.z + pc.wind.w) * 6.2831853 - 3.1415927;
	float quick = fract(grain.x * 3.0 - grain.y * 2.0 + grain.z * 3.0 + pc.gust.w) * 6.2831853 - 3.1415927;
	vec3 sway = (pc.wind.xyz * sin(slow) + pc.gust.xyz * sin(quick)) * leaf;
	vec3 from_eye = pc.centre.xyz + a_place + sway;
	gl_Position = pc.ground_projection * vec4(from_eye, 1.0);
	v_uv = vec2(a_uv.x - level * 2.0, a_uv.y - lump * 2.0);
	v_from_eye = from_eye;
	// The leaves' dapple goes with them, and a little further, which makes it flutter.
	v_grain = grain + sway * (pc.grain.w * 4.0);
	v_leaf = leaf;
	v_road = vec2(0.0, 0.0);
}
