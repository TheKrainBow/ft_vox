#include "ChunkLoader.hpp"
#include "OceanUpdates.hpp"
#include "GenerationPriority.hpp"
#include "PerfLog.hpp"
#include "Reveal.hpp"

static inline int mod_floor(int a, int b) {
	int r = a % b;
	return (r < 0) ? r + b : r;
}
static inline int floor_div(int a, int b) {
	int q = a / b, r = a % b;
	return (r && ((r < 0) != (b < 0))) ? (q - 1) : q;
}

ChunkLoader::ChunkLoader(
	int seed,
	Camera &camera,
	ThreadPool &pool,
	Chrono &chronoHelper,
	std::atomic_bool *isRunning,
	std::mutex &sharedDrawDataMutex,
	std::queue<DisplayData *>	&solidStagedDataQueue,
	std::queue<DisplayData *>	&transparentStagedDataQueue,
	CaveWaterSettings caveWaterSettings,
	LavaSettings lavaSettings,
	CaveGenerationSettings caveSettings,
	OreGenerationConfig oreConfig
)
:
_sharedDrawDataMutex(sharedDrawDataMutex),
_camera(camera),
_chronoHelper(chronoHelper),
_threadPool(pool),
_buildingDisplay(false),
_isRunning(isRunning),
_perlinGenerator(seed),
_caveGen(seed, caveSettings),
_caveWaterGen(seed, caveWaterSettings),
_lavaGen(seed, lavaSettings),
_oreGen(seed, std::move(oreConfig)),
_solidStagedDataQueue(solidStagedDataQueue),
_transparentStagedDataQueue(transparentStagedDataQueue)
{
	initData();
	_displayWorker = std::thread([this] {
		lowerCurrentThreadPriority(); // meshing must not preempt frames either
		for (;;) {
			{
				std::unique_lock<std::mutex> lock(_displayWakeMutex);
				auto woken = [this] { return _displayStop || _displayRequested; };
				// A throttled pass still owes a publish: wake up for it unprompted.
				if (_publishOwed) _displayWake.wait_for(lock, PUBLISH_INTERVAL, woken);
				else _displayWake.wait(lock, woken);
				if (_displayStop) return;
				_displayRequested = false;
			}
			// Let a waiting loader take _displayBuildMutex first (see lockDisplayBuild).
			while (_loaderWaitsForBuild.load() && getIsRunning())
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			updateFillData(true);
		}
	});
}

ChunkLoader::~ChunkLoader()
{
	_tearingDown = true; // the display worker drops its meshing batch
	{
		std::lock_guard<std::mutex> lock(_displayWakeMutex);
		_displayStop = true;
	}
	_displayWake.notify_one();
	quitStep("chunks: waiting for the display worker");
	_displayWorker.join();
	quitStep("chunks: freeing columns");
	std::lock_guard<std::mutex> lock(_chunksMutex);
	for (auto it = _chunks.begin(); it != _chunks.end(); it++)
	{
		it->second->freeSubChunks();
		delete it->second;
	}
	{
		std::lock_guard<std::mutex> lk(_sharedDrawDataMutex);
		while (_solidStagedDataQueue.size())
		{
			auto *tmp = _solidStagedDataQueue.front();
			_solidStagedDataQueue.pop();
			if (tmp)
				delete tmp;
		}
		while (_transparentStagedDataQueue.size())
		{
			auto *tmp = _transparentStagedDataQueue.front();
			_transparentStagedDataQueue.pop();
			if (tmp)
				delete tmp;
		}
	}
}

// --- Init methods ---
void ChunkLoader::initData()
{
	_chunksMemoryUsage = 0;
	_renderDistance = RENDER_DISTANCE;
	_currentRender = 0;
	_maxRender = 400;
	_countBudget = EXTRA_CACHE_CHUNKS;
	_modifiedCount = 0;
	// Initialize debug snapshot mirrors
	_dbg_chunksMemoryUsage = 0;
	_dbg_renderDistance = _renderDistance.load();
	_dbg_currentRender = 0;
	_dbg_chunksCount = 0;
	_dbg_displayedCount = 0;
	_dbg_modifiedCount = 0;
}

void ChunkLoader::loadColumnUnderCamera()
{
	// Build the spawn chunk at full resolution so decorative plants
	// (grass/flowers) are present immediately on first load.
	// Using a coarse LOD here caused sparse or missing flora until
	// the chunk was later reloaded/refined.
	Chunk* first = loadChunk(0, 0, 0, _camera.getChunkPosition(CHUNK_SIZE), RESOLUTION);
	if (first) {
		// Build faces immediately and push a synchronous display build so first frame has geometry
		first->sendFacesToDisplay();
		updateFillData();
		// No refinement needed: loaded at full RESOLUTION.
	}
}

void ChunkLoader::initSpawn()
{
	// Load first chunk under the player, and pop their position on top of it
	ivec2 chunkPos = _camera.getChunkPosition(CHUNK_SIZE);
	vec3 worldPos  = _camera.getWorldPosition();
	loadColumnUnderCamera();
	// Spawn on the water surface rather than the sea floor.
	TopBlock topBlock = findTopBlockY(chunkPos, {worldPos.x, worldPos.z}, true);
	const dvec3 camPos = _camera.getPosition();

	// Place camera: feet on ground
	_camera.setPos({camPos.x - 0.5, -(topBlock.height + 1 + EYE_HEIGHT), camPos.z - 0.5});
}

// Edits (queue if chunk not ready)
bool ChunkLoader::setBlockOrQueue(ivec2 chunkPos, ivec3 worldPos, BlockType value, bool byPlayer, bool spill) {
	std::unique_lock<std::recursive_mutex> editLock(_blockEditMutex,std::try_to_lock);
	if (!editLock.owns_lock()) {
		{
			std::lock_guard<std::mutex> lock(_pendingMutex);
			_pendingEdits[chunkPos].push_back({worldPos,value,byPlayer,spill});
		}
		scheduleDisplayUpdate();
		return false;
	}
	auto chunk = getChunk(chunkPos);
	if (!chunk) {
		std::lock_guard<std::mutex> lk(_pendingMutex);
		_pendingEdits[chunkPos].push_back({worldPos, value, byPlayer, spill});
		return false;
	}

	// A subscribed column may only have metadata so far. Even edits
	// above the natural layers must wait until it can publish a mesh.
	if (!chunk->hasBlockData() || chunk->needsGeneration(floor_div(worldPos.y, CHUNK_SIZE))) {
		std::lock_guard<std::mutex> lk(_pendingMutex);
		_pendingEdits[chunkPos].push_back({worldPos, value, byPlayer, spill});
		return false;
	}

	bool written = setBlock(chunkPos, worldPos, value, byPlayer, spill);
	if (written && byPlayer) {
		markBlockDirty(worldPos, true);
		scheduleDisplayUpdate();
	}
	return written;
}

bool ChunkLoader::playerSetBlock(ivec2 chunkPos, ivec3 worldPos, BlockType value) {
	if (_server.edit) {
		_server.edit(worldPos, value);
		if (value==FIRE || (_perlinGenerator.dimension==Dimension::Nether && isWater(value))) return true;
		// On a shared grid the server must still see what was submerged when
		// the break arrived. Predicting WATER here would turn its break into AIR.
		if (_server.mode == ServerLink::HOST && (value != AIR || waterlogged(getBlock(chunkPos, worldPos))))
			return true;
	}
	value = ocean::placed(value, getBlock(chunkPos, worldPos));
	bool ok = setBlockOrQueue(chunkPos, worldPos, value, true);
	if (ok && !serverLinked()) {
		if (value == TALL_BASE) setBlockOrQueue(chunkPos, worldPos + ivec3(0, 1, 0), TALL_TOP, true);
		auto col = [](ivec3 q) { return ivec2(glm::floor(glm::dvec2(q.x, q.z) / double(CHUNK_SIZE))); };
		ocean::update(
			worldPos, [&](ivec3 q) { return getBlock(col(q), q); },
			[&](ivec3 q, char b) { setBlockOrQueue(col(q), q, b, true); });
	}
	return ok;
}

// Only full-resolution columns get edits: written into coarse layers, they would be
// lost when those refine. Called before the blocks generate: the edits wait for them.
void ChunkLoader::reportLoaded(Chunk &chunk) {
	if (!serverLinked() || chunk.getResolution() != 1) return;
	const ivec2 pos = chunk.getPosition();
	{
		std::lock_guard<std::mutex> lock(_subscribedMutex);
		if (!_subscribed.insert(pos).second) return;
	}
	if (_server.mode == ServerLink::REMOTE) _server.column(pos, true);
	else for (auto &[p, block] : _server.editsOf(pos)) setBlockOrQueue(pos, p, block, /*byPlayer=*/true);
}

void ChunkLoader::reportEvicted(ivec2 pos) {
	if (!serverLinked()) return;
	{
		std::lock_guard<std::mutex> lock(_subscribedMutex);
		if (!_subscribed.erase(pos)) return;
	}
	if (_server.mode == ServerLink::REMOTE) _server.column(pos, false);
}

std::optional<char> ChunkLoader::leafBlock(ivec3 p) {
	if (p.y < 0) return AIR;
	const ivec2 c = LeafDecay::column(p);
	// A restored or queued edit may already own this cell. Wait until it has
	// reached the blocks before using it as a bridge or removing it.
	{
		std::lock_guard<std::mutex> lock(_pendingMutex);
		auto it = _pendingEdits.find(c);
		if (it != _pendingEdits.end())
			for (const auto &edit : it->second)
				if (edit.worldPos == p) return std::nullopt;
	}
	Chunk *chunk = getChunk(c);
	if (!chunk || !chunk->hasBlockData() || chunk->getResolution() != 1 ||
		chunk->needsGeneration(p.y / CHUNK_SIZE)) return std::nullopt;
	auto *sc = chunk->getSubChunk(p.y / CHUNK_SIZE);
	return sc ? sc->getBlock({mod_floor(p.x, CHUNK_SIZE), p.y % CHUNK_SIZE, mod_floor(p.z, CHUNK_SIZE)}) : AIR;
}

void ChunkLoader::stepLeaves(const std::function<void(ivec3)> &removed) {
	if (_server.mode == ServerLink::REMOTE) return;
	std::unique_lock<std::recursive_mutex> lock(_blockEditMutex, std::try_to_lock);
	if (!lock.owns_lock()) return;
	_leaves.step([this](ivec3 p) { return leafBlock(p); },
		[this](ivec3 p) { return getChunk(LeafDecay::column(p))->editedCells.count(p); },
		[&](ivec3 p) {
			if (setBlock(LeafDecay::column(p), p, AIR, true) && removed) removed(p);
		});
}

bool ChunkLoader::fullyLoaded(ivec2 pos) {
	Chunk *chunk = getChunk(pos);
	return chunk && chunk->getResolution() == 1 && chunk->hasBlockData();
}

void ChunkLoader::stepLiquids(std::vector<std::pair<ivec3, BlockType>> &changed) {
	stepWater(/*deferWhenBusy=*/true, &changed);
}

// Edits (queue if chunk not ready)
void ChunkLoader::applyPendingFor(const ivec2& pos) {
	std::lock_guard<std::recursive_mutex> editLock(_blockEditMutex);
	auto* chunk = getChunk(pos);
	if (!chunk || !chunk->hasBlockData()) return;
	std::vector<PendingBlock> edits;
	{
		std::lock_guard<std::mutex> lock(_pendingMutex);
		auto it = _pendingEdits.find(pos);
		if (it == _pendingEdits.end()) return;
		// Leave unfinished layers in their original order, ahead of any new
		// queued clicks. Only drain the layers whose terrain has arrived.
		auto& waiting = it->second;
		auto end = std::remove_if(waiting.begin(), waiting.end(), [&](const PendingBlock& edit) {
			if (chunk->needsGeneration(floor_div(edit.worldPos.y, CHUNK_SIZE))) return false;
			edits.push_back(edit);
			return true;
		});
		waiting.erase(end, waiting.end());
		if (waiting.empty()) _pendingEdits.erase(it);
	}
	for (const auto& edit : edits) {
		if (setBlock(pos, edit.worldPos, edit.value, edit.byPlayer, edit.spill) && edit.byPlayer)
			markBlockDirty(edit.worldPos, true);
	}
	if (!edits.empty()) {
		_leaves.loaded(pos);
		scheduleDisplayUpdate();
	}
}

// Single chunk loader
Chunk *ChunkLoader::ensureChunk(ivec2 pos, int resolution)
{
	Chunk *chunk = nullptr;

	// First, try to find an existing chunk quickly
	{
		std::lock_guard<std::mutex> lk(_chunksMutex);
		auto it = _chunks.find(pos);
		if (it != _chunks.end())
			chunk = it->second;
	}

	if (chunk)
	{
		if (chunk->getResolution() > resolution) upgradeColumns({{chunk, resolution}});
		applyPendingFor(pos);
		// Touch LRU for recently used chunk
		touchLRU(pos);
	}
	else
	{
		PerlinMap *pMap = _perlinGenerator.getPerlinMap(pos, resolution);
		Chunk *newChunk = new Chunk(pos, pMap, _caveGen, *this, _threadPool, resolution);

		bool inserted = false;
		{
			std::lock_guard<std::mutex> lk(_chunksMutex);
			auto [it, didInsert] = _chunks.emplace(pos, newChunk);
			if (didInsert)
			{
				chunk = newChunk;
				inserted = true;
			}
			else
			{
				chunk = it->second;
			}
		}

		if (!inserted)
		{
			delete newChunk;
		}
		else
		{
			// Heavy init outside the map lock so neighbors created later can find us.
			reportLoaded(*chunk); // before its blocks: edits that arrive meanwhile are queued
			chunk->loadBlocks();
			waterChunkLoaded(*chunk);
			chunk->getNeighbors();

			_chunksMemoryUsage.fetch_add(chunk->getMemorySize(), std::memory_order_relaxed);
			// Insert into LRU as most-recent entry
			touchLRU(pos);
			++_chunksCount;
			applyPendingFor(pos);
		}
	}
	return chunk;
}

