#version 430 core

uniform float radius;
in vec3 relative;
in vec2 grid;
out vec4 color;

void main()
{
	float fade = 1.0 - smoothstep(5.0, radius, length(relative));
	vec2 width = max(fwidth(grid), vec2(0.0001));
	vec2 d = abs(fract(grid + 0.5) - 0.5);
	vec2 lines = 1.0 - smoothstep(vec2(0.003), vec2(0.003) + width, d);
	lines *= 1.0 - smoothstep(vec2(0.06), vec2(0.25), width);
	float line = max(lines.x, lines.y);
	vec3 blue = mix(vec3(0.08, 0.48, 1.0), vec3(0.38, 0.84, 1.0), line);
	color = vec4(blue, fade * (0.15 + 0.18 * line));
}
