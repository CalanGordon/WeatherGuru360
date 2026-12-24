#version 450
// Google's photographs of the Earth, on the meshes they were taken of. A photograph has its own day's light in it,
// so by day it shows as it is, under the clouds' shadows; toward night it dims, reddens at the terminator as the
// ground does (globe.frag), and is left by night as the land by moonlight, dark and blue.
// The sea mirrors the sun as the globe's own does: a photograph has no water marked in it, so what is dark and
// far bluer than it is red is taken for sea, from far enough off that a shadow or a roof isn't.
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec3 v_from_eye;
layout(location = 2) in vec3 v_grain;
// How much of a tree's crown this is, 0 to 1 (earth.vert).
layout(location = 3) in float v_leaf;
// x: how much of a road this is on, 0 to 1. y: how far it was pressed down onto the road, metres
// (earth_road.vert). Both 0 away from a car.
layout(location = 4) in vec2 v_road;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 0) uniform sampler2D u_picture;
// The satellites' map of the clouds on a cube, looked up by direction from the Earth's centre.
layout(set = 0, binding = 1) uniform samplerCube u_cover;
// The noise that gives the clouds their billows, which repeats: the ground's grain from close by.
layout(set = 0, binding = 2) uniform sampler3D u_grain;
// The picture again, read a level blurrier than it shows at: what the two differ by is the picture's edges.
layout(set = 0, binding = 3) uniform sampler2D u_soft;
layout(push_constant) uniform Push {
	// xyz: the unit vector to the sun.
	vec4 sun;
	// xyz: where the camera is, from the Earth's centre.
	vec4 eye;
	// x: how dark the clouds' shadows are, 0 for none. y: how high the clouds are, in Earth radii, which says how far
	// from a cloud its shadow falls. z, w: the clouds map's value where the sky is clear, and 1 over the span from
	// there to full cloud.
	vec4 clouds;
	// x: 1 over the distance the sharpening of the picture is gone by, in Earth radii. y: the same for the
	// grain. z: how many times finer than its repeat the grain is. w: how strong it is.
	vec4 grain;
	// x: the noise's middle value, which leaves the ground as light as it was. y: 1 over the distance the sea's
	// glint is whole from, in Earth radii; it is gone at a quarter of that.
	vec4 grain_middle;
	// rgb: the grey of the mesh's plain ground as its picture has it, which what is pressed down onto a road
	// is painted (earth_lumps).
	vec4 road;
} pc;

