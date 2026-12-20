#version 430 core

uniform mat4 viewProj;
uniform vec3 eye;
uniform float radius;
uniform vec4 face; // fixed coordinate, horizontal span, axis (0 for X, 1 for Z)

out vec3 relative;
out vec2 grid;

void main()
{
	float along = (gl_VertexID & 1) == 0 ? face.y : face.z;
	float y = eye.y + (gl_VertexID < 2 ? -radius : radius);
	vec3 p = face.w == 0.0 ? vec3(face.x, y, along) : vec3(along, y, face.x);
	relative = p - eye;
	// The render origin moves in multiples of the two-block grid.
	grid = vec2(along, y) * 0.5;
	gl_Position = viewProj * vec4(relative, 1.0);
}
