#include "World.hpp"
#include "Placement.hpp"

World::World(int seed, ThreadPool &pool, Chrono &chrono)
	: seed(seed),
	  camera(),
	  noise(seed),
	  chunkMgr(seed, &_running, camera, chrono, pool),
	  player(camera, chunkMgr)
{
	chunkMgr.setPlacementOccupancyTest([this](ivec3 cell) {
		if (placement::playerOccupies(cell, player.position(), player.height())) return true;
		for (size_t i = 1; i < entities.size(); ++i)
			if (placement::playerOccupies(cell, entities[i].position, entities[i].sneaking ? SNEAK_HEIGHT : PLAYER_HEIGHT)) return true;
		const float fraction = fallingFraction(glfwGetTime());
		for (const auto &b : fallingBlocks)
			if (placement::fallingBlockOccupies(cell, b.x, glm::mix(b.previousY, b.y, fraction), b.z)) return true;
		return false;
	});
}

World::~World()
{
	stop();
}

void World::start(bool placeOnGround, bool background)
{
	_running = true;
	if (placeOnGround)
		chunkMgr.initSpawn();
	else if (!background)
		chunkMgr.loadColumnUnderCamera(); // a saved position: its ground, before gravity runs
	// The spawn is placed through the camera; from here the player owns the position.
	player.setPosition(camera.getWorldPosition() - glm::dvec3(0.0f, EYE_HEIGHT, 0.0f));
	entities[0].position = player.position();
	splashDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(LOADING_SPLASH_MS);
	// The orchestrator runs on its own thread so it doesn't consume a pool worker.
	_chunkThread = std::thread(&World::chunkWorker, this);
}

void World::stop()
{
	{
		std::lock_guard<std::mutex> g(_runningMutex);
		_running = false;
	}
	if (_chunkThread.joinable())
		_chunkThread.join();
}

bool World::isRunning()
{
	std::lock_guard<std::mutex> lockGuard(_runningMutex);
	return _running;
}

void World::loadNextChunks(ivec2 newCamChunk)
{
	_chrono.startChrono(0, "Load chunks");

	// Safer sequencing at low render distances:
	// 1) Load new chunks for the new camera center
	// 2) Then unload chunks outside the radius
	// This avoids transient empty displayed sets while a build is occurring.
	// This already runs on the chunk orchestration thread. Keep pool workers
	// available for subchunk jobs, including configurations with one worker.
	if (isRunning()) chunkMgr.loadChunks(newCamChunk);
	if (isRunning()) chunkMgr.unloadChunks(newCamChunk);

	_chrono.stopChrono(0);
	_chrono.printChrono(0);
}

void World::chunkWorker()
{
	bool firstIteration = true;
	auto lastPass = std::chrono::steady_clock::now();
	ivec2 oldCamChunk = camera.getChunkPosition(CHUNK_SIZE);
	dvec3 oldCamPos = camera.getPosition();

	while (isRunning())
	{
		dvec3 newCamPos = camera.getPosition();
		if (oldCamPos != newCamPos || firstIteration)
		{
			// Check new chunk position for necessary updates to chunks
			ivec2 camChunk = camera.getChunkPosition(CHUNK_SIZE);
			if (firstIteration)
			{
				_chrono.startChrono(0, "Load chunks");
				chunkMgr.loadChunks(camChunk);
				_chrono.stopChrono(0);
				_chrono.printChronos();
				firstIteration = false;
				lastPass = std::chrono::steady_clock::now();
			}
			else if (generationEnabled && (oldCamChunk != camChunk ||
				int(std::floor(-oldCamPos.y / CHUNK_SIZE)) != int(std::floor(-newCamPos.y / CHUNK_SIZE))))
			{
				loadNextChunks(camChunk);
				lastPass = std::chrono::steady_clock::now();
			}
			oldCamPos = newCamPos;
			oldCamChunk = camChunk;
		}
		// Until the loading screen can end, redo the pass if a cancelled one left
		// it unfinished, as a move would. After a complete pass this finds no work.
		if (passRequested.exchange(false) || (!chunkMgr.firstPassPublished()
			&& std::chrono::steady_clock::now() - lastPass > std::chrono::seconds(2)))
		{
			loadNextChunks(camera.getChunkPosition(CHUNK_SIZE));
			lastPass = std::chrono::steady_clock::now();
		}
		// Camera movement needs no busy polling between frames.
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
	}
}