void ChunkLoader::loadHidden(ivec2 pos)
{
	if (!getIsRunning()) return;
	ensureChunk(pos, 1);
	enforceCountBudget();
}

std::vector<ivec2> ChunkLoader::setPlayerCenters(const std::vector<ivec2> &centers, int radius)
{
	std::vector<std::pair<int, ivec2>> byDistance;
	std::unordered_set<ivec2, ivec2_hash> pins;
	for (ivec2 c : centers)
		for (int dz = -radius; dz <= radius; ++dz)
			for (int dx = -radius; dx <= radius; ++dx)
				if (pins.insert(c + ivec2(dx, dz)).second) byDistance.push_back({std::max(std::abs(dx), std::abs(dz)), c + ivec2(dx, dz)});
	std::sort(byDistance.begin(), byDistance.end(), [](auto &a, auto &b) { return a.first < b.first; });
	{
		std::lock_guard<std::mutex> lock(_centersMutex);
		_playerCenters = centers;
		_playerRadius = radius;
		_pinned = std::move(pins);
	}
	std::vector<ivec2> out;
	for (auto &[d, c] : byDistance) out.push_back(c);
	return out;
}

bool ChunkLoader::pinned(ivec2 column)
{
	std::lock_guard<std::mutex> lock(_centersMutex);
	return _pinned.count(column) != 0;
}

// Within `range` columns of the camera or of a server player.
bool ChunkLoader::nearCenter(ivec2 c, int range)
{
	const ivec2 cam = _camera.getChunkPosition(CHUNK_SIZE);
	if (std::max(std::abs(c.x - cam.x), std::abs(c.y - cam.y)) <= range) return true;
	std::lock_guard<std::mutex> lock(_centersMutex);
	for (ivec2 p : _playerCenters)
		if (std::max(std::abs(c.x - p.x), std::abs(c.y - p.y)) <= std::min(range, _playerRadius)) return true;
	return false;
}

Chunk *ChunkLoader::loadChunk(int x, int z, int render, const ivec2 &chunkPos, int resolution)
{
	ivec2 pos = {chunkPos.x - render / 2 + x, chunkPos.y - render / 2 + z};
	Chunk *chunk = ensureChunk(pos, resolution);

	bool displayInserted = false;
	{
		std::lock_guard<std::mutex> lk(_displayedChunksMutex);
		auto [it, inserted] = _displayedChunks.emplace(pos, chunk);
		if (!inserted) it->second = chunk;
		else {
			++_displayedCount;
			displayInserted = true;
		}
	}

	// If this chunk just became displayed again (from cache), refresh its flowers
	if (displayInserted) {
		rescanFlowersForChunk(pos);
	}

	// Ensure a freshly created chunk becomes visible: build its mesh once
	// and coalesce a display update. Skip if already meshed.
	if (chunk && !chunk->isReady()) {
		chunk->sendFacesToDisplay();
		scheduleDisplayUpdate();
	}

	// Enforce chunk count budget after any load
	enforceCountBudget();
	// unloadChunk();
	return chunk;
}

void ChunkLoader::upgradeColumns(const std::vector<std::pair<Chunk*, int>>& columns) {
	if (columns.empty()) return;
	_perfUpgrades += int(columns.size());
	// Edits and display passes wait for the whole batch: no edit lands in a layer
	// being rebuilt, and no pass meshes it half built.
	auto buildLock = lockDisplayBuild();
	std::lock_guard<std::recursive_mutex> editLock(_blockEditMutex);
	std::vector<size_t> before;
	std::vector<std::future<void>> jobs;
	for (auto [chunk, resolution] : columns) {
		before.push_back(chunk->getMemorySize());
		chunk->updateResolution(resolution, jobs);
	}
	// wait(), not get(): on shutdown the pool drops queued tasks.
	for (auto& job : jobs) job.wait();
	for (size_t i = 0; i < columns.size(); ++i) {
		Chunk* chunk = columns[i].first;
		if (chunk->getMemorySize() > before[i])
			_chunksMemoryUsage.fetch_add(chunk->getMemorySize() - before[i]);
		waterChunkLoaded(*chunk);
		reportLoaded(*chunk);
	}
	std::vector<Chunk*> upgraded;
	for (auto [chunk, resolution] : columns) upgraded.push_back(chunk);
	remeshWithNeighbors(upgraded);
	scheduleDisplayUpdate();
}

void ChunkLoader::remeshWithNeighbors(const std::vector<Chunk*>& columns) {
	// A neighbor still culled against the old coarse blocks would show the sky
	// through faces that became visible.
	std::unordered_set<ivec2, ivec2_hash> positions;
	for (Chunk* chunk : columns)
		for (ivec2 d : {ivec2(0, 0), ivec2(1, 0), ivec2(-1, 0), ivec2(0, 1), ivec2(0, -1)})
			positions.insert(chunk->getPosition() + d);
	std::vector<std::future<void>> meshes;
	for (ivec2 pos : positions)
		if (Chunk* chunk = getChunk(pos); chunk && chunk->hasBlockData())
			meshes.push_back(_threadPool.enqueue([chunk] { chunk->sendFacesToDisplay(); }));
	for (auto& mesh : meshes) mesh.wait();
	{
		// Those full meshes cover the marks the rebuild just left (edits wait for editLock).
		std::lock_guard<std::mutex> lock(_dirtyMutex);
		for (ivec2 pos : positions) {
			_dirtyChunks.erase(pos);
			_dirtyLayers.erase(pos);
		}
	}
}

// Allocate column metadata first; terrain is generated by the global layer queue.
Chunk* ChunkLoader::prepareStreamingChunk(ivec2 pos, int resolution) {
	Chunk* chunk = getChunk(pos);
	if (!chunk) {
		auto* map = _perlinGenerator.getPerlinMap(pos, resolution);
		auto created = std::make_unique<Chunk>(pos, map, _caveGen, *this, _threadPool, resolution);
		{
			std::lock_guard<std::mutex> lock(_chunksMutex);
			auto inserted = _chunks.emplace(pos, created.get());
			chunk = inserted.first->second;
			if (inserted.second) {
				created.release();
				++_chunksCount;
			}
		}
		chunk->getNeighbors(false);
	} else if (chunk->getResolution() > resolution && !chunk->hasBlockData()) {
		// No layers yet: only the map and resolution change, and the layers generate
		// at the new detail. Columns with blocks are the caller's (upgradeColumns).
		std::vector<std::future<void>> none;
		std::lock_guard<std::recursive_mutex> editLock(_blockEditMutex);
		chunk->updateResolution(resolution, none);
	}
	reportLoaded(*chunk); // before its layers generate: the server's edits wait for them
	bool redisplayed;
	{
		std::lock_guard<std::mutex> lock(_displayedChunksMutex);
		redisplayed = _displayedChunks.emplace(pos, chunk).second;
		if (redisplayed) ++_displayedCount;
	}
	touchLRU(pos);
	if (redisplayed && chunk->hasBlockData()) {
		rescanFlowersForChunk(pos);
		scheduleDisplayUpdate();
	}
	return chunk;
}

