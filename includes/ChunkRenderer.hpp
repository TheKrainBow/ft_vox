#pragma once

#include <unordered_set>
#include <queue>
#include <list>
#include <atomic>
#include <mutex>
#include <unordered_map>
#include <vector>
#include <limits>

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

class ChunkRenderer
{
private:
	// GL Unsigned ints
	/* Vertex array objects and vertex array buffers
		for solid and transparent rendering */
	GLuint									_vao = 0;
	GLuint									_vbo = 0;
	GLuint									_transparentVao = 0;
	GLuint									_quadIndices = 0;     // 4k + {0, 1, 2, 2, 1, 3} per face k, bound to both VAOs
	uint32_t								_quadIndexFaces = 0;  // faces it covers
	GLuint									_transparentIndirectBuffer = 0;
	GLuint									_indirectBuffer = 0;

	// SSBOs
	GLuint									_solidPosSSBO = 0;      // binding=3 for SOLID
	GLuint									_transpPosSSBO = 0;     // binding=3 for TRANSPARENT
	GLuint									_solidPosSrcSSBO = 0;   // binding 0 for solid pass
	GLuint									_transpPosSrcSSBO = 0;  // binding 0 for transparent pass
	GLuint									_solidInstSSBO = 0;     // binding=4 for SOLID
	GLuint									_transpInstSSBO = 0;    // binding=4 for TRANSPARENT
	// Bumped by setViewProj; the transparent commands are culled for _transpCulledRevision.
	uint64_t								_frustumRevision = 0, _transpCulledRevision = ~uint64_t(0);
	// Per-draw meta (direction etc.)
	// For compute: SRC is read-only; DST is compacted alongside commands
	GLuint									_solidMetaSrcSSBO = 0;
	GLuint									_transpMetaSrcSSBO = 0;
	GLuint									_solidMetaSSBO    = 0; // compacted, bound at draw (binding=7)
	GLuint									_transpMetaSSBO   = 0; // compacted, bound at draw (binding=7)

	// Update notifiers from ChunkManager
	std::atomic_bool						_needUpdate;
	std::atomic_bool						_needTransparentUpdate;

	// === GPU frustum culling ===
	// Discarding chunks outside of frustum view
	GLuint									_cullProgram = 0;
	GLuint									_frustumUBO  = 0;
	GLuint									_templIndirectBuffer = 0;
	GLuint									_transpTemplIndirectBuffer = 0;
	GLuint									_solidParamsBuf = 0;
	GLuint									_transpParamsBuf = 0;

	GLsizei									_solidDrawCount = 0;
	GLsizei									_transpDrawCount = 0;
	GLint _locLeafStart = -1;
	GLsizei _leafDrawCount = 0;
	GLint									_locNumDraws = -1;
	GLint									_locChunkSize = -1;
	// Occlusion uniforms
	GLint									_locPhase = -1;
	GLint									_locHiz = -1;
	GLint									_locViewProj = -1;
	GLint									_locScreenSize = -1;
	GLint									_locHizLevels = -1;
	GLint                                      _locCullFaces = -1;
	GLint                                      _locFaceEye = -1;
	// Eye of the current perspective view: solid draws of directions facing away
	// from it are skipped. Off for orthographic views (shadow pass).
	bool                                       _cullFaces = false;
	glm::vec3 _renderOrigin{0.0f};
	GLint _locRenderOrigin = -1;
	glm::vec3                                  _faceEye{0.0f};

	// Two-phase occlusion (frustum_cull.glsl). Phase 2 draws from its own
	// compacted buffers: gl_DrawID restarts at 0 for each draw call.
	GLuint									_occIndirectBuffer = 0;
	GLuint									_occPosSSBO = 0;
	GLuint									_occMetaSSBO = 0;
	GLuint									_occParamsBuf = 0;
	GLsizeiptr								_capOccCmd = 0, _capOccPos = 0, _capOccMeta = 0;
	GLuint									_visibleSSBO = 0;  // binding=11, one bit per solid instance slot
	GLsizeiptr								_capVisible = 0;
	bool									_visibleReset = true; // new instance buffer: draw all of it in phase 1
	GLuint									_hizTex = 0;
	int										_hizLevels = 0, _hizW = 0, _hizH = 0;
	glm::mat4								_hizViewProj{1.0f};

	// Debug/metrics
	long long								_lastSolidTris = 0;

	// Last good GPU-cull counts to avoid flashing fallback when mapping fails
	GLsizei									_lastGoodSolidCount = 0;
	GLsizei									_lastGoodTranspCount = 0;

	// Buffer capacities to minimize reallocations
	GLsizeiptr								_capTemplSolidCmd  = 0;
	GLsizeiptr								_capOutSolidCmd    = 0;
	GLsizeiptr								_capSolidInst      = 0;
	GLsizeiptr								_capSolidSSBO      = 0;
	GLsizeiptr								_capTemplTranspCmd = 0;
	GLsizeiptr								_capOutTranspCmd   = 0;
	GLsizeiptr								_capTranspInst     = 0;
	GLsizeiptr								_capTranspSSBO     = 0;
	GLsizeiptr								_capSolidSSBOSrc  = 0;
	GLsizeiptr								_capTranspSSBOSrc = 0;
	GLsizeiptr                                  _capSolidMetaSrc = 0;
	GLsizeiptr                                  _capTranspMetaSrc = 0;
	GLsizeiptr                                  _capSolidMeta   = 0;
	GLsizeiptr                                  _capTranspMeta  = 0;

