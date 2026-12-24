#version 450
// A mesh of Google's Photorealistic 3D Tiles that has a road over it, near a car: earth.vert, and the road
// besides. Whatever of the mesh stands on a road as a low lump, a parked car as the aeroplane saw it, is
// drawn pressed down onto the road (earth_lumps in src/earth.h says how far each vertex stands over the
// ground about it), and earth.frag paints it as the road is. Where the roads are comes from OpenStreetMap
// (the roadway, src/minimap.h), not from the tiles. Every vertex is still the mesh's own; nothing is taken
// out of it. What the two shaders share is kept the same in both.
layout(location = 0) in vec3 a_place;
layout(location = 2) in vec2 a_uv;
layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec3 v_from_eye;
layout(location = 2) out vec3 v_grain;
layout(location = 3) out float v_leaf;
// x: how much of a road the vertex is on, 0 to 1. y: how far it was pressed down onto the road, metres.
layout(location = 4) out vec2 v_road;
layout(push_constant) uniform Push {
	mat4 ground_projection;
	vec4 centre;
	vec4 grain;
	vec4 wind;
	vec4 gust;
	// xyz: east and north along the ground at the mesh's middle, times the metres in an Earth radius, so that
	// a vertex's step from the middle along them is in metres.
	vec4 east;
	vec4 north;
	// xyz: down a level of a lump, in Earth radii, as a step up. w: a level in metres.
	vec4 drop;
	// The roadway's pieces: xy where one starts, metres east and north of the mesh's middle, zw the step to
	// its end.
	vec4 piece_0;
	vec4 piece_1;
	vec4 piece_2;
	vec4 piece_3;
	vec4 piece_4;
	vec4 piece_5;
	// Two pieces each: 1 over the step's length squared, and how far from the piece the road has ended.
	vec4 size_01;
	vec4 size_23;
	vec4 size_45;
} pc;

// How much a spot is of a piece's road: 1 or more on it, 0 or less off it, between over its soft edge of
// a metre and a half (minimap_roadway_share in src/minimap.c has the same sums).
float on_piece(vec2 spot, vec4 piece, vec2 size)
{
	vec2 from = spot - piece.xy;
	vec2 off = from - piece.zw * clamp(dot(from, piece.zw) * size.x, 0.0, 1.0);
	return (size.y - sqrt(dot(off, off))) * 0.666667;
}

void main()
{
	float level = floor(a_uv.x * 0.5);
	float leaf = level * 0.142857;
	float lump = floor(a_uv.y * 0.5);
	vec3 grain = pc.grain.xyz + a_place * pc.grain.w;
	float slow = fract(grain.x + grain.y + grain.z + pc.wind.w) * 6.2831853 - 3.1415927;
	float quick = fract(grain.x * 3.0 - grain.y * 2.0 + grain.z * 3.0 + pc.gust.w) * 6.2831853 - 3.1415927;
	vec3 sway = (pc.wind.xyz * sin(slow) + pc.gust.xyz * sin(quick)) * leaf;

	vec2 spot = vec2(dot(a_place, pc.east.xyz), dot(a_place, pc.north.xyz));
	float road = max(max(on_piece(spot, pc.piece_0, pc.size_01.xy), on_piece(spot, pc.piece_1, pc.size_01.zw)),
		max(on_piece(spot, pc.piece_2, pc.size_23.xy), on_piece(spot, pc.piece_3, pc.size_23.zw)));
	road = max(road, max(on_piece(spot, pc.piece_4, pc.size_45.xy), on_piece(spot, pc.piece_5, pc.size_45.zw)));
	road = clamp(road, 0.0, 1.0);
	float pressed = lump * road;

	vec3 from_eye = pc.centre.xyz + a_place + sway - pc.drop.xyz * pressed;
	gl_Position = pc.ground_projection * vec4(from_eye, 1.0);
	v_uv = vec2(a_uv.x - level * 2.0, a_uv.y - lump * 2.0);
	v_from_eye = from_eye;
	v_grain = grain + sway * (pc.grain.w * 4.0);
	v_leaf = leaf;
	v_road = vec2(road, pressed * pc.drop.w);
}
