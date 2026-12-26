#pragma once

#include "ft_vox.hpp"
#include "NoiseGenerator.hpp"
#include "SubChunk.hpp"
#include "CaveGenerator.hpp"
#include "Chunk.hpp"
#include "Camera.hpp"
#include "Chrono.hpp"
#include "ThreadPool.hpp"
#include "Frustum.hpp"
#include "ChunkLoader.hpp"
#include "ChunkRenderer.hpp"
#include "Raycaster.hpp"

#include <unordered_set>
#include <queue>
#include <list>
#include <atomic>
#include <mutex>
#include <unordered_map>
#include <vector>
#include <limits>

class ThreadPool;
class ChunkLoader;

class ChunkManager
{
	friend struct WaterIntegrationTest;
	friend struct PlayerHitboxTest;
	friend struct LodUpgradeTreesTest;
	friend struct DeterminismTest;
private:
	// Seed for world generation
	int	_seed;

	// Running state for game loop
	std::atomic_bool	*_isRunning;

	// Reference to camera for accurate chunk loading
	Camera &_camera;

	// Common chrono for debug
	Chrono &_chronoHelper;

	// Common threadpool for the program
	ThreadPool &_threadPool;

	// Common mutexes between ChunkLoader and ChunkRenderer
	std::mutex	_solidDrawDataMutex;
	std::mutex	_transparentDrawDataMutex;

	// Loaded chunks to be added to the display (common with ChunkRenderer)
	std::queue<DisplayData *>	_solidStagedDataQueue;
	std::queue<DisplayData *>	_transparentStagedDataQueue;

	// Frustum view based chunk loading
	ChunkLoader _chunkLoader;

	// Chunk rendering helper
	ChunkRenderer _chunkRenderer;

	// Raycasting on world data
	Raycaster _raycaster;
public:
	ChunkManager(
		int seed,
		std::atomic_bool *isRunning,
		Camera &cam,
		Chrono &chrono,
		ThreadPool &pool
	);
	~ChunkManager();
	// Init method
	void	initSpawn();
	void	loadColumnUnderCamera() { _chunkLoader.loadColumnUnderCamera(); }
	void	initGLBuffer();

	// Shutdown methods
	void	shutDownGL();

	// Shared data getters
	size_t		*getMemorySizePtr();
	int			*getRenderDistancePtr();
	void		setRenderDistance(int chunks) { _chunkLoader.setRenderDistance(chunks); }
	void		setRiseAnimation(bool enabled) { _chunkLoader.setRiseAnimation(enabled); }
	void		setLodDistance(int rings) { _chunkLoader.setLodDistance(rings); }
	void		setSimulationDistance(int rings) { _chunkLoader.setSimulationDistance(rings); }
	void		setServerLink(ChunkLoader::ServerLink link) { _chunkLoader.setServerLink(std::move(link)); }
	ChunkLoader	&loader() { return _chunkLoader; }
	// A block from the server: queued until its column has generated that layer. Liquid
	// flow is not urgent: flowing cave water would force a publish and a shadow redraw each tick.
	void		applyServerEdit(ivec2 chunkPos, ivec3 worldPos, BlockType block) {
		const bool urgent = !isLiquid(block) && !isLiquid(_chunkLoader.getBlock(chunkPos, worldPos));
		_chunkLoader.setBlockOrQueue(chunkPos, worldPos, block, /*byPlayer=*/urgent);
	}
	int			*getCurrentRenderPtr();
	int			*getCachedChunksCountPtr();
	int			*getDisplayedChunksCountPtr();
	int			*getModifiedChunksCountPtr();
	void		getDisplayedChunksSnapshot(std::vector<ivec2>& out);
	bool		hasRenderableChunks();
	BlockType	getBlock(ivec2 chunkPos, ivec3 worldPos);

	// View projection setter for renderer
	// maxDistance > 0: nothing farther than that along the view direction is drawn.
	void	setViewProj(const glm::mat4& view, const glm::mat4& proj, glm::vec3 origin, bool generationView = true, float maxDistance = 0.0f);

	// Renderer sync control (used around shadow cascades)
	void    setRendererSyncMode(bool enabled);

	// Snapshot debug counters from loader (main thread only)
	void    snapshotDebugCounters();

	// Chunks loading and unloading methods
	void loadChunks(ivec2 camPos);
	void unloadChunks(ivec2 camPos);

	// Draw data swapper
	void updateDrawData();
	void preload() { _chunkRenderer.preload(); }
	float furthestLoadedDistance(const glm::vec3& eye) const {
		return _chunkRenderer.furthestLoadedDistance(eye);
	}
	void updateWaterTick();
	uint64_t lavaLightRevision() const { return _chunkLoader.lavaLightRevision(); }
	bool firstPassPublished() const { return _chunkLoader.firstPassPublished(); }
	std::vector<LavaEmitter> lavaEmitters(glm::ivec2 center, int radius) { return _chunkLoader.lavaEmitters(center, radius); }
	void waterDebugSlice(glm::ivec3 p, std::array<std::string,17>& rows) { _chunkLoader.waterDebugSlice(p,rows); }

	// Mesh rendering methods
	// Main view with occlusion: renderSolidBlocks(true), build the depth
	// pyramid (HiZ.hpp), then renderSolidBlocksOccluded (ChunkRenderer.hpp).
	int renderSolidBlocks(bool occlusionPhase1 = false);
	void renderSolidBlocksOccluded(GLuint hizTex, int hizLevels, int width, int height, const glm::mat4& viewProj);
	int renderTransparentBlocks(bool leaves);
	int renderTransparentBlocksForShadow();
	void takeShadowDirty(std::vector<glm::ivec2> &columns, bool &all) { _chunkRenderer.takeShadowDirty(columns, all); }

	// Collisions helper
	TopBlock findBlockUnderPlayer(ivec2 chunkPos, ivec3 worldPos);

	// Cache size debugging
	void printSizes() const;

	// Raycasting
	bool raycastHit(const glm::dvec3& originWorld,
		const glm::vec3& dirWorld,
		float maxDistance,
		glm::ivec3& outBlock);
	BlockType raycastHitFetch(const glm::dvec3& originWorld,
		const glm::vec3& dirWorld,
		float maxDistance,
		glm::ivec3& outBlock,
		bool includeWaterSources = false);
	bool raycastDeleteOne(const glm::dvec3& originWorld,
		const glm::vec3& dirWorld,
		float maxDistance = 5.0f);
	void setPlacementOccupancyTest(std::function<bool(ivec3)> test) { _raycaster.placementOccupied = std::move(test); }
	bool raycastPlaceOne(const glm::dvec3& originWorld,
				const glm::vec3& dirWorld,
				float maxDistance,
				BlockType block);
	bool raycastPlaceOne(const glm::dvec3& originWorld,
				const glm::vec3& dirWorld,
				float maxDistance,
				BlockType block,
				glm::ivec3& outPlaced);

	// Flowers
	void fetchAndClearDiscoveredFlowers(std::vector<std::tuple<glm::ivec2,int,glm::ivec3,BlockType>>& out);
	void fetchFlowerEdits(std::vector<std::pair<ivec3, BlockType>>& out) { _chunkLoader.fetchFlowerEdits(out); }
	template <class F> void withDisplaySnapshot(F&& read) { _chunkLoader.withDisplaySnapshot(std::forward<F>(read)); }
	uint64_t displaySetRevision() const { return _chunkLoader.displaySetRevision(); }
	uint64_t drawnRevealRevision() const;
	bool hasStagedData(bool &urgent) { return _chunkRenderer.hasStagedData(urgent); }
};