// Rank subchunks across all columns instead of finishing columns bottom-to-top.
void ChunkLoader::loadChunks(ivec2 chunkPos) {
	const int renderDistance = _renderDistance.load();
	if (renderDistance <= 0) return;
	const auto perfStart = perf::Clock::now();
	size_t perfLayers = 0;
	double perfMapsMs = 0, perfPrepareMs = 0;
	_perfUpgrades = 0;
	auto perfMs = [](perf::Clock::time_point since) {
		return std::chrono::duration<double, std::milli>(perf::Clock::now() - since).count();
	};
	// Steps of a pass, to locate stalls: height maps, column preparation
	// (resolution upgrades wait for a display pass), then generation.
	auto perfSteps = [&](const char* end) {
		std::printf("[perf] %6.1fs loading pass: %zu layers generated in %.0f ms (maps %.0f, prepare %.0f with %d upgrades)%s\n",
			perf::secondsSinceStart(), perfLayers, perfMs(perfStart), perfMapsMs, perfPrepareMs, _perfUpgrades.load(), end);
		std::fflush(stdout);
	};
	_threshold = std::numeric_limits<int>::max();
	_currentRender = 0;
	const int radius = std::max(0, (renderDistance - 1) / 2);
	// upgrade: a finer resolution for a shown column, generated beside its layers.
	struct Candidate { Chunk* chunk; int layer; int upgrade = 0; PerlinMap* map = nullptr; };
	std::vector<Candidate> pending;
	struct Upgrade { int resolution; PerlinMap* map; size_t expected;
		std::vector<std::pair<int, std::unique_ptr<SubChunk>>> layers; };
	std::unordered_map<ivec2, Upgrade, ivec2_hash> upgrading;
	std::vector<Chunk*> upgradesReady;
	// Cancelled upgrades: the shown layers stay, so the writes kept for them go there.
	auto dropUpgrades = [&] {
		std::lock_guard<std::recursive_mutex> editLock(_blockEditMutex);
		for (auto& entry : upgrading) {
			Chunk* chunk = getChunk(entry.first);
			if (!chunk) continue;
			for (auto& [worldPos, value] : chunk->endUpgrade()) setBlock(entry.first, worldPos, value, false);
		}
		upgrading.clear();
	};
	const int lodDistance = _lodDistance.load();
	auto ringResolution = [lodDistance](int ring) {
		int resolution = RESOLUTION;
		if (lodDistance <= 0) return resolution;
		for (int threshold = lodDistance; ring >= threshold && resolution < CHUNK_SIZE;) {
			resolution = std::min(CHUNK_SIZE, resolution * 2);
			if (threshold > std::numeric_limits<int>::max() / 2) break;
			threshold *= 2;
		}
		return resolution;
	};
	// Build missing height/biome maps on the pool first: the ring loop below would
	// otherwise compute them one by one while the workers idle. Each task uses a
	// private NoiseGenerator, since sampling rewrites the generator's noise settings.
	// Columns needing finer detail get a finer map built aside: the shown column
	// keeps its map until the upgrade is swapped in.
	std::unordered_map<ivec2, std::unique_ptr<PerlinMap>, ivec2_hash> finerMaps;
	const size_t seed = _perlinGenerator.getSeed();
	{
		std::vector<std::future<void>> built;
		for (int dz = -radius; dz <= radius; ++dz) for (int dx = -radius; dx <= radius; ++dx) {
			ivec2 pos = chunkPos + ivec2(dx, dz);
			int resolution = ringResolution(std::max(std::abs(dx), std::abs(dz)));
			if (_perlinGenerator.hasPerlinMap(pos)) {
				Chunk* chunk = getChunk(pos);
				if (!chunk || chunk->getResolution() <= resolution) continue;
				auto& slot = finerMaps[pos]; // node-based map: the reference stays valid
				built.push_back(_threadPool.enqueue([this, pos, resolution, seed, &slot] {
					if (!getIsRunning()) return;
					NoiseGenerator noise(seed);
					noise.dimension = _perlinGenerator.dimension;
					slot.reset(noise.buildPerlinMap(pos, CHUNK_SIZE, resolution));
				}));
				continue;
			}
			built.push_back(_threadPool.enqueue([this, pos, resolution, seed] {
				if (!getIsRunning()) return; // world torn down: drop queued work
				NoiseGenerator noise(seed);
				noise.dimension = _perlinGenerator.dimension;
				_perlinGenerator.insertPerlinMap(noise.buildPerlinMap(pos, CHUNK_SIZE, resolution));
			}));
		}
		// wait(), not get(): on shutdown the pool drops queued tasks.
		for (auto& result : built) result.wait();
		perfMapsMs = perfMs(perfStart);
	}
	const auto perfPrepareStart = perf::Clock::now();
	// Prepare nearer columns first so metadata work remains local as well.
	for (int ring = 0; ring <= radius && getIsRunning(); ++ring) {
		const int resolution = ringResolution(ring);
		if (REBUILD_LOD_UPGRADES) {
			std::vector<ivec2> rebuild;
			for (int dz = -ring; dz <= ring; ++dz) for (int dx = -ring; dx <= ring; ++dx) {
				if (std::max(std::abs(dx), std::abs(dz)) != ring) continue;
				Chunk* chunk = getChunk(chunkPos + ivec2(dx, dz));
				if (chunk && chunk->hasBlockData() && chunk->getResolution() > resolution
					&& !chunk->getModified() && !chunk->isBuilding())
					rebuild.push_back(chunkPos + ivec2(dx, dz));
			}
			if (!rebuild.empty()) {
				auto buildLock = lockDisplayBuild();
				std::lock_guard<std::recursive_mutex> editLock(_blockEditMutex);
				for (ivec2 pos : rebuild) {
					Chunk* chunk = nullptr;
					{
						std::lock_guard<std::mutex> lock(_displayedChunksMutex);
						auto it = _displayedChunks.find(pos);
						if (it != _displayedChunks.end()) {
							chunk = it->second;
							_displayedChunks.erase(it);
							--_displayedCount;
						}
					}
					if (evictChunkAtLocked(pos)) {
						clearFlowerScanMarksFor(pos);
						continue;
					}
					if (chunk) { // kept: shown again, upgraded below
						std::lock_guard<std::mutex> lock(_displayedChunksMutex);
						if (_displayedChunks.emplace(pos, chunk).second) ++_displayedCount;
					}
				}
			}
		}
		for (int dz = -ring; dz <= ring; ++dz) for (int dx = -ring; dx <= ring; ++dx) {
			if (std::max(std::abs(dx), std::abs(dz)) != ring) continue;
			const ivec2 pos = chunkPos + ivec2(dx, dz);
			auto finer = finerMaps.find(pos);
			if (finer != finerMaps.end() && finer->second) {
				Chunk* existing = getChunk(pos);
				// No layers to keep shown (or rebuilt): refine the shared map now.
				if (!existing || !existing->hasBlockData()) _perlinGenerator.adoptPerlinMap(*finer->second);
			}
			auto* chunk = prepareStreamingChunk(pos, resolution);
			if (chunk->getResolution() > resolution) {
				// Shown column needing finer detail (LOD setting, or the player came
				// closer): its finer layers queue like new ones, by the same priority;
				// the coarse column stays shown until they are all in.
				auto& slot = finerMaps[pos];
				if (!slot) {
					NoiseGenerator noise(seed);
						noise.dimension = _perlinGenerator.dimension;
					slot.reset(noise.buildPerlinMap(pos, CHUNK_SIZE, resolution));
				}
				auto* map = slot.get();
				chunk->beginUpgrade(map);
				const int top = Chunk::maxGenerationLayer(map);
				upgrading[pos] = Upgrade{resolution, map, size_t(top + 1), {}};
				for (int layer = 0; layer <= top; ++layer) pending.push_back(Candidate{chunk, layer, resolution, map});
				continue;
			}
			for (int layer = 0; layer <= chunk->maxGenerationLayer(); ++layer)
				if (chunk->needsGeneration(layer)) pending.push_back(Candidate{chunk, layer});
		}
		if (hasMoved(chunkPos)) {
			dropUpgrades();
			perfPrepareMs = perfMs(perfPrepareStart);
			if (perf::enabled() && perfMs(perfStart) > 100) perfSteps(" (cancelled while preparing: player moved)");
			return;
		}
	}
	perfPrepareMs = perfMs(perfPrepareStart);
	{
		std::lock_guard<std::mutex> lock(_plannedMutex);
		for (const auto& candidate : pending) {
			if (candidate.upgrade) continue; // its column shows coarse layers meanwhile
			auto pos = candidate.chunk->getPosition();
			_plannedLayers.insert({pos.x, candidate.layer, pos.y});
		}
	}
	// Keep every worker busy without a batch barrier: about two jobs per worker
	// stay queued, each layer installs as soon as it is ready, and priorities are
	// re-sorted at each refill so camera moves reorder the remaining work.
	const size_t inFlightTarget = std::max(size_t(1), _threadPool.workerCount() * 2);
	struct Job { Candidate candidate; std::future<std::unique_ptr<SubChunk>> result; };
	std::vector<Job> inFlight;
	bool moved = false;
	// Swaps finished upgrades in, then meshes them with their neighbors, all
	// before the display can publish one without the other.
	auto adoptUpgrades = [&](std::vector<Chunk*>& ready) {
		auto buildLock = lockDisplayBuild();
		std::lock_guard<std::recursive_mutex> editLock(_blockEditMutex);
		for (Chunk* chunk : ready) {
			auto it = upgrading.find(chunk->getPosition());
			const size_t before = chunk->getMemorySize();
			std::vector<int> layers;
			for (const auto& entry : it->second.layers) layers.push_back(entry.first);
			PerlinMap* shared = _perlinGenerator.adoptPerlinMap(*it->second.map);
			chunk->adoptResolution(it->second.resolution, shared, it->second.layers);
			for (auto& [worldPos, value] : chunk->endUpgrade()) setBlock(chunk->getPosition(), worldPos, value, false);
			reportLoaded(*chunk); // full resolution now: the server's edits apply below
			const size_t after = chunk->getMemorySize();
			if (after > before) _chunksMemoryUsage.fetch_add(after - before);
			else _chunksMemoryUsage.fetch_sub(before - after);
			upgrading.erase(it);
			// Per layer, as installs do: liquids were scanned on the generation workers.
			std::sort(layers.begin(), layers.end());
			for (int layer : layers) waterChunkLoaded(*chunk, layer);
			applyPendingFor(chunk->getPosition());
		}
		_perfUpgrades += int(ready.size());
		remeshWithNeighbors(ready);
		ready.clear();
		scheduleDisplayUpdate();
	};
	while ((!pending.empty() && !moved) || !inFlight.empty()) {
		// Swapping upgrades in blocks this thread for a while: queue deeper so the
		// workers keep generating meanwhile.
		const size_t target = upgrading.empty() ? inFlightTarget : inFlightTarget * 4;
		size_t count = moved || !getIsRunning() || inFlight.size() >= target ? 0 :
			std::min(target - inFlight.size(), pending.size());
		if (count) {
			glm::vec3 eye = _camera.getWorldPosition();
			glm::vec3 forward = _camera.getDirection();
			Frustum frustum;
			bool hasFrustum;
			{
				std::lock_guard<std::mutex> lock(_frustumMutex);
				hasFrustum = _hasCachedFrustum;
				frustum = _cachedFrustum;
			}
			auto priority = [&](const Candidate& candidate) {
				auto pos = candidate.chunk->getPosition();
				return generationPriority({pos.x, candidate.layer, pos.y}, eye, forward,
				                          hasFrustum ? &frustum : nullptr);
			};
			const ivec2 camChunk = _camera.getChunkPosition(CHUNK_SIZE);
			auto key = [&](const Candidate& candidate) {
				return std::make_pair(pastLoadingArea(candidate.chunk->getPosition(), camChunk), priority(candidate));
			};
			std::partial_sort(pending.begin(), pending.begin() + count, pending.end(),
				[&](const Candidate& a, const Candidate& b) { return key(a) < key(b); });
			for (size_t i = 0; i < count; ++i) {
				auto task = pending[i];
				inFlight.push_back({task, _threadPool.enqueue([this, task] {
					// World torn down: skip the layer, the install loop discards it anyway.
					if (!getIsRunning()) return std::unique_ptr<SubChunk>();
					return task.upgrade ? task.chunk->generateLayer(task.layer, task.upgrade, task.map)
					                    : task.chunk->generateLayer(task.layer);
				})});
			}
			pending.erase(pending.begin(), pending.begin() + count);
		}
		if (inFlight.empty()) break; // shutting down with nothing queued
		// Install whatever is ready; if nothing is, block on the oldest job.
		// Every job is joined before returning: tasks hold raw Chunk pointers.
		bool installed = false;
		for (size_t i = 0; i < inFlight.size();) {
			auto& job = inFlight[i];
			if (i > 0 || installed) {
				if (job.result.wait_for(std::chrono::seconds(0)) != std::future_status::ready) { ++i; continue; }
			} else {
				job.result.wait();
			}
			if (getIsRunning() && job.candidate.upgrade) {
				auto& upgrade = upgrading[job.candidate.chunk->getPosition()];
				upgrade.layers.emplace_back(job.candidate.layer, job.result.get());
				++perfLayers;
				if (upgrade.layers.size() == upgrade.expected) upgradesReady.push_back(job.candidate.chunk);
			} else if (getIsRunning()) {
				auto generated = job.result.get();
				auto task = job.candidate;
				// No _displayBuildMutex: the display worker holds it for whole passes and
				// starved installs. Block data swaps under SubChunk::_dataMutex; a column
				// meshed mid-install is remeshed, since install marks it dirty.
				std::lock_guard<std::recursive_mutex> editLock(_blockEditMutex);
				size_t before = task.chunk->getMemorySize();
				task.chunk->installLayer(task.layer, std::move(generated));
				++perfLayers;
				{
					std::lock_guard<std::mutex> lock(_plannedMutex);
					auto pos = task.chunk->getPosition();
					_plannedLayers.erase({pos.x, task.layer, pos.y});
				}
				_chunksMemoryUsage.fetch_add(task.chunk->getMemorySize() - before);
				waterChunkLoaded(*task.chunk, task.layer);
				applyPendingFor(task.chunk->getPosition());
			}
			// On shutdown the pool may drop queued tasks: wait() returns on the
			// broken promise and the result is discarded.
			inFlight.erase(inFlight.begin() + i);
			installed = true;
		}
		// Swap finished upgrades in batches: each one holds the display build.
		if (upgradesReady.size() >= UPGRADE_BATCH || (!upgradesReady.empty() && inFlight.empty()))
			adoptUpgrades(upgradesReady);
		scheduleDisplayUpdate();
		moved = moved || hasMoved(chunkPos);
	}
	if (!upgradesReady.empty() && getIsRunning()) adoptUpgrades(upgradesReady);
	dropUpgrades();
	{
		// Release every layer still waiting on this pass (cancelled jobs included).
		std::lock_guard<std::mutex> lock(_plannedMutex);
		_plannedLayers.clear();
	}
	if (perf::enabled() && (perfLayers || perfMs(perfStart) > 100)) {
		perfSteps(moved ? " (cancelled: player moved)" : "");
		std::lock_guard<std::mutex> lock(_dirtyMutex);
		_perfPassStart = perfStart;
		_perfPassPending = true;
	}
	if (!moved && getIsRunning()) {
		std::lock_guard<std::mutex> lock(_dirtyMutex);
		_firstPassPending = !_firstPassPublished;
	}
	scheduleDisplayUpdate();
	_currentRender = renderDistance;
	enforceCountBudget();
}

bool ChunkLoader::waitsForNeighbors(ivec2 pos, int layer) {
	std::lock_guard<std::mutex> lock(_plannedMutex);
	if (_plannedLayers.empty()) return false;
	for (auto n : {std::array<int, 3>{pos.x + 1, layer, pos.y}, {pos.x - 1, layer, pos.y},
	               {pos.x, layer, pos.y + 1}, {pos.x, layer, pos.y - 1},
	               {pos.x, layer + 1, pos.y}, {pos.x, layer - 1, pos.y}})
		if (_plannedLayers.count(n)) return true;
	return false;
}

void ChunkLoader::unloadChunks(ivec2 newCamChunk)
{

	std::vector<ivec2> toErase;
	{
		std::lock_guard<std::mutex> lk(_displayedChunksMutex);
		for (auto &kv : _displayedChunks)
		{
			if (!getIsRunning())
				break ;
			Chunk *chunk = kv.second;
			if (!chunk) continue;
			ivec2 chunkPos = chunk->getPosition();
			if (std::abs(chunkPos.x - newCamChunk.x) > _renderDistance.load(std::memory_order_relaxed) / 2
				|| std::abs(chunkPos.y - newCamChunk.y) > _renderDistance.load(std::memory_order_relaxed) / 2)
			{
				toErase.push_back(kv.first);
			}
		}
		for (const auto& key : toErase)
		{
			if (!getIsRunning())
				break ;
			auto it2 = _displayedChunks.find(key);
			if (it2 != _displayedChunks.end()) {
				if (it2->second) it2->second->revealed = false; // rises again when back in range
				_displayedChunks.erase(it2);
				--_displayedCount;
			}
			// Allow re-scan of flowers when this chunk becomes displayed again
			clearFlowerScanMarksFor(key);
		}
	}
	scheduleDisplayUpdate();
	// After display set shrinks, re-check cache pressure
	enforceCountBudget();
}

// Check if player moved
bool ChunkLoader::hasMoved(const ivec2 &oldPos)
{
	// Debounce movement: only signal a cancel if movement exceeds 1 chunk
	// away from the load center. This avoids restarting rings too aggressively
	// when sprinting or moving quickly.
	ivec2 camChunk = _camera.getChunkPosition(CHUNK_SIZE);
	int dx = std::abs((int)std::floor(oldPos.x) - (int)std::floor(camChunk.x));
	int dz = std::abs((int)std::floor(oldPos.y) - (int)std::floor(camChunk.y));
	return (std::max(dx, dz) > 1);
}

