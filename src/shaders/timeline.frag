#version 450
// The timeline's bar: the hours the clock can show, the first at its left end and the last at its right, with a
// mark for every step of the forecast and a longer one for every fourth, a line where now is and another where
// the moment shown is, the way between them lit, and along its top which hours have clouds and whose: white
// for the satellites' picture, which is of now, blue for the model's.
layout(location = 0) in vec2 v_along;
layout(location = 0) out vec4 o_color;
layout(push_constant) uniform Push {
	// x: the bar's width in pixels. y: its height. z: the hours it spans. w: the hours between its marks.
	vec4 size;
	// x: where now is along the bar, 0 to 1. y: where the moment shown is. z: how far either side of now the
	// clouds are the satellites' picture, along the bar. w: 1 if the model's clouds are held for the other hours.
	vec4 marks;
} pc;

// 1 in the rows of pixels from one to another, counted down from the bar's top, and 0 in the others.
float rows(float y, float first, float past)
{
	return step(first, y) * (1.0 - step(past, y));
}

void main()
{
	float y = (1.0 - v_along.y) * pc.size.y;
	// How many pixels the nearest mark is off, and the nearest of every fourth.
	float turn = v_along.x * pc.size.z / pc.size.w;
	float pixels = pc.size.x * pc.size.w / pc.size.z;
	float fine = abs(fract(turn + 0.5) - 0.5) * pixels;
	float coarse = abs(fract(turn * 0.25 + 0.5) - 0.5) * pixels * 4.0;
	float from_now = abs(v_along.x - pc.marks.x);
	float from_shown = abs(v_along.x - pc.marks.y) * pc.size.x;

	vec3 colour = vec3(0.02, 0.03, 0.05);
	float solid = 0.55;
	// Whose the clouds of an hour are.
	float seen = 1.0 - step(pc.marks.z, from_now);
	float strip = rows(y, 1.0, 4.0) * max(seen, pc.marks.w);
	colour = mix(colour, mix(vec3(0.38, 0.66, 1.0), vec3(1.0, 1.0, 1.0), seen), strip);
	solid = max(solid, strip);
	// The hours, lit between now and the moment shown.
	float between =
		step(min(pc.marks.x, pc.marks.y), v_along.x) * (1.0 - step(max(pc.marks.x, pc.marks.y), v_along.x));
	float track = rows(y, 7.0, 11.0);
	colour = mix(colour, mix(vec3(0.38, 0.44, 0.52), vec3(1.0, 0.82, 0.25), between), track);
	solid = max(solid, track);
	float mark = max(rows(y, 11.0, 14.0) * (1.0 - step(0.6, fine)), rows(y, 11.0, 18.0) * (1.0 - step(1.0, coarse)));
	colour = mix(colour, vec3(0.80, 0.85, 0.90), mark);
	solid = max(solid, mark);
	float at_now = rows(y, 5.0, 18.0) * (1.0 - step(1.0, from_now * pc.size.x));
	colour = mix(colour, vec3(1.0, 1.0, 1.0), at_now);
	solid = max(solid, at_now);
	float at_shown = 1.0 - step(1.5, from_shown);
	colour = mix(colour, vec3(1.0, 0.82, 0.25), at_shown);
	solid = max(solid, at_shown);
	// As what is laid over the frame is blended: the colour times how solid it is.
	o_color = vec4(colour * solid, solid);
}
