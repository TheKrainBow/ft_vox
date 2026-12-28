// What the weather does to the light on surfaces (terrain, entities, leaves,
// plants). StoneEngine::setLightingUniforms sets these.
layout(binding = 8) uniform sampler2D cloudShadowMap; // CLOUD_SHADOW_UNIT: never left on unit 0 next to another sampler type
uniform vec2 cloudShadowCorner;
uniform float cloudShadowExtent;
uniform float cloudShadowPlane;   // world y of the map's plane (bottom of the clouds)
uniform vec3 cloudShadowDir;      // toward the light that casts them
uniform bool cloudShadowsEnabled;
uniform float weatherDimming;     // 0 clear .. 0.8 dark overcast with rain
uniform float lightningFlash;     // 0..1.5: a flash nearby lights the land under the sky (Lightning.hpp)
layout(binding = 11) uniform sampler2D lightningGround; // LIGHTNING_GROUND_UNIT: the surface height (noise only, StoneEngine::updateTerrainHeights)
uniform vec2 lightningGroundCorner;
uniform float lightningGroundExtent;
uniform vec4 lightningStrike;     // xyz: the struck point, w: its channel's light now (0: none)
uniform float lightningTop;       // world y of that channel's top (the cloud base)

// Direct sun or moon light left at p after the clouds above it.
float cloudSunLight(vec3 p)
{
	if (!cloudShadowsEnabled || cloudShadowDir.y < 0.05 || p.y > cloudShadowPlane)
		return 1.0 - weatherDimming;
	vec3 q = p + cloudShadowDir * ((cloudShadowPlane - p.y) / cloudShadowDir.y);
	vec2 uv = (q.xz - cloudShadowCorner) / cloudShadowExtent;
	if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))))
		return 1.0 - weatherDimming;
	return texture(cloudShadowMap, uv).r;
}

// Sky light under the overcast: grey days are darker, never black.
float weatherSkyLight() { return 1.0 - 0.45 * weatherDimming; }

// 1 under the open sky, 0 a few blocks under the surface: lightning lights what the sky
// sees, caves stay dark. Not the sun's shadow map: at night it is the moon's, and
// lightning comes from everywhere at once.
float lightningOpen(vec3 p)
{
	if (lightningGroundExtent <= 0.0)
		return 1.0;
	vec2 uv = (p.xz - lightningGroundCorner) / lightningGroundExtent;
	if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))))
		return 1.0;
	return smoothstep(-8.0, -2.0, p.y - textureLod(lightningGround, uv, 0.0).r);
}

// Light from lightning at p (normal n), added to the scene's light: the whole sky
// flashing (tops more than walls), and the struck channel lighting what faces it,
// fading with distance.
vec3 lightningLight(vec3 p, vec3 n)
{
	if (lightningFlash <= 0.0 && lightningStrike.w <= 0.0)
		return vec3(0.0);
	float sky = 0.9 * lightningFlash * (0.6 + 0.4 * max(n.y, 0.0));
	vec3 nearest = vec3(lightningStrike.x, clamp(p.y, lightningStrike.y, lightningTop), lightningStrike.z);
	vec3 toChannel = nearest - p;
	float d = length(toChannel);
	float channel = lightningStrike.w * (0.3 + 0.7 * max(dot(n, toChannel / max(d, 1e-3)), 0.0)) / (1.0 + d * d / 1600.0);
	return vec3(0.75, 0.8, 1.0) * (sky + channel) * lightningOpen(p);
}
