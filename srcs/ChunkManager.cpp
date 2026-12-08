#include "ChunkManager.hpp"

ChunkManager::ChunkManager(
	int seed,
	std::atomic_bool *isRunning,
	Camera &cam,
	Chrono &chrono,
	ThreadPool &pool
):
_seed(seed),
_isRunning(isRunning),
_camera(cam),
_chronoHelper(chrono),
_threadPool(pool),
_solidStagedDataQueue(),
_transparentStagedDataQueue(),
_chunkLoader(
	seed,
	_camera,
	_threadPool,
	_chronoHelper,
	_isRunning,
	_solidDrawDataMutex,
	_solidStagedDataQueue,
	_transparentStagedDataQueue
),
_chunkRenderer(
	_solidDrawDataMutex,
	_transparentDrawDataMutex,
	_solidStagedDataQueue,
	_transparentStagedDataQueue
),
_raycaster(_chunkLoader, _camera)
{
}

ChunkManager::~ChunkManager()
{
}

// Init method for spawnpoint
void ChunkManager::initSpawn()
{
	_chunkLoader.initSpawn();
}

// Init method for GL buffers
void ChunkManager::initGLBuffer()
{
	_chunkRenderer.initGLBuffer();
}

// Shutdown methods
void ChunkManager::shutDownGL()
{
	_chunkRenderer.shutdownGL();
}

// Shared data getters
size_t *ChunkManager::getMemorySizePtr() { 
	return _chunkLoader.getMemorySizePtr();
}

int	*ChunkManager::getRenderDistancePtr() { 
	return _chunkLoader.getRenderDistancePtr();
}

int	*ChunkManager::getCurrentRenderPtr() { 
	return _chunkLoader.getCurrentRenderPtr();
}

int *ChunkManager::getCachedChunksCountPtr() {
	return _chunkLoader.getCachedChunksCountPtr();
}

int *ChunkManager::getDisplayedChunksCountPtr() {
	return _chunkLoader.getDisplayedChunksCountPtr();
}

int *ChunkManager::getModifiedChunksCountPtr() {
	return _chunkLoader.getModifiedChunksCountPtr();
}

BlockType ChunkManager::getBlock(ivec2 chunkPos, ivec3 worldPos)
{
	return _chunkLoader.getBlock(chunkPos, worldPos);
}

void ChunkManager::getDisplayedChunksSnapshot(std::vector<ivec2>& out)
{
	_chunkLoader.getDisplayedChunksSnapshot(out);
}

bool ChunkManager::hasRenderableChunks()
{
	return _chunkLoader.hasRenderableChunks();
}

// Shared data setters
void ChunkManager::setViewProj(const glm::mat4& view, const glm::mat4& proj, bool generationView)
{
	Frustum f = Frustum::fromVP(proj * view);
	glm::vec4 planes[6];
	for (int i = 0; i < 6; ++i)
		planes[i] = glm::vec4(f.p[i].n, f.p[i].d);
	_chunkRenderer.setViewProj(planes);
	// proj[3][3] is 0 for a perspective projection, 1 for an orthographic one.
	_chunkRenderer.setFaceCulling(proj[3][3] == 0.0f, glm::vec3(glm::inverse(view)[3]));
	if (generationView) _chunkLoader.setViewProj(f);
}

void ChunkManager::setOcclusionSource(GLuint depthTex, int width, int height,
										const glm::mat4& view, const glm::mat4& proj,
										const glm::vec3& camPos)
{
	_chunkRenderer.setOcclusionSource(depthTex, width, height, view, proj, camPos);
}

void ChunkManager::setRendererSyncMode(bool enabled)
{
	_chunkRenderer.setSyncAfterDraw(enabled);
}

void ChunkManager::snapshotDebugCounters()
{
	_chunkLoader.snapshotDebugCounters();
}

// Chunks loading and unloading methods
void ChunkManager::loadChunks(ivec2 camPos)
{
	_chunkLoader.loadChunks(camPos);
}

void ChunkManager::unloadChunks(ivec2 camPos)
{
	_chunkLoader.unloadChunks(camPos);
}

// Draw data swapper
void ChunkManager::updateDrawData()
{
	_chunkRenderer.updateDrawData();
}

// Mesh rendering methods
int ChunkManager::renderSolidBlocks()
{
	return _chunkRenderer.renderSolidBlocks();
}

int ChunkManager::renderTransparentBlocks()
{
	return _chunkRenderer.renderTransparentBlocks();
}

int ChunkManager::renderTransparentBlocksNoCullForShadow()
{
	return _chunkRenderer.renderTransparentBlocksNoCullForShadow();
}

// Collisions helper
TopBlock ChunkManager::findBlockUnderPlayer(ivec2 chunkPos, ivec3 worldPos)
{
	return _chunkLoader.findBlockUnderPlayer(chunkPos, worldPos);
}

// Cache size debugging
void ChunkManager::printSizes() const
{
	_chunkLoader.printSizes();
}

// Raycasting (selecting, placing and deleting blocks)
bool ChunkManager::raycastHit(const glm::vec3& originWorld,
						const glm::vec3& dirWorld,
						float maxDistance,
						glm::ivec3& outBlock)
{
	return _raycaster.raycastHit(originWorld, dirWorld, maxDistance, outBlock);
}

BlockType ChunkManager::raycastHitFetch(const glm::vec3& originWorld,
						const glm::vec3& dirWorld,
						float maxDistance,
						glm::ivec3& outBlock,
						bool includeWaterSources)
{
	return _raycaster.raycastHitFetch(originWorld, dirWorld, maxDistance, outBlock, includeWaterSources);
}

bool ChunkManager::raycastDeleteOne(const glm::vec3& originWorld,
				const glm::vec3& dirWorld,
				float maxDistance)
{
	return _raycaster.raycastDeleteOne(originWorld, dirWorld, maxDistance);
}

bool ChunkManager::raycastPlaceOne(const glm::vec3& originWorld,
				const glm::vec3& dirWorld,
				float maxDistance,
				BlockType block)
{
	return _raycaster.raycastPlaceOne(originWorld, dirWorld, maxDistance, block);
}

bool ChunkManager::raycastPlaceOne(const glm::vec3& originWorld,
				const glm::vec3& dirWorld,
				float maxDistance,
				BlockType block,
				glm::ivec3& outPlaced)
{
	return _raycaster.raycastPlaceOne(originWorld, dirWorld, maxDistance, block, outPlaced);
}

void ChunkManager::fetchAndClearDiscoveredFlowers(std::vector<std::tuple<glm::ivec2,int,glm::ivec3,BlockType>>& out)
{
	_chunkLoader.fetchAndClearDiscoveredFlowers(out);
}

void ChunkManager::getDisplayedSubchunksSnapshot(std::unordered_map<glm::ivec2, std::unordered_set<int>, ivec2_hash>& out)
{
	_chunkLoader.getDisplayedSubchunksSnapshot(out);
}

void ChunkManager::getRevealSnapshot(std::unordered_map<glm::ivec2, uint32_t, ivec2_hash>& out)
{
	_chunkLoader.getRevealSnapshot(out);
}

uint64_t ChunkManager::drawnRevealRevision() const
{
	return _chunkRenderer.drawnRevealRevision();
}

void ChunkManager::updateWaterTick()
{
	_chunkLoader.updateWaterTick();
}
