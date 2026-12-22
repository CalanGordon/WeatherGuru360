#version 450
// The buildings of one tile (src/city.h): each vertex is a few metres east, north and up of the tile's middle, in
// eighths of a metre, and the app gives where the middle is from the camera and which way east, north and up are
// there. So, as with the ground (tile.vert), a position is a small step from a place near the camera, and stays
// exact to the centimetre where a position on the whole sphere would not. The middle is on the land, and a
// vertex's height is from the land's there; how high it is above its own building's ground comes besides, for
// the building to rise by and its windows to be counted from. A tree is in the mesh as a building is, a crown of
// a few triangles: its vertices have under 0 where a wall's have how far along the wall they are.
layout(location = 0) in vec4 a_place;
layout(location = 2) in vec4 a_face;
layout(location = 0) out vec4 v_look;
layout(location = 1) out vec3 v_normal;
layout(location = 2) out vec3 v_from_eye;
layout(push_constant) uniform Push {
	// Positions from the camera into clip space.
	mat4 ground_projection;
	// xyz: the tile's middle from the camera, in Earth radii. w: Earth radii to an eighth of a metre.
	vec4 centre;
	// xyz: east at the middle. w: how much of their height the buildings stand at, 0 to 1: they rise as they arrive.
	vec4 east;
	// xyz: north. w: metres to an eighth of a metre.
	vec4 north;
	// xyz: up. w: how far the round ground has fallen away under the flat mesh, in eighths, for each eighth squared
	// from the middle.
	vec4 up;
	// xy: the place the camera looks at, east and north of the middle, in eighths. z: how far from it the buildings
	// begin to sink into the ground, and w: 1 over how much further they are gone, so the last of them stand
	// no higher than the ground past them, which has none.
	vec4 near;
} pc;

void main()
{
	// The four bytes come as 127ths. The second and third are the vertex's height above its building's ground, in
	// eighths and 512 more: the low 7 bits, then the high 7. The last is the tint on a wall, and -1 less the tint
	// on a roof.
	float own = floor(a_face.y * 127.0 + 0.5) + floor(a_face.z * 127.0 + 0.5) * 128.0 - 512.0;
	float tinted = a_face.w * 127.0;
	float roof = step(tinted, -0.5);
	float tree = step(a_place.w, -0.5);
	vec2 from_near = a_place.xy - pc.near.xy;
	// Trees sink from half as far out as buildings do: there are far more of them.
	float out_there = length(from_near) * (1.0 + tree);
	float stands = pc.east.w * clamp(1.0 - (out_there - pc.near.z) * pc.near.w, 0.0, 1.0);
	float fallen = dot(a_place.xy, a_place.xy) * pc.up.w;
	// What doesn't stand whole is so much under its building's ground, 12 m at the most (CITY_SINK_M), where the
	// land hides it: flat on the ground a roof would show through it in patches.
	float height = a_place.z - (1.0 - stands) * max(own + 96.0, 0.0) - fallen;
	vec3 aside = pc.east.xyz * a_place.x + pc.north.xyz * a_place.y + pc.up.xyz * height;
	vec3 from_eye = pc.centre.xyz + aside * pc.centre.w;
	gl_Position = pc.ground_projection * vec4(from_eye, 1.0);
	// The first byte is the way out of a wall (city_turn_out in src/city.c): east goes from 1 to -1 as it goes
	// from 0 to 127 or to -127, and north is what is left of 1, with its sign. city.frag makes a unit vector of it.
	float out_east = 1.0 - 2.0 * abs(a_face.x);
	float out_north = (1.0 - abs(out_east)) * (step(0.0, a_face.x) * 2.0 - 1.0);
	vec3 out_of_wall = pc.east.xyz * out_east + pc.north.xyz * out_north;
	// Along the wall and up it from the building's ground in metres, at the height the building has when it stands
	// whole, so its windows rise with it; the building's tint; and 1 on a roof, 0 on a wall.
	v_look = vec4(a_place.w * pc.north.w, own * pc.north.w, (abs(tinted) - roof) * (1.0 / 127.0), roof);
	// A crown's corners face out and up, its top and the point under it up.
	v_normal = mix(out_of_wall + pc.up.xyz * (0.8 * tree), pc.up.xyz, roof);
	v_from_eye = from_eye;
}
