#version 430 core
// Volumetric clouds (docs/plans/weather-sky.md step 4). Where, how dense and which
// type come from the shared weather (Weather.hpp region map, two textures); the
// shapes from tiling 3D noise. Lit by the sun or the moon through the atmosphere
// (atmosphere.glsl), so sunsets colour them. Output: rgb = cloud colour x alpha,
// a = coverage, composited over the frame by cloudComposite.frag.
in vec2 texCoords;
out vec4 FragColor;

uniform sampler2D depthTexture;
uniform mat4 inverseProjection;
uniform mat3 invViewRot;
uniform vec3 cameraPos;

uniform vec3 lightDir;       // sun, or moon at night
uniform float lightIntensity;
uniform float exposure;
uniform sampler2D skyView;
uniform int quality;        // 1 low (flat layer), 2 fast, 3 fancy, 4 ultra
uniform int steps;
uniform int lightSteps;
uniform float maxDistance;
uniform uint frame;

#include "atmosphere.glsl"
#include "skyview.glsl"

#include "clouds_density.glsl"

float henyeyGreenstein(float c, float g)
{
	float g2 = g * g;
	return (1.0 - g2) / (4.0 * PI * pow(1.0 + g2 - 2.0 * g * c, 1.5));
}

// Light reaching p from the light source through the clouds above it.
float lightTransmittance(vec3 p)
{
	float sum = 0.0, step = 6.0;
	for (int i = 0; i < lightSteps; ++i) {
		p += lightDir * step;
		sum += density(p, true) * step;
		step *= 1.8;
	}
	// Light scattered many times inside the cloud goes deeper than the direct beam
	// (Wrenninge's octaves): it brightens the shadowed sides and bases.
	float x = sum * absorption;
	return max(exp(-x), 0.5 * exp(-x * 0.25));
}

// Stable per-pixel jitter that changes each frame: hides the steps' banding.
float jitter()
{
	uvec2 q = uvec2(gl_FragCoord.xy) * uvec2(1597334673u, 3812015801u);
	uint h = (q.x ^ q.y ^ (frame * 2798796415u)) * 1597334673u;
	return float(h) / 4294967295.0;
}

