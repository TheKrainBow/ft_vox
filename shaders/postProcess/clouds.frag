#version 430 core
// Volumetric clouds (docs/plans/weather-sky.md step 4). Where, how dense and which
// type come from the shared weather (Weather.hpp region map, two textures); the
// shapes from tiling 3D noise. Lit by the sun or the moon through the atmosphere
// (atmosphere.glsl), so sunsets colour them. Output: rgb = cloud colour x alpha,
// a = coverage, composited over the frame by cloudComposite.frag.
in vec2 texCoords;
out vec4 FragColor;

uniform sampler2D depthTexture;
uniform sampler2D liquidDepth; // liquids keep no scene depth: one over the sky is not sky
uniform mat4 inverseProjection;
uniform mat3 invViewRot;
uniform vec3 cameraPos;

uniform vec3 lightDir;       // sun, or moon at night
uniform float exposure;
uniform sampler2D skyView;
uniform sampler2D cloudLight; // 3x1: light at the layer's bottom and top, sky ambient (cloudLight.frag)
uniform int quality;        // 1 low (flat layer), 2 fast, 3 fancy, 4 ultra
uniform int steps;          // most density samples a ray takes
uniform int lightSteps;
uniform float minStep;      // blocks between samples near the camera
uniform float stepGrow;     // ... growing with the distance: dt = clamp(t * stepGrow, minStep, 64)
uniform float maxDistance;
uniform float cloudTop;     // highest cloud top: light rays stop above it
uniform bool interleaved;   // Ultra: each pixel here marches one window pixel of its 2x2...
uniform ivec2 phase;        // ... this one (cloudResolve.frag keeps the other three)
uniform vec2 fullSize;      // the window's pixels
uniform uint frame;
uniform vec4 flashes[4];    // lightning glowing inside the clouds: xyz centre, w strength (Lightning.hpp)
uniform int flashCount;

#include "atmosphere.glsl"
#include "skyview.glsl"

#include "clouds_density.glsl"

float henyeyGreenstein(float c, float g)
{
	float g2 = g * g;
	return (1.0 - g2) / (4.0 * PI * pow(1.0 + g2 - 2.0 * g * c, 1.5));
}

// Light reaching p from the light source through the clouds above it (n samples,
// spaced wider and wider; fog left out: too thin to shade the clouds).
float lightTransmittance(vec3 p, int n)
{
	float sum = 0.0, step = 6.0;
	for (int i = 0; i < n; ++i) {
		p += lightDir * step;
		if (p.y > cloudTop) break;
		vec2 uv = weatherUV(p);
		if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) break;
		sampleStep = step;
		sum += cloudDensity(p, uv, true) * step;
		step *= 1.8;
	}
	// Light scattered many times inside the cloud goes deeper than the direct beam
	// (Wrenninge's octaves): it brightens the shadowed sides and bases.
	float x = sum * absorption;
	return max(max(exp(-x), 0.5 * exp(-x * 0.25)), 0.3 * exp(-x * 0.06));
}

