#version 450
// A line of where the street's photographs are (src/roads.h): a ribbon a few pixels wide along a piece of line on
// the ground. Each vertex has both ends of its piece, so the ribbon is widened across the line as the screen shows
// it, the same number of pixels from any distance. The ends are from the middle of the piece's tile, a few
// kilometres at the most, as the ground is drawn from the camera: nothing is summed on the whole sphere. A piece
// that goes behind the camera, as the one under it does, is cut off in front of it and the rest drawn.
layout(location = 0) in vec3 a_from;
// xyz: the piece's other end. w: which corner of the ribbon this is: its sign the side of the line, and 1 at
// a_from's end or 2 at the other, or 3 and 4 where the photographs along the piece are panoramas.
layout(location = 2) in vec4 a_to;
// x: across the ribbon, -1 to 1. y: 1 where it shows. z: 1 where the photographs are panoramas.
layout(location = 0) out vec3 v_look;
layout(push_constant) uniform Push {
	// Positions from the camera into clip space, its depths a little nearer than the ground's (src/roads.c).
	mat4 ground_projection;
	// xyz: the tile's middle from the camera. w: how far in front of the camera a piece is cut off.
	vec4 middle;
	// xy: half the frame's size, in pixels. zw: half the ribbon's width, as a share of half the frame's.
	vec4 screen;
} pc;

void main()
{
	vec4 a = pc.ground_projection * vec4(a_from + pc.middle.xyz, 1.0);
	vec4 b = pc.ground_projection * vec4(a_to.xyz + pc.middle.xyz, 1.0);
	// w is how far in front of the camera an end is. An end nearer than the cut, or behind the camera, is moved
	// along the piece to the cut; a piece with both ends there isn't seen, and all four corners of its ribbon go
	// to one point outside the frame.
	float cut = pc.middle.w;
	float shown = step(cut, max(a.w, b.w));
	float a_moved = clamp((cut - a.w) / max(b.w - a.w, 0.000000000001), 0.0, 1.0);
	float b_moved = clamp((cut - b.w) / max(a.w - b.w, 0.000000000001), 0.0, 1.0);
	vec4 from = mix(a, b, a_moved);
	vec4 to = mix(b, a, b_moved);
	float all_round = step(2.5, abs(a_to.w));
	float end = abs(a_to.w) - 1.0 - all_round * 2.0;
	float side = step(0.0, a_to.w) * 2.0 - 1.0;
	vec2 along = (to.xy / max(to.w, 0.000000000001) - from.xy / max(from.w, 0.000000000001)) * pc.screen.xy;
	vec2 across = vec2(-along.y, along.x) / max(sqrt(dot(along, along)), 0.0001);
	vec4 here = mix(from, to, end);
	vec2 moved = here.xy + across * pc.screen.zw * (side * here.w);
	vec4 corner = vec4(moved.x, moved.y, here.z, here.w);
	// Not a mix: close to the ground these numbers are millionths, and a mix with 2 would leave a quarter of
	// one of them, as a float of 2 less a millionth is good to no more.
	float hidden = 1.0 - shown;
	gl_Position = corner * shown + vec4(2.0, 2.0, 2.0, 1.0) * hidden;
	v_look = vec3(side, shown, all_round);
}
