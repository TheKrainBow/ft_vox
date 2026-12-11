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

void main() {
	vec4 ray = invProjection * vec4(texCoords*2.0-1.0,1.0,1.0);
	vec3 direction = normalize(invViewRot * ray.xyz);
	if (physicalSky) {
		FragColor = vec4(sampleSkyView(skyView, direction) + stars(direction), 1.0);
		return;
	}
	float height = pow(clamp(direction.y,0.0,1.0),0.55);
	FragColor = vec4(mix(skyHorizonColor,skyTopColor,height) + stars(direction),1.0);
}
