#pragma once

#include <unordered_set>
#include <queue>
#include <set>
#include <list>
#include <atomic>
#include <mutex>
#include <unordered_map>
#include <vector>
#include <limits>
#include <chrono>
#include <functional>
#include <optional>

#include "ft_vox.hpp"
#include "GenerationHost.hpp"
#include "LeafDecay.hpp"
#include "WaterSimulation.hpp"
#include "NoiseGenerator.hpp"
#include "SubChunk.hpp"
#include "CaveGenerator.hpp"
#include "CaveWaterGenerator.hpp"
#include "LavaGenerator.hpp"
#include "OreGenerator.hpp"
#include "LavaLighting.hpp"
#include "Chunk.hpp"
#include "Camera.hpp"
#include "Chrono.hpp"
#include "ThreadPool.hpp"
#include "Frustum.hpp"
#include "ChunkLoader.hpp"
#include "ChunkRenderer.hpp"
#include "Raycaster.hpp"
#include "InstanceArena.hpp"

class Chunk;

class ChunkLoader final : public GenerationHost
{
	friend struct WaterIntegrationTest;
	friend struct DeterminismTest;
	friend struct PlayerHitboxTest;
	friend struct SpawnFloraTest;
	friend struct GenerationBenchmark;
	friend struct ConcurrentInstallMeshingTest;
	friend struct LiquidScanTest;
	friend struct UniformLayersTest;
	friend struct LodUpgradeTreesTest;
	friend struct SimulationDistanceTest;
	friend struct IncrementalDisplayTest;
	friend struct MeshOnceTest;
	friend struct PublishThrottleTest;
	friend struct BuildLockFairnessTest;
	friend struct BuildLockConcurrencyTest;
	friend struct HostWorldTest;
	friend class HostWorld;
private:
	// Key order X,Z,Y keeps a column contiguous. Local indices are sorted
	// in the same X-fastest order as SubChunk::scanLiquids.
	using LightLayer = std::array<int,3>;
	struct LayerLights {
		std::vector<uint16_t> blocks;
		std::optional<std::vector<LavaEmitter>> faces;
	};
	std::map<LightLayer,LayerLights> _layerLights;
	bool hasLightBlock(WaterPos p) const;
	void invalidateLights(ivec2 column, int layer);
	std::vector<LavaEmitter> collectLights(LightLayer key, const std::vector<uint16_t>& blocks);
	std::atomic_uint64_t _lavaLightRevision{1};
	// Short-lived lights for edits newer than the renderer's grid. Never hold
	// this mutex while reading chunks or building the field.
	struct PendingLight { WaterPos pos; LavaEmitter emitter; uint64_t revision; };
	std::mutex _pendingLightMutex;
	std::vector<PendingLight> _pendingLights;
	std::recursive_mutex _blockEditMutex; // Serialize simulation with edits and eviction.
	std::mutex _waterMutex;
	WaterUpdateQueue _waterQueue;
	LeafDecay _leaves;
	std::optional<char> leafBlock(ivec3 p);
	std::map<std::array<int, 2>, std::set<WaterPos>> _waterWaiting;
	// Liquid updates of columns past the simulation distance, by column: they
	// resume when the player comes back within range.
	std::map<std::array<int, 2>, std::set<WaterPos>> _waterDormant;
	std::atomic_int _simulationDistance{std::numeric_limits<int>::max()}; // the game sets ClientSettings'
	ivec2 _waterCenter{std::numeric_limits<int>::max()};
	int _waterCenterDistance = 0;
	bool _waterSourceConversion = true;
	void waterChunkLoaded(Chunk& chunk, int layer = std::numeric_limits<int>::min());
	void eraseColumnLava(ivec2 column, int layer = std::numeric_limits<int>::min());
	void queueWater(const glm::ivec3& p);
	// Within 2 columns of the player: its liquid updates run first (WaterUpdateQueue).
	bool nearPlayer(WaterPos p);
	void stepWater(bool deferWhenBusy = false, std::vector<std::pair<ivec3, BlockType>> *changed = nullptr);

