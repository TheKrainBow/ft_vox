#include "Noise3DGenerator.hpp"
#include "DetMath.hpp"

Noise3DGenerator::Noise3DGenerator(unsigned int seed = 42) {
	// Permutation of 0..255, shuffled by the seed, then duplicated
	std::vector<int> perm(256);
	std::iota(perm.begin(), perm.end(), 0);
	detmath::shuffle(perm.begin(), perm.end(), seed);
	std::copy(perm.begin(), perm.end(), p);
	std::copy(perm.begin(), perm.end(), p + 256);
}

// Fractal noise: sum of multiple octaves
float Noise3DGenerator::fractalNoise(float x, float y, float z,
			int octaves = 4,
			float lacunarity = 2.0f,
			float persistence = 0.5f) const
{
	float amplitude = 1.0f;
	float frequency = 1.0f;
	float sum = 0.0f;
	float maxSum = 0.0f;

	for (int i = 0; i < octaves; i++) {
	sum += amplitude * noise(x * frequency, y * frequency, z * frequency);
	maxSum += amplitude;
	amplitude *= persistence;
	frequency *= lacunarity;
	}

	// Normalize to [-1,1]
	return sum / maxSum;
}
