#version 430 core
// Cloud shadows seen from the sun (or the moon): each texel is a point of the plane
// at the bottom of the cloud slab; it keeps the light left after crossing the clouds
// above it toward the light, so thick clouds cast deep shadows. Read through
// render/weather_light.glsl.
in vec2 texCoords;
out vec4 FragColor;
uniform vec2 shadowCorner;   // world xz of texel (0, 0)
uniform float shadowExtent;  // blocks across
uniform vec3 lightDir;       // toward the light, y > 0

#include "clouds_density.glsl"

void main()
{
	vec3 p = vec3(shadowCorner.x + texCoords.x * shadowExtent, layerMin, shadowCorner.y + texCoords.y * shadowExtent);
	float length = (layerMax - layerMin) / max(lightDir.y, 0.05);
	const int STEPS = 16;
	float dt = length / float(STEPS), sum = 0.0;
	sampleStep = dt;
	for (int i = 0; i < STEPS; ++i) {
		vec3 q = p + lightDir * (float(i) + 0.5) * dt;
		sum += cloudDensity(q, weatherUV(q), true) * dt;
	}
	FragColor = vec4(exp(-sum * absorption), 0.0, 0.0, 1.0);
}
