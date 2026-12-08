// A dirty layer waits for face neighbors planned by the running loadChunks pass,
// so it is meshed once. Nothing may wait forever: the end of the pass, completed
// or cancelled by movement, releases every waiting layer.
#include "ChunkLoader.hpp"
#include <cassert>
#include <chrono>
#include <iostream>

bool isWSL() { return false; }

struct MeshOnceTest {
	static bool dirty(ChunkLoader& loader, glm::ivec2 pos, int layer) {
		std::lock_guard<std::mutex> lock(loader._dirtyMutex);
		if (!loader._dirtyChunks.count(pos)) return false;
		auto layers = loader._dirtyLayers.find(pos);
		return layers == loader._dirtyLayers.end() || layers->second.count(layer);
	}

	// Deterministic: a planned neighbor holds the layer back, releasing it meshes it.
	static void deferral() {
		Camera camera;
		ThreadPool pool(2);
		Chrono chrono;
		std::atomic_bool running{false}; // the loader's display worker stays idle
		std::mutex drawMutex;
		std::queue<DisplayData*> solids, transparent;
		ChunkLoader loader(42, camera, pool, chrono, &running, drawMutex, solids, transparent);
		Chunk* chunk = loader.prepareStreamingChunk({0, 0}, 1);
		const int layer = 2;
		{
			std::lock_guard<std::recursive_mutex> lock(loader._blockEditMutex);
			chunk->installLayer(layer, chunk->generateLayer(layer));
		}
		loader.flushDirtyChunks(); // start from a clean dirty set
		{
			std::lock_guard<std::mutex> lock(loader._plannedMutex);
			loader._plannedLayers.insert({1, layer, 0}); // east neighbor, same layer
		}
		loader.markLayerDirty({0, 0}, layer);
		{
			// Only (0,0) holds data, so only it can be ranked.
			std::lock_guard<std::mutex> lock(loader._dirtyMutex);
			for (auto it = loader._dirtyChunks.begin(); it != loader._dirtyChunks.end();)
				it = *it == glm::ivec2(0, 0) ? std::next(it) : loader._dirtyChunks.erase(it);
		}
		auto* sub = chunk->getSubChunk(layer);
		sub->clearFaces();
		loader.flushDirtyChunks(true);
		assert(dirty(loader, {0, 0}, layer)); // still waiting
		assert(sub->getVertices().empty() && sub->getTransparentVertices().empty());
		assert(loader.waitsForNeighbors({0, 0}, layer));
		{
			std::lock_guard<std::mutex> lock(loader._plannedMutex);
			loader._plannedLayers.clear();
		}
		loader.flushDirtyChunks(true);
		assert(!dirty(loader, {0, 0}, layer));
		assert(!sub->getVertices().empty()); // meshed once released
		std::cout << "Planned neighbors hold a layer back; releasing them meshes it\n";
	}

	// An installed layer of a reduced-resolution (LOD) column must be meshed too:
	// skipping its dirty mark left far columns hidden for good.
	static void lodInstall() {
		Camera camera;
		ThreadPool pool(2);
		Chrono chrono;
		std::atomic_bool running{false};
		std::mutex drawMutex;
		std::queue<DisplayData*> solids, transparent;
		ChunkLoader loader(42, camera, pool, chrono, &running, drawMutex, solids, transparent);
		Chunk* chunk = loader.prepareStreamingChunk({0, 0}, 2);
		const int layer = 2;
		loader.flushDirtyChunks(); // start from a clean dirty set
		{
			std::lock_guard<std::recursive_mutex> lock(loader._blockEditMutex);
			chunk->installLayer(layer, chunk->generateLayer(layer));
		}
		loader.waterChunkLoaded(*chunk, layer); // what the loading pass does after an install
		assert(dirty(loader, {0, 0}, layer));
		loader.flushDirtyChunks(true);
		assert(chunk->getSubChunk(layer)->hasMesh());
		std::cout << "An installed LOD layer is meshed\n";
	}

