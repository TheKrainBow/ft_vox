#include "World.hpp"
#include <cassert>
#include <iostream>

bool isWSL() { return false; }

// Back to menu / Create world: worlds are destroyed while chunks are still
// generating, and the next world reuses the same thread pool.
int main()
{
	ThreadPool pool(4);
	Chrono chrono;
	for (int seed : {42, -7, 123456})
	{
		auto world = std::make_unique<World>(seed, pool, chrono);
		world->start(true);
		std::this_thread::sleep_for(std::chrono::milliseconds(400));
		assert(world->isRunning());
		world->stop();
		assert(!world->isRunning());
		world->chunkMgr.snapshotDebugCounters();
		assert(*world->chunkMgr.getCachedChunksCountPtr() > 0);
		world.reset();
	}
	// "Generating world..." ends when the first full loading pass is published.
	{
		World world(42, pool, chrono);
		world.start(true);
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
		while (!world.chunkMgr.firstPassPublished() && std::chrono::steady_clock::now() < deadline)
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
		assert(world.chunkMgr.firstPassPublished());
	}
	// A large render distance ends loading once the area of a distance 15 is shown;
	// the rest streams in afterwards.
	{
		World world(42, pool, chrono);
		world.chunkMgr.setRenderDistance(63);
		world.start(true);
		const auto start = std::chrono::steady_clock::now();
		while (!world.chunkMgr.firstPassPublished() && std::chrono::steady_clock::now() - start < std::chrono::seconds(60))
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
		assert(world.chunkMgr.firstPassPublished());
		std::cout << "Render distance 63 loaded its first area in "
			<< std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() << " s" << std::endl;
	}
	// The pool still runs tasks once the worlds are gone.
	assert(pool.enqueue([] { return 7; }).get() == 7);
	std::cout << "World start, stop and rebuild on a shared pool passed" << std::endl;
}