	// Modification queue for blocks breaking
	struct PendingBlock {
		glm::ivec3 worldPos;
		BlockType  value;
		bool       byPlayer; // true if edit comes from player action
		bool       spill = false; // from generation: never over an edited cell
	};
	std::unordered_map<glm::ivec2, std::vector<PendingBlock>, ivec2_hash> _pendingEdits;

	// LRU list of cached chunks (oldest at front)
	std::list<ivec2> _chunkList;
	// Map chunk position to LRU iterator for O(1) updates
	std::unordered_map<ivec2, std::list<ivec2>::iterator, ivec2_hash> _lruIndex;

	// Mutexes
	std::mutex	_pendingMutex;
	std::mutex	_chunksListMutex;
	std::mutex	_chunksMutex;
	std::mutex	_dirtyMutex;
	std::mutex	_frustumMutex;
	// Shared mutex guarding staged draw-data queues (shared with ChunkRenderer)
	std::mutex	&_sharedDrawDataMutex;
	std::mutex	_displayedChunksMutex;

	// Cached chunks
	std::unordered_map<ivec2, Chunk *, ivec2_hash>	_chunks;
	std::unordered_map<ivec2, Chunk *, ivec2_hash>	_displayedChunks;

	// Tracking memory usage of chunks (atomic for cross-thread updates)
	std::atomic_size_t _chunksMemoryUsage;
	int    _countBudget;

	// Live counters (atomic) updated by worker/render threads
	std::atomic_int _chunksCount{0};
	std::atomic_int _displayedCount{0};
	std::atomic_int _modifiedCount{0};

	// Reference to camera for accurate chunk loading
	Camera &_camera;

	// World relative data (atomics to avoid data races)
	std::atomic_int		_renderDistance;
	std::atomic_int		_currentRender;
	int				_maxRender;
	std::atomic_int	_threshold;

	// Common chrono for debug
	Chrono &_chronoHelper;

	// Common threadpool for the program
	ThreadPool &_threadPool;

	// Concurrency guard to avoid concurrent/stacked heavy builds
	std::atomic_bool	_buildingDisplay;
	std::mutex _displayBuildMutex, _displayWakeMutex;
	std::condition_variable _displayWake;
	bool _displayRequested = false, _displayStop = false;
	// Background passes publish at most once per game tick (water moves at most
	// once per tick, so it shows no lag; idle water flow halves uploads); a skipped pass
	// owes a publish, and the display worker wakes up on its own to pay it.
	static constexpr std::chrono::milliseconds PUBLISH_INTERVAL{50};
	std::chrono::steady_clock::time_point _lastPublish{};
	std::atomic_bool _publishOwed{false};
	// Perf log: start of the last loading pass, until it is meshed and published.
	// Guarded by _dirtyMutex: _displayBuildMutex would stall loadChunks for a whole display pass.
	std::chrono::steady_clock::time_point _perfPassStart{};
	bool _perfPassPending = false;
	// The first complete loading pass, until a publish started after it shows every
	// displayed column (under _dirtyMutex). Ends the "Generating world..." screen.
	bool _firstPassPending = false;
	std::atomic_bool _firstPassPublished{false};
	std::atomic_int _perfUpgrades{0}; // resolution upgrades in the current pass
	// Rise animation (Reveal.hpp): bumped when a build reveals columns; first load not animated.
	std::atomic<uint64_t> _revealRevision{0};
	std::atomic<uint64_t> _displaySetRevision{0};
	std::atomic_bool _animateReveals{false};
	std::atomic_bool _riseAnimation{true};
	std::atomic_int _lodDistance{LOD_THRESHOLD};
	// Columns within these rings mesh see-through leaves; the display worker
	// remeshes those crossing the edge as the player moves (updateLeafColumns).
	std::atomic_int _leafDistance{2};
	std::unordered_set<ivec2, ivec2_hash> _fancyLeafColumns; // display build thread only
	void updateLeafColumns();
	std::unordered_map<glm::ivec2, uint32_t, ivec2_hash> _lastRevealMs; // under _sharedDrawDataMutex
	std::thread _displayWorker;
	std::atomic_bool _tearingDown{false}; // set first in the destructor
	std::atomic_bool	*_isRunning;

