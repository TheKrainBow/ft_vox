#include "ChunkRenderer.hpp"
#include "define.hpp"
#include "PerfLog.hpp"

// Bytes one world-buffer upload sends to the GPU (for the perf log).
static long long uploadBytes(const DisplayData* d) {
	return (long long)((d->vertexData.size() + d->patchData.size()) * sizeof(int) + d->ssboData.size() * sizeof(glm::vec4)
		+ d->indirectBufferData.size() * sizeof(DrawArraysIndirectCommand) * 2 + d->drawMeta.size() * sizeof(uint32_t));
}

ChunkRenderer::ChunkRenderer(
	std::mutex &solidDrawDataMutex,
	std::mutex &transparentDrawDataMutex,
	std::queue<DisplayData *>	&solidStagedDataQueue,
	std::queue<DisplayData *>	&transparentStagedDataQueue
) :
_needUpdate(true),
_needTransparentUpdate(true),
_solidDrawDataMutex(solidDrawDataMutex),
_transparentDrawDataMutex(transparentDrawDataMutex),
_solidDrawData(nullptr),
_transparentDrawData(nullptr),
_solidStagedDataQueue(solidStagedDataQueue),
_transparentStagedDataQueue(transparentStagedDataQueue),
_hasBufferInitialized(false)
{
}

ChunkRenderer::~ChunkRenderer()
{
	delete _solidDrawData;
	delete _transparentDrawData;
	if (_uploadGuard) { glDeleteSync(_uploadGuard); _uploadGuard = 0; }
}

// Explicit GL teardown
void ChunkRenderer::shutdownGL()
{
	// Delete GL programs and buffers created by ChunkRenderer
	if (_cullProgram) { glDeleteProgram(_cullProgram); _cullProgram = 0; }
	if (_faceProgram) { glDeleteProgram(_faceProgram); _faceProgram = 0; }
	for (FaceList* l : {&_faceMain, &_faceOcc}) {
		for (GLuint* b : {&l->faces, &l->layers, &l->draws}) if (*b) { glDeleteBuffers(1, b); *b = 0; }
		l->capFaces = l->capDraws = 0;
	}
	if (_vao) { glDeleteVertexArrays(1, &_vao); _vao = 0; }
	if (_transparentVao) { glDeleteVertexArrays(1, &_transparentVao); _transparentVao = 0; }

	if (_vbo) { glDeleteBuffers(1, &_vbo); _vbo = 0; }
	if (_quadIndices) { glDeleteBuffers(1, &_quadIndices); _quadIndices = 0; _quadIndexFaces = 0; }
	if (_indirectBuffer) { glDeleteBuffers(1, &_indirectBuffer); _indirectBuffer = 0; }

	if (_transparentIndirectBuffer) { glDeleteBuffers(1, &_transparentIndirectBuffer); _transparentIndirectBuffer = 0; }

	if (_templIndirectBuffer) { glDeleteBuffers(1, &_templIndirectBuffer); _templIndirectBuffer = 0; }
	if (_transpTemplIndirectBuffer) { glDeleteBuffers(1, &_transpTemplIndirectBuffer); _transpTemplIndirectBuffer = 0; }
	if (_frustumUBO) { glDeleteBuffers(1, &_frustumUBO); _frustumUBO = 0; }

	if (_solidPosSSBO) { glDeleteBuffers(1, &_solidPosSSBO); _solidPosSSBO = 0; }
	if (_transpPosSSBO) { glDeleteBuffers(1, &_transpPosSSBO); _transpPosSSBO = 0; }
	if (_solidInstSSBO) { glDeleteBuffers(1, &_solidInstSSBO); _solidInstSSBO = 0; }
	if (_transpInstSSBO) { glDeleteBuffers(1, &_transpInstSSBO); _transpInstSSBO = 0; }
	if (_solidPosSrcSSBO)  { glDeleteBuffers(1, &_solidPosSrcSSBO);  _solidPosSrcSSBO = 0; }
	if (_transpPosSrcSSBO) { glDeleteBuffers(1, &_transpPosSrcSSBO); _transpPosSrcSSBO = 0; }
	if (_solidMetaSrcSSBO) { glDeleteBuffers(1, &_solidMetaSrcSSBO); _solidMetaSrcSSBO = 0; }
	if (_transpMetaSrcSSBO){ glDeleteBuffers(1, &_transpMetaSrcSSBO); _transpMetaSrcSSBO = 0; }
	if (_solidMetaSSBO)    { glDeleteBuffers(1, &_solidMetaSSBO);    _solidMetaSSBO = 0; }
	if (_transpMetaSSBO)   { glDeleteBuffers(1, &_transpMetaSSBO);   _transpMetaSSBO = 0; }

	if (_occIndirectBuffer) { glDeleteBuffers(1, &_occIndirectBuffer); _occIndirectBuffer = 0; }
	if (_occPosSSBO)        { glDeleteBuffers(1, &_occPosSSBO);        _occPosSSBO = 0; }
	if (_occMetaSSBO)       { glDeleteBuffers(1, &_occMetaSSBO);       _occMetaSSBO = 0; }
	if (_occParamsBuf)      { glDeleteBuffers(1, &_occParamsBuf);      _occParamsBuf = 0; }
	if (_visibleSSBO)       { glDeleteBuffers(1, &_visibleSSBO);       _visibleSSBO = 0; }
	_capOccCmd = _capOccPos = _capOccMeta = _capVisible = 0;
	_visibleReset = true;
}

