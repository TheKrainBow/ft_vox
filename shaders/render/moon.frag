#version 430 core
// The moon (drawn on sun.vert's billboard): a lit sphere showing its phase, with
// procedural maria and craters, earthshine on the dark side and a faint halo.
// Premultiplied alpha: the lit part hides the stars and sky behind it.
in vec2 UV;
out vec4 FragColor;

uniform float phase;     // 0 new, 0.5 full, 1 new again
uniform float intensity; // visibility (0 by day)
uniform sampler2D sceneDepth; // the frame's depth: the opaque disc must not cover terrain
uniform bool useSceneDepth;

float hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }

float valueNoise(vec2 p)
{
	vec2 i = floor(p), f = fract(p);
	f = f * f * (3.0 - 2.0 * f);
	return mix(mix(hash(i), hash(i + vec2(1, 0)), f.x), mix(hash(i + vec2(0, 1)), hash(i + vec2(1, 1)), f.x), f.y);
}

void main()
{
	if (useSceneDepth && texelFetch(sceneDepth, ivec2(gl_FragCoord.xy), 0).r < 0.99999)
		discard;
	const float RADIUS = 0.30; // of the billboard's half-size: the rest is halo
	vec2 q = (UV - 0.5) * 2.0 / (RADIUS * 2.0);
	float r = length(q);
	float halo = (1.0 - smoothstep(0.0, 1.0 / (RADIUS * 2.0), r)) * 0.08;
	// The phase: the sun lights the sphere from an angle that goes round in a cycle.
	float angle = phase * 6.2831853;
	vec3 light = vec3(-sin(angle), 0.0, -cos(angle));
	float lit = 0.5 - 0.5 * cos(angle); // lit fraction, for the halo
	if (r >= 1.0) {
		FragColor = vec4(vec3(0.6, 0.7, 0.9) * halo * lit * intensity, 0.0);
		return;
	}
	vec3 n = vec3(q, sqrt(1.0 - r * r));
	// Maria (dark seas) and craters.
	float maria = smoothstep(0.45, 0.65, valueNoise(q * 2.2 + 3.0));
	float craters = valueNoise(q * 9.0) * 0.5 + valueNoise(q * 23.0) * 0.25;
	float albedo = mix(0.95, 0.6, maria) * (0.8 + 0.3 * craters);
	float sunlit = smoothstep(-0.05, 0.08, dot(n, light));
	float earthshine = 0.035;
	float edge = 1.0 - smoothstep(0.96, 1.0, r);
	vec3 color = vec3(0.92, 0.93, 0.97) * albedo * (sunlit + earthshine) * intensity;
	// The dark side is about as bright as the sky around it: let the sky show through
	// it, with only a faint earthshine-lit trace of the disc.
	FragColor = vec4(color * edge, edge * intensity * max(sunlit, 0.1));
}