// Update data to be rendered
void ChunkLoader::updateFillData(bool incremental)
{
	// Other callers (rebuildDisplayDataNow, startup) would starve behind the worker too.
	auto buildLock = std::this_thread::get_id() == _displayWorker.get_id()
		? std::unique_lock<std::mutex>(_displayBuildMutex) : lockDisplayBuild();
	// If the engine is shutting down, skip any deferred heavy work
	if (!getIsRunning()) {
		return;
	}
	// Avoid piling up heavy builds and starving the render thread
	if (_buildingDisplay.exchange(true))
		return;
	std::vector<ivec2> pending;
	{
		std::lock_guard<std::mutex> lock(_pendingMutex);
		for (const auto& entry : _pendingEdits) pending.push_back(entry.first);
	}
	for (auto pos : pending) {
		auto* chunk=getChunk(pos);
		if (chunk && !chunk->isBuilding()) applyPendingFor(pos);
	}
	updateLeafColumns();
	bool urgent = flushDirtyChunks(incremental);
	if (_oreView)
		collectOres();
	// Background meshing runs every pass, but the world buffer is rebuilt and
	// re-uploaded whole: publish it at most once per PUBLISH_INTERVAL while
	// loading or while water flows. Player edits and full rebuilds publish at once.
	auto now = std::chrono::steady_clock::now();
	if (incremental && !urgent && now - _lastPublish < PUBLISH_INTERVAL) {
		_publishOwed = true;
		_buildingDisplay = false;
		return;
	}
	_publishOwed = false;
	_lastPublish = now;
	bool firstPassDone;
	{
		std::lock_guard<std::mutex> lock(_dirtyMutex);
		firstPassDone = _firstPassPending;
	}
	DisplayData *fillData = new DisplayData();
	DisplayData *transparentData = new DisplayData();
	const BuildCoverage coverage = buildFacesToDisplay(fillData, transparentData, true);
	bool published = false;
	// If the build produced no draw commands at all, skip publishing this
	// empty frame to avoid wiping renderer buffers and causing a blank frame.
	if (fillData->indirectBufferData.empty() && transparentData->indirectBufferData.empty())
	{
		delete fillData;
		delete transparentData;
		forgetDisplayLayout(); // the renderer never sees this build: start the next one whole
	}
	else
	{
		std::lock_guard<std::mutex> lk(_sharedDrawDataMutex);
		// Replace stale staged snapshots so edits are visible on the next upload.
		fillData->urgent = urgent;
		// A replaced build's slot changes carry over (InstanceArena.hpp).
		while (!_solidStagedDataQueue.empty()) {
			fillData->urgent = fillData->urgent || _solidStagedDataQueue.front()->urgent; // keep a replaced edit urgent
			mergeDisplayData(*fillData, *_solidStagedDataQueue.front());
			delete _solidStagedDataQueue.front(); _solidStagedDataQueue.pop();
		}
		while (!_transparentStagedDataQueue.empty()) {
			mergeDisplayData(*transparentData, *_transparentStagedDataQueue.front());
			delete _transparentStagedDataQueue.front(); _transparentStagedDataQueue.pop();
		}
		_solidStagedDataQueue.emplace(fillData);
		_transparentStagedDataQueue.emplace(transparentData);
		published = true;
	}
	// The loading screen ends on a publish that holds the whole first pass, or
	// the area within LOADING_RADIUS (render distances above 15 keep streaming).
	const int nearRadius = std::min(LOADING_RADIUS, (_renderDistance.load() - 1) / 2);
	const size_t nearColumns = size_t(2 * nearRadius + 1) * size_t(2 * nearRadius + 1);
	if (published && !_firstPassPublished
		&& ((firstPassDone && coverage.hidden == 0) || coverage.nearShown >= nearColumns)) {
		std::lock_guard<std::mutex> lock(_dirtyMutex);
		_firstPassPending = false;
		_firstPassPublished = true;
		_animateReveals = true; // the first load appears behind the loading screen, unanimated
	}
	if (perf::enabled()) {
		std::lock_guard<std::mutex> lock(_dirtyMutex);
		if (_perfPassPending && _dirtyChunks.empty() && _urgentLayers.empty()) {
			_perfPassPending = false;
			std::printf("[perf] %6.1fs loading pass meshed and published %.0f ms after it started\n", perf::secondsSinceStart(),
				std::chrono::duration<double, std::milli>(perf::Clock::now() - _perfPassStart).count());
			std::fflush(stdout);
		}
	}
	_buildingDisplay = false;
}

// Vertices, indirect buffers, ssbo building
ChunkLoader::BuildCoverage ChunkLoader::buildFacesToDisplay(DisplayData* fillData, DisplayData* transparentFillData, bool reuse) {
	// snapshot displayed chunks
	if (!getIsRunning())
		return {};
	std::vector<Chunk *> snapshot;
	{
		std::lock_guard<std::mutex> lk(_displayedChunksMutex);
		snapshot.reserve(_displayedChunks.size());
		for (auto &kv : _displayedChunks) snapshot.push_back(kv.second);
	}
	// Build a fresh visible subchunk snapshot locally, then swap it in atomically
	std::unordered_map<glm::ivec2, std::unordered_set<int>, ivec2_hash> nextDisplayedSubY;
	std::unordered_map<glm::ivec2, uint32_t, ivec2_hash> nextRevealMs;

	// A column is revealed once every layer from its lowest surface point upward
	// has its first mesh; until then it is not drawn at all, so plants and
	// partial layers cannot show before it (Reveal.hpp). Later remeshes (flowing
	// water) never hide it again.
	auto readyToReveal = [](Chunk* c) {
		for (int layer = c->lowestSurfaceLayer(); layer <= c->maxGenerationLayer(); ++layer)
			if (!c->layerMeshed(layer)) return false;
		return true;
	};
	const uint32_t now = revealClockMs();
	bool revealedAny = false;
	BuildCoverage coverage;
	const ivec2 camChunk = _camera.getChunkPosition(CHUNK_SIZE);
	const uint64_t build = ++_displayBuilds;
	bool full = !reuse || _solidArena.capacity == 0 || _transparentArena.capacity == 0;
	fillData->allColumnsChanged = !reuse;
	if (!reuse) _columnMeshes.clear();
	std::vector<std::pair<Chunk*, ColumnMesh*>> shown;
	shown.reserve(snapshot.size());
	auto snapshotColumn = [](Chunk* chunk, ColumnMesh& mesh) {
		chunk->snapshotDisplayData(mesh.solidVerts, mesh.solidCmds, mesh.solidOrigins, mesh.transparentVerts,
			mesh.transparentCmds, mesh.transparentOrigins, mesh.solidMeta, mesh.transparentMeta, &mesh.revision);
	};

	for (const auto& c : snapshot) {
		if (!getIsRunning())
			return {};

		if (!c->revealed) {
			if (!readyToReveal(c)) { ++coverage.hidden; continue; }
			// The first load happens behind the splash screen: no animation.
			c->revealMs = _animateReveals && _riseAnimation ? std::max(1u, (now + REVEAL_DELAY_MS) & REVEAL_CLOCK_MASK) : 0u;
			c->revealed = true;
			revealedAny = true;
		}
		uint32_t reveal = c->revealMs;
		if (reveal && revealClockDiff(now, reveal) >= int32_t(REVEAL_RISE_MS))
			c->revealMs = reveal = 0; // risen: later remeshes never replay it
		nextRevealMs[c->getPosition()] = reveal;
		if (reuse) {
			auto known = _columnMeshes.find(c->getPosition());
			if (known == _columnMeshes.end() || known->second.revision != c->meshRevision()
				|| known->second.revision == 0 || reveal != 0)
				fillData->changedColumns.push_back(c->getPosition());
		}
		const ivec2 offset = c->getPosition() - camChunk;
		if (std::max(std::abs(offset.x), std::abs(offset.y)) <= LOADING_RADIUS)
			++coverage.nearShown;
		ColumnMesh& mesh = _columnMeshes[c->getPosition()];
		mesh.build = build;
		mesh.fresh = full || mesh.revision != c->meshRevision() || mesh.revision == 0;
		if (mesh.fresh) snapshotColumn(c, mesh);
		shown.push_back({c, &mesh});
	}
	if (!getIsRunning()) return {};

	// Columns no longer shown free their slots.
	for (auto it = _columnMeshes.begin(); it != _columnMeshes.end();) {
		if (it->second.build == build) { ++it; continue; }
		fillData->changedColumns.push_back(it->first);
		_solidArena.release(it->second.solid);
		_transparentArena.release(it->second.transparent);
		it = _columnMeshes.erase(it);
	}
	// Remeshed columns keep their slot if they still fit. A full buffer grows and
	// one mostly dead space is packed: both are GPU copies, so only remeshed
	// columns leave the CPU (a full rebuild re-sent ~100 MB in one frame).
	if (!full) {
		auto place = [](InstanceArena& arena, InstanceArena::Slot& slot, uint32_t count) {
			if (!arena.place(slot, count)) {
				arena.grow(InstanceArena::slotSize(count));
				arena.place(slot, count);
			}
		};
		for (auto& [chunk, mesh] : shown)
			if (mesh->fresh) {
				place(_solidArena, mesh->solid, uint32_t(mesh->solidVerts.size()));
				place(_transparentArena, mesh->transparent, uint32_t(mesh->transparentVerts.size()));
			}
		auto compact = [&](InstanceArena& arena, InstanceArena::Slot ColumnMesh::*member, DisplayData* out) {
			if (!arena.fragmented()) return;
			std::vector<InstanceArena::Slot*> slots;
			for (auto& [chunk, mesh] : shown)
				if ((mesh->*member).capacity) slots.push_back(&(mesh->*member));
			out->moves = arena.compact(std::move(slots));
		};
		compact(_solidArena, &ColumnMesh::solid, fillData);
		compact(_transparentArena, &ColumnMesh::transparent, transparentFillData);
	}
	if (full) {
		uint32_t solidEnd = 0, transparentEnd = 0;
		for (auto& [chunk, mesh] : shown) {
			mesh->solid = {solidEnd, InstanceArena::slotSize(uint32_t(mesh->solidVerts.size()))};
			mesh->transparent = {transparentEnd, InstanceArena::slotSize(uint32_t(mesh->transparentVerts.size()))};
			solidEnd += mesh->solid.capacity;
			transparentEnd += mesh->transparent.capacity;
		}
		_solidArena.reset(solidEnd);
		_transparentArena.reset(transparentEnd);
		fillData->vertexData.assign(_solidArena.capacity, 0);
		transparentFillData->vertexData.assign(_transparentArena.capacity, 0);
	}
	fillData->fullInstances = transparentFillData->fullInstances = full;
	fillData->instanceCapacity = _solidArena.capacity;
	transparentFillData->instanceCapacity = _transparentArena.capacity;
	struct LeafDraw { float distance2; DrawArraysIndirectCommand cmd; vec4 origin; uint32_t meta; };
	std::vector<LeafDraw> leaves;
	const vec3 eye = _camera.getWorldPosition();
	auto place = [full](DisplayData* out, const InstanceArena::Slot& slot, std::vector<int>& verts) {
		if (full) std::copy(verts.begin(), verts.end(), out->vertexData.begin() + slot.offset);
		else if (!verts.empty()) {
			out->patches.push_back({slot.offset, uint32_t(verts.size()), uint32_t(out->patchData.size())});
			out->patchData.insert(out->patchData.end(), verts.begin(), verts.end());
		}
		std::vector<int>().swap(verts);
	};
	for (auto& [chunk, mesh] : shown) {
		if (mesh->fresh) {
			place(fillData, mesh->solid, mesh->solidVerts);
			place(transparentFillData, mesh->transparent, mesh->transparentVerts);
		}
		const uint32_t reveal = nextRevealMs[chunk->getPosition()];
		auto emit = [reveal, &leaves, eye](DisplayData* out, const InstanceArena::Slot& slot, const std::vector<DrawArraysIndirectCommand>& cmds,
			const std::vector<vec4>& origins, const std::vector<uint32_t>& meta) {
			for (size_t i = 0; i < cmds.size(); ++i) {
				auto cmd = cmds[i];
				cmd.baseInstance += slot.offset;
				const uint32_t bits = (meta[i] & 0xFu) | (reveal << 4);
				if (meta[i] & LEAF_DRAW) {
					const vec3 delta = vec3(origins[i]) + vec3(CHUNK_SIZE * 0.5f) - eye;
					leaves.push_back({dot(delta, delta), cmd, origins[i], bits});
					continue;
				}
				out->indirectBufferData.push_back(cmd);
				out->ssboData.push_back(origins[i]);
				out->drawMeta.push_back(bits);
			}
		};
		emit(fillData, mesh->solid, mesh->solidCmds, mesh->solidOrigins, mesh->solidMeta);
		emit(transparentFillData, mesh->transparent, mesh->transparentCmds, mesh->transparentOrigins, mesh->transparentMeta);
		// Plants have their own mesh, so a plant-only subchunk has no terrain
		// draw commands. Include all loaded layers once this chunk has terrain
		// in the display snapshot (also allowing transparent-only terrain).
		if (!mesh->solidCmds.empty() || !mesh->transparentCmds.empty()) {
			std::vector<int> subs;
			chunk->getSubIndices(subs);
			nextDisplayedSubY[chunk->getPosition()].insert(subs.begin(), subs.end());
		}
	}

	// Reorder commands only on display builds. The instance arena stays in place.
	std::stable_sort(leaves.begin(), leaves.end(), [](const LeafDraw& a, const LeafDraw& b) {
		return a.distance2 < b.distance2;
	});
	transparentFillData->leafDraws = leaves.size();
	for (const auto& leaf : leaves) {
		transparentFillData->indirectBufferData.push_back(leaf.cmd);
		transparentFillData->ssboData.push_back(leaf.origin);
		transparentFillData->drawMeta.push_back(leaf.meta);
	}

	if (revealedAny) ++_revealRevision;
	fillData->revealRevision = transparentFillData->revealRevision = _revealRevision;

	// Publish the freshly built visible subchunk snapshot atomically
	{
		std::lock_guard<std::mutex> lk(_sharedDrawDataMutex);
		if (nextDisplayedSubY != _lastDisplayedSubY || nextRevealMs != _lastRevealMs) ++_displaySetRevision;
		_lastDisplayedSubY.swap(nextDisplayedSubY);
		_lastRevealMs.swap(nextRevealMs);
	}
	return coverage;
}