// Shared data setters
void ChunkRenderer::setViewProj(glm::vec4 planes[6]) {
	// Orphan UBO storage to avoid writing into memory potentially in use
	glNamedBufferData(_frustumUBO, 6 * sizeof(glm::vec4), planes, GL_DYNAMIC_DRAW);
}

// Swap old rendering data with new staged data from ChunkLoader
void ChunkRenderer::updateDrawData()
{
	std::lock_guard<std::mutex> lock(_solidDrawDataMutex);

	// queues: keep only the newest staged data to minimize uploads
	// A skipped build's slot changes carry over to the next one (InstanceArena.hpp).
	while (_solidStagedDataQueue.size() > 1)
	{
		DisplayData *old = _solidStagedDataQueue.front();
		_solidStagedDataQueue.pop();
		mergeDisplayData(*_solidStagedDataQueue.front(), *old);
		delete old;
	}
	while (_transparentStagedDataQueue.size() > 1)
	{
		DisplayData *old = _transparentStagedDataQueue.front();
		_transparentStagedDataQueue.pop();
		mergeDisplayData(*_transparentStagedDataQueue.front(), *old);
		delete old;
	}
	if (!_solidStagedDataQueue.empty())
	{
		DisplayData *stagedData = _solidStagedDataQueue.front();
		if (_needUpdate && _solidDrawData) mergeDisplayData(*stagedData, *_solidDrawData); // never uploaded
		std::swap(stagedData, _solidDrawData);
		_drawnRevealRevision = _solidDrawData->revealRevision;
		delete stagedData;
		stagedData = nullptr;
		_solidStagedDataQueue.pop();
		_needUpdate = true;
		// Avoid warmup template path to prevent initial full-scene flash
		_solidWarmupFrames = 0;
	}
	if (!_transparentStagedDataQueue.empty())
	{
		
		DisplayData *stagedData = _transparentStagedDataQueue.front();
		if (_needTransparentUpdate && _transparentDrawData) mergeDisplayData(*stagedData, *_transparentDrawData); // never uploaded
		std::swap(stagedData, _transparentDrawData);
		delete stagedData;
		stagedData = nullptr;
		_transparentStagedDataQueue.pop();
		_needTransparentUpdate = true;
		// Avoid warmup template path for transparent as well
		_transpWarmupFrames = 0;
	}

	// SSBOs are uploaded per-pass in pushVerticesToOpenGL
	// removed debug mismatch logs for solid
	// Transparent sanity (uses the same SSBO)
	// removed debug mismatch logs for transparent
}

// Read the active render snapshot, not queued generation or cached columns.
// Origins survive CPU instance-buffer cleanup after upload. Recompute against
// the current eye so flying vertically and moving back toward terrain both work.
float ChunkRenderer::furthestLoadedDistance(const glm::vec3& eye) const
{
	float distanceSquared = 0.0f;
	for (const auto* data : {_solidDrawData, _transparentDrawData}) {
		if (!data) continue;
		for (const auto& origin : data->ssboData) {
			glm::vec3 minimum(origin);
			glm::vec3 maximum = minimum + glm::vec3(CHUNK_SIZE);
			glm::vec3 extent = glm::max(glm::abs(minimum - eye), glm::abs(maximum - eye));
			distanceSquared = std::max(distanceSquared, glm::dot(extent, extent));
		}
	}
	return std::sqrt(distanceSquared);
}

