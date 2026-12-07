// Complements build_lock_fairness.cpp: several waiters at once, batch eviction
// rules, and no deadlock when eviction, synchronous rebuilds and the display
// worker all contend for _displayBuildMutex (also at shutdown).
#include "ChunkLoader.hpp"
#include <algorithm>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <iostream>
#include <set>

bool isWSL() { return false; }

// Fails the test (instead of hanging until `timeout`) if a phase deadlocks.
struct Watchdog {
	std::mutex m;
	std::condition_variable cv;
	bool done = false;
	std::thread t;
	Watchdog(const char* what, int seconds) {
		t = std::thread([this, what, seconds] {
			std::unique_lock<std::mutex> lock(m);
			if (!cv.wait_for(lock, std::chrono::seconds(seconds), [this] { return done; })) {
				std::fprintf(stderr, "DEADLOCK: %s did not finish within %d s\n", what, seconds);
				std::_Exit(1);
			}
		});
	}
	~Watchdog() {
		{ std::lock_guard<std::mutex> lock(m); done = true; }
		cv.notify_one();
		t.join();
	}
};

// Friend of ChunkLoader (declared in ChunkLoader.hpp for build_lock_fairness.cpp).
struct BuildLockConcurrencyTest {
	using Clock = std::chrono::steady_clock;
	static double msSince(Clock::time_point t) {
		return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
	}

	// Display worker kept meshing every displayed column, plus a renderer-side drain.
	struct BusyWorker {
		ChunkLoader& loader;
		std::mutex& drawMutex;
		std::queue<DisplayData*>& solids;
		std::queue<DisplayData*>& transparent;
		std::vector<glm::ivec2> displayed;
		std::atomic_bool hammer{true};
		std::atomic<long long> passes{0};
		std::thread busy, drain;
		BusyWorker(ChunkLoader& l, std::mutex& dm, std::queue<DisplayData*>& s, std::queue<DisplayData*>& t)
			: loader(l), drawMutex(dm), solids(s), transparent(t) {
			loader.getDisplayedChunksSnapshot(displayed);
			assert(!displayed.empty());
			busy = std::thread([this] {
				while (hammer) {
					for (auto pos : displayed) loader.markChunkDirty(pos);
					loader.scheduleDisplayUpdate();
					std::this_thread::sleep_for(std::chrono::microseconds(200));
				}
			});
			drain = std::thread([this] {
				while (hammer) {
					{
						std::lock_guard<std::mutex> lock(drawMutex);
						while (!solids.empty()) { delete solids.front(); solids.pop(); ++passes; }
						while (!transparent.empty()) { delete transparent.front(); transparent.pop(); }
					}
					std::this_thread::sleep_for(std::chrono::milliseconds(2));
				}
			});
		}
		void stop() {
			hammer = false;
			if (busy.joinable()) busy.join();
			if (drain.joinable()) drain.join();
		}
		~BusyWorker() { stop(); }
	};

	// (a) Several threads wait at the same time: each gets the lock within about one pass.
	static void concurrentWaiters() {
		Camera camera;
		ThreadPool pool(2);
		Chrono chrono;
		std::atomic_bool running{true};
		std::mutex drawMutex;
		std::queue<DisplayData*> solids, transparent;
		ChunkLoader loader(42, camera, pool, chrono, &running, drawMutex, solids, transparent);
		loader._renderDistance = 5;
		loader.loadChunks(camera.getChunkPosition(CHUNK_SIZE));
		BusyWorker worker(loader, drawMutex, solids, transparent);
		std::this_thread::sleep_for(std::chrono::milliseconds(200));

		Watchdog dog("concurrent waiters", 30);
		const int waiters = 4, rounds = 80;
		std::vector<double> worst(waiters, 0);
		auto windowStart = Clock::now();
		long long passesBefore = worker.passes.load();
		std::vector<std::thread> threads;
		for (int w = 0; w < waiters; ++w)
			threads.emplace_back([&, w] {
				for (int i = 0; i < rounds; ++i) {
					auto start = Clock::now();
					{ auto lock = loader.lockDisplayBuild(); }
					worst[w] = std::max(worst[w], msSince(start));
					std::this_thread::sleep_for(std::chrono::milliseconds(5 + w));
				}
			});
		for (auto& t : threads) t.join();
		double passMs = msSince(windowStart) / std::max(1LL, worker.passes.load() - passesBefore);
		long long passesDuring = worker.passes.load() - passesBefore;
		worker.stop();
		running = false;
		double overall = *std::max_element(worst.begin(), worst.end());
		std::cout << "concurrent waiters: worst wait " << overall << " ms, display pass ~" << passMs
		          << " ms, " << passesDuring << " publishes while waiting" << std::endl;
		assert(passesDuring > 5);                 // the worker really was busy meanwhile
		for (double ms : worst) assert(ms < 4 * passMs + 50);
		std::cout << "Several concurrent waiters all get the display build lock within about one pass passed" << std::endl;
	}

