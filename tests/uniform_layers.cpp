// A generated layer of one block type keeps a single byte instead of its array
// (SubChunk::compactIfUniform). Reads must see that block everywhere, and the
// first write must bring the array back without changing any other cell.
#include "ChunkLoader.hpp"
#include <cassert>
#include <iostream>

bool isWSL() { return false; }

struct UniformLayersTest {
static void run() {
	Camera camera;
	ThreadPool pool(1);
	Chrono chrono;
	std::atomic_bool running{false};
	std::mutex drawMutex;
	std::queue<DisplayData*> solids, transparent;
	ChunkLoader loader(42, camera, pool, chrono, &running, drawMutex, solids, transparent);
	const size_t cells = size_t(CHUNK_SIZE) * CHUNK_SIZE * CHUNK_SIZE;
	int compacted = 0;
	for (int z = 0; z < 4; ++z) for (int x = 0; x < 4; ++x) {
		Chunk* chunk = loader.prepareStreamingChunk({x, z}, 1);
		for (int layer = 0; layer <= chunk->maxGenerationLayer(); ++layer) {
			auto sub = chunk->generateLayer(layer);
			if (sub->getMemorySize() >= cells) continue; // kept its array
			++compacted;
			const char block = sub->getBlock({0, 0, 0});
			for (int y = 0; y < CHUNK_SIZE; ++y) for (int zz = 0; zz < CHUNK_SIZE; ++zz) for (int xx = 0; xx < CHUNK_SIZE; ++xx)
				assert(sub->getBlock({xx, y, zz}) == block);
			assert(sub->getBlock({CHUNK_SIZE, 0, 0}) == AIR); // outside the layer
			const char other = block == STONE ? AIR : STONE;
			sub->setBlockLocal(5, 6, 7, other);
			assert(sub->getMemorySize() >= cells); // the array is back
			for (int y = 0; y < CHUNK_SIZE; ++y) for (int zz = 0; zz < CHUNK_SIZE; ++zz) for (int xx = 0; xx < CHUNK_SIZE; ++xx)
				assert(sub->getBlock({xx, y, zz}) == ((xx == 5 && y == 6 && zz == 7) ? other : block));
		}
	}
	assert(compacted > 0); // deep stone layers exist in this area
	std::cout << "uniform layers: " << compacted << " compacted layers read and expanded correctly" << std::endl;
}
};

int main() {
	UniformLayersTest::run();
	std::_Exit(0); // shortcut: skips loader teardown, as the generation benchmark does
}