// Render passes for solid and transparent blocks
int ChunkRenderer::renderSolidBlocks(bool occlusionPhase1)
{
	if (!_solidDrawData) return 0;
	if (_needUpdate) { auto start = perf::Clock::now(); pushVerticesToOpenGL(false); perf::upload(uploadBytes(_solidDrawData), start); }
	if (_solidDrawCount == 0) {
		// No fresh commands this frame. If a last good count exists, draw those
		// existing commands to avoid an empty frame while chunks update.
		if (_lastGoodSolidCount > 0) {
			glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, _solidPosSSBO);
			glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, _solidInstSSBO);
			glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 7, _solidMetaSSBO);
			glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 7, _solidMetaSSBO);
			glBindVertexArray(_vao);
			glBindBuffer(GL_DRAW_INDIRECT_BUFFER, _indirectBuffer);
			glBindBuffer(GL_PARAMETER_BUFFER_ARB, 0);
			glMultiDrawElementsIndirect(GL_TRIANGLES, GL_UNSIGNED_INT, nullptr, _lastGoodSolidCount,
				sizeof(DrawElementsIndirectCommand)
			);
			glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
			glBindVertexArray(0);
			return (int)_lastSolidTris; // approximate, kept from last build
		}
		return 0;
	}

	// Warmup/template path intentionally disabled on startup to avoid flashing
	bool useTemplatePath = (_solidWarmupFrames > 0);
	if (_solidDrawCount > 0 && _solidPosSrcSSBO && _templIndirectBuffer && useTemplatePath) {
		// Template path: bind SOURCE position, instances and per-draw meta
		glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, _solidPosSrcSSBO);
		glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, _solidInstSSBO);
		glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 7, _solidMetaSrcSSBO);
		glBindVertexArray(_vao);
		glBindBuffer(GL_DRAW_INDIRECT_BUFFER, _templIndirectBuffer);
		glBindBuffer(GL_PARAMETER_BUFFER_ARB, 0);
		glMultiDrawElementsIndirect(GL_TRIANGLES, GL_UNSIGNED_INT, nullptr, _solidDrawCount,
								   sizeof(DrawElementsIndirectCommand));
		glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
		glBindVertexArray(0);
		if (_solidWarmupFrames > 0) --_solidWarmupFrames;
		return (int)_lastSolidTris;
	}

	runGpuCulling(false, occlusionPhase1 ? 1 : 0);
	if (occlusionPhase1) perf::mark("solid-cull"); // main view only: the other passes keep their totals

	// Bind per-pass SSBOs (single-buffer path)
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, _solidPosSSBO);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, _solidInstSSBO);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 7, _solidMetaSSBO);

	glBindVertexArray(_vao);
	glBindBuffer(GL_DRAW_INDIRECT_BUFFER, _indirectBuffer);
	glBindBuffer(GL_PARAMETER_BUFFER_ARB, _solidParamsBuf); // contains uint drawCount

	// Exactly one draw below: the explicit path for small lists, IndirectCount
	// otherwise (an unconditional IndirectCount here drew the world twice).
	// Robust path for small draw lists: avoid IndirectCount on some drivers
	// that may drop draws when the count is small. Read the count and use
	// glMultiDrawArraysIndirect explicitly.
	bool usedExplicit = drawCompactFaces(false, occlusionPhase1);
	if (!usedExplicit && _solidDrawCount <= 32) {
		GLuint* mapped = (GLuint*)glMapNamedBufferRange(
			_solidParamsBuf, 0, sizeof(GLuint), GL_MAP_READ_BIT);
		GLuint dc = 0;
		if (mapped) { dc = *mapped; glUnmapNamedBuffer(_solidParamsBuf); }
		if (dc > 0) {
			_lastGoodSolidCount = (GLsizei)dc;
			glBindBuffer(GL_PARAMETER_BUFFER_ARB, 0);
			glMultiDrawElementsIndirect(GL_TRIANGLES, GL_UNSIGNED_INT, nullptr, (GLsizei)dc,
									   sizeof(DrawElementsIndirectCommand));
			glBindBuffer(GL_PARAMETER_BUFFER_ARB, _solidParamsBuf);
			usedExplicit = true;
		}
	}
	if (!usedExplicit) {
		glMultiDrawElementsIndirectCount(GL_TRIANGLES, GL_UNSIGNED_INT, /*indirect*/ nullptr,
									   /*drawcount*/ 0, /*maxcount*/ _solidDrawCount,
									   sizeof(DrawElementsIndirectCommand));
	}

	glBindBuffer(GL_PARAMETER_BUFFER_ARB, 0);
	glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);

	// When requested (shadow rendering), the next culling pass must not overwrite
	// the shared command/instance buffers while this draw is still in flight
	// (rare "scrambled subchunk" flashes). Order it on the GPU: a CPU fence wait
	// here stalled the frame for the whole GPU queue (10-24 ms per shadow update).
	if (_syncAfterDraw)
		glMemoryBarrier(GL_ALL_BARRIER_BITS);

	// Always set an upload guard after finishing a draw using these buffers.
	// On the next upload, wait on this to avoid races.
	if (_uploadGuard) { glDeleteSync(_uploadGuard); _uploadGuard = 0; }
	_uploadGuard = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);

	// Prefer cached triangles count if CPU buffers were discarded
	long long tris = 0;
	if (!_solidDrawData->indirectBufferData.empty()) {
		for (const auto& c : _solidDrawData->indirectBufferData) {
			long long per = (c.count >= 3) ? (c.count - 2) : 0;
			tris += (long long)c.instanceCount * per;
		}
		_lastSolidTris = tris;
	} else {
		tris = _lastSolidTris;
	}

	// After solid upload/draw, CPU-side solid draw data is no longer needed
	// Keep ssboData for the transparent pass upload
	if (!_needUpdate) {
		_solidDrawData->vertexData.clear();
		_solidDrawData->indirectBufferData.clear();
		_solidDrawData->drawMeta.clear();
		std::vector<int>().swap(_solidDrawData->vertexData);
		std::vector<InstancePatch>().swap(_solidDrawData->patches);
		std::vector<int>().swap(_solidDrawData->patchData);
		std::vector<DrawArraysIndirectCommand>().swap(_solidDrawData->indirectBufferData);
		std::vector<uint32_t>().swap(_solidDrawData->drawMeta);
	}
	// removed draw count log
	return (int)tris;
}

int ChunkRenderer::renderTransparentBlocks()
{
	if (!_transparentDrawData) return 0;
	if (_needTransparentUpdate) { auto start = perf::Clock::now(); pushVerticesToOpenGL(true); perf::upload(uploadBytes(_transparentDrawData), start); }
	if (_transpDrawCount == 0) return 0;

	// Bypass compute compaction for transparent: use template commands and SOURCE buffers
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, _transpPosSrcSSBO);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, _transpInstSSBO);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 7, _transpMetaSrcSSBO);

	glDisable(GL_CULL_FACE);
	glBindVertexArray(_transparentVao);
	glBindBuffer(GL_DRAW_INDIRECT_BUFFER, _transpTemplIndirectBuffer);
	glMultiDrawElementsIndirect(GL_TRIANGLES, GL_UNSIGNED_INT, nullptr, _transpDrawCount,
							  sizeof(DrawElementsIndirectCommand));
	glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
	glBindVertexArray(0);
	// Set an upload guard after finishing transparent draw, too
	if (_uploadGuard) { glDeleteSync(_uploadGuard); _uploadGuard = 0; }
	_uploadGuard = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
	// After transparent upload/draw, CPU-side transparent draw data is no longer needed
	if (!_needTransparentUpdate) {
		_transparentDrawData->vertexData.clear();
		_transparentDrawData->indirectBufferData.clear();
		_transparentDrawData->drawMeta.clear();
		std::vector<int>().swap(_transparentDrawData->vertexData);
		std::vector<InstancePatch>().swap(_transparentDrawData->patches);
		std::vector<int>().swap(_transparentDrawData->patchData);
		std::vector<DrawArraysIndirectCommand>().swap(_transparentDrawData->indirectBufferData);
		std::vector<uint32_t>().swap(_transparentDrawData->drawMeta);
	}
	return (int)_transpDrawCount;
	// removed dumps for transparent
	// Early-return above; code below is never executed in template path
	// Keeping function structure minimal for now while stabilizing visuals.
}

