#version 450
// A patch of the ground: one tile's worth of the sphere, as a grid. Each vertex holds where it is across and down its
// tile and the sines and cosines of its angles from the tile's middle; the app gives the middle's own, and where the
// middle is from the camera. So the position is built as a small step from the middle, and stays exact to the metre
// where a position on the whole sphere would not (src/tiles.c, tile_vertex_from_eye, is the same arithmetic).
layout(location = 0) in vec3 a_place;
layout(location = 2) in vec4 a_angles;
layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec3 v_normal;
layout(location = 2) out vec4 v_day_uv;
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
	vec3 from_eye = pc.centre.xyz + offset - normal * (a_place.z * pc.centre.w);
	gl_Position = pc.ground_projection * vec4(from_eye, 1.0);
	v_uv = pc.map_rect.xy + a_place.xy * pc.map_rect.zw;
	v_normal = normal;
	v_day_uv = vec4(pc.own_rect.xy + a_place.xy * pc.own_rect.zw, pc.under_rect.xy + a_place.xy * pc.under_rect.zw);
}