// Dirty chunks management
bool ChunkLoader::flushDirtyChunks(bool incremental) {
	// Snapshot candidates before ranking: never inspect chunk/subchunk state
	// while holding the dirty lock used by concurrent edits and generation.
	std::vector<std::pair<ivec2, std::set<int>>> candidates;
	if (incremental) {
		std::lock_guard<std::mutex> lock(_dirtyMutex);
		if (_urgentLayers.empty()) {
			for (auto pos : _dirtyChunks) {
				auto layers = _dirtyLayers.find(pos);
				candidates.emplace_back(pos, layers == _dirtyLayers.end() ?
				                        std::set<int>{} : layers->second);
			}
		}
	}
	// Best priority of each displayable dirty column; the top ones mesh in parallel.
	std::vector<std::pair<GenerationPriority, ivec2>> ranked;
	// Layers waiting for planned neighbors, and columns with nothing but such layers.
	std::unordered_map<ivec2, std::set<int>, ivec2_hash> deferred;
	std::unordered_set<ivec2, ivec2_hash> waiting;
	if (!candidates.empty()) {
		auto eye = _camera.getWorldPosition();
		auto forward = _camera.getDirection();
		Frustum frustum;
		bool hasFrustum;
		{
			std::lock_guard<std::mutex> lock(_frustumMutex);
			frustum = _cachedFrustum;
			hasFrustum = _hasCachedFrustum;
		}
		for (const auto& candidate : candidates) {
			auto* chunk = getChunk(candidate.first);
			if (!chunk || !chunk->hasBlockData()) continue;
			std::vector<int> layers;
			chunk->getSubIndices(layers);
			bool haveBest = false;
			GenerationPriority best{};
			for (int layer : layers) {
				if (!candidate.second.empty() && !candidate.second.count(layer)) continue;
				// Dirty neighboring layers may not have arrived yet. They must
				// not promote a distant column using geometry it cannot display.
				if (chunk->needsGeneration(layer)) continue;
				if (waitsForNeighbors(candidate.first, layer)) {
					deferred[candidate.first].insert(layer);
					continue;
				}
				auto priority = generationPriority({candidate.first.x, layer, candidate.first.y},
				                                   eye, forward, hasFrustum ? &frustum : nullptr);
				if (!haveBest || priority < best) {
					haveBest = true;
					best = priority;
				}
			}
			if (haveBest) ranked.emplace_back(best, candidate.first);
			else if (deferred.count(candidate.first)) waiting.insert(candidate.first);
		}
		size_t keep = std::min(ranked.size(), std::max(size_t(1), _threadPool.workerCount()));
		const ivec2 camChunk = _camera.getChunkPosition(CHUNK_SIZE);
		std::partial_sort(ranked.begin(), ranked.begin() + keep, ranked.end(),
			[&](const auto& a, const auto& b) {
				return std::make_pair(pastLoadingArea(a.second, camChunk), a.first)
					< std::make_pair(pastLoadingArea(b.second, camChunk), b.first);
			});
		ranked.resize(keep);
	}

	std::vector<std::pair<ivec2, std::set<int>>> jobs;
	bool urgent = false;
	// Per job: layers left out of an "all layers" job because they wait.
	std::vector<std::set<int>> excluded;
	bool more = false;
	{
		std::lock_guard<std::mutex> lk(_dirtyMutex);
		if (incremental && !_urgentLayers.empty()) {
			urgent = true;
			// Publish player changes together before unrelated background columns.
			for (auto& entry : _urgentLayers) {
				auto layers = std::move(entry.second);
				auto dirty = _dirtyLayers.find(entry.first);
				if (dirty != _dirtyLayers.end()) {
					layers.insert(dirty->second.begin(), dirty->second.end());
					_dirtyLayers.erase(dirty);
					_dirtyChunks.erase(entry.first);
				}
				// Keep a queued full rebuild: it may contain generation changes
				// outside the edited layers.
				jobs.emplace_back(entry.first, std::move(layers));
				excluded.emplace_back();
			}
			_urgentLayers.clear();
		} else {
			auto take = [&](ivec2 pos) {
				std::set<int> layers;
				auto dirty = _dirtyLayers.find(pos);
				bool all = dirty == _dirtyLayers.end();
				if (!all) {
					layers = std::move(dirty->second);
					_dirtyLayers.erase(dirty);
				}
				_dirtyChunks.erase(pos);
				_urgentLayers.erase(pos);
				std::set<int> skip;
				auto wait = deferred.find(pos);
				if (wait != deferred.end()) {
					// Waiting layers stay dirty; the rest of the column meshes now.
					skip = wait->second;
					for (int layer : skip) layers.erase(layer);
					_dirtyChunks.insert(pos);
					_dirtyLayers[pos].insert(skip.begin(), skip.end());
					if (!all && layers.empty()) return; // an empty set would mean "all"
				}
				jobs.emplace_back(pos, std::move(layers));
				excluded.push_back(all ? std::move(skip) : std::set<int>{});
			};
			// Bound background work so an edit never waits for a whole world batch:
			// an incremental pass takes only the best columns, one per worker.
			if (incremental && !ranked.empty()) {
				for (const auto& entry : ranked)
					if (_dirtyChunks.count(entry.second)) take(entry.second);
			} else if (incremental) {
				// Columns without data drain one per pass; waiting ones wait.
				for (auto pos : _dirtyChunks)
					if (!waiting.count(pos)) { take(pos); break; }
			} else {
				while (!_dirtyChunks.empty()) take(*_dirtyChunks.begin());
			}
		}
		// Columns only waiting for neighbors need no new pass: the install of a
		// neighbor or the end of the loading pass schedules one.
		more = !_urgentLayers.empty();
		for (auto pos : _dirtyChunks)
			if (!waiting.count(pos)) { more = true; break; }
	}
	// One job per column: two threads never mesh the same chunk, which could
	// publish a mesh missing a just-installed layer. This thread works through the
	// list itself and pool tasks only help, so a busy pool (generation, a blocked
	// worker) never delays publishing a player edit. A helper that starts late
	// finds no work and exits without touching the loader.
	struct MeshWork {
		ChunkLoader* loader;
		std::vector<std::pair<ivec2, Chunk*>> jobs;
		std::vector<std::set<int>> layers, excluded;
		std::atomic_size_t next{0}, done{0};
		void run() {
			for (size_t i; (i = next.fetch_add(1)) < jobs.size(); ++done) {
				Chunk* chunk = jobs[i].second;
				// Holding a job keeps the loader alive (its thread waits for done);
				// once the loader is being destroyed, the rest of the batch is skipped.
				if (!chunk || loader->_tearingDown) continue;
				if (layers[i].empty() && !excluded[i].empty()) {
					// "All layers but the waiting ones", resolved at mesh time.
					std::vector<int> all;
					chunk->getSubIndices(all);
					for (int layer : all)
						if (!excluded[i].count(layer)) layers[i].insert(layer);
					if (layers[i].empty()) continue;
				}
				chunk->sendFacesToDisplay(layers[i].empty() ? nullptr : &layers[i]);
			}
		}
	};
	auto work = std::make_shared<MeshWork>();
	work->loader = this;
	for (size_t i = 0; i < jobs.size(); ++i) {
		work->jobs.emplace_back(jobs[i].first, getChunk(jobs[i].first));
		work->layers.push_back(std::move(jobs[i].second));
		work->excluded.push_back(std::move(excluded[i]));
	}
	for (size_t i = 1; i < work->jobs.size() && i < _threadPool.workerCount(); ++i)
		_threadPool.enqueue([work] { work->run(); });
	work->run();
	// Jobs other threads already took must finish before the display build reads them.
	while (work->done.load() < work->jobs.size()) std::this_thread::yield();
	if (incremental && more) scheduleDisplayUpdate();
	return urgent;
}

// See-through leaves cost every pass a face between each pair of leaves: only
// the rings near the player have them. A column crossing the edge is remeshed.
void ChunkLoader::updateLeafColumns() {
	const int rings = _leafDistance.load();
	const ivec2 center = _camera.getChunkPosition(CHUNK_SIZE);
	std::unordered_set<ivec2, ivec2_hash> wanted;
	for (int dz = -rings; rings > 0 && dz <= rings; ++dz)
		for (int dx = -rings; dx <= rings; ++dx) wanted.insert(center + ivec2(dx, dz));
	auto set = [&](ivec2 pos, bool fancy) {
		Chunk* chunk = getChunk(pos);
		if (!chunk || chunk->fancyLeaves.exchange(fancy) == fancy) return;
		if (!chunk->hasBlockData()) return; // the first mesh reads the flag
		auto layers = chunk->leafLayers();
		if (layers.empty()) return;
		std::lock_guard<std::mutex> lock(_dirtyMutex);
		// Preserve a pending whole-column rebuild and any outstanding edits.
		if (_dirtyChunks.insert(pos).second || _dirtyLayers.count(pos))
			_dirtyLayers[pos].insert(layers.begin(), layers.end());
	};
	for (ivec2 pos : wanted) set(pos, true);
	for (ivec2 pos : _fancyLeafColumns)
		if (!wanted.count(pos)) set(pos, false);
	_fancyLeafColumns = std::move(wanted);
}

void ChunkLoader::markChunkDirty(const ivec2& pos) {
	std::lock_guard<std::mutex> lk(_dirtyMutex);
	_dirtyChunks.insert(pos);
	_dirtyLayers.erase(pos);
}

void ChunkLoader::markLayerDirty(const ivec2& pos, int layer) {
	std::lock_guard<std::mutex> lock(_dirtyMutex);
	for (int dx = -1; dx <= 1; ++dx) for (int dz = -1; dz <= 1; ++dz) {
		ivec2 neighbor = pos + ivec2(dx, dz);
		bool inserted = _dirtyChunks.insert(neighbor).second;
		if (inserted || _dirtyLayers.count(neighbor))
			for (int dy = -1; dy <= 1; ++dy) _dirtyLayers[neighbor].insert(layer + dy);
	}
}

void ChunkLoader::markBlockDirty(const ivec3& worldPos, bool urgent) {
	std::lock_guard<std::mutex> lk(_dirtyMutex);
	// Faces and liquid corner heights sample adjacent cells, including diagonals.
	// Include vertical neighbors at subchunk boundaries as well.
	for (int dx = -1; dx <= 1; ++dx)
		for (int dz = -1; dz <= 1; ++dz) {
			ivec2 pos(floor_div(worldPos.x + dx, CHUNK_SIZE),
			          floor_div(worldPos.z + dz, CHUNK_SIZE));
			bool inserted = _dirtyChunks.insert(pos).second;
			for (int dy = -1; dy <= 1; ++dy) {
				int layer = floor_div(worldPos.y + dy, CHUNK_SIZE);
				if (inserted || _dirtyLayers.count(pos)) _dirtyLayers[pos].insert(layer);
				if (urgent) _urgentLayers[pos].insert(layer);
			}
		}
}

// Shared data getters
Chunk *ChunkLoader::getChunk(const ivec2& pos) {
	Chunk* c = nullptr;
	{
		std::lock_guard<std::mutex> lock(_chunksMutex);
		auto it = _chunks.find(pos);
		if (it != _chunks.end()) c = it->second;
	}
	if (c) touchLRU(pos);
	return c;
}

SubChunk* ChunkLoader::getSubChunk(ivec3 &position) {
	Chunk* c = nullptr;
	{
		std::lock_guard<std::mutex> lk(_chunksMutex);
		auto it = _chunks.find(ivec2(position.x, position.z));
		if (it != _chunks.end()) c = it->second;
	}
	return c ? c->getSubChunk(position.y) : nullptr;
}

BlockType ChunkLoader::getBlock(ivec2 chunkPos, ivec3 worldPos) {
	auto chunk = getChunk(chunkPos);
	if (!chunk) return AIR;
	// Floor before resolving local coordinates so negative Y cannot alias subchunk 0.
	int subChunkIndex = floor_div(worldPos.y, CHUNK_SIZE);
	SubChunk *subchunk = chunk->getSubChunk(subChunkIndex);
	if (!subchunk) return AIR;
	int localX = (worldPos.x % CHUNK_SIZE + CHUNK_SIZE) % CHUNK_SIZE;
	int localY = (worldPos.y % CHUNK_SIZE + CHUNK_SIZE) % CHUNK_SIZE;
	int localZ = (worldPos.z % CHUNK_SIZE + CHUNK_SIZE) % CHUNK_SIZE;
	return subchunk->getBlock({localX, localY, localZ});
}