void main()
{
	float depth = texture(depthTexture, texCoords).r;
	vec4 viewPos = inverseProjection * vec4(texCoords * 2.0 - 1.0, depth * 2.0 - 1.0, 1.0);
	viewPos.xyz /= viewPos.w;
	vec3 dir = normalize(invViewRot * viewPos.xyz);
	float sceneDistance = depth >= 0.99999 ? 1e9 : length(viewPos.xyz);

	// The part of the ray inside the cloud slab, before the scene and maxDistance.
	float t0, t1;
	if (abs(dir.y) < 1e-4) {
		if (cameraPos.y < layerMin || cameraPos.y > layerMax) { FragColor = vec4(0.0); return; }
		t0 = 0.0, t1 = maxDistance;
	} else {
		float ta = (layerMin - cameraPos.y) / dir.y, tb = (layerMax - cameraPos.y) / dir.y;
		t0 = max(min(ta, tb), 0.0);
		t1 = max(ta, tb);
	}
	t1 = min(t1, min(sceneDistance, maxDistance));
	if (t1 <= t0) { FragColor = vec4(0.0); return; }

	// Light colour: the source's light after the atmosphere above the layer (red at sunset).
	// at the clouds' real altitude (km, not blocks: cumulus ~1.5, cirrus ~8), so high
	// clouds stay lit and pink a while after the sun has set for the ground.
	vec3 lightLow = transmittanceTo(vec3(0.0, PLANET_RADIUS + max(0.3, (layerMin - 64.0) / 100.0), 0.0), lightDir) * lightIntensity;
	vec3 lightHigh = transmittanceTo(vec3(0.0, PLANET_RADIUS + max(0.3, (layerMax - 64.0) / 100.0), 0.0), lightDir) * lightIntensity;
	// The eye adapts as the light fades: a low sun lights the clouds up to 4x (the
	// orange and pink of sunsets), as a photo exposed for the dusk sky shows.
	float adapt = 1.0 + 3.0 * (1.0 - smoothstep(0.02, 0.35, lightDir.y));
	lightLow *= adapt, lightHigh *= adapt;
	vec3 light = 0.5 * (lightLow + lightHigh);
	vec3 ambient = sampleSkyView(skyView, vec3(0.0, 1.0, 0.0));
	ambient = pow(ambient, vec3(2.2)); // display -> roughly linear
	// Under a cloud the light comes from the whole sky and the ground, not the zenith only: less blue.
	ambient = mix(ambient, vec3(dot(ambient, vec3(0.2126, 0.7152, 0.0722))), 0.5) * ambientStrength;
	float cosTheta = dot(dir, lightDir);
	float phase = mix(henyeyGreenstein(cosTheta, 0.75), henyeyGreenstein(cosTheta, -0.25), 0.35) * 4.0 * PI;

	vec3 radiance = vec3(0.0);
	float transmittance = 1.0, weightedT = 0.0, weightSum = 0.0;
	if (quality == 1) {
		// Low: one flat layer at the middle of the slab.
		float mid = 0.5 * (layerMin + layerMax);
		float t = (mid - cameraPos.y) / dir.y;
		if (abs(dir.y) > 1e-4 && t > 0.0 && t < min(sceneDistance, maxDistance)) {
			vec3 p = cameraPos + dir * t;
			vec4 a = texture(weatherA, weatherUV(p));
			vec4 n = texture(shapeNoise, vec3((p.xz + shapeOffset.xz) / shapeScale, 0.5).xzy);
			float shape = clamp(remap(n.r, 0.4, 0.9, 0.0, 1.0), 0.0, 1.0); // the noise's 2%..98%
			float d = clamp(remap(shape, 1.0 - a.x, 1.0, 0.0, 1.0), 0.0, 1.0) * clamp(a.y * 2.0, 0.0, 1.0);
			transmittance = 1.0 - d;
			radiance = (light * (0.6 + 0.4 * phase) * 0.5 + ambient) * d;
			weightedT = t, weightSum = 1.0;
		}
	} else {
		float j = jitter();
		float prevT = t0;
		for (int i = 0; i < steps && transmittance > 0.01; ++i) {
			// More samples near the camera: t grows with the square of the step index.
			float s = (float(i) + j) / float(steps);
			float t = t0 + (t1 - t0) * s * s;
			float dt = t - prevT;
			prevT = t;
			if (dt <= 0.0) continue;
			vec3 p = cameraPos + dir * t;
			float d = density(p, false);
			if (d <= 0.0) continue;
			float extinction = d * absorption;
			float stepT = exp(-extinction * dt);
			float lightT = lightTransmittance(p);
			float powder = 1.0 - exp(-2.0 * d * absorption * 20.0);
			// Less sky light reaches low in the layer: darker bases, bright tops.
			float height = clamp((p.y - layerMin) / max(layerMax - layerMin, 1.0), 0.0, 1.0);
			light = mix(lightLow, lightHigh, height);
			vec3 scattered = (light * lightT * phase * mix(1.0, powder, 0.5) + ambient * mix(0.4, 1.0, height)) * extinction;
			radiance += transmittance * (scattered - scattered * stepT) / max(extinction, 1e-6);
			weightedT += t * transmittance * (1.0 - stepT);
			weightSum += transmittance * (1.0 - stepT);
			transmittance *= stepT;
		}
	}
	float alpha = 1.0 - transmittance;
	if (alpha < 0.002) { FragColor = vec4(0.0); return; }
	vec3 color = pow(1.0 - exp(-radiance / alpha * exposure), vec3(1.0 / 2.2));
	// Far clouds fade into the sky behind them (aerial perspective).
	float distance = weightedT / max(weightSum, 1e-5);
	float haze = 1.0 - exp(-distance / 5000.0); // air between, not the draw distance
	color = mix(color, sampleSkyView(skyView, dir), haze * 0.8);
	alpha *= 1.0 - haze * haze * 0.5;
	FragColor = vec4(color * alpha, alpha);
}
