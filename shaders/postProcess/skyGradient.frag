#version 430 core
in vec2 texCoords;
out vec4 FragColor;
uniform mat4 invProjection;
uniform mat3 invViewRot;
uniform vec3 skyTopColor;
uniform vec3 skyHorizonColor;
uniform bool physicalSky; // else the old two-colour gradient
uniform sampler2D skyView;
uniform float starVisibility; // 0 by day .. 1 on a clear night
uniform float skyAngle;       // the sun's angle on its circle: the stars turn with it
uniform float auroraVisibility; // 0 .. 1: clear, cold nights high in the mountains
uniform float auroraTime;       // seconds: the curtains drift and ripple
uniform float lightningFlash;   // 0..1: a strike nearby lights the whole sky

// Copy of skyview.glsl: tests/water_lighting.cpp compiles this file without #include.
vec2 skyViewUV(vec3 dir)
{
	float elevation = asin(clamp(dir.y, 0.0, 1.0));
	return vec2(atan(dir.z, dir.x) / (2.0 * 3.14159265) + 0.5, sqrt(elevation / (0.5 * 3.14159265)));
}

vec3 sampleSkyView(sampler2D skyView, vec3 dir)
{
	return texture(skyView, skyViewUV(normalize(dir))).rgb;
}

uvec3 starHash(ivec3 p)
{
	uvec3 v = uvec3(p) * uvec3(1597334673u, 3812015801u, 2798796415u);
	v = (v.x ^ v.y ^ v.z) * uvec3(1597334673u, 3812015801u, 2798796415u);
	return v ^ (v >> 16u);
}

// A fixed star field on the celestial sphere, turning with the sun's circle (about z).
vec3 stars(vec3 direction)
{
	if (starVisibility <= 0.0 || direction.y < -0.05) return vec3(0.0);
	float c = cos(skyAngle), s = sin(skyAngle);
	vec3 d = vec3(c * direction.x + s * direction.y, -s * direction.x + c * direction.y, direction.z);
	const float CELLS = 220.0;
	vec3 p = d * CELLS;
	ivec3 cell = ivec3(floor(p));
	vec3 sum = vec3(0.0);
	for (int z = 0; z <= 1; ++z) for (int y = 0; y <= 1; ++y) for (int x = 0; x <= 1; ++x) {
		ivec3 q = cell + ivec3(x, y, z) - ivec3(1) + ivec3(round(fract(p)));
		uvec3 h = starHash(q);
		if (h.x % 1000u >= 6u) continue; // about one cell in 170 holds a star
		vec3 star = vec3(q) + vec3(h.yzx % 1000u) / 1000.0;
		float dist = length(normalize(star) - d) * CELLS; // in cells
		float brightness = pow(float(h.z % 1000u) / 1000.0, 3.0) * 1.5 + 0.15;
		float temperature = float(h.y % 100u) / 100.0; // blue-white to orange
		vec3 tint = mix(vec3(0.75, 0.85, 1.0), vec3(1.0, 0.85, 0.65), temperature);
		sum += tint * brightness * (1.0 - smoothstep(0.0, 0.35, dist));
	}
	// Dimmer near the horizon (more air), twinkle-free.
	return sum * starVisibility * smoothstep(-0.05, 0.25, direction.y);
}

float auroraHash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }

float auroraNoise(vec2 p)
{
	vec2 i = floor(p), f = fract(p);
	f = f * f * (3.0 - 2.0 * f);
	return mix(mix(auroraHash(i), auroraHash(i + vec2(1, 0)), f.x),
		mix(auroraHash(i + vec2(0, 1)), auroraHash(i + vec2(1, 1)), f.x), f.y);
}

// Northern lights: curtains hanging in a layer high above the ground (real ones,
// 100 to 300 km up), sampled where the view ray crosses stacked heights. The bright
// oxygen green (557.7 nm) fills the curtain, a hint of red oxygen (630 nm) and violet
// nitrogen at the top. Fixed to the ground, not the stars; strongest towards the north
// (-z) and up overhead. Values are display colours (the sky is not tone mapped).
vec3 aurora(vec3 direction)
{
	if (auroraVisibility <= 0.0) return vec3(0.0);
	// The whole night sky turns a deep blue around it (airglow, and the eye adapting).
	vec3 glow = vec3(0.01, 0.035, 0.10) * smoothstep(-0.1, 0.4, direction.y);
	if (direction.y < 0.01) return glow * auroraVisibility;
	const int LAYERS = 32;
	vec3 sum = vec3(0.0);
	float jitter = auroraHash(gl_FragCoord.xy); // per pixel: no bands between the layers
	for (int i = 0; i < LAYERS; ++i) {
		float h = (float(i) + jitter) / float(LAYERS); // 0 the lower edge .. 1 the top
		vec2 p = direction.xz / direction.y * (1.0 + 1.5 * h); // where the ray reaches this height
		// The curtain folds: a wavy line running east-west, slowly writhing.
		float fold = p.y + 2.2 * auroraNoise(vec2(p.x * 0.18, auroraTime * 0.02))
			+ 0.5 * auroraNoise(vec2(p.x * 0.9 - auroraTime * 0.05, p.y * 0.4));
		float across = abs(fract(fold * 0.22) - 0.5) * 2.0; // 0 on a curtain
		// A bright core and a wide soft glow around it; the top spreads.
		float width = 0.05 + 0.15 * h;
		float sheet = exp(-across * across / (width * width)) + 0.25 * exp(-across * across / 0.1);
		// Soft vertical streaks along the curtain, flickering slowly.
		float rays = 0.65 + 0.35 * auroraNoise(vec2(p.x * 5.0 + fold * 2.0, auroraTime * 0.2));
		float place = smoothstep(6.0, 0.0, p.y) * smoothstep(-14.0, -5.0, p.y);
		vec3 tint = mix(vec3(0.25, 1.0, 0.6), vec3(0.15, 0.9, 0.7), h)
			+ vec3(0.35, 0.0, 0.3) * smoothstep(0.75, 1.0, h);
		sum += tint * sheet * rays * place * exp(-1.8 * h);
	}
	// Air near the horizon swallows it, like the stars.
	vec3 light = sum * (4.5 / float(LAYERS)) * smoothstep(0.01, 0.15, direction.y);
	light += vec3(0.6, 0.25, 0.45) * max(light.g - 0.75, 0.0); // the brightest folds wash out to white-mint
	return (glow + light) * auroraVisibility;
}

void main() {
	vec4 ray = invProjection * vec4(texCoords*2.0-1.0,1.0,1.0);
	vec3 direction = normalize(invViewRot * ray.xyz);
	if (physicalSky) {
		FragColor = vec4(sampleSkyView(skyView, direction) + stars(direction) + aurora(direction) + vec3(0.55, 0.6, 0.8) * lightningFlash * 0.35, 1.0);
		return;
	}
	float height = pow(clamp(direction.y,0.0,1.0),0.55);
	FragColor = vec4(mix(skyHorizonColor,skyTopColor,height) + stars(direction) + aurora(direction) + vec3(0.55, 0.6, 0.8) * lightningFlash * 0.35,1.0);
}