int ChunkRenderer::renderTransparentBlocksNoCullForShadow()
{
	if (!_transparentDrawData) return 0;
	// Do not update/upload; assume previous frame uploaded buffers exist
	if (_transpDrawCount == 0) return 0;

	// Bind per-pass SSBOs: use SOURCE positions (binding=3) so no compute is required
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, _transpPosSrcSSBO);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, _transpInstSSBO);
	// Use SOURCE meta here to match the template commands (no compaction)
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 7, _transpMetaSrcSSBO);

	glDisable(GL_CULL_FACE);
	glBindVertexArray(_transparentVao);
	glBindBuffer(GL_DRAW_INDIRECT_BUFFER, _transpTemplIndirectBuffer);
	glMultiDrawElementsIndirect(GL_TRIANGLES, GL_UNSIGNED_INT, nullptr, _transpDrawCount,
							 sizeof(DrawElementsIndirectCommand));
	glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
	glBindVertexArray(0);
	return (int)_transpDrawCount;
}

// GPU side frustum culling helpers (init and run)
void ChunkRenderer::initGpuCulling() {
	_cullProgram  = compileComputeShader("shaders/compute/frustum_cull.glsl");
	_locNumDraws  = glGetUniformLocation(_cullProgram, "numDraws");
	_locChunkSize = glGetUniformLocation(_cullProgram, "chunkSize");
	_locPhase      = glGetUniformLocation(_cullProgram, "phase");
	_locHiz        = glGetUniformLocation(_cullProgram, "hiz");
	_locViewProj   = glGetUniformLocation(_cullProgram, "viewProj");
	_locScreenSize = glGetUniformLocation(_cullProgram, "screenSize");
	_locHizLevels  = glGetUniformLocation(_cullProgram, "hizLevels");
	_locCullFaces = glGetUniformLocation(_cullProgram, "cullFaces");
	_locFaceEye   = glGetUniformLocation(_cullProgram, "faceEye");
	_faceProgram  = compileComputeShader("shaders/compute/face_cull.glsl");
	_locFaceMode       = glGetUniformLocation(_faceProgram, "mode");
	_locFaceEyeUniform = glGetUniformLocation(_faceProgram, "eye");
	_locChunkFaces     = glGetUniformLocation(_faceProgram, "chunkFaces");
	_locMaxChunks      = glGetUniformLocation(_faceProgram, "maxChunks");

	// Frustum UBO (6 vec4)
	glCreateBuffers(1, &_frustumUBO);
	glNamedBufferData(_frustumUBO, sizeof(glm::vec4) * 6, nullptr, GL_DYNAMIC_DRAW);
}

void ChunkRenderer::runGpuCulling(bool transparent, int phase) {
	GLuint templ = transparent ? _transpTemplIndirectBuffer : _templIndirectBuffer;
	GLsizei count = transparent ? _transpDrawCount : _solidDrawCount;
	if (count <= 0) return;
	const bool occ = phase == 2;
	GLuint out    = occ ? _occIndirectBuffer : transparent ? _transparentIndirectBuffer : _indirectBuffer;
	GLuint param  = occ ? _occParamsBuf : transparent ? _transpParamsBuf : _solidParamsBuf;
	GLuint posSrc = transparent ? _transpPosSrcSSBO : _solidPosSrcSSBO;
	GLuint posDst = occ ? _occPosSSBO : transparent ? _transpPosSSBO : _solidPosSSBO;
	GLuint metaSrc= transparent ? _transpMetaSrcSSBO: _solidMetaSrcSSBO;
	GLuint metaDst= occ ? _occMetaSSBO : transparent ? _transpMetaSSBO : _solidMetaSSBO;

	// reset counter to 0 using orphaning to avoid racing on in-use storage
	GLuint zero = 0;
	glNamedBufferData(param, sizeof(GLuint), &zero, GL_DYNAMIC_DRAW);

	// Visibility record: one bit per instance slot (frustum_cull.glsl). A whole
	// new instance buffer moves every draw, so it starts all visible (phase 1
	// then draws the whole frustum once).
	if (!transparent && phase != 0) {
		if (_visibleSSBO == 0) glCreateBuffers(1, &_visibleSSBO);
		const GLsizeiptr instances = _capSolidInst / GLsizeiptr(sizeof(int));
		const GLsizeiptr bytes = (instances / 32 + 1) * GLsizeiptr(sizeof(GLuint));
		if (_capVisible < bytes) {
			GLsizeiptr cap = std::max<GLsizeiptr>(_capVisible, 4096);
			while (cap < bytes) cap *= 2;
			glNamedBufferData(_visibleSSBO, cap, nullptr, GL_DYNAMIC_DRAW);
			_capVisible = cap;
			_visibleReset = true;
		}
		if (_visibleReset) {
			const GLuint one = 1u;
			glClearNamedBufferSubData(_visibleSSBO, GL_R32UI, 0, _capVisible, GL_RED_INTEGER, GL_UNSIGNED_INT, &one);
			_visibleReset = false;
		}
		glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 11, _visibleSSBO);
	}

	glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);

	GLint prev = 0; glGetIntegerv(GL_CURRENT_PROGRAM, &prev);
	glUseProgram(_cullProgram);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, posSrc); // read
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, templ);  // read
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, out);    // write (commands)
	glBindBufferBase(GL_UNIFORM_BUFFER,        3, _frustumUBO);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 5, param);  // counter
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 6, posDst); // write (compacted posRes)
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 7, metaSrc); // read meta
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 8, metaDst); // write compacted meta

	glUniform1ui(_locNumDraws, (GLuint)count);
	glUniform1f (_locChunkSize, (float)CHUNK_SIZE);
	glUniform1i(_locPhase, transparent ? 0 : phase);
	// Leaves and water draw both sides: only solid faces can be culled by direction.
	if (_locCullFaces >= 0) glUniform1i(_locCullFaces, !transparent && _cullFaces ? 1 : 0);
	if (_locFaceEye >= 0)   glUniform3fv(_locFaceEye, 1, glm::value_ptr(_faceEye));
	if (occ) {
		glBindTextureUnit(7, _hizTex);
		glUniform1i(_locHiz, 7);
		glUniform1i(_locHizLevels, _hizLevels);
		glUniform2f(_locScreenSize, float(_hizW), float(_hizH));
		glUniformMatrix4fv(_locViewProj, 1, GL_FALSE, glm::value_ptr(_hizViewProj));
	}

	GLuint groups = (count + 63u) / 64u;
	glDispatchCompute(groups, 1, 1);

	glMemoryBarrier(GL_COMMAND_BARRIER_BIT | GL_SHADER_STORAGE_BARRIER_BIT);
	if (occ) glBindTextureUnit(7, 0);
	glUseProgram(prev ? (GLuint)prev : 0);
}