	static int dist(glm::ivec2 a, glm::ivec2 b) { return std::max(std::abs(a.x - b.x), std::abs(a.y - b.y)); }

	// (b) Batch eviction keeps the rules: displayed and player-modified chunks survive,
	// count goes back to the budget, farthest freed first.
	static void batchEviction() {
		Camera camera;
		ThreadPool pool(2);
		Chrono chrono;
		std::atomic_bool running{true};
		std::mutex drawMutex;
		std::queue<DisplayData*> solids, transparent;
		ChunkLoader loader(42, camera, pool, chrono, &running, drawMutex, solids, transparent);
		loader._renderDistance = 5;
		loader._countBudget = 5;
		glm::ivec2 a = camera.getChunkPosition(CHUNK_SIZE);
		loader.loadChunks(a);
		std::vector<glm::ivec2> displayedA;
		loader.getDisplayedChunksSnapshot(displayedA);
		assert(displayedA.size() >= 9);

		// Player edit in an old column that will leave the view.
		glm::ivec2 modified = a + glm::ivec2(-2, 0);
		assert(loader.getChunk(modified));
		assert(loader.setBlock(modified, {modified.x * CHUNK_SIZE + 8, 1024, modified.y * CHUNK_SIZE + 8}, STONE, true));

		// Direct calls: a displayed or modified chunk is never evicted.
		{
			auto lock = loader.lockDisplayBuild();
			std::lock_guard<std::recursive_mutex> edit(loader._blockEditMutex);
			int before = loader._chunksCount.load();
			assert(!loader.evictChunkAtLocked(a));
			assert(!loader.evictChunkAtLocked(modified));
			assert(loader._chunksCount.load() == before);
			assert(loader.getChunk(a) && loader.getChunk(modified));
		}
		assert(!loader.evictChunkAt(a));
		assert(loader.getChunk(a));

		// Walk 10 chunks away: the old area is no longer displayed.
		auto eye = camera.getWorldPosition();
		camera.setPos({-(eye.x + 10 * CHUNK_SIZE), -eye.y, -eye.z});
		glm::ivec2 b = camera.getChunkPosition(CHUNK_SIZE);
		assert(dist(a, b) == 10);
		loader.loadChunks(b);
		std::set<std::pair<int, int>> before;
		{
			std::lock_guard<std::mutex> lock(loader._chunksMutex);
			for (auto& kv : loader._chunks) before.insert({kv.first.x, kv.first.y});
		}
		loader.unloadChunks(b);

		std::vector<glm::ivec2> displayedB;
		loader.getDisplayedChunksSnapshot(displayedB);
		assert(!displayedB.empty());
		for (auto pos : displayedB) assert(loader.getChunk(pos));  // displayed survive
		assert(loader.getChunk(modified));                         // modified survives

		const int renderCells = 5 * 5;
		const int budget = renderCells + 5 + loader._modifiedCount.load();
		int count = loader._chunksCount.load();
		std::cout << "batch eviction: " << before.size() << " chunks -> " << count << ", budget " << budget << std::endl;
		assert((int)before.size() > budget);  // eviction really had work to do
		assert(count == budget);              // back to budget, not below

		// Farthest first: every evicted chunk is at least as far as every evictable survivor.
		std::set<std::pair<int, int>> displayedSet;
		for (auto pos : displayedB) displayedSet.insert({pos.x, pos.y});
		int nearestEvicted = 1 << 30, farthestKept = -1;
		for (auto [x, z] : before) {
			glm::ivec2 pos(x, z);
			Chunk* chunk = loader.getChunk(pos);
			if (!chunk) nearestEvicted = std::min(nearestEvicted, dist(pos, b));
			else if (!displayedSet.count({x, z}) && !chunk->getModified())
				farthestKept = std::max(farthestKept, dist(pos, b));
		}
		assert(nearestEvicted != (1 << 30));
		assert(farthestKept <= nearestEvicted);

		// Direct evict of the modified chunk, now out of view: still refused.
		assert(!displayedSet.count({modified.x, modified.y}));
		assert(!loader.evictChunkAt(modified));
		{
			auto lock = loader.lockDisplayBuild();
			std::lock_guard<std::recursive_mutex> edit(loader._blockEditMutex);
			assert(!loader.evictChunkAtLocked(modified));
		}
		assert(loader.getChunk(modified) && loader._chunksCount.load() == count);

		// Direct evict of a plain, undisplayed chunk does free it.
		for (auto [x, z] : before) {
			glm::ivec2 pos(x, z);
			Chunk* chunk = loader.getChunk(pos);
			if (chunk && !displayedSet.count({x, z}) && !chunk->getModified() && !chunk->isBuilding()) {
				int n = loader._chunksCount.load();
				assert(loader.evictChunkAt(pos));
				assert(!loader.getChunk(pos));
				assert(loader._chunksCount.load() == n - 1);
				break;
			}
		}
		running = false;
		{ auto wait = loader.lockDisplayBuild(); }
		std::cout << "Batch eviction keeps displayed and modified chunks and frees farthest first passed" << std::endl;
	}