void main()
{
	vec3 normal = normalize(pc.eye.xyz + v_from_eye);
	float height = dot(normal, pc.sun.xyz);
	vec3 photo = texture(u_picture, v_uv).rgb;
	vec3 soft = texture(u_soft, v_uv).rgb;
	float away = sqrt(dot(v_from_eye, v_from_eye));
	float near = clamp(1.0 - away * pc.grain.x, 0.0, 1.0);
	// What the picture and its blurrier level differ by is an edge where it is much, a kerb or a line on
	// the road, and the grit of the picture's own packing where it is little. So an edge is made more of,
	// and what is plain is taken half the way to the blurrier level, which has half the grit: sharper and
	// cleaner at once, with nothing taken out that was a shape.
	vec3 edge = photo - soft;
	float much = abs(dot(edge, vec3(0.30, 0.50, 0.20)));
	// A road is plainer than most of the ground and has sharper lines: on one, what is plain goes most of
	// the way to the blurrier level, and an edge, a line painted on it or its kerb, is made more of still.
	float road = v_road.x;
	photo = max(photo + edge *
		((clamp(much * 30.0 - 0.3, 0.0, 1.0) * (1.4 + 0.8 * road) - 0.5 - 0.35 * road) * near), 0.0);

	// A photograph has a texel for every 10 cm of the ground or more, and from close by that is a smear. So
	// what is green there, where leaves and grass would be, is given a grain, which is no detail of the
	// place, only a texture for the eye to rest on. A road and a wall get an eighth of it: on their plain
	// greys the whole of it was a mottle that looked like noise, the first build that had it showed.
	// Past where the grain is gone, every pixel looks the noise up at the one place. Left to look it up
	// where it lies, far ground has each pixel many texels from the next, all over the noise, which a GPU
	// is slow at.
	float nearer = clamp(1.0 - away * pc.grain.y, 0.0, 1.0);
	float fine = (texture(u_grain, v_grain * (pc.grain.z * step(0.001, nearer))).r - pc.grain_middle.x) * nearer;
	// What stood on a road and was pressed flat (earth_road.vert) has the road's grey in place of its own
	// picture, a car's; so has what lies flat on a road and is far more coloured than a road is, a car that
	// was moving: red or blue, and not green, as a verge is, nor yellow or the red of brick, as a line on
	// the road and a pavement are. The grey keeps a little of how light the place was, so that one in the
	// shade is darker, and has the road's grain.
	float soft_light = dot(soft, vec3(0.30, 0.50, 0.20));
	float paint = max(max(soft.r, soft.g), soft.b) - min(min(soft.r, soft.g), soft.b);
	float warm = clamp((soft.g - soft.b) * 8.0, 0.0, 1.0);
	float repaint = clamp(max(v_road.y * 12.0, (paint - 0.25) * 6.0 * (1.0 - warm)), 0.0, 1.0) * road;
	vec3 tarmac = pc.road.rgb * (clamp(soft_light / max(dot(pc.road.rgb, vec3(0.30, 0.50, 0.20)), 0.02),
		0.8, 1.12) * (1.0 + fine * 0.5));
	photo = mix(photo, tarmac, repaint);
	float leafy = clamp((photo.g - max(photo.r, photo.b)) * 6.0, 0.0, 1.0);
	// A tree's crown, which is green and stands over the ground, has more of the grain and is darker, as the
	// inside of a tree is: its leaves are drawn about it, lighter (leaf.frag).
	float tree = v_leaf * leafy;
	vec3 day = photo * (1.0 + fine * pc.grain.w * (0.12 + 1.88 * leafy) +
		tree * (fine * 0.7 + v_leaf * 0.1 - 0.20));
	// What is bright has a little glow about it, from the blurrier level: a white roof, a line on the road.
	day += soft * (max(dot(soft, vec3(0.30, 0.50, 0.20)) - 0.72, 0.0) * 0.9);

	float daylight = smoothstep(-0.10, 0.22, height);
	float dusk = smoothstep(-0.10, 0.02, height) * (1.0 - smoothstep(0.02, 0.30, height));
	vec3 tint = mix(vec3(1.0, 1.0, 1.0), vec3(1.0, 0.62, 0.38), dusk);

	// The cloud that shades this ground is toward the sun from it, further the lower the sun.
	vec3 slant = (pc.sun.xyz - normal * height) * (pc.clouds.y / max(height, 0.25));
	float over = clamp((texture(u_cover, normal + slant).r - pc.clouds.z) * pc.clouds.w, 0.0, 1.0);
	float shadow = over * over * (3.0 - 2.0 * over) * pc.clouds.x;

	// The sums are globe.frag's, with a sea that has to be bluer to count, as a city's shadows are bluish too.
	float water = clamp((photo.b - photo.r) / max(photo.b, 0.04) * 2.5 - 0.75, 0.0, 1.0) *
		clamp(away * pc.grain_middle.y * 1.3333 - 0.3333, 0.0, 1.0);
	vec3 look = v_from_eye * (-1.0 / max(away, 0.0000001));
	float mirror = max(dot(normal, normalize(look + pc.sun.xyz)), 0.0001);
	float glint = pow(mirror, 120.0) * 0.9 + pow(mirror, 12.0) * 0.12;

	float grey = dot(day, vec3(0.30, 0.50, 0.20));
	vec3 night = vec3(0.050, 0.068, 0.120) * (grey * 0.8 + 0.05);
	vec3 color = day * tint * ((1.0 - shadow) * (0.02 + 1.02 * daylight)) + night * (1.0 - daylight);
	color += vec3(1.0, 0.93, 0.80) * (glint * water * daylight * (1.0 - shadow));
	// The grade: a photograph from the air is flat and a little blue, as the air between was. Its colours
	// are made a little more of, its darks a little darker, and by day it is warmed.
	float light = dot(color, vec3(0.30, 0.50, 0.20));
	color = (light + (color - light) * 1.14) * (0.84 + 0.20 * light);
	color = color * vec3(1.0 + 0.035 * daylight, 1.0, 1.0 - 0.06 * daylight);
	o_color = vec4(max(color, 0.0), 1.0);
}
