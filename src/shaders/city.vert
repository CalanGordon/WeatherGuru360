#version 450
// The buildings of one tile (src/city.h): each vertex is a few metres east, north and up of the tile's middle, in
// eighths of a metre, and the app gives where the middle is from the camera and which way east, north and up are
// there. So, as with the ground (tile.vert), a position is a small step from a place near the camera, and stays
// exact to the centimetre where a position on the whole sphere would not.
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
	vec2 from_near = a_place.xy - pc.near.xy;
	float stands = pc.east.w * clamp(1.0 - (length(from_near) - pc.near.z) * pc.near.w, 0.0, 1.0);
	float fallen = dot(a_place.xy, a_place.xy) * pc.up.w;
	// What doesn't stand whole is so much under the ground, 3 m at the most, where the ground hides it: flat on the
	// ground a roof would show through it in patches.
	float height = a_place.z * stands - fallen - (1.0 - stands) * 24.0;
	vec3 aside = pc.east.xyz * a_place.x + pc.north.xyz * a_place.y + pc.up.xyz * height;
	vec3 from_eye = pc.centre.xyz + aside * pc.centre.w;
	gl_Position = pc.ground_projection * vec4(from_eye, 1.0);
	// Along the wall and up it in metres, at the height the building has when it stands whole, so its windows rise
	// with it; the building's tint; and 1 on a roof, 0 on a wall.
	v_look = vec4(a_place.w * pc.north.w, a_place.z * pc.north.w, a_face.w, a_face.z);
	v_normal = pc.east.xyz * a_face.x + pc.north.xyz * a_face.y + pc.up.xyz * a_face.z;
	v_from_eye = from_eye;
}
