#version 450
// The little map (src/minimap.h): a road as a ribbon, the map's ground, its edge and the car's mark, all flat. A
// vertex is a place, in metres east and north of where its shape was made, and a step from there, which a
// ribbon's corner has to its side of the road. The app says where the shape's own middle is from the map's,
// how the map is turned, and where on the screen it is.
layout(location = 0) in vec4 a_line;
layout(location = 2) in float a_tone;
layout(location = 0) out float v_tone;
layout(push_constant) uniform Push {
	// xy: the cosine and the sine of the angle the shape is turned by on the map. zw: where the shape's own
	// middle is from the map's, metres east and north, before the turn.
	vec4 turn;
	// xy: the map's middle in clip space. zw: clip space's units to a metre, across and up.
	vec4 frame;
	// x: how much of a vertex's step is taken: 1 a ribbon as wide as its road, more a dark edge about it.
	// y: the depth the shape is drawn at.
	vec4 look;
} pc;

void main()
{
	vec2 at = a_line.xy + a_line.zw * pc.look.x + pc.turn.zw;
	vec2 turned = vec2(at.x * pc.turn.x - at.y * pc.turn.y, at.x * pc.turn.y + at.y * pc.turn.x);
	gl_Position = vec4(pc.frame.xy + turned * pc.frame.zw, pc.look.y, 1.0);
	v_tone = a_tone;
}
