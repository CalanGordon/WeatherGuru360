#version 450
// The little map's flat shapes (map.vert): one colour, or for the roads a colour between a lane's and a
// motorway's by the kind of road. Each colour is multiplied by its cover already, which is its alpha.
layout(location = 0) in float v_tone;
layout(location = 0) out vec4 o_color;
layout(push_constant) uniform Push {
	vec4 lane;
	vec4 highway;
} pc;

void main()
{
	o_color = pc.lane + (pc.highway - pc.lane) * v_tone;
}
