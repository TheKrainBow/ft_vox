// Cloud and ground-fog density from the weather map (Weather.hpp) and the cloud
// noise; shared by clouds.frag and cloudShadow.frag.
uniform sampler2D weatherA; // cover, density, base y, top y
uniform sampler2D weatherB; // type, precipitation, base y, inverse thickness
uniform vec2 weatherOrigin; // world xz of the map's corner
uniform float regionSize;
uniform float mapSize;      // regions across
uniform float layerMin, layerMax; // lowest base and highest top of the map (and of the fog)
uniform sampler2D weatherC; // fog, fog depth, mean ground
uniform sampler2D terrainHeight; // the surface around the camera (noise only)
uniform vec2 terrainCorner;
uniform float terrainExtent;
uniform bool fogEnabled;
uniform float fogDensity;

uniform sampler3D shapeNoise;
uniform sampler3D detailNoise;
uniform vec3 shapeOffset;  // wind drift, wrapped to the noise's period (blocks)
uniform vec3 detailOffset;
uniform float shapeScale;  // blocks per shape texture tile
uniform float detailScale;
uniform float densityScale;
uniform float absorption;  // extinction per unit density per block
uniform float ambientStrength;
uniform float simTime;         // seconds, wrapped: fog flowing down the slopes
// Per region, over its 3x3 neighbours, the heights that may hold matter (min > max: none):
uniform sampler2D weatherD;    // low clouds min/max y, ground fog min/max y
uniform sampler2D weatherE;    // altocumulus min/max y, cirrus min/max y
float detailFade = 1.0;        // 0 skips the detail erosion (far samples: too small to see)
// Blocks between the samples of the current ray: the noise is read from the mip level
// whose texels are about half that (far and light samples: coarser, cache-friendly,
// no shimmer). 0: the full texture.
float sampleStep = 0.0;
float noiseLod(float texelBlocks) { return max(0.0, log2(max(sampleStep, 1e-3) / texelBlocks) - 1.0); }
float stormShade = 0.0;        // set by cloudDensity: how much of it is storm cloud (cumulonimbus 1, nimbostratus 0.6)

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
	return type == 2 ? 0.5 : type == 3 ? 0.7 : type == 1 ? 0.95 : 1.0;
}

vec2 weatherUV(vec3 p) { return (p.xz - weatherOrigin) / (regionSize * mapSize); }

float cloudDensity(vec3 p, vec2 uv, bool cheap);

// How far along dir from p there is surely no cloud (nor fog, when on): 0 = maybe here.
// The bounds cover the region's 3x3 neighbours, all that the density at any point up to
// 128 blocks sideways from p can blend, so the run stops there and asks again.
float emptyRun(vec3 p, vec3 dir, bool fog)
{
	vec2 uv = weatherUV(p);
	if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return 1e9; // left the map: never back
	ivec2 cell = clamp(ivec2(uv * mapSize), ivec2(0), ivec2(int(mapSize) - 1));
	vec4 b = texelFetch(weatherD, cell, 0), e = texelFetch(weatherE, cell, 0);
	float run = 1e9;
	for (int k = 0; k < 4; ++k) {
		vec2 r = k == 0 ? b.xy : k == 1 ? b.zw : k == 2 ? e.xy : e.zw;
		if ((k == 1 && !fog) || r.x > r.y) continue;
		if (p.y >= r.x && p.y <= r.y) return 0.0;
		if (p.y < r.x && dir.y > 0.0) run = min(run, (r.x - p.y) / dir.y);
		else if (p.y > r.y && dir.y < 0.0) run = min(run, (r.y - p.y) / dir.y);
	}
	return min(run, 128.0 / max(length(dir.xz), 1e-3));
}

// Ground fog: the same matter as the clouds, held under a flat inversion at the
// region's mean ground + fog depth. It fills the valleys up to that level and
// mountains poke out of it, instead of draping over them.
float groundFog(vec3 p, vec2 uv)
{
	vec4 c = texture(weatherC, uv);
	float top = c.z + c.y;
	if (c.x < 0.01 || p.y > top) return 0.0;
	vec2 tuv = (p.xz - terrainCorner) / terrainExtent;
	float ground = all(greaterThanEqual(tuv, vec2(0.0))) && all(lessThanEqual(tuv, vec2(1.0)))
		? texture(terrainHeight, tuv).r : c.z;
	if (p.y < ground - 4.0) return 0.0; // under the surface: caves stay clear
	vec3 q = p + shapeOffset * 0.5;
	float n;
	if (simTime <= 0.0) // Flowing fog off: still wisps, no slope to read
		n = textureLod(shapeNoise, q / (shapeScale * 0.5), noiseLod(shapeScale / 256.0)).g;
	else {
		// Cold fog slides down the slopes: its wisps stream along the downhill direction.
		vec2 texel = 1.0 / vec2(textureSize(terrainHeight, 0));
		vec2 slope = vec2(texture(terrainHeight, tuv + vec2(texel.x, 0.0)).r - texture(terrainHeight, tuv - vec2(texel.x, 0.0)).r,
			texture(terrainHeight, tuv + vec2(0.0, texel.y)).r - texture(terrainHeight, tuv - vec2(0.0, texel.y)).r);
		vec2 flow = -slope / max(length(slope), 1.0) * 2.0; // up to 2 blocks a second
		// Flow map: two samples, each drifting for one period then restarting, cross-faded
		// half a period apart. flow * simTime alone stretched the noise without bound where
		// the flow turns (ridges, valley floors): streaky walls after a minute of play.
		const float PERIOD = 10.0; // seconds: at most 20 blocks of drift per sample
		float phase0 = fract(simTime / PERIOD), phase1 = fract(simTime / PERIOD + 0.5);
		vec3 drift = vec3(flow.x, 0.0, flow.y) * PERIOD;
		float lod = noiseLod(shapeScale / 256.0);
		n = mix(textureLod(shapeNoise, (q - drift * phase0) / (shapeScale * 0.5), lod).g, // slow wisps
			textureLod(shapeNoise, (q - drift * phase1) / (shapeScale * 0.5), lod).g, abs(2.0 * phase0 - 1.0));
	}
	// Thins over the top third of the layer, with a wavy surface from the noise.
	return c.x * (1.0 - smoothstep(top - c.y * 0.6, top, p.y + (n - 0.5) * c.y * 0.4)) * mix(0.5, 1.0, n) * fogDensity;
}