	// (c) Concurrent eviction + rebuild + waiters while the worker is busy, then shutdown
	// with a waiter: nothing deadlocks and the worker still publishes afterwards.
	static void noDeadlock() {
		Camera camera;
		ThreadPool pool(2);
		Chrono chrono;
		std::atomic_bool running{true};
		std::mutex drawMutex;
		std::queue<DisplayData*> solids, transparent;
		ChunkLoader loader(42, camera, pool, chrono, &running, drawMutex, solids, transparent);
		loader._renderDistance = 5;
		loader._countBudget = -100000; // every enforceCountBudget takes the batch locks
		glm::ivec2 a = camera.getChunkPosition(CHUNK_SIZE);
		loader.loadChunks(a);
		BusyWorker worker(loader, drawMutex, solids, transparent);

		{
			Watchdog dog("concurrent eviction + rebuild + waiters", 30);
			std::atomic_bool go{true};
			std::vector<std::thread> threads;
			for (int t = 0; t < 2; ++t)
				threads.emplace_back([&, t] {  // evict around, displayed ones included (must be refused)
					for (int i = 0; go; ++i) {
						glm::ivec2 pos = a + glm::ivec2((i + t) % 7 - 3, (i / 7 + t) % 7 - 3);
						std::this_thread::sleep_for(std::chrono::milliseconds(1));  // paced: hot loops starve each other on the unfair mutex
						loader.evictChunkAt(pos);
						loader.enforceCountBudget();
					}
				});
			threads.emplace_back([&] {
				while (go) {
					loader.rebuildDisplayDataNow();
					std::this_thread::sleep_for(std::chrono::milliseconds(5));
				}
			});
			threads.emplace_back([&] {
				while (go) {
					std::this_thread::sleep_for(std::chrono::milliseconds(1));
					auto lock = loader.lockDisplayBuild();
					std::lock_guard<std::recursive_mutex> edit(loader._blockEditMutex);
				}
			});
			threads.emplace_back([&] {  // the player keeps editing meanwhile
				for (int i = 0; go; ++i) {
					loader.setBlock(a, {a.x * CHUNK_SIZE + 8, 1024 + i % 8, a.y * CHUNK_SIZE + 8}, (i & 1) ? STONE : AIR, true);
					std::this_thread::sleep_for(std::chrono::milliseconds(1));  // edits come at frame rate, not in a hot loop
				}
			});
			std::this_thread::sleep_for(std::chrono::seconds(3));
			go = false;
			for (auto& t : threads) t.join();
		}
		// Every displayed chunk survived the storm.
		for (auto pos : worker.displayed) assert(loader.getChunk(pos));

		// The display worker was not left giving way forever.
		{
			Watchdog dog("display worker progress after contention", 20);
			long long p = worker.passes.load();
			while (worker.passes.load() < p + 3) std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}

		// Shutdown while a waiter exists: the waiter still gets the lock.
		{
			Watchdog dog("shutdown with a waiter", 20);
			std::atomic_bool got{false};
			std::thread waiter([&] {
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
				auto lock = loader.lockDisplayBuild();
				got = true;
			});
			running = false;
			waiter.join();
			assert(got);
			{ auto lock = loader.lockDisplayBuild(); }
			loader.rebuildDisplayDataNow();  // no-op once stopped, must not block
		}
		worker.stop();
		std::cout << "No deadlock under concurrent eviction, rebuild, waiters and shutdown passed" << std::endl;
	}
};

int main(int argc, char** argv) {
	std::string only = argc > 1 ? argv[1] : "";
	if (only.empty() || only == "waiters") BuildLockConcurrencyTest::concurrentWaiters();
	if (only.empty() || only == "eviction") BuildLockConcurrencyTest::batchEviction();
	if (only.empty() || only == "deadlock") BuildLockConcurrencyTest::noDeadlock();
	std::cout << "Build lock concurrency checks passed" << std::endl;
	std::_Exit(0); // skip loader teardown, like build_lock_fairness.cpp
}
