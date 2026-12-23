#version 450
// A border (src/atlas.h): a ribbon a few pixels wide along a line between two corners on the ground. Each vertex
// has both ends of its line, so the ribbon is widened across the line as the screen shows it, the same number of
// pixels from any height. As with the ground (tile.vert), nothing is summed on the whole sphere: an end is taken
// from the camera, the camera's place in two parts, the float nearest it and what that float leaves.
layout(location = 0) in vec3 a_from;
// xyz: the line's other end. w: which corner of the ribbon this is: its sign the side of the line, and 1 at
// a_from's end or 2 at the other.
layout(location = 2) in vec4 a_to;
// x: across the ribbon, -1 to 1. y: how much of it shows, less toward the horizon.
layout(location = 0) out vec2 v_look;
layout(push_constant) uniform Push {
	// Positions from the camera into clip space.
	mat4 ground_projection;
	// xyz: where the camera is from the Earth's centre, as near as a float has it. w: how far above the sphere
	// the lines lie, in Earth radii: the height of the land looked at.
	vec4 eye;
	// xyz: what that float leaves of the camera's place. w: 1 over the height of the camera above a corner's
	// horizon at which the corner shows whole.
	vec4 eye_rest;
	// The corners have a map's latitudes, and under Google's tiles the sphere has others (src/earth.h): x is what
	// the polar axis is shortened by, 1 for the app's own ground, and yzw the series that brings a corner back
	// to the sphere after it, which a normalize would be too rough for.
	vec4 squash;
	// xy: half the frame's size, in pixels. zw: half the ribbon's width, as a share of half the frame's.
	vec4 screen;
} pc;

vec3 on_sphere(vec3 place)
{
	float yy = place.y * place.y;
	float grow = 1.0 + yy * (pc.squash.y + yy * (pc.squash.z + yy * pc.squash.w));
	return vec3(place.x * grow, place.y * pc.squash.x * grow, place.z * grow);
}

void main()
{
	vec3 from = on_sphere(a_from);
	vec3 to = on_sphere(a_to.xyz);
	vec3 from_eye = (from - pc.eye.xyz) + (from * pc.eye.w - pc.eye_rest.xyz);
	vec3 to_eye = (to - pc.eye.xyz) + (to * pc.eye.w - pc.eye_rest.xyz);
	vec4 a = pc.ground_projection * vec4(from_eye, 1.0);
	vec4 b = pc.ground_projection * vec4(to_eye, 1.0);
	// How high the camera is above each corner's own horizon: under 0, the Earth hides the corner.
	float over_a = -dot(from, from_eye);
	float over_b = -dot(to, to_eye);
	// A line with an end behind the camera has no direction on the screen, and one wholly past the horizon
	// isn't seen: all four corners of such a ribbon go to one point outside the frame.
	float shown = step(0.000000001, a.w) * step(0.000000001, b.w) * step(0.0, max(over_a, over_b));
	float end = abs(a_to.w) - 1.0;
	float side = step(0.0, a_to.w) * 2.0 - 1.0;
	vec2 along = (b.xy / max(b.w, 0.000000001) - a.xy / max(a.w, 0.000000001)) * pc.screen.xy;
	vec2 across = vec2(-along.y, along.x) / max(sqrt(dot(along, along)), 0.0001);
	vec4 here = mix(a, b, end);
	vec2 moved = here.xy + across * pc.screen.zw * (side * here.w);
	vec4 corner = vec4(moved.x, moved.y, here.z, here.w);
	// Not a mix, which from close to the ground would leave little of a corner's small numbers (road.vert).
	float hidden = 1.0 - shown;
	gl_Position = corner * shown + vec4(2.0, 2.0, 2.0, 1.0) * hidden;
	v_look = vec2(side, clamp(mix(over_a, over_b, end) * pc.eye_rest.w, 0.0, 1.0) * shown);
}
