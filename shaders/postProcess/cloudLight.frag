#version 430 core
// The colours clouds.frag lights every cloud pixel with, once a frame into a 3x1
// texture (they do not depend on the pixel): x = 0 the light at the cloud layer's
// bottom, 1 at its top, 2 the ambient light from the whole sky.
out vec4 FragColor;

uniform vec3 lightDir;       // sun, or moon at night
uniform float lightIntensity;
uniform float auroraVisibility;
uniform float ambientStrength;
uniform float layerMin, layerMax;
uniform sampler2D skyView;

#include "atmosphere.glsl"
#include "skyview.glsl"

void main()
{
	// Light colour: the source's light after the atmosphere above the layer (red at sunset).
	// at the clouds' real altitude (km, not blocks: cumulus ~1.5, cirrus ~8), so high
	// clouds stay lit and pink a while after the sun has set for the ground.
	vec3 lightLow = transmittanceTo(vec3(0.0, PLANET_RADIUS + max(0.3, (layerMin - 64.0) / 100.0), 0.0), lightDir) * lightIntensity;
	vec3 lightHigh = transmittanceTo(vec3(0.0, PLANET_RADIUS + max(0.3, (layerMax - 64.0) / 100.0), 0.0), lightDir) * lightIntensity;
	// The eye adapts as the light fades: a low sun lights the clouds up to 4x (the
	// orange and pink of sunsets), as a photo exposed for the dusk sky shows.
	float adapt = 1.0 + 2.0 * (1.0 - smoothstep(0.02, 0.35, lightDir.y));
	lightLow *= adapt, lightHigh *= adapt;
	// The whole sky lights the clouds, not the zenith only: at dusk its pinks and oranges.
	// Under the northern lights, the sky above is blue with green curtains: about the
	// aurora's average over the sky in skyGradient.frag (display colour).
	vec3 aurora = (vec3(0.01, 0.035, 0.10) + vec3(0.2, 1.0, 0.6) * 0.2) * auroraVisibility;
	vec3 ambient = vec3(0.0);
	for (int k = 0; k < 4; ++k) {
		float a = float(k) * 1.5707963;
		ambient += pow(sampleSkyView(skyView, normalize(vec3(cos(a), 0.35, sin(a)))) + aurora * 0.6, vec3(2.2)); // display -> roughly linear
	}
	ambient = 0.5 * ambient / 4.0 + 0.5 * pow(sampleSkyView(skyView, vec3(0.0, 1.0, 0.0)) + aurora, vec3(2.2));
	ambient = mix(ambient, vec3(dot(ambient, vec3(0.2126, 0.7152, 0.0722))), 0.2) * ambientStrength * 1.5;
	int x = int(gl_FragCoord.x);
	FragColor = vec4(x == 0 ? lightLow : x == 1 ? lightHigh : ambient, 1.0);
}