// Cloud density at p (0 = clear). cheap: skip the detail erosion (light rays).
float density(vec3 p, bool cheap)
{
	vec2 uv = weatherUV(p);
	if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return 0.0;
	float fog = fogEnabled ? groundFog(p, uv) : 0.0;
	return max(fog, cloudDensity(p, uv, cheap));
}

float cloudDensity(vec3 p, vec2 uv, bool cheap)
{
	vec4 a = texture(weatherA, uv);
	float cover = a.x;
	if (cover < 0.01) return 0.0;
	float h = (p.y - a.z) / max(a.w - a.z, 1.0); // interpolated heights: erosion only
	// Type and heights are per region: blend the four nearest regions' profiles, each
	// at its own base and top. A border between types is otherwise a vertical wall,
	// and interpolated heights a thin sheet ramping from the fog up to high clouds.
	vec2 f = uv * mapSize - 0.5;
	ivec2 i0 = ivec2(floor(f));
	vec2 w = f - floor(f);
	float shapeH = 0.0, lumps = 0.0, anvil = 0.0, cirrus = 0.0, storm = 0.0;
	for (int k = 0; k < 4; ++k) {
		ivec2 c = clamp(i0 + ivec2(k & 1, k >> 1), ivec2(0), ivec2(int(mapSize) - 1));
		float wk = ((k & 1) == 1 ? w.x : 1.0 - w.x) * ((k >> 1) == 1 ? w.y : 1.0 - w.y);
		vec4 region = texelFetch(weatherB, c, 0);
		int type = int(region.x + 0.5);
		float hk = (p.y - region.z) * region.w;
		shapeH += wk * profile(type, hk);
		lumps += wk * lumpiness(type);
		anvil += type == 4 ? wk * smoothstep(0.75, 0.95, hk) : 0.0;
		cirrus += type == 6 ? wk : 0.0;
		storm += type == 4 ? wk : type == 3 ? 0.6 * wk : 0.0;
	}
	stormShade = storm;
	// The cumulonimbus anvil spreads under its top.
	cover = min(1.0, cover + 0.4 * anvil);
	// Shape is clamped to [0,1]. Even its maximum cannot clear the density
	// threshold here, so neither the 3D noise nor detail erosion can contribute.
	float threshold = 1.0 - cover * 0.85;
	if (shapeH <= threshold) return 0.0;
	vec3 q = p + shapeOffset;
	// Cirrus: streaks, from stretched noise (a second sample on its borders only).
	float lod = noiseLod(shapeScale / 128.0);
	vec4 n = cirrus < 1.0 ? textureLod(shapeNoise, q / shapeScale, lod) : vec4(0.0);
	if (cirrus > 0.0) n = mix(n, textureLod(shapeNoise, vec3(q.x * 0.35, q.y, q.z * 1.5) / shapeScale, lod), cirrus);
	float fbm = n.g * 0.625 + n.b * 0.25 + n.a * 0.125;
	float shape = remap(n.r, fbm - 1.0, 1.0, 0.0, 1.0);
	shape = clamp(remap(shape, 0.55, 0.95, 0.0, 1.0), 0.0, 1.0); // the noise's 2%..98%: spread it over 0..1
	shape = mix(1.0, shape, lumps);
	// Even a full cover keeps a threshold: its base stays lumpy instead of a flat plane.
	float d = clamp(remap(shape * shapeH, threshold, 1.0, 0.0, 1.0), 0.0, 1.0);
	if (d <= 0.0) return 0.0;
	if (!cheap && detailFade > 0.0) {
		vec3 e = textureLod(detailNoise, (p + detailOffset) / detailScale, noiseLod(detailScale / 32.0)).rgb;
		float erosion = e.r * 0.625 + e.g * 0.25 + e.b * 0.125;
		erosion = mix(erosion, 1.0 - erosion, clamp(h * 4.0, 0.0, 1.0)); // wispy bottoms, billowy tops
		d = clamp(remap(d, erosion * 0.35 * detailFade, 1.0, 0.0, 1.0), 0.0, 1.0);
	}
	return d * a.y / max(cover, 0.01) * densityScale;
}