// Faces per draw of the face pass: its quad index buffer stays 1.5 MB.
static constexpr uint32_t FACE_CHUNK = 65536;

bool ChunkRenderer::drawCompactFaces(bool occ, bool markPerf)
{
	GLint prog = 0;
	glGetIntegerv(GL_CURRENT_PROGRAM, &prog);
	const GLint loc = prog ? glGetUniformLocation(GLuint(prog), "compactFaces") : -1;
	// Orthographic views (shadows) have no eye to face; their shader keeps the layer draws.
	if (!_facePass || !_cullFaces || loc < 0 || !_faceProgram || _solidDrawCount <= 0) return false;

	FaceList& l = occ ? _faceOcc : _faceMain;
	const GLsizeiptr faces = std::max<GLsizeiptr>(_capSolidInst / GLsizeiptr(sizeof(int)), 1);
	const GLsizeiptr chunks = (faces + FACE_CHUNK - 1) / FACE_CHUNK;
	if (!l.faces) { glCreateBuffers(1, &l.faces); glCreateBuffers(1, &l.layers); glCreateBuffers(1, &l.draws); }
	if (l.capFaces < faces) {
		glNamedBufferData(l.faces, faces * GLsizeiptr(sizeof(int)), nullptr, GL_DYNAMIC_DRAW);
		glNamedBufferData(l.layers, faces * GLsizeiptr(sizeof(GLuint)), nullptr, GL_DYNAMIC_DRAW);
		l.capFaces = faces;
	}
	const GLsizeiptr drawBytes = 2 * GLsizeiptr(sizeof(GLuint)) + chunks * GLsizeiptr(sizeof(DrawElementsIndirectCommand));
	if (l.capDraws < drawBytes) {
		glNamedBufferData(l.draws, drawBytes, nullptr, GL_DYNAMIC_DRAW);
		l.capDraws = drawBytes;
	}
	ensureQuadIndices(FACE_CHUNK);
	glClearNamedBufferSubData(l.draws, GL_R32UI, 0, 2 * sizeof(GLuint), GL_RED_INTEGER, GL_UNSIGNED_INT, nullptr);

	glUseProgram(_faceProgram);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, occ ? _occIndirectBuffer : _indirectBuffer);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 5, occ ? _occParamsBuf : _solidParamsBuf);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 6, occ ? _occPosSSBO : _solidPosSSBO);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 8, occ ? _occMetaSSBO : _solidMetaSSBO);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, _solidInstSSBO);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 9, l.layers);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 10, l.faces);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 12, l.draws);
	glBindBufferBase(GL_UNIFORM_BUFFER, 3, _frustumUBO);
	glUniform3fv(_locFaceEyeUniform, 1, glm::value_ptr(_faceEye));
	glUniform1ui(_locChunkFaces, FACE_CHUNK);
	glUniform1ui(_locMaxChunks, GLuint(chunks));
	glUniform1i(_locFaceMode, 0);
	glDispatchCompute(GLuint(std::min<GLsizei>(_solidDrawCount, 65535)), 1, 1); // the shader loops past 65535 layers
	glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
	glUniform1i(_locFaceMode, 1);
	glDispatchCompute(1, 1, 1);
	glMemoryBarrier(GL_COMMAND_BARRIER_BIT | GL_SHADER_STORAGE_BARRIER_BIT);
	glUseProgram(GLuint(prog));
	if (markPerf) perf::mark("face-pass");

	glUniform1i(loc, 1);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, occ ? _occPosSSBO : _solidPosSSBO);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, l.faces);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 7, occ ? _occMetaSSBO : _solidMetaSSBO);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 9, l.layers);
	glBindVertexArray(_vao);
	glBindBuffer(GL_DRAW_INDIRECT_BUFFER, l.draws);
	glBindBuffer(GL_PARAMETER_BUFFER_ARB, l.draws);
	glMultiDrawElementsIndirectCount(GL_TRIANGLES, GL_UNSIGNED_INT, (const void*)(2 * sizeof(GLuint)),
		GLintptr(sizeof(GLuint)), GLsizei(chunks), sizeof(DrawElementsIndirectCommand));
	glBindBuffer(GL_PARAMETER_BUFFER_ARB, 0);
	glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
	glBindVertexArray(0);
	glUniform1i(loc, 0);
	if (occ) {
		if (_uploadGuard) { glDeleteSync(_uploadGuard); _uploadGuard = 0; }
		_uploadGuard = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
	}
	return true;
}