	// Terrain generation heavy lifters
	NoiseGenerator	_perlinGenerator;
	CaveGenerator	_caveGen;
	CaveWaterGenerator _caveWaterGen;
	LavaGenerator _lavaGen;
	OreGenerator _oreGen;

	// Chunks edit tracking
	std::unordered_set<ivec2, ivec2_hash> _dirtyChunks;
	// A missing layer entry means the entire dirty column needs rebuilding.
	std::unordered_map<ivec2, std::set<int>, ivec2_hash> _dirtyLayers;
	std::unordered_map<ivec2, std::set<int>, ivec2_hash> _urgentLayers;
	// Layers the running loadChunks pass will install soon. A dirty layer waits for
	// these face neighbors so it is meshed once, not again when each one arrives.
	// Cleared when the pass ends, completed or cancelled, so nothing waits forever.
	std::mutex _plannedMutex;
	std::set<std::array<int, 3>> _plannedLayers;
	bool waitsForNeighbors(ivec2 pos, int layer);

	// Frustum loading data
	Frustum	_cachedFrustum;
	bool	_hasCachedFrustum = false;

	// Loaded chunks to be added to the display (common with ChunkRenderer)
	std::queue<DisplayData *>	&_solidStagedDataQueue;
	std::queue<DisplayData *>	&_transparentStagedDataQueue;

	// Flowers discovered in world data (by subchunk), staged for the renderer
	// Map: chunk -> subY -> list of (cell, type)
	std::unordered_map<glm::ivec2, std::unordered_map<int, std::vector<std::pair<glm::ivec3, BlockType>>>, ivec2_hash> _discoveredFlowers;
	std::vector<std::pair<ivec3, BlockType>> _flowerEdits; // under _flowersMutex
	// Guard for discovered flower structures
	std::mutex _flowersMutex;
	// Track which sublayers have been scanned to avoid re-scanning/duplicating
	std::unordered_set<std::string> _flowersScannedKeys;
	static std::string _flowerKey(const glm::ivec2& cpos, int subY) {
		return std::to_string(cpos.x) + ":" + std::to_string(cpos.y) + ":" + std::to_string(subY);
	}
	// Snapshot of currently displayed subchunks per chunk (from last build)
	std::unordered_map<glm::ivec2, std::unordered_set<int>, ivec2_hash> _lastDisplayedSubY;
	// Debug snapshot values exposed to UI (stable addresses, written on main thread)
	size_t _dbg_chunksMemoryUsage{0};
	int _dbg_renderDistance{0};
	int _dbg_currentRender{0};
	int _dbg_chunksCount{0};
	int _dbg_displayedCount{0};
	int _dbg_modifiedCount{0};

	// Methods
private:
	// Init methods
	void initData();

	// Edits (queue if chunk not ready)
	void applyPendingFor(const ivec2& pos);