// Shared chunk setters
// Match the worker's colors and positions. A newly placed lava source uses
// its center until the worker has determined which faces are exposed.
static LavaEmitter blockLight(WaterPos p, char block)
{
	int level = pickleLight(block);
	return {p[0]+.5f, p[1]+(level ? .3f : .5f), p[2]+.5f,
		level ? float(level) : isLitFurnace(block) || isLava(block) ? 0.f : -float(blockEmission(block))};
}

void ChunkLoader::pendingLights(uint64_t completed, std::vector<LavaEmitter>& out)
{
	std::lock_guard<std::mutex> lock(_pendingLightMutex);
	out.clear();
	_pendingLights.erase(std::remove_if(_pendingLights.begin(), _pendingLights.end(),
		[completed](const PendingLight& light) { return light.revision <= completed; }), _pendingLights.end());
	for (const auto& light : _pendingLights) out.push_back(light.emitter);
}

bool ChunkLoader::setBlock(ivec2 chunkPos, ivec3 worldPos, BlockType value, bool byPlayer, bool spill) {
    std::lock_guard<std::recursive_mutex> editLock(_blockEditMutex);
	auto chunk = getChunk(chunkPos);
	if (!chunk) return false;
	// A layer generated after a player's or the server's edit spills its trees and
	// cacti over it: the edit stays (else a broken cactus comes back on this client only).
	if (spill && chunk->editedCells.count(worldPos)) return false;
	if (byPlayer) chunk->editedCells.insert(worldPos);
	// Written into the coarse layers, it would be lost when the finer ones replace them.
	if (!byPlayer && chunk->deferUpgradeSpill(worldPos, value)) return false;

	const int subY = (int)std::floor((double)worldPos.y / (double)CHUNK_SIZE);
	SubChunk* sc = chunk->getOrCreateSubChunk(subY, /*generate=*/false);
	if (!sc) return false;

	const int lx = (worldPos.x % CHUNK_SIZE + CHUNK_SIZE) % CHUNK_SIZE;
	const int ly = (worldPos.y % CHUNK_SIZE + CHUNK_SIZE) % CHUNK_SIZE;
	const int lz = (worldPos.z % CHUNK_SIZE + CHUNK_SIZE) % CHUNK_SIZE;

	const char previous = sc->getBlock({lx, ly, lz});
	if (previous == value) return true;
	// Write directly with localized coordinates to avoid re-dispatch loops
	sc->setBlockLocal(lx, ly, lz, value);
	if (byPlayer && _server.mode != ServerLink::REMOTE && (LeafDecay::treeBlock(previous) || LeafDecay::treeBlock(value)))
		_leaves.changed(worldPos, [this](ivec3 q) { return leafBlock(q); });
	WaterPos lavaPos{worldPos.x,worldPos.y,worldPos.z};
	bool lightingChanged = isLava(previous) || isLava(value) || blockEmission(previous) || blockEmission(value);
	if (lightingChanged) {
		auto& blocks = _layerLights[{chunkPos.x,chunkPos.y,subY}].blocks;
		uint16_t index = lx + CHUNK_SIZE*(lz + CHUNK_SIZE*ly);
		auto it = std::lower_bound(blocks.begin(),blocks.end(),index);
		bool present = it!=blocks.end() && *it==index;
		if (isLava(value) || blockEmission(value)) {
			if (!present) blocks.insert(it,index);
		} else if (present) blocks.erase(it);
	}
	for (auto d:{WaterPos{1,0,0},WaterPos{-1,0,0},WaterPos{0,1,0},WaterPos{0,-1,0},WaterPos{0,0,1},WaterPos{0,0,-1}})
		lightingChanged=lightingChanged || hasLightBlock({worldPos.x+d[0],worldPos.y+d[1],worldPos.z+d[2]});
	if (lightingChanged) {
		invalidateLights(chunkPos,subY);
		uint64_t revision = ++_lavaLightRevision;
		auto fixture = [](char b) { return blockEmission(b) && (!isLava(b) || b == LAVA); };
		if (fixture(previous) || fixture(value)) {
			std::lock_guard<std::mutex> lock(_pendingLightMutex);
			_pendingLights.erase(std::remove_if(_pendingLights.begin(), _pendingLights.end(),
				[&](const PendingLight& light) { return light.pos == lavaPos; }), _pendingLights.end());
			// Keep removals until the grid catches up, even if the light was
			// placed and broken while the worker was building an older snapshot.
			// -16 is outside the emission range (see block_light.glsl).
			LavaEmitter light = fixture(value) ? blockLight(lavaPos, value) :
				LavaEmitter{lavaPos[0]+.5f, lavaPos[1]+.5f, lavaPos[2]+.5f, -16.f};
			if (_pendingLights.size() == 16) _pendingLights.erase(_pendingLights.begin());
			_pendingLights.push_back({lavaPos, light, revision});
		}
	}


	// Only player actions count as modifications for eviction protection UI
	if (byPlayer && !chunk->getModified()) { chunk->setAsModified(); ++_modifiedCount; }
	// A wall edit can pin or release a hanging vine without changing the
	// vine blocks. Refresh just the affected face and its two shared edges.
	auto supportsVine = [](char b) { return b != AIR && !isFlower(b) && !isLiquid(b); };
	if (!spill && supportsVine(previous) != supportsVine(value)) {
		constexpr ivec3 outward[] = {{1,0,0}, {0,0,1}, {-1,0,0}, {0,0,-1}};
		for (int face = 0; face < 4; ++face) {
			const auto vine = worldPos + outward[face];
			const auto column = LeafDecay::column(vine);
			if (getBlock(column, vine) != VINE + face) continue;
			for (int dy : {-1, 0, 1}) {
				const auto cell = vine + ivec3(0,dy,0);
				if (getBlock(column, cell) != VINE + face) continue;
				std::lock_guard<std::mutex> lk(_flowersMutex);
				_flowerEdits.push_back({cell, BlockType(VINE + face)});
			}
		}
	}
	if (isFlower(previous) || isFlower(value)) {
		// Columns not displayed get their plants from the scan when they are.
		// shortcut: a displayed layer not scanned yet can get its plant twice (edit, then
		// scan); a flower edit in the frames a column takes to show is rare.
		bool displayed;
		{
			std::lock_guard<std::mutex> lk(_displayedChunksMutex);
			displayed = _displayedChunks.count(chunkPos) != 0;
		}
		if (displayed) {
			std::lock_guard<std::mutex> lk(_flowersMutex);
			_flowerEdits.push_back({worldPos, BlockType(value)});
		}
	}
	markBlockDirty(worldPos);
	queueWater(worldPos);
	return true;
}

void ChunkLoader::setViewProj(Frustum &f)
{
	std::lock_guard<std::mutex> lk(_frustumMutex);
	_cachedFrustum = f;
	_hasCachedFrustum = true;
}

TopBlock ChunkLoader::findTopBlockY(ivec2 chunkPos, ivec2 worldPos, bool includeLiquids) {
	auto chunk = getChunk(chunkPos);
	if (!chunk) return TopBlock();
	int localX = (worldPos.x % CHUNK_SIZE + CHUNK_SIZE) % CHUNK_SIZE;
	int localZ = (worldPos.y % CHUNK_SIZE + CHUNK_SIZE) % CHUNK_SIZE;
	return chunk->getTopBlock(localX, localZ, includeLiquids);
}

TopBlock ChunkLoader::findBlockUnderPlayer(ivec2 chunkPos, ivec3 worldPos) {
	std::lock_guard<std::mutex> lock(_chunksMutex);

	auto it = _chunks.find({chunkPos.x, chunkPos.y});
	if (it == _chunks.end() || !it->second)
		return TopBlock();

	Chunk* chunk = it->second;

	const int localX = mod_floor(worldPos.x, CHUNK_SIZE);
	const int localZ = mod_floor(worldPos.z, CHUNK_SIZE);

	int startSubY   = floor_div(worldPos.y, CHUNK_SIZE);
	int startLocalY = mod_floor(worldPos.y, CHUNK_SIZE);

	return chunk->getFirstSolidBelow(localX, startLocalY, localZ, startSubY);
}

bool ChunkLoader::getIsRunning() {
	// During early construction, running mutex/flag may not be wired yet
	if (_isRunning == nullptr)
		return true;
	return *_isRunning;
}

void ChunkLoader::snapshotDebugCounters() {
	// Called from main thread before UI render
	_dbg_chunksMemoryUsage = _chunksMemoryUsage.load(std::memory_order_relaxed);
	_dbg_renderDistance   = _renderDistance.load(std::memory_order_relaxed);
	_dbg_currentRender    = _currentRender.load(std::memory_order_relaxed);
	_dbg_chunksCount      = _chunksCount.load(std::memory_order_relaxed);
	_dbg_displayedCount   = _displayedCount.load(std::memory_order_relaxed);
	_dbg_modifiedCount    = _modifiedCount.load(std::memory_order_relaxed);
}

int *ChunkLoader::getCurrentRenderPtr() { return &_dbg_currentRender; }
size_t *ChunkLoader::getMemorySizePtr() { return &_dbg_chunksMemoryUsage; }
int *ChunkLoader::getRenderDistancePtr() { return &_dbg_renderDistance; }
int *ChunkLoader::getCachedChunksCountPtr() { return &_dbg_chunksCount; }
int *ChunkLoader::getDisplayedChunksCountPtr() { return &_dbg_displayedCount; }
int *ChunkLoader::getModifiedChunksCountPtr() { return &_dbg_modifiedCount; }
NoiseGenerator &ChunkLoader::getNoiseGenerator() { return _perlinGenerator; }

void ChunkLoader::printSizes() const
{
	{
		// Intentionally left blank: debug size prints removed
	}
}

// Shared data getters
void ChunkLoader::getDisplayedChunksSnapshot(std::vector<ivec2>& out) {
	std::lock_guard<std::mutex> lk(_displayedChunksMutex);
	out.clear();
	out.reserve(_displayedChunks.size());
	for (const auto& kv : _displayedChunks) out.push_back(kv.first);
}

bool ChunkLoader::hasRenderableChunks() {
	// Meshing takes the chunk's display-data lock before plant discovery
	// checks the displayed set. Release the set lock before inspecting meshes
	// so the startup readiness check cannot take these locks in reverse order.
	std::vector<Chunk*> snapshot;
	{
		std::lock_guard<std::mutex> lk(_displayedChunksMutex);
		snapshot.reserve(_displayedChunks.size());
		for (const auto &kv : _displayedChunks) snapshot.push_back(kv.second);
	}
	for (Chunk* c : snapshot) {
		if (!c) continue;
		if (!c->isReady()) continue;
		// Consider renderable if any indirect commands exist (solid or transparent)
		// Use thread-safe predicate to avoid reading vectors concurrently
		if (c->hasAnyDraws())
			return true;
	}
	return false;
}

// The displayed columns' ores, as last meshed. Under the display build lock (updateFillData):
// eviction, which deletes columns, waits for it. The column pointers are copied first:
// meshing takes _displayedChunksMutex while holding a column's face lock.
void ChunkLoader::collectOres() {
	std::vector<Chunk *> snapshot;
	{
		std::lock_guard<std::mutex> lk(_displayedChunksMutex);
		snapshot.reserve(_displayedChunks.size());
		for (auto &kv : _displayedChunks) snapshot.push_back(kv.second);
	}
	std::vector<SubChunk::Ore> ores;
	for (Chunk *chunk : snapshot)
		chunk->appendOres(ores);
	std::lock_guard<std::mutex> lock(_oresMutex);
	_oreSnapshot.swap(ores);
	_oresFresh = true;
}

bool ChunkLoader::takeOres(std::vector<SubChunk::Ore> &out) {
	std::lock_guard<std::mutex> lock(_oresMutex);
	if (!_oresFresh) return false;
	out.swap(_oreSnapshot);
	_oresFresh = false;
	return true;
}

void ChunkLoader::scheduleDisplayUpdate() {
	if (!getIsRunning()) return;
	{
		std::lock_guard<std::mutex> lock(_displayWakeMutex);
		_displayRequested = true;
	}
	_displayWake.notify_one();
}

void ChunkLoader::rebuildDisplayDataNow()
{
	// Build staged data synchronously; guards inside will noop if shutting down
	updateFillData();
}

// --- LRU + eviction helpers ---
void ChunkLoader::touchLRU(const ivec2& pos) {
	std::lock_guard<std::mutex> lk(_chunksListMutex);
	auto it = _lruIndex.find(pos);
	if (it != _lruIndex.end()) {
		// Move existing entry to back (most recent)
		_chunkList.splice(_chunkList.end(), _chunkList, it->second);
		it->second = std::prev(_chunkList.end());
	} else {
		_chunkList.emplace_back(pos);
		_lruIndex[pos] = std::prev(_chunkList.end());
	}
}

