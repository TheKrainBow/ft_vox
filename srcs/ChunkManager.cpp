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
void ChunkManager::setViewProj(const glm::mat4& view, const glm::mat4& proj, glm::vec3 origin, bool generationView, float maxDistance)
{
	Frustum f = Frustum::fromVP(proj * view);
	if (maxDistance > 0.0f) {
		const glm::vec3 forward = -glm::vec3(view[0][2], view[1][2], view[2][2]);
		const glm::vec3 eye = glm::vec3(glm::inverse(view)[3]);
		f.p[5].n = -forward; // far plane: inside while dot(forward, x - eye) <= maxDistance
		f.p[5].d = glm::dot(forward, eye) + maxDistance;
	}
	glm::vec4 planes[6];
	for (int i = 0; i < 6; ++i)
		planes[i] = glm::vec4(f.p[i].n, f.p[i].d);
	f.origin = origin;
	_chunkRenderer.setViewProj(planes, origin);
	// proj[3][3] is 0 for a perspective projection, 1 for an orthographic one.
	_chunkRenderer.setFaceCulling(proj[3][3] == 0.0f, glm::vec3(glm::inverse(view)[3]));
	if (generationView) _chunkLoader.setViewProj(f);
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
int ChunkManager::renderSolidBlocks(bool occlusionPhase1)
{
	return _chunkRenderer.renderSolidBlocks(occlusionPhase1);
}

void ChunkManager::renderSolidBlocksOccluded(GLuint hizTex, int hizLevels, int width, int height, const glm::mat4& viewProj)
{
	_chunkRenderer.renderSolidBlocksOccluded(hizTex, hizLevels, width, height, viewProj);
}

int ChunkManager::renderTransparentBlocks(bool leaves)
{
	return _chunkRenderer.renderTransparentBlocks(leaves);
}

int ChunkManager::renderTransparentBlocksForShadow()
{
	return _chunkRenderer.renderTransparentBlocksForShadow();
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
bool ChunkManager::raycastHit(const glm::dvec3& originWorld,
						const glm::vec3& dirWorld,
						float maxDistance,
						glm::ivec3& outBlock)
{
	return _raycaster.raycastHit(originWorld, dirWorld, maxDistance, outBlock);
}

BlockType ChunkManager::raycastHitFetch(const glm::dvec3& originWorld,
						const glm::vec3& dirWorld,
						float maxDistance,
						glm::ivec3& outBlock,
						bool includeWaterSources)
{
	return _raycaster.raycastHitFetch(originWorld, dirWorld, maxDistance, outBlock, includeWaterSources);
}

bool ChunkManager::raycastDeleteOne(const glm::dvec3& originWorld,
				const glm::vec3& dirWorld,
				float maxDistance)
{
	return _raycaster.raycastDeleteOne(originWorld, dirWorld, maxDistance);
}

bool ChunkManager::raycastPlaceOne(const glm::dvec3& originWorld,
				const glm::vec3& dirWorld,
				float maxDistance,
				BlockType block)
{
	return _raycaster.raycastPlaceOne(originWorld, dirWorld, maxDistance, block);
}

bool ChunkManager::raycastPlaceOne(const glm::dvec3& originWorld,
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

uint64_t ChunkManager::drawnRevealRevision() const
{
	return _chunkRenderer.drawnRevealRevision();
}

void ChunkManager::updateWaterTick()
{
	_chunkLoader.updateWaterTick();
}