	// Runtime chunk loading/unloading
	Chunk *loadChunk(int x, int z, int render, const ivec2 &chunkPos, int resolution);
	bool hasMoved(const ivec2 &oldPos);
	// What a build showed: displayed columns left out (not fully meshed yet), and
	// columns shown within LOADING_RADIUS chunks of the camera.
	struct BuildCoverage { size_t hidden = 0, nearShown = 0; };
	// reuse: hand the renderer only the columns remeshed since the last build
	// (InstanceArena.hpp). Off: a full build, which also restarts the layout.
	BuildCoverage buildFacesToDisplay(DisplayData *fillData, DisplayData *transparentFillData, bool reuse = false);
	// A shown column as the last build laid it out (display build thread only).
	struct ColumnMesh {
		uint64_t revision = 0;
		uint64_t build = 0; // last build that showed it
		bool fresh = false; // snapshotted by the current build
		InstanceArena::Slot solid, transparent;
		std::vector<DrawArraysIndirectCommand> solidCmds, transparentCmds; // baseInstance within the slot
		std::vector<vec4> solidOrigins, transparentOrigins;
		std::vector<uint32_t> solidMeta, transparentMeta; // direction and lava bits
		std::vector<int> solidVerts, transparentVerts;    // only while a build places them
	};
	std::unordered_map<ivec2, ColumnMesh, ivec2_hash> _columnMeshes;
	InstanceArena _solidArena, _transparentArena;
	uint64_t _displayBuilds = 0;
	void forgetDisplayLayout() { _columnMeshes.clear(); _solidArena = {}; _transparentArena = {}; }
	// The loading screen ends once the area of a render distance 15 is shown,
	// or the whole first pass if the render distance is smaller.
	static constexpr int LOADING_RADIUS = 7;
	// Columns rebuilt per upgrade batch: bounds how long edits and display passes wait.
	static constexpr size_t UPGRADE_BATCH = 16;
	// Columns needing finer detail are dropped and generated anew instead of
	// upgraded in place. shortcut: the upgrade path is about 3x slower for reasons
	// not found yet; it stays for edited columns and to be fixed later.
	static constexpr bool REBUILD_LOD_UPGRADES = false;
	// Until loading ends, columns past the loading area (plus the ring its edge
	// columns wait on to mesh) generate and mesh last, so a large render distance
	// doesn't delay the first frame.
	bool pastLoadingArea(ivec2 pos, ivec2 camChunk) const {
		const ivec2 d = pos - camChunk;
		return !_firstPassPublished && std::max(std::abs(d.x), std::abs(d.y)) > LOADING_RADIUS + 1;
	}
	std::atomic_bool _oreView{false};
	void updateFillData(bool incremental = false);
	void collectOres();
	std::mutex _oresMutex;
	std::vector<SubChunk::Ore> _oreSnapshot; // the F8 view's, from the last display pass
	bool _oresFresh = false;

	// Chunks edit tracking
	// Returns true when it flushed player edits (urgent layers).
	bool	flushDirtyChunks(bool incremental = false);
	void markBlockDirty(const ivec3& worldPos, bool urgent = false);
	void markLayerDirty(const ivec2& pos, int layer);
	Chunk* prepareStreamingChunk(ivec2 pos, int resolution);
	// Rebuilds columns at a finer resolution, many layers at once on the pool.
	void upgradeColumns(const std::vector<std::pair<Chunk*, int>>& columns);
	// Meshes columns and their face neighbors before any display pass can publish
	// them apart. Callers hold the display build and edit locks.
	void remeshWithNeighbors(const std::vector<Chunk*>& columns);