void ChunkLoader::enforceCountBudget() {
	// Dynamic budget: visible grid + slack + modified chunks (non-evictable)
	int renderCells = _renderDistance.load(std::memory_order_relaxed) * _renderDistance.load(std::memory_order_relaxed);
	std::vector<std::pair<ivec2,int>> candidates; // pos, distance
	candidates.reserve(_chunks.size());

	ivec2 camChunk = _camera.getChunkPosition(CHUNK_SIZE);

	// Snapshot displayed set for quick checks
	std::unordered_set<ivec2, ivec2_hash> displayedSnapshot;
	{
		std::lock_guard<std::mutex> lk(_displayedChunksMutex);
		displayedSnapshot.reserve(_displayedChunks.size() * 2);
		for (auto &kv : _displayedChunks) displayedSnapshot.insert(kv.first);
	}

	std::unordered_set<ivec2, ivec2_hash> pins;
	{
		std::lock_guard<std::mutex> lock(_centersMutex);
		pins = _pinned;
	}
	int modifiedCount = 0;
	{
		std::lock_guard<std::mutex> ck(_chunksMutex);
		for (auto &kv : _chunks) {
			Chunk* c = kv.second;
			if (!c) continue;
			if (c->getModified() && !serverLinked()) {
				++modifiedCount;
				continue; // never evict modified: their edits exist only here
			}
			// Prefer to only evict non-displayed chunks; never the server's players' (HOST)
			if (displayedSnapshot.find(kv.first) != displayedSnapshot.end() || pins.count(kv.first))
				continue;
			// Chebyshev distance on chunk grid
			int dx = std::abs(kv.first.x - camChunk.x);
			int dz = std::abs(kv.first.y - camChunk.y);
			int dist = std::max(dx, dz);
			candidates.emplace_back(kv.first, dist);
		}
	}

	const int requiredBudget = renderCells + _countBudget + modifiedCount + int(pins.size());
	if (_chunksCount <= requiredBudget) return;

	// Evict farthest first
	std::sort(candidates.begin(), candidates.end(), [](auto &a, auto &b){ return a.second > b.second; });

	const auto perfStart = perf::Clock::now();
	int evicted = 0;
	{
		// One lock acquisition for the whole batch: each one waits for a display pass.
		auto buildLock = lockDisplayBuild();
		std::lock_guard<std::recursive_mutex> editLock(_blockEditMutex);
		for (auto &cand : candidates) {
			if (_chunksCount <= requiredBudget) break;
			evicted += evictChunkAtLocked(cand.first);
		}
	}
	if (perf::enabled() && evicted) {
		std::printf("[perf] %6.1fs evicted %d chunks in %.0f ms\n", perf::secondsSinceStart(), evicted,
			std::chrono::duration<double, std::milli>(perf::Clock::now() - perfStart).count());
		std::fflush(stdout);
	}
}

// The display worker takes _displayBuildMutex back to back while work keeps
// coming (water flowing into a cave), and std::mutex is not fair: the loader
// starved for seconds (14 s seen). The worker stands back while any other
// thread waits here.
std::unique_lock<std::mutex> ChunkLoader::lockDisplayBuild() {
	++_loaderWaitsForBuild;
	std::unique_lock<std::mutex> lock(_displayBuildMutex);
	--_loaderWaitsForBuild;
	return lock;
}

bool ChunkLoader::evictChunkAt(const ivec2& candidate) {
	auto buildLock = lockDisplayBuild();
	std::lock_guard<std::recursive_mutex> editLock(_blockEditMutex);
	return evictChunkAtLocked(candidate);
}

// Caller holds _displayBuildMutex and _blockEditMutex.
bool ChunkLoader::evictChunkAtLocked(const ivec2& candidate) {
	// Lookup the chunk
	Chunk* chunk = nullptr;
	{
		std::lock_guard<std::mutex> ck(_chunksMutex);
		auto itc = _chunks.find(candidate);
		if (itc != _chunks.end()) chunk = itc->second;
	}
	if (!chunk) return false;

	// Skip chunks being built, or modified (their edits exist only here, unless a server keeps them),
	// or kept for the server's players (HOST)
	if (chunk->isBuilding() || (chunk->getModified() && !serverLinked()) || pinned(candidate)) return false;

	// Also skip if displayed
	{
		std::lock_guard<std::mutex> dk(_displayedChunksMutex);
		if (_displayedChunks.find(candidate) != _displayedChunks.end())
			return false;
	}

	// Evict: remove from LRU, maps and free memory
	{
		std::lock_guard<std::mutex> lk(_chunksListMutex);
		auto it = _lruIndex.find(candidate);
		if (it != _lruIndex.end()) {
			_chunkList.erase(it->second);
			_lruIndex.erase(it);
		}
	}

	size_t freed = chunk->getMemorySize();
	chunk->unloadNeighbors();
	{
		// Reloading rescans the column's liquids.
		std::lock_guard<std::mutex> lock(_waterMutex);
		_waterDormant.erase({candidate.x, candidate.y});
	}

	// Drop any staged/planted flower data for this chunk to prevent
	// unbounded growth while exploring.
	{
		std::lock_guard<std::mutex> fk(_flowersMutex);
		// Remove any still-staged discoveries for this chunk
		_discoveredFlowers.erase(candidate);
		// Remove scanned-keys for all subY belonging to this chunk
		const std::string prefix = std::to_string(candidate.x) + ":" + std::to_string(candidate.y) + ":";
		for (auto it = _flowersScannedKeys.begin(); it != _flowersScannedKeys.end(); ) {
			if (it->rfind(prefix, 0) == 0) it = _flowersScannedKeys.erase(it);
			else ++it;
		}
	}

	{
		std::lock_guard<std::mutex> pk(_pendingMutex);
		_pendingEdits.erase(candidate);
	}
	{
		std::lock_guard<std::mutex> dk(_displayedChunksMutex);
		auto it = _displayedChunks.find(candidate);
		if (it != _displayedChunks.end()) {
			_displayedChunks.erase(it);
			--_displayedCount;
		}
	}
	{
		std::lock_guard<std::mutex> ck(_chunksMutex);
		auto itc = _chunks.find(candidate);
		if (itc != _chunks.end()) {
			_chunks.erase(itc);
			--_chunksCount;
		}
	}
	eraseColumnLava(candidate);
	++_lavaLightRevision;
	reportEvicted(candidate);
	ivec2 chunkPos = chunk->getPosition();
	_perlinGenerator.removePerlinMap(chunkPos.x, chunkPos.y);
	chunk->freeSubChunks();
	delete chunk;
	if (_chunksMemoryUsage.load(std::memory_order_relaxed) >= freed)
		_chunksMemoryUsage.fetch_sub(freed, std::memory_order_relaxed);
	else
		_chunksMemoryUsage = 0;
	return true;
}

// --- Flowers discovery helpers ---
void ChunkLoader::scanAndRecordFlowersFor(const glm::ivec2& cpos, int subY, SubChunk* sc, int resolution)
{
	if (!sc) return;
	// Neighbor linking can mesh a chunk before loadChunk registers it for
	// display. Publishing plants then lets the renderer prune them as absent,
	// while the scan mark prevents their discovery after registration.
	{
		std::lock_guard<std::mutex> lk(_displayedChunksMutex);
		if (_displayedChunks.find(cpos) == _displayedChunks.end()) return;
	}
	// Avoid scanning the same sublayer multiple times
	const std::string key = _flowerKey(cpos, subY);
	{
		std::lock_guard<std::mutex> lk(_flowersMutex);
		if (_flowersScannedKeys.find(key) != _flowersScannedKeys.end()) return;
		_flowersScannedKeys.insert(key);
	}

	// Record any plant cells, in world coordinates
	std::vector<std::pair<glm::ivec3, BlockType>> flowers;
	sc->findFlowers(resolution, flowers);
	for (auto& flower : flowers)
		flower.first += glm::ivec3(cpos.x * CHUNK_SIZE, subY * CHUNK_SIZE, cpos.y * CHUNK_SIZE);
	if (!flowers.empty()) {
		std::lock_guard<std::mutex> lk(_flowersMutex);
		auto &bySub = _discoveredFlowers[cpos];
		auto &vec = bySub[subY];
		vec.insert(vec.end(), flowers.begin(), flowers.end());
	}
}

void ChunkLoader::fetchAndClearDiscoveredFlowers(std::vector<std::tuple<glm::ivec2,int,glm::ivec3,BlockType>>& out)
{
	std::lock_guard<std::mutex> lk(_flowersMutex);
	for (auto &kv : _discoveredFlowers) {
		const glm::ivec2 cpos = kv.first;
		for (auto &kv2 : kv.second) {
			int subY = kv2.first;
			auto &lst = kv2.second;
			for (auto &p : lst) {
				out.emplace_back(cpos, subY, p.first, p.second);
			}
		}
	}
	_discoveredFlowers.clear();
}

void ChunkLoader::fetchFlowerEdits(std::vector<std::pair<ivec3, BlockType>>& out)
{
	std::lock_guard<std::mutex> lk(_flowersMutex);
	out.swap(_flowerEdits);
	_flowerEdits.clear();
}

void ChunkLoader::getDisplayedSubchunksSnapshot(std::unordered_map<glm::ivec2, std::unordered_set<int>, ivec2_hash>& out)
{
	std::lock_guard<std::mutex> lk(_sharedDrawDataMutex);
	out = _lastDisplayedSubY;
}

void ChunkLoader::clearFlowerScanMarksFor(const glm::ivec2& cpos)
{
	std::lock_guard<std::mutex> lk(_flowersMutex);
	const std::string prefix = std::to_string(cpos.x) + ":" + std::to_string(cpos.y) + ":";
	for (auto it = _flowersScannedKeys.begin(); it != _flowersScannedKeys.end(); ) {
		if (it->rfind(prefix, 0) == 0) it = _flowersScannedKeys.erase(it);
		else ++it;
	}
}

void ChunkLoader::rescanFlowersForChunk(const glm::ivec2& cpos)
{
	Chunk* c = getChunk(cpos);
	if (!c) return;
	if (c->getResolution() != 1) return; // only scan at full-res
	std::vector<int> subs; c->getSubIndices(subs);
	for (int subY : subs) {
		SubChunk* sc = c->getSubChunk(subY);
		if (sc) scanAndRecordFlowersFor(cpos, subY, sc, c->getResolution());
	}
}

bool ChunkLoader::nearPlayer(WaterPos p) {
    return nearCenter({floor_div(p[0], CHUNK_SIZE), floor_div(p[2], CHUNK_SIZE)}, 2);
}

void ChunkLoader::queueWater(const glm::ivec3& p) {
    if (_server.mode == ServerLink::REMOTE) return; // the server flows liquids
    std::lock_guard<std::mutex> lock(_waterMutex);
    auto schedule = [&](glm::ivec3 q) {
        glm::ivec2 cp(floor_div(q.x, CHUNK_SIZE), floor_div(q.z, CHUNK_SIZE));
        char block=getBlock(cp,q);
        if (isLiquid(block)) _waterQueue.schedule({q.x,q.y,q.z},isLava(block) ? LAVA_TICK_DELAY : WATER_TICK_DELAY, nearPlayer({q.x,q.y,q.z}));
    };
    schedule(p);
    for (auto d : WATER_SIDES) schedule({p.x+d[0],p.y,p.z+d[2]});
    schedule({p.x,p.y+1,p.z});
    schedule({p.x,p.y-1,p.z});
}

bool ChunkLoader::hasLightBlock(WaterPos p) const {
    auto it = _layerLights.find({floor_div(p[0],32),floor_div(p[2],32),floor_div(p[1],32)});
    if (it==_layerLights.end()) return false;
    const auto& blocks = it->second.blocks;
    return std::binary_search(blocks.begin(),blocks.end(),mod_floor(p[0],32)+32*mod_floor(p[2],32)+1024*mod_floor(p[1],32));
}

// Face exposure also depends on the six adjacent layers, even if the
// changed layer has no lights of its own.
void ChunkLoader::invalidateLights(ivec2 column, int layer) {
    constexpr int low = std::numeric_limits<int>::min();
    for (ivec2 d : {ivec2(0),ivec2(1,0),ivec2(-1,0),ivec2(0,1),ivec2(0,-1)}) {
        auto cp = column+d;
        bool all = layer==low;
        int pad = d==ivec2(0) ? 1 : 0;
        auto it = _layerLights.lower_bound({cp.x,cp.y,all ? low : layer-pad});
        while (it!=_layerLights.end() && it->first[0]==cp.x && it->first[1]==cp.y &&
               (all || it->first[2]<=layer+pad)) {
            it->second.faces.reset();
            ++it;
        }
    }
}

void ChunkLoader::eraseColumnLava(ivec2 column, int layer) {
    invalidateLights(column,layer);
    auto first = _layerLights.lower_bound({column.x,column.y,layer});
    auto last = _layerLights.upper_bound({column.x,column.y,layer==std::numeric_limits<int>::min()
        ? std::numeric_limits<int>::max() : layer});
    _layerLights.erase(first,last);
}

