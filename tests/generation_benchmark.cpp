// Times a full world load at the default render distance, headless:
// generation (ChunkLoader::loadChunks) then until the display worker has meshed everything.
#include "ChunkLoader.hpp"
#include <chrono>
#include <iostream>

bool isWSL() { return false; }

struct GenerationBenchmark {
	static bool meshingDone(ChunkLoader& loader) {
		std::lock_guard<std::mutex> lock(loader._dirtyMutex);
		return loader._dirtyChunks.empty() && loader._urgentLayers.empty();
	}
	static void run(ChunkLoader& loader, Camera& camera, ThreadPool& pool) {
		using Clock = std::chrono::steady_clock;
		auto ms = [](Clock::time_point since) {
			return std::chrono::duration<double, std::milli>(Clock::now() - since).count();
		};
		auto start = Clock::now();
		loader.loadChunks(camera.getChunkPosition(CHUNK_SIZE));
		double generated = ms(start);
		while (!meshingDone(loader))
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		// Wait for the display pass still in flight.
		{ std::lock_guard<std::mutex> lock(loader._displayBuildMutex); }
		double meshed = ms(start);
		std::cout << "threads:            " << pool.workerCount() << "\n"
		          << "render distance:    " << loader._renderDistance.load() << "\n"
		          << "chunks:             " << loader._chunksCount.load() << "\n"
		          << "generation:         " << generated << " ms\n"
		          << "generation+meshing: " << meshed << " ms" << std::endl;
	}
};

int main() {
	Camera camera;
	ThreadPool pool(std::thread::hardware_concurrency());
	Chrono chrono;
	std::atomic_bool running(true);
	std::mutex drawMutex;
	std::queue<DisplayData*> solids, transparent;
	ChunkLoader loader(42, camera, pool, chrono, &running, drawMutex, solids, transparent);
	GenerationBenchmark::run(loader, camera, pool);
	running = false;
	// shortcut: skips teardown (the queued display work would stall it); fine for a benchmark.
	std::_Exit(0);
}
