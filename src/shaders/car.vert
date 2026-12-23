#version 450
// The car (src/car.h): its body, or a wheel. Each vertex is a share of the car's reach along the axes of what it
// is a part of, and the app gives those axes in the world, as long as that reach is in Earth radii, and where
// their middle is from the camera, worked out in doubles. So, as with the ground (earth.vert), a position is
// never a sum on the whole sphere, where a float is good to half a metre and no better.
layout(location = 0) in vec4 a_place;
// rgb: the colour. w: how glossy.
layout(location = 1) in vec4 a_colour;
layout(location = 2) in vec4 a_normal;
// x: how much a metal. y: which lamp. z: how much glass. w: how much light reaches the place.
layout(location = 3) in vec4 a_look;
layout(location = 0) out vec3 v_normal;
layout(location = 1) out vec3 v_from_eye;
layout(location = 2) out vec4 v_colour;
layout(location = 3) out vec4 v_look;
layout(push_constant) uniform Push {
	// Positions from the camera into clip space.
	mat4 ground_projection;
	// xyz: the middle of the body, or of the wheel, from the camera, in Earth radii. w: 1 over the reach, which
	// makes the axes a unit long for the normal.
	vec4 centre;
	// The body's or the wheel's own axes in the world, each as long as the car's reach in Earth radii: to its
	// left, up, and the way it faces.
	vec4 across;
	vec4 upward;
	vec4 along;
} pc;

void main()
{
	vec3 from_eye = pc.centre.xyz + pc.across.xyz * a_place.x + pc.upward.xyz * a_place.y + pc.along.xyz * a_place.z;
	gl_Position = pc.ground_projection * vec4(from_eye, 1.0);
	v_normal = (pc.across.xyz * a_normal.x + pc.upward.xyz * a_normal.y + pc.along.xyz * a_normal.z) * pc.centre.w;
	v_from_eye = from_eye;
	v_colour = a_colour;
	v_look = a_look;
}