	// Common mutexes between ChunkLoader and ChunkRenderer
	std::mutex								&_solidDrawDataMutex;
	std::mutex								&_transparentDrawDataMutex;

	// Solid and transparent rendering data
	DisplayData								*_solidDrawData;
	DisplayData								*_transparentDrawData;

	// Staged rendering data queue shared with ChunkLoader
	std::queue<DisplayData *>	&_solidStagedDataQueue;
	std::queue<DisplayData *>	&_transparentStagedDataQueue;

	// Boolean to avoid double buffer init
	bool	_hasBufferInitialized;

	// Optional GPU sync after each solid draw (used for shadow cascades)
	bool    _syncAfterDraw = false;
	uint64_t _drawnRevealRevision = 0; // render thread only
	// Columns changed by the builds swapped in since the last full shadow redraw (render thread only).
	std::vector<glm::ivec2> _shadowDirtyColumns;
	bool _shadowDirtyAll = true;
	// Fence to ensure previous frame finished before CPU uploads to shared buffers
	GLsync  _uploadGuard = 0;
	bool _stageMeshUploads = false;
public:
	ChunkRenderer(
		std::mutex &solidDrawDataMutex,
		std::mutex &transparentDrawDataMutex,
		std::queue<DisplayData *>	&solidStagedDataQueue,
		std::queue<DisplayData *>	&transparentStagedDataQueue
	);
	~ChunkRenderer();

	// Rendering methods
	// occlusionPhase1: main view, draws only what was visible last frame;
	// renderSolidBlocksOccluded then draws the rest that the depth pyramid shows.
	int renderSolidBlocks(bool occlusionPhase1 = false);
	void renderSolidBlocksOccluded(GLuint hizTex, int hizLevels, int width, int height, const glm::mat4& viewProj);
	int renderTransparentBlocks(bool leaves);
	// Shadow pass draws both materials with the light's frustum.
	int renderTransparentBlocksForShadow();
	// The changed columns since the last call; all: redraw everything.
	void takeShadowDirty(std::vector<glm::ivec2> &columns, bool &all) {
		columns.swap(_shadowDirtyColumns);
		_shadowDirtyColumns.clear();
		all = _shadowDirtyAll;
		_shadowDirtyAll = false;
	}

	// OpenGL setup for rendering
	void initGLBuffer();
	void ensureQuadIndices(uint32_t faces);

	// Explicit GL teardown
	void shutdownGL();

	// Shared data setters
	void setViewProj(glm::vec4 planes[6], glm::vec3 origin);

	// Swap current rendering data with new one sent from ChunkLoader
	void updateDrawData();
	void preload() {
		// A recently departed world can still be drawing. Leave its meshes
		// staged for the next frame instead of waiting on the upload fence.
		if (_uploadGuard && glClientWaitSync(_uploadGuard, 0, 0) == GL_TIMEOUT_EXPIRED) return;
		updateDrawData();
		if (_needUpdate && _solidDrawData) pushVerticesToOpenGL(false);
		if (_needTransparentUpdate && _transparentDrawData) pushVerticesToOpenGL(true);
	}
	// Reveal revision of the solid data being drawn: changes when new columns appear.
	uint64_t drawnRevealRevision() const { return _drawnRevealRevision; }
	// Whether a newer world mesh waits for updateDrawData, and if it holds a player edit.
	bool hasStagedData(bool &urgent) {
		std::lock_guard<std::mutex> lock(_solidDrawDataMutex);
		urgent = !_solidStagedDataQueue.empty() && _solidStagedDataQueue.back()->urgent;
		return !_solidStagedDataQueue.empty() || !_transparentStagedDataQueue.empty();
	}
	float furthestLoadedDistance(const glm::vec3& eye) const;

	// Control optional GPU sync after draw (avoid buffer races across passes)
	void setSyncAfterDraw(bool enabled) { _syncAfterDraw = enabled; }
	void setFaceCulling(bool enabled, const glm::vec3& eye) { _cullFaces = enabled; _faceEye = eye; }
private:
	// GPU side frustum culling helpers
	void initGpuCulling();
	void runGpuCulling(bool transparent, int phase = 0, GLuint leafDraws = 0);

    // Warmup frames after data upload that draw using the
	// template indirect buffer + SOURCE positions to avoid any
	// subtle compaction/driver edge cases on tiny batches.
	int _solidWarmupFrames = 0;
	int _transpWarmupFrames = 0;

	// Helper to send vertices to GPU before rendering stage
	// Both solid and transparent
	void pushVerticesToOpenGL(bool isTransparent);
	bool prepareTransparentDraws();
};
