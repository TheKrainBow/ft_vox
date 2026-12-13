#version 430 core
// Lightning bolts, sparks, smoke and scorch marks (StoneEngine::renderLightning): quads
// built on the CPU, positions relative to the camera.
layout(location = 0) in vec3 position;
layout(location = 1) in vec4 colour;
layout(location = 2) in vec2 edge; // -1..1 across the quad, and along it (0: not faded along)
uniform mat4 viewProj; // projection x view rotation
out vec4 vColour;
out vec2 vEdge;

void main()
{
	vColour = colour;
	vEdge = edge;
	gl_Position = viewProj * vec4(position, 1.0);
}
