#version 450
// The car's paint, glass, metal and lamps (src/car.h), and the shadow under it. A surface shows its own colour by
// the sun's light and the sky's, and mirrors what is about it: the sky overhead, the sky at the horizon or the
// ground, by which way the mirrored view goes, more of it the glossier the surface and the flatter the view
// along it, and the sun as a glint. Glass shows only what it mirrors, and what is behind it darkened.
layout(location = 0) in vec3 v_normal;
layout(location = 1) in vec3 v_from_eye;
layout(location = 2) in vec4 v_colour;
layout(location = 3) in vec4 v_look;
layout(location = 0) out vec4 o_color;
layout(push_constant) uniform Push {
	// xyz: the unit vector to the light: the sun by day, and by night the moon, taken as overhead.
	vec4 sun;
	// xyz: up at the car. w: how much of the sky's light a surface has besides the sun's.
	vec4 up;
	// rgb: the sky overhead. w: how bright the headlights are.
	vec4 high;
	// rgb: the sky at the horizon. w: how bright the rear lights are.
	vec4 low;
	// rgb: the ground. w: 1 for the shadow under the car, which is drawn with this shader too.
	vec4 ground;
	// rgb: that light's colour. w: how dark the shadow is.
	vec4 light;
	vec4 spare;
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

	vec3 base = v_colour.rgb;
	float gloss = v_colour.w;
	float metal = v_look.x;
	float lamp = v_look.y;
	float glass = v_look.z;
	float reached = v_look.w;

	// What a surface mirrors: a twenty-fifth of the light for anything but a metal, a metal's own colour, and
	// all of it for a view along the surface.
	float rim = pow(1.0 - towards, 5.0);
	vec3 mirror = mix(vec3(0.04, 0.04, 0.04), base, metal);
	mirror = mirror + (vec3(1.0, 1.0, 1.0) - mirror) * rim;
	float glint = pow(max(dot(mirrored, pc.sun.xyz), 0.0), 12.0 + 180.0 * gloss * gloss) * gloss;

	float sunlit = max(dot(normal, pc.sun.xyz), 0.0);
	vec3 above = (pc.high.rgb + pc.low.rgb) * 0.5;
	vec3 skylight = mix(pc.ground.rgb, above, 0.5 + 0.5 * dot(normal, pc.up.xyz)) * pc.up.w;
	vec3 matte = base * (pc.light.rgb * sunlit + skylight) * (reached * (1.0 - metal * gloss));
	vec3 shine = around * mirror * (gloss * reached) + pc.light.rgb * glint;

	// A lamp has its light's colour: dim when it is off, and bright by itself when it is on.
	float head = step(0.75, lamp);
	float brake = step(0.4, lamp) - head;
	float any = step(0.15, lamp);
	vec3 color = matte * (1.0 - 0.6 * any) + shine + base * (head * pc.high.w + brake * pc.low.w);

	vec3 pane = around * (0.06 + 0.94 * rim) + pc.light.rgb * glint;
	color = mix(color, pane, glass);
	float cover = mix(1.0, 0.5 + 0.5 * rim, glass);

	// The colour is multiplied by its cover already, as the blend takes it; the shadow is black, and covers as
	// much as its vertices say.
	vec4 shade = vec4(0.0, 0.0, 0.0, reached * pc.light.w);
	o_color = mix(vec4(color, cover), shade, pc.ground.w);
}
