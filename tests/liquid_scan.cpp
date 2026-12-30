// The liquid scan done on the generation worker (SubChunk::scanLiquids) must
// schedule exactly the same water/lava updates and lava blocks as the original
// install-time scan in ChunkLoader::waterChunkLoaded.
#include "ChunkLoader.hpp"
#include <cassert>
#include <iostream>

bool isWSL() { return false; }

struct LiquidScanTest {
	struct Result { std::vector<WaterPos> scheduled; std::set<WaterPos> lava; };

	static Result build(bool workerScan, bool bottomUp) {
		Camera camera;
		ThreadPool pool(1);
		Chrono chrono;
		std::atomic_bool running{false}; // keep the display worker idle
		std::mutex drawMutex;
		std::queue<DisplayData*> solids, transparent;
		ChunkLoader loader(42, camera, pool, chrono, &running, drawMutex, solids, transparent);
		for (int z = -3; z <= 2; ++z) for (int x = -3; x <= 2; ++x) {
			Chunk* chunk = loader.prepareStreamingChunk({x, z}, 1);
			int top = chunk->maxGenerationLayer();
			for (int i = 0; i <= top; ++i) {
				int layer = bottomUp ? i : top - i;
				auto sub = chunk->generateLayer(layer);
				assert(sub->liquidsScanned);
				if (!workerScan) sub->liquidsScanned = false; // force the install-time scan
				std::lock_guard<std::recursive_mutex> lock(loader._blockEditMutex);
				chunk->installLayer(layer, std::move(sub));
				loader.waterChunkLoaded(*chunk, layer);
			}
		}
		Result result;
		for (const auto& [key, lights] : loader._layerLights)
			for (auto i : lights.blocks) {
				WaterPos p{key[0]*32+i%32, key[2]*32+i/1024, key[1]*32+i/32%32};
				assert(loader.hasLightBlock(p));
				result.lava.insert(p);
			}
		while (loader._waterQueue.size()) {
			auto batch = loader._waterQueue.advance(SIZE_MAX);
			result.scheduled.insert(result.scheduled.end(), batch.begin(), batch.end());
		}
		return result;
	}
};

int main() {
	for (bool bottomUp : {true, false}) {
		auto reference = LiquidScanTest::build(false, bottomUp);
		auto scanned = LiquidScanTest::build(true, bottomUp);
		assert(!reference.scheduled.empty() && !reference.lava.empty());
		assert(scanned.scheduled == reference.scheduled);
		assert(scanned.lava == reference.lava);
		std::cout << (bottomUp ? "bottom-up" : "top-down") << ": " << reference.scheduled.size()
		          << " liquid updates, " << reference.lava.size() << " lava blocks\n";
	}
	std::cout << "Worker liquid scan matches the install-time scan passed" << std::endl;
	std::_Exit(0); // skip loader teardown
}
