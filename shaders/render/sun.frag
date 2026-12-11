#version 430 core

in vec2 UV;
out vec4 FragColor;

uniform vec3 sunColor;
uniform float intensity; // e.g. 2.0 for glow

void main()
{
	float dist = length(UV - 0.5); // center fade
	// A small disc too bright to look at (it clips to white), a tight glow around
	// it, then the wide soft halo. Linear in sunColor x intensity.
	float disc = 1.0 - smoothstep(0.07, 0.09, dist);
	float glow = exp(-dist * dist * 80.0);
	float halo = 1.0 - smoothstep(0.0, 0.5, dist);
	float alpha = disc * 3.0 + glow * 0.8 + halo * 0.3;
	vec3 color = sunColor * intensity * alpha;

	FragColor = vec4(color, min(alpha, 1.0));
}
