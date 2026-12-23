#version 450
// A mesh of Google's Photorealistic 3D Tiles (src/earth.h): land, buildings and trees as they were photographed.
// Each vertex is a small step from its mesh's middle, in Earth radii, and the app gives where that middle is from
// the camera, worked out in doubles. So, as with the ground (tile.vert), a position is never a sum on the whole
// sphere, where a float is good to half a metre and no better.
layout(location = 0) in vec3 a_place;
layout(location = 2) in vec2 a_uv;
layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec3 v_from_eye;
// Where the vertex is in the grain the ground has from close by (earth.frag), in repeats of it.
layout(location = 2) out vec3 v_grain;
layout(push_constant) uniform Push {
	// Positions from the camera into clip space.
	mat4 ground_projection;
	// xyz: the mesh's middle from the camera, in Earth radii.
	vec4 centre;
	// xyz: where the mesh's middle is in the grain, less the whole repeats before it, so that meshes side by
	// side have one grain. w: how many times the grain repeats in an Earth radius.
	vec4 grain;
} pc;

void main()
{
	vec3 from_eye = pc.centre.xyz + a_place;
	gl_Position = pc.ground_projection * vec4(from_eye, 1.0);
	v_uv = a_uv;
	v_from_eye = from_eye;
	v_grain = pc.grain.xyz + a_place * pc.grain.w;
}