void ChunkLoader::waterChunkLoaded(Chunk& chunk, int layer) {
    const bool singleLayer = layer != std::numeric_limits<int>::min();
    std::lock_guard<std::recursive_mutex> editLock(_blockEditMutex);
    auto cp = chunk.getPosition();
    // Diagonal surface samples must refresh when formerly missing data arrives.
    // LOD columns skip the liquids below but still need this, or they never mesh.
    auto markDirty = [&] {
        if (singleLayer) markLayerDirty(cp,layer);
        else for (int dx = -1; dx <= 1; ++dx)
            for (int dz = -1; dz <= 1; ++dz) markChunkDirty({cp.x+dx,cp.y+dz});
    };
    if (chunk.getResolution() != 1 || !chunk.hasBlockData()) return markDirty();
    _leaves.loaded(cp);
    eraseColumnLava(cp, layer);
    ++_lavaLightRevision;
    {
        std::lock_guard<std::mutex> lock(_waterMutex);
        auto it = _waterWaiting.find({cp.x,cp.y});
        if (it != _waterWaiting.end()) {
            for (auto p : it->second) {
                char block=getBlock({floor_div(p[0],32),floor_div(p[2],32)},{p[0],p[1],p[2]});
                _waterQueue.schedule(p,isLava(block) ? LAVA_TICK_DELAY : WATER_TICK_DELAY, nearPlayer(p));
            }
            _waterWaiting.erase(it);
        }
    }
    // One-time initialization, never a per-frame scan. Interior ocean sources
    // cannot spread; only exposed and boundary water needs an initial tick.
    std::vector<int> subs;
    if (singleLayer) subs.push_back(layer);
    else chunk.getSubIndices(subs);
    std::sort(subs.begin(), subs.end());
    for (int sy : subs) {
        auto* sc = chunk.getSubChunk(sy);
        if (singleLayer && sc->liquidsScanned) {
            // Scanned on the generation worker; only the layer below is read here.
            if (!sc->lavaCells.empty())
                _layerLights[{cp.x,cp.y,sy}].blocks = std::move(sc->lavaCells);
            for (auto cell : sc->liquidCells) {
                int x = cell.index%32, y = cell.index/1024, z = cell.index/32%32;
                glm::ivec3 p(cp.x*CHUNK_SIZE+x, sy*CHUNK_SIZE+y, cp.y*CHUNK_SIZE+z);
                char b = sc->getBlock({x,y,z});
                bool active = cell.active;
                if (!active) {
                    char below = getBlock(cp, p - glm::ivec3(0,1,0));
                    active = liquidNeedsTick(b, below);
                }
                if (active && _server.mode != ServerLink::REMOTE) { // else the server flows liquids
                    std::lock_guard<std::mutex> lock(_waterMutex);
                    _waterQueue.schedule({p.x,p.y,p.z},isLava(b) ? LAVA_TICK_DELAY : WATER_TICK_DELAY, nearPlayer({p.x,p.y,p.z}));
                }
            }
            sc->liquidCells = {};
            sc->lavaCells = {};
            sc->liquidsScanned = false;
            continue;
        }
        for (int y = 0; y < CHUNK_SIZE; ++y)
        for (int z = 0; z < CHUNK_SIZE; ++z)
        for (int x = 0; x < CHUNK_SIZE; ++x) {
            char b = sc->getBlock({x,y,z});
            if (isLava(b) || blockEmission(b)) _layerLights[{cp.x,cp.y,sy}].blocks.push_back(x+32*z+1024*y);
            if (!isLiquid(b)) continue;
            glm::ivec3 p(cp.x*CHUNK_SIZE+x, sy*CHUNK_SIZE+y, cp.y*CHUNK_SIZE+z);
            bool active = (!waterlogged(b) && b != (isLava(b) ? LAVA : WATER)) || x == 0 || z == 0 ||
                x == CHUNK_SIZE-1 || z == CHUNK_SIZE-1;
            for (auto d : {glm::ivec3(1,0,0), glm::ivec3(-1,0,0),
                glm::ivec3(0,0,1), glm::ivec3(0,0,-1), glm::ivec3(0,-1,0)}) {
                auto q = p+d;
                if (floor_div(q.x, CHUNK_SIZE) != cp.x ||
                    floor_div(q.z, CHUNK_SIZE) != cp.y) continue;
                char neighbor = getBlock(cp, q);
                active = active || liquidNeedsTick(b, neighbor);
            }
            if (active && _server.mode != ServerLink::REMOTE) { // else the server flows liquids
                std::lock_guard<std::mutex> lock(_waterMutex);
                _waterQueue.schedule({p.x,p.y,p.z},isLava(b) ? LAVA_TICK_DELAY : WATER_TICK_DELAY, nearPlayer({p.x,p.y,p.z}));
            }
        }
    }
    markDirty();
}

void ChunkLoader::stepWater(bool deferWhenBusy, std::vector<std::pair<ivec3, BlockType>> *changed) {
    if (_server.mode == ServerLink::REMOTE) return; // the server flows liquids
    std::unique_lock<std::recursive_mutex> editLock(_blockEditMutex, std::defer_lock);
    // Refinement/initialization may hold this lock for a whole chunk build.
    // Leave the queue intact and retry on the next game tick instead of
    // making the renderer wait for generation or lighting collection.
    if (deferWhenBusy) {
        if (!editLock.try_lock()) return;
    } else editLock.lock();
    auto chunkAt = [](WaterPos p) {
        return glm::ivec2(floor_div(p[0], CHUNK_SIZE), floor_div(p[2], CHUNK_SIZE));
    };
    const ivec2 center = _camera.getChunkPosition(CHUNK_SIZE);
    const int range = _simulationDistance.load();
    auto inRange = [&](ivec2 cp) { return nearCenter(cp, range); };
    std::vector<ivec2> players;
    {
        std::lock_guard<std::mutex> lock(_centersMutex);
        players = _playerCenters;
    }
    std::vector<WaterPos> batch;
    {
        std::lock_guard<std::mutex> lock(_waterMutex);
        // A player changed column (or the setting): wake the columns now in range.
        if (center != _waterCenter || range != _waterCenterDistance || players != _waterPlayerCenters) {
            _waterCenter = center;
            _waterCenterDistance = range;
            _waterPlayerCenters = players;
            for (auto it = _waterDormant.begin(); it != _waterDormant.end();) {
                if (!inRange({it->first[0], it->first[1]})) { ++it; continue; }
                for (auto p : it->second) {
                    char block = getBlock(chunkAt(p), {p[0],p[1],p[2]});
                    _waterQueue.schedule(p, isLava(block) ? LAVA_TICK_DELAY : WATER_TICK_DELAY, nearPlayer(p));
                }
                it = _waterDormant.erase(it);
            }
        }
        batch = _waterQueue.advance();
        // Far liquids wait: each update remeshes and re-uploads the world.
        batch.erase(std::remove_if(batch.begin(), batch.end(), [&](WaterPos p) {
            auto cp = chunkAt(p);
            if (inRange(cp)) return false;
            _waterDormant[{cp.x, cp.y}].insert(p);
            return true;
        }), batch.end());
    }
    for (auto p : batch) {
        std::map<WaterPos, char> cache;
        std::set<std::array<int, 2>> missing;
        auto read = [&](WaterPos q) -> char {
            if (q[1] <= 0) return BEDROCK;
            auto found = cache.find(q);
            if (found != cache.end()) return found->second;
            auto cp = chunkAt(q);
            Chunk* c = getChunk(cp);
            char b = WATER_UNKNOWN;
            if (!c || !c->hasBlockData() || c->getResolution() != 1 ||
                c->needsGeneration(floor_div(q[1],CHUNK_SIZE)))
                missing.insert({cp.x,cp.y});
            else b = getBlock(cp, {q[0],q[1],q[2]});
            cache[q] = b;
            return b;
        };
        std::map<WaterPos, char> changes;
        auto write = [&](WaterPos q, char b) {
            changes[q] = b;
            cache[q] = b;
        };
        if (isLava(read(p))) processLavaTick(read,write,p);
        else processWaterTick(read, write, p, _waterSourceConversion);
        if (!missing.empty()) {
            std::lock_guard<std::mutex> lock(_waterMutex);
            for (auto cp : missing) _waterWaiting[cp].insert(p);
        } else {
            for (auto [q,b] : changes) {
                if (!setBlock(chunkAt(q), {q[0],q[1],q[2]}, b, true)) continue;
                if (changed) changed->push_back({{q[0],q[1],q[2]}, b});
            }
        }
    }
}

void ChunkLoader::setWaterSourceConversion(bool enabled) {
    std::lock_guard<std::recursive_mutex> lock(_blockEditMutex);
    _waterSourceConversion = enabled;
}

size_t ChunkLoader::pendingWaterUpdates() {
    std::lock_guard<std::mutex> lock(_waterMutex);
    return _waterQueue.size();
}

// Simulation must run even when a display snapshot is waiting for the renderer.
// The game's fixed-step accumulator calls this once for every elapsed tick.
void ChunkLoader::updateWaterTick() {
    if (_server.mode != ServerLink::HOST) { // HOST: the server's tick steps both
        stepWater(true);
        stepLeaves();
    }
    bool dirty;
    {
        std::lock_guard<std::mutex> lock(_dirtyMutex);
        dirty = !_dirtyChunks.empty();
    }
    // Retry publication on later ticks if a previous snapshot is still staged.
    if (dirty) scheduleDisplayUpdate();
}

// A bounded debug snapshot; disabled mode never calls this or scans water.
void ChunkLoader::waterDebugSlice(glm::ivec3 center, std::array<std::string,17>& rows) {
    std::lock_guard<std::recursive_mutex> lock(_blockEditMutex);
    for (int z = -8; z <= 8; ++z) {
        auto& row = rows[z+8];
        row.clear();
        for (int x = -8; x <= 8; ++x) {
            auto p = center + glm::ivec3(x,0,z);
            glm::ivec2 cp(floor_div(p.x,CHUNK_SIZE),floor_div(p.z,CHUNK_SIZE));
            auto c = getChunk(cp);
            char b = c && c->hasBlockData() && c->getResolution() == 1 ? getBlock(cp,p) : WATER_UNKNOWN;
            std::string label = isLava(b) ? "L" : b == WATER ? "S" : b == WATER_FALLING ? "F8" :
                isWater(b) ? std::to_string(waterAmount(b)) : b == WATER_UNKNOWN ? "?" :
                waterReplaceable(b) ? "." : "#";
            row += label + std::string(3-label.size(),' ');
        }
    }
}

std::vector<LavaEmitter> ChunkLoader::lavaEmitters(glm::ivec2 center, int radius) {
    std::vector<LightLayer> layers;
    {
        std::lock_guard<std::recursive_mutex> lock(_blockEditMutex);
        for (const auto& entry : _layerLights) {
            auto k = entry.first;
            if (std::max(std::abs(k[0]-center.x),std::abs(k[1]-center.y))<=radius)
                layers.push_back(k);
        }
    }
    // Release the edit lock between layers. Changes during collection
    // have a newer revision and will trigger another snapshot.
    std::vector<LavaEmitter> emitters;
    for (auto k : layers) {
        std::lock_guard<std::recursive_mutex> lock(_blockEditMutex);
        auto it = _layerLights.find(k);
        if (it==_layerLights.end()) continue;
        auto& lights = it->second;
        if (!lights.faces) lights.faces = collectLights(k,lights.blocks);
        emitters.insert(emitters.end(),lights.faces->begin(),lights.faces->end());
    }
    return emitters;
}

std::vector<LavaEmitter> ChunkLoader::collectLights(LightLayer key, const std::vector<uint16_t>& blocks) {
    std::vector<LavaEmitter> emitters;
    auto* owner = getChunk({key[0],key[1]});
    if (!owner || !owner->hasBlockData() || owner->getResolution()!=1 || blocks.empty()) return emitters;
    auto* sub = owner->getSubChunk(key[2]);
    if (!sub) return emitters;
    std::array<uint8_t,32*32*32> data;
    sub->copyRows(data.data(),32);
    const int ox=key[0]*32, oy=key[2]*32, oz=key[1]*32;
    auto read=[&](WaterPos p) {
        int x=p[0]-ox, y=p[1]-oy, z=p[2]-oz;
        if (unsigned(x|y|z)<32) return char(data[x+32*z+1024*y]);
        ivec2 cp{floor_div(p[0],32),floor_div(p[2],32)};
        auto* chunk=getChunk(cp);
        if (!chunk || !chunk->hasBlockData() || chunk->getResolution()!=1) return char(WATER_UNKNOWN);
        return getBlock(cp,{p[0],p[1],p[2]});
    };
    for (auto i:blocks) {
        WaterPos p{ox+i%32,oy+i/1024,oz+i/32%32};
        char block=read(p);
		if (!isLava(block)) {
			if (blockEmission(block)) emitters.push_back(blockLight(p, block));
			continue;
		}
        float height=isLava(read({p[0],p[1]+1,p[2]})) ? 1.0f : lavaHeight(block)/15.0f;
        for (auto d:{WaterPos{1,0,0},WaterPos{-1,0,0},WaterPos{0,1,0},WaterPos{0,-1,0},WaterPos{0,0,1},WaterPos{0,0,-1}}) {
            char adjacent=read({p[0]+d[0],p[1]+d[1],p[2]+d[2]});
            if (adjacent==WATER_UNKNOWN || isLava(adjacent)) continue;
            Direction direction=d[1]==1 ? UP : d[1]==-1 ? DOWN : NORTH;
            bool exposed=faceDisplayCondition(LAVA,adjacent,direction);
            if (exposed) emitters.push_back({p[0]+0.5f+d[0]*0.5f,p[1]+(d[1]==1 ? height : d[1]==-1 ? 0.0f : height*0.5f),p[2]+0.5f+d[2]*0.5f,0});
        }
    }
    return emitters;
}
