#version 430
// The clouds' tiling 3D noise (shaders/postProcess/clouds.frag), made once at start.
// shape (128^3): r = Perlin-Worley (billows), g/b/a = Worley fbm at 2, 4, 8x the cells.
// detail (32^3): r/g/b = Worley fbm at three frequencies, to erode the edges.
layout(local_size_x = 4, local_size_y = 4, local_size_z = 4) in;
layout(rgba8, binding = 0) uniform writeonly image3D target;
uniform int size;     // texels across
uniform bool detail;

vec3 hash3(ivec3 p)
{
	uvec3 v = uvec3(p) * uvec3(1597334673u, 3812015801u, 2798796415u);
	v = (v.x ^ v.y ^ v.z) * uvec3(1597334673u, 3812015801u, 2798796415u);
	return vec3(v) / 4294967295.0;
}

// 1 at a feature point, 0 far from all: cells wrap every `period` so it tiles.
float worley(vec3 p, int period)
{
	ivec3 cell = ivec3(floor(p));
	vec3 f = fract(p);
	float best = 1.0;
	for (int z = -1; z <= 1; ++z)
		for (int y = -1; y <= 1; ++y)
			for (int x = -1; x <= 1; ++x) {
				ivec3 o = ivec3(x, y, z);
				vec3 feature = vec3(o) + hash3((cell + o + period) % period);
				best = min(best, dot(feature - f, feature - f));
			}
	return 1.0 - sqrt(best);
}

float worleyFbm(vec3 uv, int cells)
{
	return worley(uv * float(cells), cells) * 0.625
		+ worley(uv * float(cells * 2), cells * 2) * 0.25
		+ worley(uv * float(cells * 4), cells * 4) * 0.125;
}

vec3 gradient(ivec3 p, int period)
{
	return normalize(hash3((p + period) % period) * 2.0 - 1.0);
}

float perlin(vec3 p, int period)
{
	ivec3 i = ivec3(floor(p));
	vec3 f = fract(p);
	vec3 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
	float n[8];
	for (int k = 0; k < 8; ++k) {
		ivec3 o = ivec3(k & 1, (k >> 1) & 1, k >> 2);
		n[k] = dot(gradient(i + o, period), f - vec3(o));
	}
	float x0 = mix(mix(n[0], n[1], u.x), mix(n[2], n[3], u.x), u.y);
	float x1 = mix(mix(n[4], n[5], u.x), mix(n[6], n[7], u.x), u.y);
	return mix(x0, x1, u.z);
}

float perlinFbm(vec3 uv, int cells)
{
	float sum = 0.0, amplitude = 1.0, norm = 0.0;
	for (int o = 0; o < 5; ++o) {
		int c = cells << o;
		sum += perlin(uv * float(c), c) * amplitude;
		norm += amplitude;
		amplitude *= 0.5;
	}
	// Summed octaves cluster around 0: stretch them to fill 0..1.
	return clamp(sum / norm * 1.6 + 0.5, 0.0, 1.0);
}

float remap(float v, float a, float b, float c, float d) { return c + (v - a) / (b - a) * (d - c); }

void main()
{
	ivec3 texel = ivec3(gl_GlobalInvocationID);
	if (any(greaterThanEqual(texel, ivec3(size)))) return;
	vec3 uv = (vec3(texel) + 0.5) / float(size);
	vec4 value;
	if (detail)
		value = vec4(worleyFbm(uv, 2), worleyFbm(uv, 4), worleyFbm(uv, 8), 1.0);
	else {
		float w = worleyFbm(uv, 4);
		float p = perlinFbm(uv, 4);
		float perlinWorley = clamp(remap(p, w - 1.0, 1.0, 0.0, 1.0), 0.0, 1.0);
		value = vec4(perlinWorley, worleyFbm(uv, 4), worleyFbm(uv, 8), worleyFbm(uv, 16));
	}
	imageStore(target, texel, value);
}
