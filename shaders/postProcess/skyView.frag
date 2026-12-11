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
uniform float twilight;    // strength of the sunrise/sunset grade (F3+T)

// Sunrise and sunset colours that single scattering in RGB misses (the blue twilight
// zenith comes from multiple scattering and ozone): orange low toward the sun,
// salmon-pink above it and opposite, deep blue overhead. Display space.
vec3 twilightColor(vec3 dir, vec3 sun)
{
	float up = max(dir.y, 0.0);
	vec2 d = normalize(dir.xz + vec2(1e-5)), s = normalize(sun.xz + vec2(1e-5));
	float toward = pow(0.5 + 0.5 * dot(d, s), 2.0);
	vec3 horizon = mix(vec3(0.85, 0.45, 0.45), vec3(1.0, 0.52, 0.12), toward);
	vec3 band = mix(vec3(0.45, 0.38, 0.62), vec3(0.95, 0.48, 0.42), toward);
	vec3 zenith = vec3(0.09, 0.16, 0.40);
	vec3 c = mix(mix(horizon, band, smoothstep(0.0, 0.15, up)), zenith, smoothstep(0.08, 0.7, up));
	// Fades as the sun goes deeper; the glow toward it lasts longest.
	float light = smoothstep(-0.2, 0.04, sun.y);
	return c * mix(0.15, 1.0, light * mix(light, 1.0, toward * (1.0 - smoothstep(0.0, 0.3, up))));
}

#include "atmosphere.glsl"

void main()
{
	float azimuth = (texCoords.x - 0.5) * 2.0 * PI;
	float elevation = texCoords.y * texCoords.y * 0.5 * PI;
	vec3 dir = vec3(cos(elevation) * cos(azimuth), sin(elevation), cos(elevation) * sin(azimuth));
	vec3 radiance = skyRadiance(dir, sunDir, sunIntensity, moonDir, moonIntensity);
	vec3 color = pow(1.0 - exp(-radiance * exposure), vec3(1.0 / 2.2));
	// Around sunrise and sunset only: sun from 11 degrees below to 17 above the horizon.
	float dusk = smoothstep(-0.2, -0.03, sunDir.y) * (1.0 - smoothstep(0.1, 0.3, sunDir.y));
	color = mix(color, twilightColor(dir, sunDir), dusk * twilight);
	color += mix(nightHorizon, nightTop, pow(texCoords.y, 1.1));
	float grey = dot(color, vec3(0.299, 0.587, 0.114));
	color = mix(color, vec3(grey * 0.9), overcast);
	FragColor = vec4(color, 1.0);
}
