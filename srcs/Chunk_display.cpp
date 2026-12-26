// Meshing and display side of Chunk: not linked into ft_vox_server, so _host is
// always the client's ChunkLoader here.
#include "Chunk.hpp"
#include "ChunkLoader.hpp"

void Chunk::getNeighbors(bool remesh)
{
	ivec2 northPos{_position.x, _position.y - 1};
	ivec2 southPos{_position.x, _position.y + 1};
	ivec2 eastPos{_position.x + 1, _position.y};
	ivec2 westPos{_position.x - 1, _position.y};
	_north = static_cast<ChunkLoader&>(_host).getChunk(northPos);
	_south = static_cast<ChunkLoader&>(_host).getChunk(southPos);
	_east = static_cast<ChunkLoader&>(_host).getChunk(eastPos);
	_west = static_cast<ChunkLoader&>(_host).getChunk(westPos);

	// Update neighbor-completeness flag so faces can be emitted even if
	// all neighbors already existed before this chunk was created.
	_hasAllNeighbors = _north && _south && _east && _west;

	if (_north) {
		_north->setSouthChunk(this);
		if (remesh) _north->sendFacesToDisplay();
	}
	if (_south) {
		_south->setNorthChunk(this);
		if (remesh) _south->sendFacesToDisplay();
	}
	if (_east) {
		_east->setWestChunk(this);
		if (remesh) _east->sendFacesToDisplay();
	}
	if (_west) {
		_west->setEastChunk(this);
		if (remesh) _west->sendFacesToDisplay();
	}

	// If fully surrounded, generate faces immediately.
	if (remesh && _hasAllNeighbors)
		sendFacesToDisplay();
}

void Chunk::sendFacesToDisplay(const std::set<int>* layers)
{
	// Build faces even if not fully surrounded yet. Missing neighbors are treated
	// as transparent at borders; when neighbors arrive, both chunks will be
	// remeshed to resolve seams.
	if (_isInit == false)
		return;

	auto subs = subChunkList();
	// Layer meshes change only under this lock: snapshotDisplayData reads them coherently.
	std::lock_guard<std::mutex> lkSend(_sendFacesMutex);
	for (SubChunk* sc : subs) {
		// Terrain layers can still be waiting for neighbours. Above the
		// generation range no install will follow a queued server edit, so
		// include those layers in the first available mesh (e.g. a high portal).
		const int layer = sc->getPosition().y;
		if (!layers || layers->count(layer) || (!sc->hasMesh() && layer > maxGenerationLayer()))
			sc->sendFacesToDisplay();
		// Discover and record any flower cells in this subchunk for the renderer
		if (_resolution == 1)
			static_cast<ChunkLoader&>(_host).scanAndRecordFlowersFor(_position, sc->getPosition().y, sc, _resolution.load());
	}
	static std::atomic<uint64_t> revisions{0};
	_meshRevision = ++revisions;
	_facesSent = true;
}

std::set<int> Chunk::leafLayers()
{
	auto subs = subChunkList();
	std::lock_guard<std::mutex> lock(_sendFacesMutex);
	std::set<int> layers;
	for (SubChunk* sc : subs)
		if (sc->meshResolution() == 1 && sc->meshHasLeaves())
			layers.insert(sc->getPosition().y);
	return layers;
}

void Chunk::appendOres(std::vector<SubChunk::Ore> &out)
{
	auto subs = subChunkList();
	std::lock_guard<std::mutex> lock(_sendFacesMutex);
	for (SubChunk *sc : subs)
		out.insert(out.end(), sc->ores().begin(), sc->ores().end());
}

// Draw commands per layer: one per solid direction with faces, and per transparent
// direction separate leaves, ordinary liquids/ice and shaped lava (see snapshotDisplayData).
std::array<size_t,6> Chunk::displaySizes() {
	auto subs = subChunkList();
	std::lock_guard<std::mutex> lock(_sendFacesMutex);
	return displaySizes(subs);
}

// Caller holds _sendFacesMutex.
std::array<size_t,6> Chunk::displaySizes(const std::vector<SubChunk*>& subs) {
	std::array<size_t,6> sizes{};
	for (SubChunk* sc : subs) {
		sizes[0] += sc->getVertices().size() + (sc->getVertices().empty() ? 0 : SOLID_DRAW_HEADER);
		sizes[1] += sc->getTransparentVertices().size();
		for (int d = 0; d < 6; ++d) {
			int lava = sc->getLavaShapedCounts()[d];
			sizes[2] += sc->getDirCounts()[d] > 0;
			int leaves = sc->getLeafCounts()[d];
			sizes[3] += (leaves > 0) + (sc->getTranspDirCounts()[d] - lava - leaves > 0) + (lava > 0);
		}
	}
	sizes[4] = sizes[2];
	sizes[5] = sizes[3];
	return sizes;
}

bool Chunk::hasAnyDraws() {
	auto subs = subChunkList();
	std::lock_guard<std::mutex> lock(_sendFacesMutex);
	for (SubChunk* sc : subs)
		if (!sc->getVertices().empty() || !sc->getTransparentVertices().empty()) return true;
	return false;
}

