// The display worker re-takes _displayBuildMutex back to back while dirty work
// keeps coming (water flowing into a cave). The loader (evictions, resolution
// upgrades) must still get the lock within about one display pass, not starve.
#include "ChunkLoader.hpp"
#include <cassert>
#include <chrono>
#include <iostream>

bool isWSL() { return false; }

struct BuildLockFairnessTest {
	using Clock = std::chrono::steady_clock;

	static void run() {
		Camera camera;
		ThreadPool pool(2);
		Chrono chrono;
		std::atomic_bool running{true};
		std::mutex drawMutex;
		std::queue<DisplayData*> solids, transparent;
		ChunkLoader loader(42, camera, pool, chrono, &running, drawMutex, solids, transparent);
		loader._renderDistance = 5;
		loader.loadChunks(camera.getChunkPosition(CHUNK_SIZE));
		std::vector<glm::ivec2> displayed;
		loader.getDisplayedChunksSnapshot(displayed);
		assert(!displayed.empty());

		// Keep the display worker meshing every displayed column, pass after pass.
		std::atomic_bool hammer{true};
		std::atomic<long long> passes{0};
		std::thread busy([&] {
			while (hammer) {
				for (auto pos : displayed) loader.markChunkDirty(pos);
				loader.scheduleDisplayUpdate();
				std::this_thread::sleep_for(std::chrono::microseconds(200));
			}
		});
		std::thread drain([&] { // the renderer side: drop published snapshots
			while (hammer) {
				{
					std::lock_guard<std::mutex> lock(drawMutex);
					while (!solids.empty()) { delete solids.front(); solids.pop(); ++passes; }
					while (!transparent.empty()) { delete transparent.front(); transparent.pop(); }
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
			}
		});
		// Publishes are at most one per PUBLISH_INTERVAL (50 ms): the window must
		// be long enough for more than 10 of them.
		std::this_thread::sleep_for(std::chrono::milliseconds(500));

		auto windowStart = Clock::now();
		long long passesBefore = passes.load();
		double worstMs = 0;
		for (int i = 0; i < 60; ++i) {
			auto start = Clock::now();
			{ auto lock = loader.lockDisplayBuild(); }
			worstMs = std::max(worstMs, std::chrono::duration<double, std::milli>(Clock::now() - start).count());
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		// Average display pass, from the publish rate while the loader probed.
		double passMs = std::chrono::duration<double, std::milli>(Clock::now() - windowStart).count()
			/ std::max(1LL, passes.load() - passesBefore);
		// A synchronous full rebuild from another thread is not starved either.
		auto rebuildStart = Clock::now();
		loader.rebuildDisplayDataNow();
		double rebuildMs = std::chrono::duration<double, std::milli>(Clock::now() - rebuildStart).count();
		hammer = false;
		busy.join();
		drain.join();
		running = false;
		std::cout << "worst loader wait " << worstMs << " ms, synchronous rebuild " << rebuildMs
		          << " ms, display pass ~" << passMs << " ms, " << passes.load() << " publishes" << std::endl;
		assert(passes.load() > 10);                // the worker really was busy
		assert(worstMs < 4 * passMs + 50);         // about one pass, never a starvation streak
		assert(rebuildMs < 4 * passMs + 500);
		std::cout << "Loader gets the display build lock while the display worker stays busy passed" << std::endl;
	}
};

int main() {
	BuildLockFairnessTest::run();
	std::_Exit(0); // skip loader teardown
}
