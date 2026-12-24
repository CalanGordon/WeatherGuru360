#version 450
// The leaves that lie on the road about a car and fly in its wake (src/leaves.h): each a flat shape of four
// corners, the app's own, laid over whatever the ground is. A corner is metres east, north and up of the
// leaves' middle, and the app says where that middle is from the camera, worked out in doubles, as the
// ground's is (earth.vert).
layout(location = 0) in vec3 a_at;
// xy: where in the leaf the corner is, -1 to 1 along it and across. z: the leaf's colour, a whole number,
// and a half more for a leaf that lies.
layout(location = 2) in vec3 a_leaf;
layout(location = 0) out vec3 v_leaf;
layout(push_constant) uniform Push {
	// Positions from the camera into clip space.
	mat4 ground_projection;
	// xyz: the leaves' middle from the camera, in Earth radii.
	vec4 centre;
	// xyz: a metre east, north and up there, in Earth radii. up.w: how much nearer the camera a leaf that
	// lies is drawn than it is, in Earth radii.
	vec4 east;
	vec4 north;
	vec4 up;
} pc;

void main()
{
	vec3 from_eye = pc.centre.xyz + pc.east.xyz * a_at.x + pc.north.xyz * a_at.y + pc.up.xyz * a_at.z;
	float kind = floor(a_leaf.z);
	float lies = (a_leaf.z - kind) * 2.0;
	// The road the car is given is never quite where the ground is drawn, so a leaf that lies on it would be
	// half under the ground here and float there. It is drawn a little nearer than it is, along the eye's
	// own line to it, which leaves it where it is in the frame and in front of the ground it lies on.
	float away = max(sqrt(dot(from_eye, from_eye)), 0.0000001);
	from_eye = from_eye * (1.0 - min(lies * pc.up.w / away, 0.5));
	gl_Position = pc.ground_projection * vec4(from_eye, 1.0);
	v_leaf = vec3(a_leaf.x, a_leaf.y, kind);
}
