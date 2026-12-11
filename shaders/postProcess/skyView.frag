#version 430 core
// The physical sky for every direction, into a small texture (see skyview.glsl),
// already exposed and gamma-encoded like the rest of the frame.
in vec2 texCoords;
out vec4 FragColor;
uniform vec3 sunDir;
uniform vec3 moonDir;
uniform float sunIntensity;
uniform float moonIntensity;
uniform float exposure;
uniform vec3 nightTop;     // sRGB floor, so nights are not black
uniform vec3 nightHorizon;
uniform float overcast;    // weatherDimming: the sky greys under cover

#include "atmosphere.glsl"

void main()
{
	float azimuth = (texCoords.x - 0.5) * 2.0 * PI;
	float elevation = texCoords.y * texCoords.y * 0.5 * PI;
	vec3 dir = vec3(cos(elevation) * cos(azimuth), sin(elevation), cos(elevation) * sin(azimuth));
	vec3 radiance = skyRadiance(dir, sunDir, sunIntensity, moonDir, moonIntensity);
	vec3 color = pow(1.0 - exp(-radiance * exposure), vec3(1.0 / 2.2));
	color += mix(nightHorizon, nightTop, pow(texCoords.y, 1.1));
	float grey = dot(color, vec3(0.299, 0.587, 0.114));
	color = mix(color, vec3(grey * 0.9), overcast);
	FragColor = vec4(color, 1.0);
}
