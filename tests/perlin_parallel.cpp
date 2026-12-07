// Height/biome maps built on the pool by a private NoiseGenerator (ChunkLoader::loadChunks)
// must equal the maps the shared generator builds through getPerlinMap, even after it
// has sampled other columns.
#include "NoiseGenerator.hpp"
#include <cassert>
#include <cstring>
#include <iostream>

bool isWSL() { return false; }

// Only cells on the resolution grid are written; the others stay uninitialized.
template<class T>
static void sameArray(const T* a, const T* b, int resolution) {
	assert((a == nullptr) == (b == nullptr));
	if (!a) return;
	for (int z = 0; z < CHUNK_SIZE; z += resolution)
		for (int x = 0; x < CHUNK_SIZE; x += resolution)
			assert(std::memcmp(&a[z*CHUNK_SIZE+x], &b[z*CHUNK_SIZE+x], sizeof(T)) == 0);
}

int main() {
	const size_t seed = 42;
	NoiseGenerator shared(seed);
	int compared = 0;
	for (int resolution : {1, 2, 4})
	for (int z = -3; z <= 3; ++z) for (int x = -3; x <= 3; ++x) {
		ivec2 pos(x * 7 + resolution, z * 5 - resolution);
		auto* serial = shared.getPerlinMap(pos, resolution);
		NoiseGenerator privateNoise(seed);
		auto* parallel = privateNoise.buildPerlinMap(pos, CHUNK_SIZE, resolution);
		assert(parallel->position == serial->position && parallel->resolution == serial->resolution);
		assert(parallel->heighest == serial->heighest && parallel->lowest == serial->lowest);
		sameArray(parallel->heightMap, serial->heightMap, resolution);
		sameArray(parallel->treeMap, serial->treeMap, resolution);
		sameArray(parallel->grassMap, serial->grassMap, resolution);
		sameArray(parallel->flowerMask, serial->flowerMask, resolution);
		sameArray(parallel->flowerR, serial->flowerR, resolution);
		sameArray(parallel->flowerY, serial->flowerY, resolution);
		sameArray(parallel->flowerB, serial->flowerB, resolution);
		sameArray(parallel->biomeMap, serial->biomeMap, resolution);
		delete parallel;
		++compared;
	}
	// A duplicate insert keeps the cached map and frees the new one.
	ivec2 cached(-21, 15);
	auto* kept = shared.getPerlinMap(cached);
	NoiseGenerator privateNoise(seed);
	shared.insertPerlinMap(privateNoise.buildPerlinMap(cached, CHUNK_SIZE, 1));
	assert(shared.getPerlinMap(cached) == kept);
	std::cout << "Parallel height maps match the shared generator on " << compared << " maps passed" << std::endl;
}
