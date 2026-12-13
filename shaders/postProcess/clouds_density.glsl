// Cloud and ground-fog density from the weather map (Weather.hpp) and the cloud
// noise; shared by clouds.frag and cloudShadow.frag.
uniform sampler2D weatherA; // cover, density, base y, top y
uniform sampler2D weatherB; // type, precipitation, wind x, wind z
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
uniform sampler3D holes;       // cloud_holes.glsl: 1 = punched clear (wraps: GL_REPEAT)
uniform bool holesEnabled;
uniform vec3 holeOrigin;       // the simulated window
uniform vec3 holeExtent;
uniform float simTime;         // seconds, wrapped: fog flowing down the slopes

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

// Ground fog: the same matter as the clouds, held under a flat inversion at the
// region's mean ground + fog depth. It fills the valleys up to that level and
// mountains poke out of it, instead of draping over them.
float groundFog(vec3 p, vec2 uv)
{
	vec4 c = texture(weatherC, uv);
	if (c.x < 0.01) return 0.0;
	vec2 tuv = (p.xz - terrainCorner) / terrainExtent;
	float ground = all(greaterThanEqual(tuv, vec2(0.0))) && all(lessThanEqual(tuv, vec2(1.0)))
		? texture(terrainHeight, tuv).r : c.z;
	if (p.y < ground - 4.0) return 0.0; // under the surface: caves stay clear
	float top = c.z + c.y;
	if (p.y > top) return 0.0;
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
	vec3 q = p + shapeOffset * 0.5, drift = vec3(flow.x, 0.0, flow.y) * PERIOD;
	float n = mix(texture(shapeNoise, (q - drift * phase0) / (shapeScale * 0.5)).g, // slow wisps
		texture(shapeNoise, (q - drift * phase1) / (shapeScale * 0.5)).g, abs(2.0 * phase0 - 1.0));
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
	float shapeH = 0.0, lumps = 0.0, anvil = 0.0, cirrus = 0.0;
	for (int k = 0; k < 4; ++k) {
		ivec2 c = clamp(i0 + ivec2(k & 1, k >> 1), ivec2(0), ivec2(int(mapSize) - 1));
		float wk = ((k & 1) == 1 ? w.x : 1.0 - w.x) * ((k >> 1) == 1 ? w.y : 1.0 - w.y);
		int type = int(texelFetch(weatherB, c, 0).x + 0.5);
		vec4 ak = texelFetch(weatherA, c, 0);
		float hk = (p.y - ak.z) / max(ak.w - ak.z, 1.0);
		shapeH += wk * profile(type, hk);
		lumps += wk * lumpiness(type);
		anvil += type == 4 ? wk * smoothstep(0.75, 0.95, hk) : 0.0;
		cirrus += type == 6 ? wk : 0.0;
	}
	if (shapeH <= 0.0) return 0.0;
	vec3 q = p + shapeOffset;
	// The cumulonimbus anvil spreads under its top.
	cover = min(1.0, cover + 0.4 * anvil);
	// Cirrus: streaks, from stretched noise (a second sample on its borders only).
	vec4 n = cirrus < 1.0 ? texture(shapeNoise, q / shapeScale) : vec4(0.0);
	if (cirrus > 0.0) n = mix(n, texture(shapeNoise, vec3(q.x * 0.35, q.y, q.z * 1.5) / shapeScale), cirrus);
	float fbm = n.g * 0.625 + n.b * 0.25 + n.a * 0.125;
	float shape = remap(n.r, fbm - 1.0, 1.0, 0.0, 1.0);
	shape = clamp(remap(shape, 0.55, 0.95, 0.0, 1.0), 0.0, 1.0); // the noise's 2%..98%: spread it over 0..1
	shape = mix(1.0, shape, lumps);
	// Even a full cover keeps a threshold: its base stays lumpy instead of a flat plane.
	float d = clamp(remap(shape * shapeH, 1.0 - cover * 0.85, 1.0, 0.0, 1.0), 0.0, 1.0);
	if (d <= 0.0) return 0.0;
	if (!cheap) {
		vec3 e = texture(detailNoise, (p + detailOffset) / detailScale).rgb;
		float erosion = e.r * 0.625 + e.g * 0.25 + e.b * 0.125;
		erosion = mix(erosion, 1.0 - erosion, clamp(h * 4.0, 0.0, 1.0)); // wispy bottoms, billowy tops
		d = clamp(remap(d, erosion * 0.35, 1.0, 0.0, 1.0), 0.0, 1.0);
	}
	if (holesEnabled) {
		vec3 hp = (p - holeOrigin) / holeExtent;
		if (all(greaterThanEqual(hp, vec3(0.0))) && all(lessThanEqual(hp, vec3(1.0))))
			d *= 1.0 - texture(holes, p / holeExtent).r; // world-anchored, wraps like the volume
	}
	return d * a.y / max(cover, 0.01) * densityScale;
}