	// LRU + cache budget helpers
	void touchLRU(const ivec2& pos);
	void enforceCountBudget();
	bool evictChunkAt(const ivec2& pos);
	bool evictChunkAtLocked(const ivec2& pos);
	std::unique_lock<std::mutex> lockDisplayBuild(); // any thread but the display worker: never starved by it
	std::atomic_int _loaderWaitsForBuild{0};
public:
	// Set when a server owns the blocks (docs/adr/0001-multiplayer.md), before the
	// world starts. Both modes report the player's own edits and may evict edited
	// columns (the server keeps their edits).
	// - HOST: the server shares this loader's blocks (HostWorld). Liquids flow here,
	//   stepped by the server's tick (stepLiquids); a column gets its recorded edits
	//   (editsOf) when it reaches full resolution.
	// - REMOTE: the loader subscribes to the full-resolution columns it loads and
	//   unsubscribes on eviction (column), and simulates no liquids.
	// Called from loader threads.
	struct ServerLink {
		enum Mode { NONE, HOST, REMOTE } mode = NONE;
		std::function<void(ivec3 pos, BlockType block)> edit;
		std::function<void(ivec2 column, bool loaded)> column;
		std::function<std::vector<std::pair<ivec3, BlockType>>(ivec2 column)> editsOf;
	};
	void setServerLink(ServerLink link) { _server = std::move(link); }
	// The host shares the server grid, so placement requests are applied there after validation.
	bool playerSetBlock(ivec2 chunkPos, ivec3 worldPos, BlockType value);
	// After the streaming thread joins, release this world's edit subscriptions.
	void unsubscribeAll() {
		std::lock_guard<std::mutex> lock(_subscribedMutex);
		if (_server.mode == ServerLink::REMOTE)
			for (auto pos : _subscribed) _server.column(pos, false);
		_subscribed.clear();
	}
	bool serverLinked() const { return _server.mode != ServerLink::NONE; }
	// HOST: one tick of liquids; the blocks it changed are appended to `changed`.
	void stepLiquids(std::vector<std::pair<ivec3, BlockType>> &changed);
	// Record each removal while the column is still locked against eviction.
	void stepLeaves(const std::function<void(ivec3)> &removed = {});
	// The column is loaded at full resolution with its blocks.
	bool fullyLoaded(ivec2 column);
	// HOST: the server's players (columns). The columns within `radius` of one are
	// pinned: never evicted, and liquids flow there as around the camera. Returns them,
	// nearest a player first, for the caller to load (loadHidden).
	std::vector<ivec2> setPlayerCenters(const std::vector<ivec2> &centers, int radius);
	bool pinned(ivec2 column);
	// Loads the column at full resolution without drawing it. Blocks for its generation:
	// call it from its own thread, never a pool task (generation waits on the pool).
	void loadHidden(ivec2 column);
private:
	ServerLink _server;
	std::mutex _subscribedMutex;
	std::unordered_set<ivec2, ivec2_hash> _subscribed;
	void reportLoaded(Chunk &chunk);
	void reportEvicted(ivec2 column);
	std::mutex _centersMutex;
	std::vector<ivec2> _playerCenters;
	int _playerRadius = 0;
	std::unordered_set<ivec2, ivec2_hash> _pinned;
	std::vector<ivec2> _waterPlayerCenters; // what stepWater last woke dormant liquids for
	bool nearCenter(ivec2 column, int range);
	// Finds or generates the column at `resolution` (finer only); not displayed.
	Chunk *ensureChunk(ivec2 pos, int resolution);
public:
	ChunkLoader(
		int seed,
		Camera &camera,
		ThreadPool &pool,
		Chrono &chronoHelper,
		std::atomic_bool *isRunning,
		std::mutex &sharedDrawDataMutex,
		std::queue<DisplayData *>	&solidStagedDataQueue,
		std::queue<DisplayData *>	&transparentStagedDataQueue,
		CaveWaterSettings caveWaterSettings = {},
		LavaSettings lavaSettings = {},
		CaveGenerationSettings caveSettings = {},
		OreGenerationConfig oreConfig = {}
	);
	~ChunkLoader();

	// Init methods
	void initSpawn();
	// The column under the camera, at full resolution and drawn, before the first frame.
	void loadColumnUnderCamera();

	// Runtime chunk loading/unloading/updating
	void	loadChunks(ivec2 camPosition);
	void	unloadChunks(ivec2 newCamChunk);
	void	scheduleDisplayUpdate();
	// Advance simulation once per fixed game tick; rendering only consumes meshes.
	void	updateWaterTick();
	void setWaterSourceConversion(bool enabled);
	size_t pendingWaterUpdates();
	void waterDebugSlice(glm::ivec3 center, std::array<std::string,17>& rows);
	// Synchronous rebuild of staged DisplayData snapshot (used for compaction)
	void	rebuildDisplayDataNow();
	bool oreView() const { return _oreView.load(); }
	// F8: draws only the ores (StoneEngine), from the meshes as they are: no remesh.
	void setOreView(bool enabled) { _oreView = enabled; if (enabled) scheduleDisplayUpdate(); }
	// The ores collected since the last call (each display pass while the view is on); false: none new.
	bool takeOres(std::vector<SubChunk::Ore> &out);
	// Snapshot atomics into UI-visible plain fields (call on main thread)
	void	snapshotDebugCounters();

