#version 450
// The air's glow, added to the frame: a band of haze inside the limb, thickest where the ray grazes the ground, and a
// halo outside it that dies away with height. Blue where the sun is high, the colour of dusk at the terminator, and
// nothing on the night side. From inside the air it is the sky: brightest at the horizon, darker overhead.
//
// tests/preview.cc compiles this file as C++ and draws with it, so it keeps to what GLSL and C++ both take.
layout(location = 0) in vec3 v_ray;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 0) uniform sampler2D u_clouds;
layout(push_constant) uniform Push {
	// xyz: where the camera is. w: h * (2 + h) for its height h over the sphere, in Earth radii: what the
	// square of its distance from the centre is over 1, which a sum of floats would lose near the ground.
	vec4 eye;
	// xyz: the unit vector to the sun. w: how strong the glow is.
	vec4 sun;
	// xy: 1 over the frame's width and height in pixels. z: how much of the air the clouds hide where they cover
	// the frame: all of it from under their top, as most of the air a ray goes through is then behind them, and
	// none from far over it. w: half a pixel of the clouds' frame, in this frame's pixels.
	vec4 clouds;
} pc;

void main()
{
	vec3 ray = normalize(v_ray);
	// The ray's nearest point to the Earth's centre, and how far from the centre that is. A ray that climbs away
	// from the Earth is nearest it at the camera.
	float along = -dot(pc.eye.xyz, ray);
	vec3 nearest = pc.eye.xyz + ray * max(along, 0.0);
	float miss = length(nearest);
	// Half the ray's chord through the ground, which is also the cosine of the angle it meets the ground at; 0 for a
	// ray that misses.
	float chord = sqrt(max(1.0 - miss * miss, 0.0));
	// Where the ray meets the ground, or the point of the limb it passes.
	vec3 spot = normalize(nearest - ray * chord);
	float height = dot(spot, pc.sun.xyz);

	float graze = 1.0 - chord;
	float graze2 = graze * graze;
	float haze = graze2 * graze2 * graze * 0.94 + 0.06;
	float above = max(miss - 1.0, 0.0);
	float halo = exp(-above * 70.0) * 0.88 + exp(-above * 10.0) * 0.12;
	// A ray that climbs passes through less air the steeper it climbs: the sine of its climb, 0 for one that doesn't.
	float climb = max(-along, 0.0) / length(pc.eye.xyz);
	float thin = exp(-climb * 3.2);

	float lit = smoothstep(-0.20, 0.25, height);
	vec3 air = mix(vec3(1.0, 0.42, 0.18), vec3(0.30, 0.56, 1.0), smoothstep(-0.05, 0.35, height));
	// Brighter looking toward the sun, as air scatters most light forward.
	float forward = max(dot(ray, pc.sun.xyz), 0.0);
	// A ray that meets the ground has only the air this side of the ground to glow: from a street, a few
	// metres of it, where from space it is all the air there is. How far along the ray the ground is, as
	// a quotient and not as the difference of two numbers that are nearly 1; and the glow of that much
	// air, which is all of it from 30 km or so and a twelfth of it from a kilometre.
	float clear = along * along - pc.eye.w;
	float ground = smoothstep(0.0, 0.000000001, clear) * smoothstep(0.0, 0.000000001, along);
	float reach = max(pc.eye.w, 0.0) / max(along + sqrt(max(clear, 0.0)), 0.000000001);
	float through = 1.0 - ground * exp(-reach * 530.0);
	float glow = haze * halo * thin * lit * (1.0 + 1.5 * forward * forward) * pc.sun.w * through;
	// The clouds' cover as over.frag reads it, four readings about the pixel: each pixel of a square of four of
	// the clouds' frame starts its steps a different way in, and one reading alone shows that as a comb along
	// the horizon.
	vec2 at = gl_FragCoord.xy * pc.clouds.xy;
	vec2 down_right = pc.clouds.xy * pc.clouds.w;
	vec2 up_right = vec2(down_right.x, -down_right.y);
	float cover = texture(u_clouds, at + down_right).a + texture(u_clouds, at - down_right).a;
	cover = cover + texture(u_clouds, at + up_right).a + texture(u_clouds, at - up_right).a;
	float hidden = cover * 0.25 * pc.clouds.z;
	o_color = vec4(air * (glow * (1.0 - hidden)), 1.0);
}