// Phase 2 of the main view: draws hidden last frame that the depth pyramid
// of this frame's phase 1 shows now. Nothing is read back to the CPU.
void ChunkRenderer::renderSolidBlocksOccluded(GLuint hizTex, int hizLevels, int width, int height, const glm::mat4& viewProj)
{
	if (!_solidDrawData || _solidDrawCount == 0 || !hizTex) return;
	_hizTex = hizTex;
	_hizLevels = hizLevels;
	_hizW = width;
	_hizH = height;
	_hizViewProj = viewProj;

	auto ensure = [](GLuint& buf, GLsizeiptr& cap, GLsizeiptr bytes) {
		if (!buf) glCreateBuffers(1, &buf);
		if (cap >= bytes) return;
		GLsizeiptr c = std::max<GLsizeiptr>(cap, 4096);
		while (c < bytes) c *= 2;
		glNamedBufferData(buf, c, nullptr, GL_DYNAMIC_DRAW);
		cap = c;
	};
	const GLsizeiptr n = _solidDrawCount;
	ensure(_occIndirectBuffer, _capOccCmd, n * GLsizeiptr(sizeof(DrawElementsIndirectCommand)));
	ensure(_occPosSSBO, _capOccPos, n * GLsizeiptr(sizeof(glm::vec4)));
	ensure(_occMetaSSBO, _capOccMeta, n * GLsizeiptr(sizeof(uint32_t)));
	if (!_occParamsBuf) glCreateBuffers(1, &_occParamsBuf);

	runGpuCulling(false, 2);
	if (drawCompactFaces(true)) return;

	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, _occPosSSBO);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, _solidInstSSBO);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 7, _occMetaSSBO);
	glBindVertexArray(_vao);
	glBindBuffer(GL_DRAW_INDIRECT_BUFFER, _occIndirectBuffer);
	glBindBuffer(GL_PARAMETER_BUFFER_ARB, _occParamsBuf);
	glMultiDrawElementsIndirectCount(GL_TRIANGLES, GL_UNSIGNED_INT, nullptr, 0, _solidDrawCount, sizeof(DrawElementsIndirectCommand));
	glBindBuffer(GL_PARAMETER_BUFFER_ARB, 0);
	glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
	glBindVertexArray(0);
	if (_uploadGuard) { glDeleteSync(_uploadGuard); _uploadGuard = 0; }
	_uploadGuard = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
}

// OpenGL setup for culling and rendering
void ChunkRenderer::initGLBuffer()
{
	if (_hasBufferInitialized) return;

	glGenVertexArrays(1, &_vao);
	glGenBuffers(1, &_vbo);
	glCreateBuffers(1, &_indirectBuffer); // Create, not Gen: filled with glNamedBufferData before any bind

	// Static quad strip
	GLint vertices[] = { 0,0,0, 1,0,0, 0,1,0, 1,1,0 };

	// Solid VAO
	glBindVertexArray(_vao);
	glBindBuffer(GL_ARRAY_BUFFER, _vbo);
	glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
	glVertexAttribIPointer(0, 3, GL_INT, 3 * sizeof(GLint), (void*)0);
	glBindVertexArray(0);

	// Transparent VAO
	glGenVertexArrays(1, &_transparentVao);
	glCreateBuffers(1, &_transparentIndirectBuffer);

	glBindVertexArray(_transparentVao);
	glBindBuffer(GL_ARRAY_BUFFER, _vbo);
	glVertexAttribIPointer(0, 3, GL_INT, 3 * sizeof(GLint), (void*)0);
	glBindVertexArray(0);

	// Create template SSBOs for compute inputs
	glCreateBuffers(1, &_templIndirectBuffer);
	glCreateBuffers(1, &_transpTemplIndirectBuffer);

	// Parameter buffers store the draw count written by the compute culling pass.
	// Use glNamedBufferData to orphan storage safely when resetting.
	glCreateBuffers(1, &_solidParamsBuf);
	glNamedBufferData(_solidParamsBuf, sizeof(GLuint), nullptr, GL_DYNAMIC_DRAW);
	glCreateBuffers(1, &_transpParamsBuf);
	glNamedBufferData(_transpParamsBuf, sizeof(GLuint), nullptr, GL_DYNAMIC_DRAW);
	initGpuCulling();
	_hasBufferInitialized = true;
}

// The commands as the GPU draws them (vertex pulling, terrain.vert): 6 indices per
// face from the shared quad index buffer, offset by 4 * the first face, so the
// shader's gl_VertexID is 4 * face + corner and the two shared corners are computed
// once. baseInstance stays the first face: the culling shader keys visibility on it.
static std::vector<DrawElementsIndirectCommand> gpuCommands(const std::vector<DrawArraysIndirectCommand> &cmds, uint32_t &maxFaces)
{
	std::vector<DrawElementsIndirectCommand> out(cmds.size());
	for (size_t i = 0; i < cmds.size(); ++i) {
		out[i] = {cmds[i].instanceCount * 6, 1, 0, int(cmds[i].baseInstance * 4), cmds[i].baseInstance};
		maxFaces = std::max(maxFaces, cmds[i].instanceCount);
	}
	return out;
}