	// Shared data getters
	Chunk*			getChunk(const ivec2 &position);
	SubChunk*		getSubChunk(ivec3 &position);
	BlockType		getBlock(ivec2 chunkPos, ivec3 worldPos);
	TopBlock		findTopBlockY(ivec2 chunkPos, ivec2 worldPos, bool includeLiquids = false);
	TopBlock		findBlockUnderPlayer(ivec2 chunkPos, ivec3 worldPos);
	bool			getIsRunning() override;
	NoiseGenerator &getNoiseGenerator() override;
	CaveGenerator &getCaveGenerator() override { return _caveGen; }
	const CaveWaterGenerator& getCaveWaterGenerator() const override { return _caveWaterGen; }
	const LavaGenerator& getLavaGenerator() const override { return _lavaGen; }
	const OreGenerator& getOreGenerator() const override { return _oreGen; }
	void spillBlock(ivec2 chunkPos, ivec3 worldPos, BlockType block) override {
		setBlockOrQueue(chunkPos, worldPos, block, /*byPlayer=*/false, /*spill=*/true);
		markChunkDirty(chunkPos);
	}
	void pendingLights(uint64_t completed, std::vector<LavaEmitter>& out);
	uint64_t lavaLightRevision() const { return _lavaLightRevision.load(); }
	bool firstPassPublished() const { return _firstPassPublished.load(); }
	// Exposed lava faces of columns within `radius` chunks of `center` (all by default).
	std::vector<LavaEmitter> lavaEmitters(glm::ivec2 center = {0, 0}, int radius = std::numeric_limits<int>::max());
	void			getDisplayedChunksSnapshot(std::vector<glm::ivec2>& out);
	bool			hasRenderableChunks();

	// Shared data setters
	bool	setBlockOrQueue(ivec2 chunkPos, ivec3 worldPos, BlockType value, bool byPlayer = true, bool spill = false);
	void	markChunkDirty(const ivec2& pos);
	bool	setBlock(ivec2 chunkPos, ivec3 worldPos, BlockType value, bool byPlayer, bool spill = false);
	void	setViewProj(Frustum &f);

	// Flowers: scan a subchunk once and stage its flower cells for the renderer
	void scanAndRecordFlowersFor(const glm::ivec2& cpos, int subY, class SubChunk* sc, int resolution);
	// Flowers: fetch and clear all staged flower cells
	void fetchAndClearDiscoveredFlowers(std::vector<std::tuple<glm::ivec2,int,glm::ivec3,BlockType>>& out);
	// Flower cells that setBlock changed in displayed columns (server edits, other
	// players, liquids washing plants away): their render instances are redone.
	void fetchFlowerEdits(std::vector<std::pair<ivec3, BlockType>>& out);

	// Visible subchunks snapshot for external culling (e.g., flower instances)
	void getDisplayedSubchunksSnapshot(std::unordered_map<glm::ivec2, std::unordered_set<int>, ivec2_hash>& out);
	// Reads the last published layers and rise starts in place (no copy), under their lock.
	template <class F> void withDisplaySnapshot(F&& read) {
		std::lock_guard<std::mutex> lk(_sharedDrawDataMutex);
		read(_lastDisplayedSubY, _lastRevealMs);
	}
	// Changes when the displayed columns, their layers or rise starts change
	// (not on a remesh of the same layers).
	uint64_t displaySetRevision() const { return _displaySetRevision.load(); }

	// Debug shared data getters and prints
	size_t	*getMemorySizePtr();
	int		*getRenderDistancePtr();
	// Chunks across; the next loading pass loads and unloads to match.
	int		renderDistance() const { return _renderDistance.load(); }
	void	setRenderDistance(int chunks) { _renderDistance = chunks; }
	// Settings > Shaders: columns revealed from now on rise, or appear at once.
	void	setRiseAnimation(bool enabled) { _riseAnimation = enabled; }
	// Rings at full detail before blocks double in size (0: LOD off); the next
	// loading pass applies it. Columns already finer than asked keep their detail.
	void	setLodDistance(int rings) { _lodDistance = rings; }
	void	setLeafDistance(int rings) { _leafDistance = rings; }
	void	setSimulationDistance(int rings) { _simulationDistance = rings; }
	int		*getCurrentRenderPtr();
	int		*getCachedChunksCountPtr();
	int		*getDisplayedChunksCountPtr();
	int		*getModifiedChunksCountPtr();
	void	printSizes() const;

	private:
	// Flowers helpers for lifetime across display cycles
	void clearFlowerScanMarksFor(const glm::ivec2& cpos);
	void rescanFlowersForChunk(const glm::ivec2& cpos);
};
