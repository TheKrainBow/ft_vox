// Background display passes publish the world buffer at most once per
// PUBLISH_INTERVAL. A throttled pass must still publish later without any new
// event, and player edits must publish at once.
#include "ChunkLoader.hpp"
#include <cassert>
#include <chrono>
#include <iostream>

bool isWSL() { return false; }

struct PublishThrottleTest {
	using Clock = std::chrono::steady_clock;

	static bool staged(ChunkLoader& loader) {
		std::lock_guard<std::mutex> lock(loader._sharedDrawDataMutex);
		return !loader._solidStagedDataQueue.empty();
	}
	static void clearStaged(ChunkLoader& loader) {
		std::lock_guard<std::mutex> lock(loader._sharedDrawDataMutex);
		while (!loader._solidStagedDataQueue.empty()) { delete loader._solidStagedDataQueue.front(); loader._solidStagedDataQueue.pop(); }
		while (!loader._transparentStagedDataQueue.empty()) { delete loader._transparentStagedDataQueue.front(); loader._transparentStagedDataQueue.pop(); }
	}
	// Pretend the last publish happens `delay` from now, so passes before it are throttled.
	static void holdPublishes(ChunkLoader& loader, std::chrono::milliseconds delay) {
		std::lock_guard<std::mutex> lock(loader._displayBuildMutex);
		loader._lastPublish = Clock::now() + delay - ChunkLoader::PUBLISH_INTERVAL;
	}
	static bool waitFor(std::function<bool()> done, std::chrono::milliseconds limit) {
		auto deadline = Clock::now() + limit;
		while (Clock::now() < deadline) {
			if (done()) return true;
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		return done();
	}
	static bool drained(ChunkLoader& loader) {
		std::lock_guard<std::mutex> lock(loader._dirtyMutex);
		return loader._dirtyChunks.empty() && loader._urgentLayers.empty();
	}

	static void run() {
		Camera camera;
		ThreadPool pool(2);
		Chrono chrono;
		std::atomic_bool running{true};
		std::mutex drawMutex;
		std::queue<DisplayData*> solids, transparent;
		ChunkLoader loader(42, camera, pool, chrono, &running, drawMutex, solids, transparent);
		glm::ivec2 pos(0, 0);
		loader.loadChunk(0, 0, 0, pos, 1);
		assert(waitFor([&] { return drained(loader); }, std::chrono::seconds(10)));
		{ std::lock_guard<std::mutex> lock(loader._displayBuildMutex); }

		// 1. Throttled background pass: nothing published while held, then
		// published unprompted once the interval has passed.
		clearStaged(loader);
		holdPublishes(loader, std::chrono::milliseconds(300));
		loader.markChunkDirty(pos);
		loader.scheduleDisplayUpdate();
		assert(waitFor([&] { return drained(loader); }, std::chrono::seconds(5)));
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
		assert(!staged(loader));         // meshed, but publication is held back
		assert(loader._publishOwed.load());
		assert(waitFor([&] { return staged(loader); }, std::chrono::seconds(2)));
		assert(!loader._publishOwed.load());

		// 2. A player edit inside the interval publishes at once.
		clearStaged(loader);
		holdPublishes(loader, std::chrono::seconds(10));
		auto top = loader.findTopBlockY(pos, {8, 8});
		auto start = Clock::now();
		loader.setBlockOrQueue(pos, {8, top.height, 8}, AIR, true);
		assert(waitFor([&] { return staged(loader); }, std::chrono::milliseconds(500)));
		double ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();

		running = false;
		{ std::lock_guard<std::mutex> lock(loader._displayBuildMutex); }
		std::cout << "Throttled passes publish later unprompted; player edits publish at once ("
		          << ms << " ms) passed" << std::endl;
	}
};

int main() {
	PublishThrottleTest::run();
	std::_Exit(0); // skip loader teardown
}