void ChunkRenderer::ensureQuadIndices(uint32_t faces)
{
	if (faces <= _quadIndexFaces) return;
	uint32_t n = std::max<uint32_t>(_quadIndexFaces * 2, 4096);
	while (n < faces) n *= 2;
	std::vector<uint32_t> indices(size_t(n) * 6);
	static const uint32_t QUAD[6] = {0, 1, 2, 2, 1, 3}; // the old triangle strip's two triangles
	for (uint32_t k = 0; k < n; ++k)
		for (int i = 0; i < 6; ++i) indices[size_t(k) * 6 + i] = 4 * k + QUAD[i];
	if (!_quadIndices) glCreateBuffers(1, &_quadIndices);
	glNamedBufferData(_quadIndices, GLsizeiptr(indices.size() * sizeof(uint32_t)), indices.data(), GL_STATIC_DRAW);
	glVertexArrayElementBuffer(_vao, _quadIndices);
	glVertexArrayElementBuffer(_transparentVao, _quadIndices);
	_quadIndexFaces = n;
}

// Helper to send vertices to GPU before rendering stage
// For both solid and transparent
void ChunkRenderer::pushVerticesToOpenGL(bool transparent)
{
	std::lock_guard<std::mutex> lock(_solidDrawDataMutex);
	DisplayData* data = transparent ? _transparentDrawData : _solidDrawData;
	// A whole new instance buffer: wait for the GPU to finish with the old one.
	// Slot copies (glNamedBufferSubData) are ordered after earlier draws by GL.
	if (_uploadGuard && data->fullInstances) {
		glClientWaitSync(_uploadGuard, GL_SYNC_FLUSH_COMMANDS_BIT, GLuint64(1000000000));
		glDeleteSync(_uploadGuard);
		_uploadGuard = 0;
	}
	auto ensureCapacityOnly = [](GLuint buf, GLsizeiptr& cap, GLsizeiptr neededBytes, GLenum usage)
	{
		// Grow when needed, and also opportunistically shrink when the buffer is
		// much larger than current content to reduce RAM usage from stale peaks.
		if (cap < neededBytes) {
			GLsizeiptr newCap = cap > 0 ? cap : (GLsizeiptr)4096;
			while (newCap < neededBytes) newCap *= 2;
			glNamedBufferData(buf, newCap, nullptr, usage);
			cap = newCap;
		} else if (cap > 0 && neededBytes >= 0) {
			// Shrink if grown far beyond current needs.
			// Threshold: if needed < 1/4 capacity and capacity > 1MB
			const GLsizeiptr oneMB = (GLsizeiptr)1 << 20;
			if (cap > oneMB && neededBytes < (cap / 4)) {
				GLsizeiptr newCap = (GLsizeiptr)4096;
				while (newCap < neededBytes) newCap *= 2;
				glNamedBufferData(buf, newCap, nullptr, usage);
				cap = newCap;
			}
		}
	};

	// Helper to orphan-and-upload each update to avoid races with driver threads
	auto ensureCapacityAndUpload = [](GLuint buf, GLsizeiptr& cap, GLsizeiptr neededBytes, const void* data, GLenum usage)
	{
		if (neededBytes <= 0) {
			// keep minimal non-zero storage
			glNamedBufferData(buf, 1, nullptr, usage);
			cap = 1;
			return;
		}
		// Orphan storage and upload new content in one step
		glNamedBufferData(buf, neededBytes, data, usage);
		cap = neededBytes;
	};

	auto uploadInstances = [&](GLuint buf, GLsizeiptr& cap, GLsizeiptr bytes, DisplayData& d) {
		if (d.fullInstances) { ensureCapacityAndUpload(buf, cap, bytes, d.vertexData.data(), GL_DYNAMIC_DRAW); return; }
		for (const auto& patch : d.patches) {
			const GLsizeiptr offset = GLsizeiptr(patch.offset) * GLsizeiptr(sizeof(int));
			const GLsizeiptr size = GLsizeiptr(patch.count) * GLsizeiptr(sizeof(int));
			if (offset + size <= cap) glNamedBufferSubData(buf, offset, size, d.patchData.data() + patch.data);
		}
	};

	if (transparent)
	{
	const GLsizeiptr nCmd      = (GLsizeiptr)_transparentDrawData->indirectBufferData.size();
	const GLsizeiptr bytesCmd  = nCmd * sizeof(DrawElementsIndirectCommand);
	const GLsizeiptr nInst     = (GLsizeiptr)_transparentDrawData->vertexData.size();
	const GLsizeiptr bytesInst = nInst * sizeof(int);
	const GLsizeiptr bytesSSBO = (GLsizeiptr)_transparentDrawData->ssboData.size() * sizeof(glm::vec4);
	const GLsizeiptr bytesMeta = (GLsizeiptr)_transparentDrawData->drawMeta.size() * sizeof(uint32_t);

		// Ensure buffers exist
		if (!_transpInstSSBO) glCreateBuffers(1, &_transpInstSSBO);
		if (!_transpPosSSBO)  glCreateBuffers(1, &_transpPosSSBO);     // DESTINATION (compute writes)
	if (!_transpPosSrcSSBO) glCreateBuffers(1, &_transpPosSrcSSBO); // SOURCE (uploaded here)

		// Upload template + out commands (as before)
		uint32_t maxFaces = 0;
		const auto cmds = gpuCommands(_transparentDrawData->indirectBufferData, maxFaces);
		ensureQuadIndices(maxFaces);
		ensureCapacityAndUpload(_transpTemplIndirectBuffer, _capTemplTranspCmd, bytesCmd, cmds.data(), GL_STATIC_DRAW);
		ensureCapacityAndUpload(_transparentIndirectBuffer, _capOutTranspCmd, bytesCmd, cmds.data(), GL_DYNAMIC_DRAW);

		// Upload instance SSBO (binding=4)
	uploadInstances(_transpInstSSBO, _capTranspInst, bytesInst, *_transparentDrawData);

		// Upload SOURCE pos SSBO (binding=0 for compute)
	ensureCapacityAndUpload(_transpPosSrcSSBO, _capTranspSSBOSrc, bytesSSBO,
		_transparentDrawData->ssboData.data(), GL_DYNAMIC_DRAW);

	// Upload SOURCE meta (compute reads), ensure DEST meta (compute writes)
	if (!_transpMetaSrcSSBO) glCreateBuffers(1, &_transpMetaSrcSSBO);
	ensureCapacityAndUpload(_transpMetaSrcSSBO, _capTranspMetaSrc, bytesMeta,
		_transparentDrawData->drawMeta.data(), GL_DYNAMIC_DRAW);
	if (!_transpMetaSSBO) glCreateBuffers(1, &_transpMetaSSBO);
	ensureCapacityOnly(_transpMetaSSBO, _capTranspMeta, bytesMeta, GL_DYNAMIC_DRAW);

		// Ensure DESTINATION pos SSBO (binding=6 for compute, later bound for draw)
		// No SubData upload; compute shader fills it.
		ensureCapacityOnly(_transpPosSSBO, _capTranspSSBO, bytesSSBO, GL_DYNAMIC_DRAW);

		_transpDrawCount = (GLsizei)nCmd;
		perf::counters().transparentDraws = nCmd;
		_needTransparentUpdate = false;
	}
	else
	{
	const GLsizeiptr nCmd      = (GLsizeiptr)_solidDrawData->indirectBufferData.size();
	const GLsizeiptr bytesCmd  = nCmd * sizeof(DrawElementsIndirectCommand);
	const GLsizeiptr nInst     = (GLsizeiptr)_solidDrawData->vertexData.size();
	const GLsizeiptr bytesInst = nInst * sizeof(int);
	const GLsizeiptr bytesSSBO = (GLsizeiptr)_solidDrawData->ssboData.size() * sizeof(glm::vec4);
	const GLsizeiptr bytesMeta = (GLsizeiptr)_solidDrawData->drawMeta.size() * sizeof(uint32_t);

		// Ensure buffers exist
		if (!_solidInstSSBO)  glCreateBuffers(1, &_solidInstSSBO);
		if (!_solidPosSSBO)   glCreateBuffers(1, &_solidPosSSBO);      // DESTINATION
		if (!_solidPosSrcSSBO) glCreateBuffers(1, &_solidPosSrcSSBO);  // SOURCE

		// Upload template and out command buffers
		uint32_t maxFaces = 0;
		const auto cmds = gpuCommands(_solidDrawData->indirectBufferData, maxFaces);
		ensureQuadIndices(maxFaces);
		ensureCapacityAndUpload(_templIndirectBuffer, _capTemplSolidCmd, bytesCmd, cmds.data(), GL_STATIC_DRAW);
		ensureCapacityAndUpload(_indirectBuffer, _capOutSolidCmd, bytesCmd, cmds.data(), GL_DYNAMIC_DRAW);

		// Upload instance SSBO (binding=4)
	uploadInstances(_solidInstSSBO, _capSolidInst, bytesInst, *_solidDrawData);

		// Upload SOURCE pos SSBO (binding=0 for compute)
	ensureCapacityAndUpload(_solidPosSrcSSBO, _capSolidSSBOSrc, bytesSSBO,
		_solidDrawData->ssboData.data(), GL_DYNAMIC_DRAW);

	// Upload SOURCE meta (compute reads), ensure DEST meta
	if (!_solidMetaSrcSSBO) glCreateBuffers(1, &_solidMetaSrcSSBO);
	ensureCapacityAndUpload(_solidMetaSrcSSBO, _capSolidMetaSrc, bytesMeta,
		_solidDrawData->drawMeta.data(), GL_DYNAMIC_DRAW);
	if (!_solidMetaSSBO) glCreateBuffers(1, &_solidMetaSSBO);
	ensureCapacityOnly(_solidMetaSSBO, _capSolidMeta, bytesMeta, GL_DYNAMIC_DRAW);

		// Ensure DESTINATION pos SSBO (binding=6 for compute, later bound for draw)
		ensureCapacityOnly(_solidPosSSBO, _capSolidSSBO, bytesSSBO, GL_DYNAMIC_DRAW);

		_solidDrawCount = (GLsizei)nCmd;
		perf::counters().solidDraws = nCmd;
		if (_solidDrawData->fullInstances) _visibleReset = true;
		// Compute triangles count once while CPU data is present (unchanged)
		long long tris = 0;
		for (const auto& c : _solidDrawData->indirectBufferData) {
			long long per = (c.count >= 3) ? (c.count - 2) : 0;
			tris += (long long)c.instanceCount * per;
		}
		_lastSolidTris = tris;
		_needUpdate = false;
	}
}