// Light from the lightning flashing in the clouds around p: it fills the cloud for a
// hundred blocks, scattered, without shadows.
vec3 flashLight(vec3 p)
{
	float sum = 0.0;
	for (int i = 0; i < flashCount; ++i) {
		vec3 d = p - flashes[i].xyz;
		sum += flashes[i].w / (1.0 + dot(d, d) / (90.0 * 90.0));
	}
	return vec3(0.75, 0.8, 1.0) * 8.0 * sum;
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
	vec2 uv = interleaved ? (floor(gl_FragCoord.xy) * 2.0 + vec2(phase) + 0.5) / fullSize : texCoords;
	float depth;
	if (cameraPos.y < layerMin || cameraPos.y > layerMax) {
		// Keep the background through small holes in foliage. The composite
		// clips the cloud against the foreground at full resolution.
		vec2 center = (floor(gl_FragCoord.xy) * 2.0 + 1.0) / vec2(textureSize(depthTexture, 0));
		vec4 d = min(textureGather(depthTexture, center), textureGather(liquidDepth, center));
		depth = max(max(d.x, d.y), max(d.z, d.w));
	} else {
		depth = min(texture(depthTexture, uv).r, texture(liquidDepth, uv).r);
	}
	vec4 viewPos = inverseProjection * vec4(uv * 2.0 - 1.0, depth * 2.0 - 1.0, 1.0);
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

	// The light and sky colours, the same for every pixel: cloudLight.frag, once a frame.
	vec3 lightLow = texelFetch(cloudLight, ivec2(0, 0), 0).rgb, lightHigh = texelFetch(cloudLight, ivec2(1, 0), 0).rgb;
	vec3 ambient = texelFetch(cloudLight, ivec2(2, 0), 0).rgb;
	vec3 light = 0.5 * (lightLow + lightHigh);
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
			radiance = (light * (0.6 + 0.4 * phase) * 0.5 + ambient + (flashCount > 0 ? flashLight(p) * 0.3 : vec3(0.0))) * d;
			weightedT = t, weightSum = 1.0;
		}
	} else {
		// Steps grow with the distance (detail far away is smaller than a pixel). Empty air
		// is crossed in one jump to the next layer that may hold clouds (emptyRun), and
		// inside a layer in coarse steps (3x, cheap density) until one meets a cloud: then
		// back one coarse step and on in fine steps, until a few fine ones find nothing.
		float j = jitter();
		// In ground fog a surface can be closer than the first jittered sample.
		// Start at the eye and jitter inside each interval, never past the surface.
		bool nearFog = fogEnabled && t0 == 0.0;
		float t = nearFog ? t0 : t0 + j * clamp(t0 * stepGrow, minStep, 64.0);
		int samples = 0, misses = 0;
		bool coarse = true;
		for (int i = 0; i < 3 * steps && samples < steps && t < t1 && transmittance > 0.01; ++i) {
			vec3 p = cameraPos + dir * t;
			float dt = clamp(t * stepGrow, minStep, 64.0);
			sampleStep = dt;
			if (coarse) {
				float run = emptyRun(p, dir, fogEnabled);
				if (run > 0.0) { t += run + j * dt; continue; }
				if (density(p, true) <= 0.0) { t += 3.0 * dt; continue; }
				coarse = false, misses = 0;
				t = max(t - 2.0 * dt, t0);
				continue;
			}
			++samples;
			// A full final step would add a ring of opacity every minStep blocks.
			float segment = nearFog ? min(dt, t1 - t) : dt;
			float ts = nearFog ? t + j * segment : t;
			if (nearFog) p = cameraPos + dir * ts;
			t += segment;
			detailFade = 1.0 - smoothstep(0.5, 0.8, ts / maxDistance);
			sampleStep = dt;
			float d = density(p, false);
			if (d <= 0.0) {
				coarse = ++misses >= 4;
				continue;
			}
			misses = 0;
			float extinction = d * absorption;
			float stepT = exp(-extinction * segment);
			// Far samples barely show their self-shadowing: fewer light samples there.
			float lightT = lightTransmittance(p, ts > 0.5 * maxDistance ? min(lightSteps, 3) : lightSteps);
			float powder = 1.0 - exp(-40.0 * extinction);
			// Less sky light reaches low in the layer: darker bases, bright tops.
			float height = clamp((p.y - layerMin) / max(layerMax - layerMin, 1.0), 0.0, 1.0);
			light = mix(lightLow, lightHigh, height);
			// Storm clouds are thick with water and rain: little light gets through, dark grey.
			float storm = stormShade;
			vec3 scattered = light * lightT * phase * mix(1.0, powder, 0.5) * (1.0 - 0.5 * storm)
				+ ambient * mix(0.4, 1.0, height) * (1.0 - 0.65 * storm);
			if (flashCount > 0)
				scattered += flashLight(p);
			float contribution = transmittance * (1.0 - stepT);
			radiance += contribution * scattered * min(extinction * 1e6, 1.0);
			weightedT += ts * contribution;
			weightSum += contribution;
			transmittance *= stepT;
		}
	}
	float alpha = 1.0 - transmittance;
	if (alpha < 0.002) { FragColor = vec4(0.0); return; }
	// Tone map the brightness, keep the hue: a bright orange rim stays orange instead
	// of clipping to white channel by channel.
	vec3 hdr = radiance / alpha * exposure;
	float lum = max(dot(hdr, vec3(0.2126, 0.7152, 0.0722)), 1e-5);
	vec3 color = pow(clamp(hdr * ((1.0 - exp(-lum)) / lum), 0.0, 1.0), vec3(1.0 / 2.2));
	// Far clouds fade into the sky behind them (aerial perspective).
	float distance = weightedT / max(weightSum, 1e-5);
	float haze = 1.0 - exp(-distance / 5000.0); // air between, not the draw distance
	color = mix(color, sampleSkyView(skyView, dir), haze * 0.8);
	alpha *= 1.0 - haze * haze * 0.5;
	FragColor = vec4(color * alpha, alpha);
}
