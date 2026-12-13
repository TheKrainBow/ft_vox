// What the weather does to the light on surfaces (terrain, entities, leaves,
// plants). StoneEngine::setLightingUniforms sets these.
layout(binding = 8) uniform sampler2D cloudShadowMap; // CLOUD_SHADOW_UNIT: never left on unit 0 next to another sampler type
uniform vec2 cloudShadowCorner;
uniform float cloudShadowExtent;
uniform float cloudShadowPlane;   // world y of the map's plane (bottom of the clouds)
uniform vec3 cloudShadowDir;      // toward the light that casts them
uniform bool cloudShadowsEnabled;
uniform float weatherDimming;     // 0 clear .. 0.8 dark overcast with rain
uniform float lightningFlash;     // 0..1: a strike nearby lights the land (Lightning.hpp)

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

// Sky light from a lightning flash, added to the sky fill (shadowed like it: caves stay dark).
float lightningFill() { return 0.9 * lightningFlash; }
