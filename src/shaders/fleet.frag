#version 450
// A vehicle of the traffic (src/fleet.h), and the shadow under it. Its picture has the light and shade of its
// own shape painted in, so the sun's is laid on more gently than on the car's plain colours (car.frag); what
// the marks say is paint takes the vehicle's colour and a coat that mirrors the sky, what they say is glass
// mirrors it more, and its lamps are lit: the rear ones by the brake and by night, the front ones by night.
// Somebody on foot is drawn with it too (src/fleet.h): their marks say what they wear instead, red a shirt,
// which takes the paint, green their hair and blue their shorts, each a colour of their own, and what is
// left of the picture, most of it skin, is darkened to theirs. Cloth and skin mirror next to nothing.
layout(location = 0) in vec3 v_normal;
layout(location = 1) in vec3 v_from_eye;
layout(location = 2) in vec4 v_coords;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 0) uniform sampler2D u_picture;
// r: how much it is paint. g: glass. b: a rear light. Of somebody on foot: a shirt, hair, shorts.
layout(set = 0, binding = 1) uniform sampler2D u_marks;
layout(push_constant) uniform Push {
	// xyz: the unit vector to the light: the sun by day, and by night the moon, taken as overhead.
	vec4 sun;
	// xyz: up at the vehicle. w: how much of the sky's light a surface has besides the sun's.
	vec4 up;
	// rgb: the sky overhead. w: how bright the headlights are.
	vec4 high;
	// rgb: the sky at the horizon. w: how bright the rear lights are.
	vec4 low;
	// rgb: the ground. w: 1 for the shadow under the vehicle, which is drawn with this shader too.
	vec4 ground;
	// rgb: that light's colour. w: how dark the shadow is.
	vec4 light;
	// rgb: the vehicle's paint. w: how much of the vehicle shows, as it comes and goes.
	vec4 paint;
	// rgb: the shorts of somebody on foot. w: 1 for them, 0 for a vehicle.
	vec4 shorts;
	// rgb: their hair.
	vec4 hair;
	// rgb: what the picture is multiplied by where it is none of those: their skin's shade, and 1 for a
	// vehicle.
	vec4 skin;
} pc;

void main()
{
	vec3 view = normalize(v_from_eye);
	vec3 normal = normalize(v_normal);
	// A panel seen from behind is lit as from its front: the model's panels have no thickness.
	float facing = dot(normal, view);
	normal = normal * (1.0 - 2.0 * step(0.0, facing));
	float towards = clamp(abs(facing), 0.0, 1.0);
	vec3 mirrored = view + normal * (2.0 * towards);
	float lift = dot(mirrored, pc.up.xyz);
	vec3 sky = mix(pc.low.rgb, pc.high.rgb, clamp(lift, 0.0, 1.0));
	vec3 around = mix(sky, pc.ground.rgb, clamp(-lift * 5.0, 0.0, 1.0));

	vec4 marks = texture(u_marks, v_coords.xy);
	vec3 picture = texture(u_picture, v_coords.xy).rgb;
	float person = pc.shorts.w;
	float painted = marks.r;
	float glass = marks.g * (1.0 - person);
	float lamp = marks.b * (1.0 - person);
	// Paint is grey in the picture, as light as the shape's own shade leaves it.
	vec3 coat = pc.paint.rgb;
	float grey = picture.g * 1.08;
	vec3 base = mix(picture * pc.skin.rgb, coat * grey, painted);
	base = mix(base, pc.hair.rgb * grey, marks.g * person);
	base = mix(base, pc.shorts.rgb * grey, marks.b * person);
	float gloss = (0.10 + 0.50 * painted + 0.55 * glass) * (1.0 - 0.85 * person);

	float rim = pow(1.0 - towards, 5.0);
	float mirror = 0.04 + 0.96 * rim;
	float glint = pow(max(dot(mirrored, pc.sun.xyz), 0.0), 12.0 + 180.0 * gloss * gloss) * gloss;
	float sunlit = max(dot(normal, pc.sun.xyz), 0.0);
	vec3 above = (pc.high.rgb + pc.low.rgb) * 0.5;
	vec3 skylight = mix(pc.ground.rgb, above, 0.5 + 0.5 * dot(normal, pc.up.xyz)) * pc.up.w;
	vec3 matte = base * (pc.light.rgb * (0.38 + 0.50 * sunlit) + skylight * 0.60);
	vec3 shine = around * (mirror * gloss) + pc.light.rgb * glint;

	// A rear light is what is red; a headlight is what is bright and no paint, at the front.
	float bright = smoothstep(0.50, 0.80, picture.g) * (1.0 - painted);
	vec3 lit = picture * (lamp * pc.low.w * 1.5 + v_coords.z * bright * pc.high.w * 2.4);
	vec3 color = matte + shine + lit;
	// Glass shows what it mirrors over a little of what the picture has of it.
	vec3 pane = around * (0.10 + 0.90 * rim) + pc.light.rgb * glint + matte * 0.35;
	color = mix(color, pane, glass * 0.75);

	// The colour is multiplied by how much of it shows already, as the blend takes it; the shadow is black, and
	// covers as much as its vertices say.
	vec4 shade = vec4(0.0, 0.0, 0.0, v_coords.w * pc.light.w);
	o_color = mix(vec4(color, 1.0), shade, pc.ground.w) * pc.paint.w;
}
