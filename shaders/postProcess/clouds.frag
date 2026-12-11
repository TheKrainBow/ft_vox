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

uniform sampler2D weatherA; // cover, density, base y, top y
uniform sampler2D weatherB; // type, precipitation, wind x, wind z
uniform vec2 weatherOrigin; // world xz of the map's corner
uniform float regionSize;
uniform float mapSize;      // regions across
uniform float layerMin, layerMax; // lowest base and highest top of the map

uniform sampler3D shapeNoise;
uniform sampler3D detailNoise;
uniform vec3 shapeOffset;  // wind drift, wrapped to the noise's period (blocks)
uniform vec3 detailOffset;
uniform float shapeScale;  // blocks per shape texture tile
uniform float detailScale;
uniform float densityScale;
uniform float absorption;  // extinction per unit density per block
uniform float ambientStrength;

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

float remap(float v, float a, float b, float c, float d) { return c + (v - a) / max(b - a, 1e-5) * (d - c); }

// Vertical profile of each type (CloudType order), h = 0 at the base, 1 at the top.
float profile(int type, float h)
{
	if (h <= 0.0 || h >= 1.0) return 0.0;
	if (type == 0) return smoothstep(0.0, 0.08, h) * (1.0 - smoothstep(0.4, 1.0, h));   // cumulus
	if (type == 1) return smoothstep(0.0, 0.15, h) * (1.0 - smoothstep(0.5, 1.0, h));   // stratocumulus
	if (type == 2) return smoothstep(0.0, 0.1, h) * (1.0 - smoothstep(0.6, 1.0, h));    // stratus / fog
	if (type == 3) return smoothstep(0.0, 0.05, h) * (1.0 - smoothstep(0.7, 1.0, h));   // nimbostratus
	if (type == 4) return smoothstep(0.0, 0.05, h) * (1.0 - smoothstep(0.88, 1.0, h));  // cumulonimbus
	if (type == 5) return smoothstep(0.0, 0.2, h) * (1.0 - smoothstep(0.5, 1.0, h));    // altocumulus
	return smoothstep(0.0, 0.3, h) * (1.0 - smoothstep(0.5, 1.0, h));                   // cirrus
}

// How much the shape noise shows per type: layers are smooth, cumulus lumpy.
float lumpiness(int type)
{
	return type == 2 ? 0.25 : type == 3 ? 0.4 : type == 1 ? 0.6 : 1.0;
}

vec2 weatherUV(vec3 p) { return (p.xz - weatherOrigin) / (regionSize * mapSize); }

// Cloud density at p (0 = clear). cheap: skip the detail erosion (light rays).
float density(vec3 p, bool cheap)
{
	vec2 uv = weatherUV(p);
	if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return 0.0;
	vec4 a = texture(weatherA, uv);
	float cover = a.x;
	if (cover < 0.01) return 0.0;
	float h = (p.y - a.z) / max(a.w - a.z, 1.0);
	int type = int(texture(weatherB, uv).x + 0.5);
	float shapeH = profile(type, h);
	if (shapeH <= 0.0) return 0.0;
	vec3 q = p + shapeOffset;
	if (type == 6) q.xz *= vec2(0.35, 1.5); // cirrus: streaks
	// The cumulonimbus anvil spreads under its top.
	if (type == 4) cover = min(1.0, cover + smoothstep(0.75, 0.95, h) * 0.4);
	vec4 n = texture(shapeNoise, q / shapeScale);
	float fbm = n.g * 0.625 + n.b * 0.25 + n.a * 0.125;
	float shape = remap(n.r, fbm - 1.0, 1.0, 0.0, 1.0);
	shape = mix(1.0, shape, lumpiness(type));
	float d = clamp(remap(shape * shapeH, 1.0 - cover, 1.0, 0.0, 1.0), 0.0, 1.0);
	if (d <= 0.0) return 0.0;
	if (!cheap) {
		vec3 e = texture(detailNoise, (p + detailOffset) / detailScale).rgb;
		float erosion = e.r * 0.625 + e.g * 0.25 + e.b * 0.125;
		erosion = mix(erosion, 1.0 - erosion, clamp(h * 4.0, 0.0, 1.0)); // wispy bottoms, billowy tops
		d = clamp(remap(d, erosion * 0.35, 1.0, 0.0, 1.0), 0.0, 1.0);
	}
	return d * a.y / max(cover, 0.01) * densityScale;
}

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
	return exp(-sum * absorption);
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
	vec3 layerPoint = vec3(0.0, PLANET_RADIUS + viewerAltitude + 0.3, 0.0);
	vec3 light = transmittanceTo(layerPoint, lightDir) * lightIntensity;
	vec3 ambient = sampleSkyView(skyView, vec3(0.0, 1.0, 0.0));
	ambient = pow(ambient, vec3(2.2)) * ambientStrength; // display -> roughly linear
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
			float d = clamp(remap(n.r, 1.0 - a.x, 1.0, 0.0, 1.0), 0.0, 1.0) * clamp(a.y * 2.0, 0.0, 1.0);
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
			vec3 scattered = (light * lightT * phase * mix(1.0, powder, 0.5) + ambient) * extinction;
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
	float haze = 1.0 - exp(-distance / (maxDistance * 0.6));
	color = mix(color, sampleSkyView(skyView, dir), haze * 0.8);
	alpha *= 1.0 - haze * haze * 0.5;
	FragColor = vec4(color * alpha, alpha);
}
