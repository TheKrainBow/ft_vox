#version 430 core
// Lightning bolts (StoneEngine::renderLightning): quads built on the CPU, facing the
// camera, positions relative to it.
layout(location = 0) in vec3 position;
layout(location = 1) in vec4 colour;
layout(location = 2) in float edge; // -1..1 across the quad
uniform mat4 viewProj; // projection x view rotation
out vec4 vColour;
out float vEdge;

void main()
{
	vColour = colour;
	vEdge = edge;
	gl_Position = viewProj * vec4(position, 1.0);
}
