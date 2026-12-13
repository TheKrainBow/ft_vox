#pragma once
#include <vector>
#include <numeric>
#include <random>
#include <algorithm>
#include <cmath>

class Noise3DGenerator {
	public:
		Noise3DGenerator(unsigned int seed);
		/// Returns noise in range [-1,1]. Inline: the cave sampler calls it ~5 times per block.
		float noise(float x, float y, float z) const {
			// Same values as std::floor for |v| < 2^31 (the int cast was already required).
			int fx = floorInt(x), fy = floorInt(y), fz = floorInt(z);
			int X = fx & 255, Y = fy & 255, Z = fz & 255;
			x -= float(fx);
			y -= float(fy);
			z -= float(fz);
			float u = fade(x), v = fade(y), w = fade(z);
			// Hash coordinates of the 8 cube corners
			int A  = p[X] + Y,     AA = p[A] + Z, AB = p[A + 1] + Z;
			int B  = p[X + 1] + Y, BA = p[B] + Z, BB = p[B + 1] + Z;
			// Add blended results from 8 corners of cube
			return lerp(w,
				lerp(v,
					lerp(u, grad(p[AA], x, y, z),
							grad(p[BA], x - 1, y, z)),
					lerp(u, grad(p[AB], x, y - 1, z),
							grad(p[BB], x - 1, y - 1, z))),
				lerp(v,
					lerp(u, grad(p[AA + 1], x, y, z - 1),
							grad(p[BA + 1], x - 1, y, z - 1)),
					lerp(u, grad(p[AB + 1], x, y - 1, z - 1),
							grad(p[BB + 1], x - 1, y - 1, z - 1))));
		}
		float fractalNoise(float x, float y, float z,
					int octaves,
					float lacunarity,
					float persistence) const;

	private:
		int p[512]; // permutation of 0..255, twice
		static int floorInt(float v) { int i = int(v); return v < float(i) ? i - 1 : i; }
		static float fade(float t) { return t * t * t * (t * (t * 6 - 15) + 10); } // 6t^5 - 15t^4 + 10t^3
		static float lerp(float t, float a, float b) { return a + t * (b - a); }
		static float grad(int hash, float x, float y, float z) {
			int h = hash & 15;
			float u = h < 8 ? x : y;
			float v = h < 4 ? y : (h == 12 || h == 14 ? x : z);
			return ((h & 1) ? -u : u) + ((h & 2) ? -v : v);
		}
};
