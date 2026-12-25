#version 450
// An aircraft (src/aircraft.h): a small picture of one, flat to the screen, its nose the way it flies as the
// screen shows that, at the place it has flown on to since it was last heard. As with the borders (line.vert),
// nothing is summed on the whole sphere: its place is taken from the camera, the camera's in two parts.
layout(location = 0) in vec3 a_place;
// How far its place on the unit sphere moves a second.
layout(location = 2) in vec3 a_rate;
// x: how high it is, in Earth radii. y: when it was at a_place, seconds. zw: which corner of the picture.
layout(location = 3) in vec4 a_more;
// xy: where in the picture, the nose at +y. z: what a pixel is of the picture.
layout(location = 0) out vec3 v_at;
layout(push_constant) uniform Push {
	// Positions from the camera into clip space.
	mat4 ground_projection;
	// xyz: where the camera is from the Earth's centre, as near as a float has it. w: the moment drawn, seconds.
	vec4 eye;
	// xyz: what that float leaves of the camera's place. w: how long after it was heard one still shows.
	vec4 eye_rest;
	// xy: half the frame's size, in pixels. z: half a picture's side at the least. w: half its side as the
	// aircraft is, at a distance of one Earth radius.
	vec4 screen;
	// x: how far the picture reaches past the aircraft's own shape.
	// y: one nearer the camera than this, in Earth radii, isn't drawn: a model of it is (src/hangar.h).
	vec4 look;
} pc;

void main()
{
	float age = pc.eye.w - a_more.y;
	vec3 moved = a_place + a_rate * age;
	vec3 place = normalize(moved);
	vec3 from_eye = (place - pc.eye.xyz) + (place * a_more.x - pc.eye_rest.xyz);
	float away = sqrt(dot(from_eye, from_eye));
	vec4 a = pc.ground_projection * vec4(from_eye, 1.0);
	// A fiftieth of the way to it further on along its way: which way that is on the screen.
	vec3 ahead = from_eye + normalize(a_rate) * (away * 0.02);
	vec4 b = pc.ground_projection * vec4(ahead, 1.0);
	vec2 along = (b.xy / max(b.w, 0.000000001) - a.xy / max(a.w, 0.000000001)) * pc.screen.xy;
	float along_long = sqrt(dot(along, along));
	// One that flies straight at the camera, or from it, has no way across the screen: its nose is up then.
	float has = step(0.02, along_long);
	vec2 nose = (along * has + vec2(0.0, 1.0 - has)) / max(along_long * has + (1.0 - has), 0.0001);
	vec2 wing = vec2(nose.y, -nose.x);
	float half_px = max(pc.screen.z, pc.screen.w / max(away, 0.0000001));
	vec2 corner = (wing * a_more.z + nose * a_more.w) * (half_px * pc.look.x);
	// The Earth hides one whose line from the camera goes through it: the place on that line nearest the
	// Earth's centre is inside the sphere. Looking up from the camera, nothing of it is in the way.
	float toward = -dot(pc.eye.xyz, from_eye) / max(away * away, 0.00000000000001);
	vec3 nearest = pc.eye.xyz + from_eye * clamp(toward, 0.0, 1.0);
	float clear = max(dot(nearest, nearest) - 1.0, -toward);
	float shown = step(0.000000001, a.w) * step(0.0, clear) * step(age, pc.eye_rest.w) * step(pc.look.y, away);
	// Its depth is of no use, as nothing is tested against it: half the way in keeps it from being cut off.
	vec4 here = vec4(a.x + corner.x / pc.screen.x * a.w, a.y + corner.y / pc.screen.y * a.w, a.w * 0.5, a.w);
	float hidden = 1.0 - shown;
	gl_Position = here * shown + vec4(2.0, 2.0, 2.0, 1.0) * hidden;
	v_at = vec3(a_more.z * pc.look.x, a_more.w * pc.look.x, 1.0 / half_px);
}