	// LOD turned off or the player came closer: the column is rebuilt finer, and
	// it and its neighbors are remeshed before any display pass publishes, so a
	// neighbor never stays culled against the old coarse blocks (sky through seams).
	static void lodUpgrade() {
		Camera camera;
		ThreadPool pool(2);
		Chrono chrono;
		std::atomic_bool running{false};
		std::mutex drawMutex;
		std::queue<DisplayData*> solids, transparent;
		ChunkLoader loader(42, camera, pool, chrono, &running, drawMutex, solids, transparent);
		const int layer = 2;
		Chunk* chunk = loader.prepareStreamingChunk({0, 0}, 2);
		Chunk* neighbor = loader.prepareStreamingChunk({1, 0}, 2);
		{
			std::lock_guard<std::recursive_mutex> lock(loader._blockEditMutex);
			chunk->installLayer(layer, chunk->generateLayer(layer));
			neighbor->installLayer(layer, neighbor->generateLayer(layer));
		}
		loader.flushDirtyChunks();
		neighbor->getSubChunk(layer)->clearFaces(); // stands for a mesh built against the old blocks
		loader.upgradeColumns({{chunk, 1}});
		assert(chunk->getResolution() == 1);
		assert(chunk->getSubChunk(layer)->hasMesh() && neighbor->getSubChunk(layer)->hasMesh());
		assert(!dirty(loader, {0, 0}, layer) && !dirty(loader, {1, 0}, layer));
		std::cout << "An upgraded LOD column and its neighbors are remeshed together\n";
	}

	// Real pass cancelled by movement: no layer may stay waiting afterwards.
	static void cancelledPass() {
		Camera camera;
		ThreadPool pool(2);
		Chrono chrono;
		std::atomic_bool running{true};
		std::mutex drawMutex;
		std::queue<DisplayData*> solids, transparent;
		ChunkLoader loader(42, camera, pool, chrono, &running, drawMutex, solids, transparent);
		loader._renderDistance = 7;
		glm::ivec2 start = camera.getChunkPosition(CHUNK_SIZE);
		std::thread pass([&] { loader.loadChunks(start); });
		// Move far away as soon as some layers are planned and a few installed.
		for (;;) {
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
			std::lock_guard<std::mutex> lock(loader._plannedMutex);
			if (loader._plannedLayers.size() > 0 && loader._chunksMemoryUsage.load() > 0) break;
		}
		auto eye = camera.getWorldPosition();
		camera.setPos({-(eye.x + 10 * CHUNK_SIZE), -eye.y, -eye.z});
		pass.join();
		{
			std::lock_guard<std::mutex> lock(loader._plannedMutex);
			assert(loader._plannedLayers.empty());
		}
		// The pass really was cancelled: some planned layers were never generated.
		bool ungenerated = false;
		std::vector<glm::ivec2> displayed;
		loader.getDisplayedChunksSnapshot(displayed);
		for (auto pos : displayed) {
			Chunk* chunk = loader.getChunk(pos);
			for (int layer = 0; chunk && layer <= chunk->maxGenerationLayer(); ++layer)
				ungenerated = ungenerated || chunk->needsGeneration(layer);
		}
		assert(ungenerated);
		// The display worker must drain every dirty column, waiting ones included.
		auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
		for (;;) {
			{
				std::lock_guard<std::mutex> lock(loader._dirtyMutex);
				if (loader._dirtyChunks.empty() && loader._urgentLayers.empty()) break;
			}
			assert(std::chrono::steady_clock::now() < deadline);
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
		running = false;
		std::lock_guard<std::mutex> wait(loader._displayBuildMutex);
		std::cout << "Cancelled loading pass releases every waiting layer and the display drains\n";
	}
};

int main() {
	MeshOnceTest::deferral();
	MeshOnceTest::lodInstall();
	MeshOnceTest::lodUpgrade();
	MeshOnceTest::cancelledPass();
	std::cout << "Mesh-once deferral checks passed" << std::endl;
	std::_Exit(0); // skip loader teardown
}
