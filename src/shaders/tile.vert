#version 450
// A patch of the ground: one tile's worth of the sphere, as a grid. Each vertex holds where it is across and down its
// tile and the sines and cosines of its angles from the tile's middle; the app gives the middle's own, and where the
// middle is from the camera. So the position is built as a small step from the middle, and stays exact to the metre
// where a position on the whole sphere would not (src/tiles.c, tile_vertex_from_eye, is the same arithmetic).
//
// A second stream holds the land's relief for the patch (src/terrain.h): each vertex's height, which lifts it off
// the sphere, and the ground's slope there, which the sun lights.
layout(location = 0) in vec3 a_place;
layout(location = 2) in vec4 a_angles;
// x: the height, in steps. y, z: the slope to the east and to the north, in steps.
layout(location = 3) in vec4 a_relief;
layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec3 v_normal;
layout(location = 2) out vec4 v_day_uv;
// x: how much lighter the ground here is for its slope than flat ground, where that is 1: under 0 turned from
// the sun. y: 0. globe.frag lights the ground by it.
layout(location = 3) out vec2 v_relief;
layout(push_constant) uniform Push {
	// Positions from the camera into clip space.
	mat4 ground_projection;
	// xyz: the tile's middle from the camera. w: how far a skirt hangs below the patch's edge.
	vec4 centre;
	// The middle's sin and cos of latitude, then of longitude.
	vec4 centre_angles;
	// Where the tile lies in the maps of the whole Earth, in the texture on it and in the one under that: xy a corner,
	// zw the size.
	vec4 map_rect;
	vec4 own_rect;
	vec4 under_rect;
	// xyz: the unit vector to the sun. w: Earth radii to a step of height.
	vec4 sun;
	// x: how much is made of a step of slope near the camera. y: 1 over how far from the camera that holds.
	// z: the power of the distance past there that more is made of it by, as ground far off is drawn with fewer
	// vertices, which smooth its slopes away. w: a height every vertex has besides its own, in Earth radii, for a
	// patch whose relief isn't made yet.
	vec4 relief;
} pc;

void main()
{
	float sin_lat = pc.centre_angles.x;
	float cos_lat = pc.centre_angles.y;
	float sin_lon = pc.centre_angles.z;
	float cos_lon = pc.centre_angles.w;
	// a_angles: sin and cos - 1 of the vertex's latitude from the middle's, then of its longitude. By the angle sum
	// formulas, how much the vertex's sines and cosines differ from the middle's.
	float more_sin_lat = sin_lat * a_angles.y + cos_lat * a_angles.x;
	float more_cos_lat = cos_lat * a_angles.y - sin_lat * a_angles.x;
	float more_sin_lon = sin_lon * a_angles.w + cos_lon * a_angles.z;
	float more_cos_lon = cos_lon * a_angles.w - sin_lon * a_angles.z;
	vec3 offset = vec3(
		cos_lat * more_sin_lon + more_cos_lat * sin_lon + more_cos_lat * more_sin_lon,
		more_sin_lat,
		cos_lat * more_cos_lon + more_cos_lat * cos_lon + more_cos_lat * more_cos_lon);
	vec3 normal = vec3(cos_lat * sin_lon, sin_lat, cos_lat * cos_lon) + offset;
	float lift = a_relief.x * pc.sun.w + pc.relief.w - a_place.z * pc.centre.w;
	vec3 from_eye = pc.centre.xyz + offset + normal * lift;
	gl_Position = pc.ground_projection * vec4(from_eye, 1.0);
	v_uv = pc.map_rect.xy + a_place.xy * pc.map_rect.zw;
	v_normal = normal;
	v_day_uv = vec4(pc.own_rect.xy + a_place.xy * pc.own_rect.zw, pc.under_rect.xy + a_place.xy * pc.under_rect.zw);

	// East and north along the ground at the vertex, and how much of the way to the sun lies along each. Where the
	// sun is nearly overhead it lights every slope alike, and the relief fades.
	float sin_lat_here = sin_lat + more_sin_lat;
	float cos_lat_here = cos_lat + more_cos_lat;
	float sin_lon_here = sin_lon + more_sin_lon;
	float cos_lon_here = cos_lon + more_cos_lon;
	vec3 east = vec3(cos_lon_here, 0.0, -sin_lon_here);
	vec3 north = vec3(-sin_lat_here * sin_lon_here, cos_lat_here, -sin_lat_here * cos_lon_here);
	vec2 sunward = vec2(dot(east, pc.sun.xyz), dot(north, pc.sun.xyz));
	sunward = sunward / max(length(sunward), 0.45);
	float far = max(length(from_eye) * pc.relief.y, 1.0);
	float more = pow(far, pc.relief.z);
	vec2 slope = vec2(a_relief.y, a_relief.z) * (pc.relief.x * more);
	// A slope toward the sun is lighter than flat ground and one away from it darker, as a map's hill shading has
	// it: the light on the slope over the light on the flat, for a sun halfway up the sky, less 1. No slope is
	// lighter or darker by more than `most`, which it nears as it steepens and never meets, so steep land has
	// shades between its lit side and its dark one. From far `most` is less: mountains are stripes of a pixel
	// or two from there, and lit as starkly as from among them they are a zebra's.
	float lean = (1.0 - dot(slope, sunward)) / sqrt(1.0 + dot(slope, slope)) - 1.0;
	float most = 0.55 / sqrt(more);
	v_relief = vec2(lean / sqrt(1.0 + lean * lean / (most * most)), 0.0);
}