void Chunk::getAABB(glm::vec3& minp, glm::vec3& maxp) {
	const float xs = _position.x * CHUNK_SIZE;
	const float zs = _position.y * CHUNK_SIZE;

	int minIdx = INT_MAX, maxIdx = INT_MIN;
	{
		std::lock_guard<std::mutex> lock(_subChunksMutex);
		for (const auto& kv : _subChunks) {
			minIdx = std::min(minIdx, kv.first);
			maxIdx = std::max(maxIdx, kv.first);
		}
	}
	if (minIdx == INT_MAX) {
		minp = { xs, 0.0f,  zs };
		maxp = { xs + CHUNK_SIZE, CHUNK_SIZE, zs + CHUNK_SIZE };
		return;
	}
	minp = { xs,               float(minIdx * CHUNK_SIZE), zs };
	maxp = { xs + CHUNK_SIZE,  float((maxIdx + 1) * CHUNK_SIZE), zs + CHUNK_SIZE };
}

void Chunk::snapshotDisplayData(
	std::vector<int>& outSolidVerts,
	std::vector<DrawArraysIndirectCommand>& outSolidCmds,
	std::vector<vec4>& outSSBOSolid,
	std::vector<int>& outTranspVerts,
	std::vector<DrawArraysIndirectCommand>& outTranspCmds,
	std::vector<vec4>& outSSBOTransp,
	std::vector<uint32_t>& outMetaSolid,
	std::vector<uint32_t>& outMetaTransp,
	uint64_t* outRevision)
{
	for (auto* out : {&outSolidVerts, &outTranspVerts}) out->clear();
	for (auto* out : {&outSolidCmds, &outTranspCmds}) out->clear();
	for (auto* out : {&outSSBOSolid, &outSSBOTransp}) out->clear();
	for (auto* out : {&outMetaSolid, &outMetaTransp}) out->clear();
	auto subs = subChunkList();
	std::lock_guard<std::mutex> lock(_sendFacesMutex);
	if (outRevision) *outRevision = _meshRevision;
	const auto sizes = displaySizes(subs);
	outSolidVerts.reserve(sizes[0]);
	outTranspVerts.reserve(sizes[1]);
	outSolidCmds.reserve(sizes[2]); outSSBOSolid.reserve(sizes[2]); outMetaSolid.reserve(sizes[2]);
	outTranspCmds.reserve(sizes[3]); outSSBOTransp.reserve(sizes[3]); outMetaTransp.reserve(sizes[3]);
	const int order[6] = { UP, DOWN, NORTH, SOUTH, EAST, WEST };
	for (SubChunk* sc : subs) {
		auto &vertices            = sc->getVertices();
		auto &transparentVertices = sc->getTransparentVertices();
		const int* tDirCounts     = sc->getTranspDirCounts();
		ivec3 pos = sc->getPosition();
		const vec4 origin{ pos.x * CHUNK_SIZE, pos.y * CHUNK_SIZE, pos.z * CHUNK_SIZE, sc->meshResolution() };

		// One draw for every SOLID face of the layer (AMD pays per draw). The faces are
		// in Direction order, behind a header of SOLID_DRAW_HEADER ints: where directions
		// 1..5 start, counted from the draw's first face (terrain.vert). Direction 7 in
		// the meta: mixed, never culled as facing away (frustum_cull.glsl).
		if (!vertices.empty()) {
			const int* dirCounts = sc->getDirCounts();
			for (int d = 1, start = 0; d < 6; ++d) outSolidVerts.push_back(start += dirCounts[d - 1]);
		}
		uint32_t running = (uint32_t)outSolidVerts.size();
		outSolidVerts.insert(outSolidVerts.end(), vertices.begin(), vertices.end());
		if (!vertices.empty()) {
			outSolidCmds.push_back(DrawArraysIndirectCommand{ 4, (uint32_t)vertices.size(), 0, running });
			outSSBOSolid.push_back(origin);
			outMetaSolid.push_back(7u);
		}
		// Per-direction draws for TRANSPARENT
		running = (uint32_t)outTranspVerts.size();
		outTranspVerts.insert(outTranspVerts.end(), transparentVertices.begin(), transparentVertices.end());
		for (int d : order) {
			int count = tDirCounts[d];
			if (count <= 0) continue;
			// Shaped instances use all 32 bits for position and corner heights.
			// Keep their material in draw metadata (bit 3) without growing instances.
			int lavaCount = sc->getLavaShapedCounts()[d];
			int leaves = sc->getLeafCounts()[d];
			auto emit = [&](int groupCount, uint32_t flags) {
				if (!groupCount) return;
				outTranspCmds.push_back(DrawArraysIndirectCommand{ 4, (uint32_t)groupCount, 0, running });
				outSSBOTransp.push_back(origin);
				outMetaTransp.push_back((uint32_t)d | flags);
				running += (uint32_t)groupCount;
			};
			emit(leaves, LEAF_DRAW);
			emit(count - lavaCount - leaves, 0);
			emit(lavaCount, 8u);
		}
	}
}

