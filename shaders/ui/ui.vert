#version 460 core

// Screen pixels, origin top-left.
layout (location = 0) in vec2 inPos;
layout (location = 1) in vec2 inUv;
layout (location = 2) in vec4 inColor;

uniform vec2 screenSize;

out vec2 uv;
out vec4 color;

void main()
{
	vec2 ndc = inPos / screenSize * 2.0 - 1.0;
	gl_Position = vec4(ndc.x, -ndc.y, 0.0, 1.0);
	uv = inUv;
	color = inColor;
}
