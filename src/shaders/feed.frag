#version 450
// A camera's picture (src/cams.h) in a rectangle of the frame, which bar.vert places: the part of a texture
// that the picture fills, as it is.
layout(location = 0) in vec2 v_along;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 0) uniform sampler2D u_picture;
layout(push_constant) uniform Push {
	// xy: the part of the texture's width and height the picture fills. zw: half a texel of each, which keeps
	// the reading off what lies past the picture's edge.
	vec4 part;
	// x: how much of the picture shows, 0 to 1.
	vec4 look;
} pc;

void main()
{
	// v_along counts up the frame from its bottom; the picture's rows count down from its top.
	vec2 along = vec2(v_along.x, 1.0 - v_along.y);
	vec2 at = clamp(along * pc.part.xy, pc.part.zw, pc.part.xy - pc.part.zw);
	vec4 texel = texture(u_picture, at);
	o_color = vec4(texel.rgb * pc.look.x, pc.look.x);
}
