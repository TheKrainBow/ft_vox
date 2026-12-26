// Meshing side of SubChunk: not linked into ft_vox_server, so _host is always
// the client's ChunkLoader here.
#include "SubChunk.hpp"
#include "ChunkLoader.hpp"

bool compareUpFaces(const SubChunk::Face& a, const SubChunk::Face& b) {
	if (a.texture != b.texture)
		return (a.texture > b.texture);
	if (a.position.y != b.position.y)
		return a.position.y < b.position.y;
	if (a.position.x != b.position.x)
		return a.position.x < b.position.x;
	return a.position.z < b.position.z;
}

bool compareUpStep2Faces(const SubChunk::Face& a, const SubChunk::Face& b) {
	if (a.texture != b.texture)
		return (a.texture < b.texture);
	if (a.position.y != b.position.y)
		return a.position.y < b.position.y;
	if (a.position.z != b.position.z)
		return a.position.z < b.position.z;
	return a.position.x < b.position.x;
}

bool compareNorthFaces(const SubChunk::Face& a, const SubChunk::Face& b) {
	if (a.texture != b.texture)
		return (a.texture < b.texture);
	if (a.position.z != b.position.z)
		return a.position.z < b.position.z;
	if (a.position.y != b.position.y)
		return a.position.y < b.position.y;
	return a.position.x < b.position.x;
}

bool compareNorthStep2Faces(const SubChunk::Face& a, const SubChunk::Face& b) {
	if (a.texture != b.texture)
		return (a.texture < b.texture);
	if (a.position.z != b.position.z)
		return a.position.z < b.position.z;
	if (a.position.x != b.position.x)
		return a.position.x < b.position.x;
	return a.position.y < b.position.y;
}

bool compareEastFaces(const SubChunk::Face& a, const SubChunk::Face& b) {
	if (a.texture != b.texture)
		return (a.texture < b.texture);
	if (a.position.x != b.position.x)
		return a.position.x < b.position.x;
	if (a.position.z != b.position.z)
		return a.position.z < b.position.z;
	return a.position.y < b.position.y;
}

bool compareEastStep2Faces(const SubChunk::Face& a, const SubChunk::Face& b) {
	if (a.texture != b.texture)
		return (a.texture < b.texture);
	if (a.position.x != b.position.x)
		return a.position.x < b.position.x;
	if (a.position.y != b.position.y)
		return a.position.y < b.position.y;
	return a.position.z < b.position.z;
}


void SubChunk::processUpVertex(std::vector<Face> *faces, std::vector<int> *vertexData)
{
	if (faces[UP].empty())
		return ;
	std::sort(faces[UP].begin(), faces[UP].end(), compareUpFaces);
	std::vector<Face> mergedFacesZ;
	std::vector<Face> mergedFaces;

	bool isFirst = true;
	Face lastFace;
	Face newFace;
	for (Face face : faces[UP])
	{
		// Prevent merging of UP faces for logs and cactus (top caps never touch)
		if (isFirst || newFace.size.y > 31 || newFace.texture != face.texture || face.position.x != newFace.position.x || face.position.y != newFace.position.y || lastFace.position.z != face.position.z - _resolution || face.texture == T_LOG_TOP || face.texture == T_CACTUS_TOP)
		{
			if (isFirst == false)
				mergedFacesZ.push_back(newFace);
			isFirst = false;
			newFace = Face(face);
		}
		newFace.size.y += _resolution;
		lastFace = Face(face);
	}
	mergedFacesZ.push_back(newFace);
	std::sort(mergedFacesZ.begin(), mergedFacesZ.end(), compareUpStep2Faces);
	isFirst = true;
	for (Face face : mergedFacesZ)
	{
		// Prevent merging of UP faces for logs and cactus (top caps never touch)
		if (isFirst || newFace.size.x > 31 || face.texture != newFace.texture || face.position.y != newFace.position.y || face.position.z != newFace.position.z || lastFace.position.x != face.position.x - _resolution || newFace.size.y != face.size.y || face.texture == T_LOG_TOP || face.texture == T_CACTUS_TOP)
		{
			if (!isFirst)
				mergedFaces.push_back(newFace);
			isFirst = false;
			newFace = Face(face);
		}
		newFace.size.x += _resolution;
		lastFace = Face(face);
	}
	mergedFaces.push_back(newFace);

	for (Face face : mergedFaces) {
		addTextureVertex(face, vertexData);
	}
}

void SubChunk::processDownVertex(std::vector<Face> *faces, std::vector<int> *vertexData)
{
	if (faces[DOWN].empty())
		return ;
	std::sort(faces[DOWN].begin(), faces[DOWN].end(), compareUpFaces);
	std::vector<Face> mergedFacesZ;
	std::vector<Face> mergedFaces;

	bool isFirst = true;
	Face lastFace;
	Face newFace;
	for (Face face : faces[DOWN])
	{
		// Prevent merging of DOWN faces for logs and cactus (bottom caps never touch)
		if (isFirst || newFace.size.y > 31 || face.texture != newFace.texture || face.position.x != newFace.position.x || face.position.y != newFace.position.y || lastFace.position.z != face.position.z - _resolution || face.texture == T_LOG_TOP || face.texture == T_CACTUS_TOP)
		{
			if (!isFirst)
				mergedFacesZ.push_back(newFace);
			isFirst = false;
			newFace = Face(face);
		}
		newFace.size.y += _resolution;
		lastFace = Face(face);
	}
	mergedFacesZ.push_back(newFace);

	std::sort(mergedFacesZ.begin(), mergedFacesZ.end(), compareUpStep2Faces);
	isFirst = true;
	for (Face face : mergedFacesZ)
	{
		// Prevent merging of DOWN faces for logs and cactus (bottom caps never touch)
		if (isFirst || newFace.size.x > 31 || face.texture != newFace.texture || face.position.y != newFace.position.y || face.position.z != newFace.position.z || lastFace.position.x != face.position.x - _resolution || newFace.size.y != face.size.y || face.texture == T_LOG_TOP || face.texture == T_CACTUS_TOP)
		{
			if (!isFirst)
				mergedFaces.push_back(newFace);
			isFirst = false;
			newFace = Face(face);
		}
		newFace.size.x += _resolution;
		lastFace = Face(face);
	}
	mergedFaces.push_back(newFace);

	for (Face face : mergedFaces) {
		addTextureVertex(face, vertexData);
	}
}

void SubChunk::processNorthVertex(std::vector<Face> *faces, std::vector<int> *vertexData)
{
	if (faces[NORTH].empty())
		return ;
	std::sort(faces[NORTH].begin(), faces[NORTH].end(), compareNorthFaces);
	std::vector<Face> mergedFacesZ;
	std::vector<Face> mergedFaces;

	bool isFirst = true;
	Face lastFace;
	Face newFace;
	for (Face face : faces[NORTH])
	{
		// Disable horizontal (X-axis) merging for log/cactus side faces to avoid elongated quads
		// when multiple blocks sit side-by-side. Vertical (Y) merging remains
		if (isFirst || newFace.size.x > 31 || face.texture != newFace.texture || face.position.y != newFace.position.y || face.position.z != newFace.position.z || lastFace.position.x != face.position.x - _resolution || face.texture == T_LOG_SIDE || face.texture == T_CACTUS_SIDE)
		{
			if (!isFirst)
				mergedFacesZ.push_back(newFace);
			isFirst = false;
			newFace = Face(face);
		}
		newFace.size.x += _resolution;
		lastFace = Face(face);
	}
	mergedFacesZ.push_back(newFace);

	std::sort(mergedFacesZ.begin(), mergedFacesZ.end(), compareNorthStep2Faces);
	isFirst = true;
	for (Face face : mergedFacesZ)
	{
		if (isFirst || newFace.size.y > 31 || face.texture != newFace.texture || face.position.x != newFace.position.x || face.position.z != newFace.position.z || lastFace.position.y != face.position.y - _resolution || newFace.size.x != face.size.x)
		{
			if (!isFirst)
				mergedFaces.push_back(newFace);
			isFirst = false;
			newFace = Face(face);
		}
		newFace.size.y += _resolution;
		lastFace = Face(face);
	}
	mergedFaces.push_back(newFace);

	for (Face face : mergedFaces) {
		addTextureVertex(face, vertexData);
	}
}

void SubChunk::processSouthVertex(std::vector<Face> *faces, std::vector<int> *vertexData)
{
	if (faces[SOUTH].empty())
		return ;
	std::sort(faces[SOUTH].begin(), faces[SOUTH].end(), compareNorthFaces);
	std::vector<Face> mergedFacesZ;
	std::vector<Face> mergedFaces;

	bool isFirst = true;
	Face lastFace;
	Face newFace;
	for (Face face : faces[SOUTH])
	{
		// Disable horizontal (X-axis) merging for log/cactus side faces for SOUTH-facing quads
		if (isFirst || newFace.size.x > 31 || face.texture != newFace.texture || face.position.y != newFace.position.y || face.position.z != newFace.position.z || lastFace.position.x != face.position.x - _resolution || face.texture == T_LOG_SIDE || face.texture == T_CACTUS_SIDE)
		{
			if (!isFirst)
				mergedFacesZ.push_back(newFace);
			isFirst = false;
			newFace = Face(face);
		}
		newFace.size.x += _resolution;
		lastFace = Face(face);
	}
	mergedFacesZ.push_back(newFace);

	std::sort(mergedFacesZ.begin(), mergedFacesZ.end(), compareNorthStep2Faces);
	isFirst = true;
	for (Face face : mergedFacesZ)
	{
		if (isFirst || newFace.size.y > 31 || face.texture != newFace.texture || face.position.x != newFace.position.x || face.position.z != newFace.position.z || lastFace.position.y != face.position.y - _resolution || newFace.size.x != face.size.x)
		{
			if (!isFirst)
				mergedFaces.push_back(newFace);
			isFirst = false;
			newFace = Face(face);
		}
		newFace.size.y += _resolution;
		lastFace = Face(face);
	}
	mergedFaces.push_back(newFace);

	for (Face face : mergedFaces) {
		addTextureVertex(face, vertexData);
	}
}

void SubChunk::processEastVertex(std::vector<Face> *faces, std::vector<int> *vertexData)
{
	if (faces[EAST].empty())
		return ;
	std::sort(faces[EAST].begin(), faces[EAST].end(), compareEastFaces);
	std::vector<Face> mergedFacesZ;
	std::vector<Face> mergedFaces;

	bool isFirst = true;
	Face lastFace;
	Face newFace;
	for (Face face : faces[EAST])
	{
		if (isFirst || newFace.size.x > 31 || face.texture != newFace.texture || face.position.z != newFace.position.z || face.position.x != newFace.position.x || lastFace.position.y != face.position.y - _resolution)
		{
			if (!isFirst)
				mergedFacesZ.push_back(newFace);
			isFirst = false;
			newFace = Face(face);
		}
		newFace.size.x += _resolution;
		lastFace = Face(face);
	}
	mergedFacesZ.push_back(newFace);
	std::sort(mergedFacesZ.begin(), mergedFacesZ.end(), compareEastStep2Faces);
	isFirst = true;
	for (Face face : mergedFacesZ)
	{
		// Disable horizontal (Z-axis) merging for log/cactus side faces to avoid elongated quads
		if (isFirst || newFace.size.y > 31 || face.texture != newFace.texture || face.position.x != newFace.position.x || face.position.y != newFace.position.y || lastFace.position.z != face.position.z - _resolution || newFace.size.x != face.size.x || face.texture == T_LOG_SIDE || face.texture == T_CACTUS_SIDE)
		{
			if (!isFirst)
				mergedFaces.push_back(newFace);
			isFirst = false;
			newFace = Face(face);
		}
		newFace.size.y += _resolution;
		lastFace = Face(face);
	}
	mergedFaces.push_back(newFace);

	for (Face face : mergedFaces) {
		addTextureVertex(face, vertexData);
	}
}

void SubChunk::processWestVertex(std::vector<Face> *faces, std::vector<int> *vertexData)
{
	if (faces[WEST].empty())
		return ;
	std::sort(faces[WEST].begin(), faces[WEST].end(), compareEastFaces);
	std::vector<Face> mergedFacesZ;
	std::vector<Face> mergedFaces;

	bool isFirst = true;
	Face lastFace;
	Face newFace;
	for (Face face : faces[WEST])
	{
		if (isFirst || newFace.size.y > 31 || face.texture != newFace.texture || face.position.z != newFace.position.z || face.position.x != newFace.position.x || lastFace.position.y != face.position.y - _resolution)
		{
			if (!isFirst)
				mergedFacesZ.push_back(newFace);
			isFirst = false;
			newFace = Face(face);
		}
		newFace.size.x += _resolution;
		lastFace = Face(face);
	}
	mergedFacesZ.push_back(newFace);
	std::sort(mergedFacesZ.begin(), mergedFacesZ.end(), compareEastStep2Faces);
	isFirst = true;
	for (Face face : mergedFacesZ)
	{
		// Disable horizontal (Z-axis) merging for log/cactus side faces on WEST-facing quads
		if (isFirst || newFace.size.y > 31 || face.texture != newFace.texture || face.position.x != newFace.position.x || face.position.y != newFace.position.y || lastFace.position.z != face.position.z - _resolution || newFace.size.x != face.size.x || face.texture == T_LOG_SIDE || face.texture == T_CACTUS_SIDE)
		{
			if (!isFirst)
				mergedFaces.push_back(newFace);
			isFirst = false;
			newFace = Face(face);
		}
		newFace.size.y += _resolution;
		lastFace = Face(face);
	}
	mergedFaces.push_back(newFace);

	for (Face face : mergedFaces) {
		addTextureVertex(face, vertexData);
	}
}


void SubChunk::addFace(ivec3 position, Direction dir, TextureType texture, bool isTransparent) {
	Face newFace;
	newFace.position = position;
	newFace.size = ivec2(0, 0);
	// newFace.size = ivec2(1, 1);
	newFace.direction = dir;
	newFace.texture = texture;
	if (texture == T_LAVA || (texture>=T_LAVA_FLOW_1 && texture<=T_LAVA_FLOW_7)) {
		bool covered=false;
		if (position.y+_resolution<CHUNK_SIZE) covered=isLava(getBlock(position+ivec3(0,_resolution,0)));
		else if (auto* upper=_chunk.getSubChunk(_position.y+1)) covered=isLava(upper->getBlock({position.x,0,position.z}));
		if (dir==DOWN || covered) newFace.texture=T_LAVA_FULL;
	}
	bool lava = texture == T_LAVA || (texture >= T_LAVA_FLOW_1 && texture <= T_LAVA_FLOW_7);
	if ((texture == T_WATER || lava) && _resolution == 1) {
		newFace.waterCorners = waterCorners(position, lava);
		if (lava && !newFace.waterCorners) newFace.texture = T_LAVA;
		// Only the corners touching this face determine whether it is a full
		// rectangle. Bottom faces always lie on the block boundary.
		uint32_t corners = (newFace.waterCorners >> 15) & 0xffffu;
		uint32_t mask = 0xffffu;
		if (dir == NORTH) mask = 0x00ffu;
		if (dir == SOUTH) mask = 0xff00u;
		if (dir == WEST) mask = 0x0f0fu;
		if (dir == EAST) mask = 0xf0f0u;
		if (dir == DOWN || (corners & mask) == mask) {
			newFace.texture = lava ? T_LAVA_FULL : T_WATER_FULL;
			newFace.waterCorners = 0;
		}
	}
	if (isTransparent)
		_transparentFaces[dir].push_back(newFace);
	else
		_faces[dir].push_back(newFace);
}

// Every cell sharing a corner samples the same four world cells, including
// across chunk boundaries. Flat source surfaces retain greedy meshing.
uint32_t SubChunk::waterCorners(ivec3 position, bool lava) {
    // Match addUpFace at the top layer. All samples directly above
    // this column share one lookup, including while the chunk is loading.
    auto* upper = position.y == CHUNK_SIZE-1 ? _chunk.getSubChunk(_position.y+1) : nullptr;
    auto read = [&](ivec3 local) -> char {
        if (local.x >= 0 && local.x < CHUNK_SIZE && local.z >= 0 && local.z < CHUNK_SIZE) {
            if (local.y == CHUNK_SIZE)
                return upper ? upper->getBlock({local.x,0,local.z}) : char(AIR);
            return meshRead(local);
        }
        ivec3 world = _position * CHUNK_SIZE + local;
        return static_cast<ChunkLoader&>(_host).getBlock({(int)std::floor(double(world.x) / CHUNK_SIZE),
            (int)std::floor(double(world.z) / CHUNK_SIZE)}, world);
    };
    auto sample = [&](int x, int y, int z) {
        return read(position + ivec3(x, y, z));
    };
    auto heights = lava ? lavaSurfaceCorners(sample) : waterSurfaceCorners(sample);
    uint32_t packed = 0;
    for (int i = 0; i < 4; ++i) packed |= uint32_t(heights[i]) << (4 * i);
    return packed == 0xddddu ? 0 : (0x80000000u | (packed << 15));
}

void SubChunk::addDownFace(BlockType current, ivec3 position, TextureType texture, bool isTransparent)
{
	char block = 0;
	if (position.y > 0)
		block = meshRead({position.x, position.y - _resolution, position.z});
	else
	{
		SubChunk *underChunk = nullptr;
		underChunk = _chunk.getSubChunk(_position.y - 1);
		if (!underChunk)
			block = AIR;
		else
			block = underChunk->getBlock({position.x, CHUNK_SIZE - _resolution, position.z});
	}
	if (showFace(current, block, DOWN))
		addFace(position, DOWN, texture, isTransparent);
}

void SubChunk::addUpFace(BlockType current, ivec3 position, TextureType texture, bool isTransparent)
{
	char block = 0;
	if (position.y != CHUNK_SIZE - _resolution)
		block = meshRead({position.x, position.y + _resolution, position.z});
	else
	{
		SubChunk *overChunk = _chunk.getSubChunk(_position.y + 1);
		if (overChunk)
			block = overChunk->getBlock({position.x, 0, position.z});
		else
			block = AIR;

	}
	if (showFace(current, block, UP))
		addFace(position, UP, texture, isTransparent);
}


void SubChunk::addNorthFace(BlockType current, ivec3 position, TextureType texture, bool isTransparent)
{
	if (position.z != 0) {
		// Same layer, same detail: isNeighborTransparent reduces to this one read.
		if (showFace(current, meshRead(ivec3(position.x, position.y, position.z - _resolution)), NORTH))
			return addFace(position, NORTH, texture, isTransparent);
		return;
	}
	auto chunk = _chunk.getNorthChunk();      // neighbor chunk
	// Unknown water boundaries are closed until the neighboring terrain arrives.
	if (!chunk) { if (!isLiquid(current)) addFace(position, NORTH, texture, isTransparent); return; }

	SubChunk* subChunk = chunk->getSubChunk(_position.y);
	if (!subChunk) { if (isLiquid(current) && chunk->hasBlockData()) addFace(position, NORTH, texture, isTransparent); return; }
	if (!subChunk->isNeighborTransparent(ivec3(position.x, position.y, CHUNK_SIZE - subChunk->_resolution), NORTH, current, _resolution))
		return;

	addFace(position, NORTH, texture, isTransparent);
}

void SubChunk::addSouthFace(BlockType current, ivec3 position, TextureType texture, bool isTransparent)
{
	if (position.z != CHUNK_SIZE - _resolution) {
		// Same layer, same detail: isNeighborTransparent reduces to this one read.
		if (showFace(current, meshRead(ivec3(position.x, position.y, position.z + _resolution)), SOUTH))
			return addFace(position, SOUTH, texture, isTransparent);
		return;
	}
	auto chunk = _chunk.getSouthChunk();
	if (!chunk) { if (!isLiquid(current)) addFace(position, SOUTH, texture, isTransparent); return; }

	SubChunk* subChunk = chunk->getSubChunk(_position.y);
	if (!subChunk) { if (isLiquid(current) && chunk->hasBlockData()) addFace(position, SOUTH, texture, isTransparent); return; }
	if (!subChunk->isNeighborTransparent(ivec3(position.x, position.y, 0), SOUTH, current, _resolution))
		return;

	addFace(position, SOUTH, texture, isTransparent);
}

void SubChunk::addWestFace(BlockType current, ivec3 position, TextureType texture, bool isTransparent)
{
	if (position.x != 0) {
		// Same layer, same detail: isNeighborTransparent reduces to this one read.
		if (showFace(current, meshRead(ivec3(position.x - _resolution, position.y, position.z)), WEST))
			return addFace(position, WEST, texture, isTransparent);
		return;
	}
	auto chunk = _chunk.getWestChunk();
	if (!chunk) { if (!isLiquid(current)) addFace(position, WEST, texture, isTransparent); return; }

	SubChunk* subChunk = chunk->getSubChunk(_position.y);
	if (!subChunk) { if (isLiquid(current) && chunk->hasBlockData()) addFace(position, WEST, texture, isTransparent); return; }
	if (!subChunk->isNeighborTransparent(ivec3(CHUNK_SIZE - subChunk->_resolution, position.y, position.z), WEST, current, _resolution))
		return;

	addFace(position, WEST, texture, isTransparent);
}

void SubChunk::addEastFace(BlockType current, ivec3 position, TextureType texture, bool isTransparent)
{
	if (position.x != CHUNK_SIZE - _resolution) {
		// Same layer, same detail: isNeighborTransparent reduces to this one read.
		if (showFace(current, meshRead(ivec3(position.x + _resolution, position.y, position.z)), EAST))
			return addFace(position, EAST, texture, isTransparent);
		return;
	}
	auto chunk = _chunk.getEastChunk();
	if (!chunk) { if (!isLiquid(current)) addFace(position, EAST, texture, isTransparent); return; }

	SubChunk* subChunk = chunk->getSubChunk(_position.y);
	if (!subChunk) { if (isLiquid(current) && chunk->hasBlockData()) addFace(position, EAST, texture, isTransparent); return; }
	if (!subChunk->isNeighborTransparent(ivec3(0, position.y, position.z), EAST, current, _resolution))
		return;

	addFace(position, EAST, texture, isTransparent);
}

bool SubChunk::solidLeaves() const { return _resolution > 1 || !_chunk.fancyLeaves.load(std::memory_order_relaxed); }

void SubChunk::addBlock(BlockType block, ivec3 position, TextureType down, TextureType up, TextureType north, TextureType south, TextureType east, TextureType west, bool isTransparent = false)
{
	addUpFace(block, position, up, isTransparent);
	addDownFace(block, position, down, isTransparent);
	addNorthFace(block, position, north, isTransparent);
	addSouthFace(block, position, south, isTransparent);
	addWestFace(block, position, west, isTransparent);
	addEastFace(block, position, east, isTransparent);
}

// Show all faces
// void SubChunk::addBlock(BlockType block, ivec3 position, TextureType down, TextureType up, TextureType north, TextureType south, TextureType east, TextureType west, bool isTransparent = false)
// {
// 	(void)block;
// 	addFace(position, NORTH, north, isTransparent);
// 	addFace(position, SOUTH, south, isTransparent);
// 	addFace(position, WEST, west, isTransparent);
// 	addFace(position, UP, up, isTransparent);
// 	addFace(position, DOWN, down, isTransparent);
// 	addFace(position, EAST, east, isTransparent);
// }

void SubChunk::clearFaces() {
	// std::cout << "Cleared faces" << std::endl;
	for (int i = 0; i < 6; i++)
	{
		_faces[i].clear();
		_transparentFaces[i].clear();
	}
	_vertexData.clear();
	_transparentVertexData.clear();
	_hasSentFaces = false;
	_needUpdate = true;
	_needTransparentUpdate = true;
}

void SubChunk::sendFacesToDisplay()
{
	if (!_isFullyLoaded)
		return ;
	setMeshSnapshot(true);
	struct EndMeshing { SubChunk *sc; ~EndMeshing() { sc->setMeshSnapshot(false); } } endMeshing{this};
	clearFaces();
	_meshHasLeaves = false;
	_ores.clear();

	// Full detail: one bit per block of each (x, z) column, over y. A block that is
	// opaque with its 6 neighbours in this layer is opaque has no face: skipped
	// without reading anything (most of a layer underground). Ores are still listed.
	// Edge blocks are never "buried": their neighbours are in other layers.
	static thread_local uint32_t work[CHUNK_SIZE*CHUNK_SIZE];
	if (_meshSnapshot) {
		uint32_t opaque[CHUNK_SIZE*CHUNK_SIZE], solid[CHUNK_SIZE*CHUNK_SIZE], ores[CHUNK_SIZE*CHUNK_SIZE];
		for (int x = 0; x < CHUNK_SIZE; ++x) for (int z = 0; z < CHUNK_SIZE; ++z) {
			uint32_t o = 0, n = 0, r = 0;
			for (int y = 0; y < CHUNK_SIZE; ++y) {
				const char b = meshRead({x, y, z});
				o |= uint32_t(!isTransparent(b)) << y;
				n |= uint32_t(b != AIR) << y;
				r |= uint32_t(isOre(b)) << y;
			}
			opaque[x*CHUNK_SIZE+z] = o; solid[x*CHUNK_SIZE+z] = n; ores[x*CHUNK_SIZE+z] = r;
		}
		for (int x = 0; x < CHUNK_SIZE; ++x) for (int z = 0; z < CHUNK_SIZE; ++z) {
			const int i = x*CHUNK_SIZE+z;
			const uint32_t o = opaque[i];
			uint32_t buried = o & (o << 1) & (o >> 1);
			buried &= x > 0 ? opaque[i-CHUNK_SIZE] : 0;
			buried &= x < CHUNK_SIZE-1 ? opaque[i+CHUNK_SIZE] : 0;
			buried &= z > 0 ? opaque[i-1] : 0;
			buried &= z < CHUNK_SIZE-1 ? opaque[i+1] : 0;
			work[i] = (solid[i] & ~buried) | ores[i];
		}
	}

	for (int x = 0; x < CHUNK_SIZE; x += _resolution)
	{
		for (int y = 0; y < CHUNK_SIZE; y += _resolution)
		{
			for (int z = 0; z < CHUNK_SIZE; z += _resolution)
			{
				if (_meshSnapshot && !(work[x*CHUNK_SIZE+z] >> y & 1u))
					continue;
				const char block = meshRead({x, y, z});
				if (isOre(block)) // the F8 view draws these as cubes, without remeshing
					_ores.push_back({_position * CHUNK_SIZE + ivec3(x, y, z), _resolution, block});
				if (oceanSolid(block) || block == SNOW_LAYER) {
					TextureType t = block == ICE		  ? T_ICE
									: block == SNOW_LAYER ? T_SNOW_LAYER
									: block == PACKED_ICE ? T_PACKED_ICE
									: block == BLUE_ICE	  ? T_BLUE_ICE
									: block == CLAY		  ? T_CLAY
														  : TextureType(T_CORAL + block - CORAL);
					addBlock(block, {x, y, z}, t, t, t, t, t, t, block == ICE);
					continue;
				}
				if (isFurnace(block)) {
					const auto front = furnaceFace(block);
					const auto opening = isLitFurnace(block) ? T_LIT_FURNACE : T_FURNACE;
					auto side = [&](FurnaceFace face) { return front == face ? opening : T_FURNACE_SIDE; };
					addBlock(block, {x, y, z}, T_FURNACE_BOTTOM, T_FURNACE_TOP, side(FurnaceFace::North), side(FurnaceFace::South),
						side(FurnaceFace::East), side(FurnaceFace::West));
					continue;
				}
				switch (waterlogged(block) ? WATER : block)
				{
					case 0:
						break;
					case DIRT:
						addBlock(DIRT, ivec3(x, y, z), T_DIRT, T_DIRT, T_DIRT, T_DIRT, T_DIRT, T_DIRT);
						break;
					case GLASS:
						addBlock(block, {x,y,z}, T_GLASS, T_GLASS, T_GLASS, T_GLASS, T_GLASS, T_GLASS);
						break;
					case NETHERRACK: {
						constexpr auto t = T_NETHERRACK;
						addBlock(block, {x,y,z}, t,t,t,t,t,t);
						break;
					}
					case QUARTZ_ORE: {
						constexpr auto t = T_QUARTZ_ORE;
						addBlock(block, {x,y,z}, t,t,t,t,t,t);
						break;
					}
					case QUARTZ_BLOCK: {
						constexpr auto t = T_QUARTZ_BLOCK;
						addBlock(block, {x,y,z}, t,t,t,t,t,t);
						break;
					}
					case NETHER_BRICKS: {
						constexpr auto t = T_NETHER_BRICKS;
						addBlock(block, {x,y,z}, t,t,t,t,t,t);
						break;
					}
					case GLOWSTONE: {
						constexpr auto t = T_GLOWSTONE;
						addBlock(block, {x,y,z}, t,t,t,t,t,t);
						break;
					}
					case SOUL_SAND: {
						constexpr auto t = T_SOUL_SAND;
						addBlock(block, {x,y,z}, t,t,t,t,t,t);
						break;
					}
					case OBSIDIAN:
						addBlock(OBSIDIAN, ivec3(x, y, z), T_OBSIDIAN, T_OBSIDIAN, T_OBSIDIAN, T_OBSIDIAN, T_OBSIDIAN, T_OBSIDIAN);
						break;
					case COBBLE:
						addBlock(COBBLE, ivec3(x, y, z), T_COBBLE, T_COBBLE, T_COBBLE, T_COBBLE, T_COBBLE, T_COBBLE);
						break;
					case BEDROCK:
						addBlock(BEDROCK, ivec3(x, y, z), T_BEDROCK, T_BEDROCK, T_BEDROCK, T_BEDROCK, T_BEDROCK, T_BEDROCK);
						break;
					case SANDSTONE:
						addBlock(block, ivec3(x, y, z), T_SANDSTONE, T_SANDSTONE, T_SANDSTONE, T_SANDSTONE, T_SANDSTONE, T_SANDSTONE);
						break;
					case STONE:
						addBlock(STONE, ivec3(x, y, z), T_STONE, T_STONE, T_STONE, T_STONE, T_STONE, T_STONE);
						break;
					case COAL_ORE:
						addBlock(COAL_ORE, ivec3(x, y, z), T_COAL_ORE, T_COAL_ORE, T_COAL_ORE, T_COAL_ORE, T_COAL_ORE, T_COAL_ORE);
						break;
					case IRON_ORE:
						addBlock(IRON_ORE, ivec3(x, y, z), T_IRON_ORE, T_IRON_ORE, T_IRON_ORE, T_IRON_ORE, T_IRON_ORE, T_IRON_ORE);
						break;
					case GOLD_ORE:
						addBlock(GOLD_ORE, ivec3(x, y, z), T_GOLD_ORE, T_GOLD_ORE, T_GOLD_ORE, T_GOLD_ORE, T_GOLD_ORE, T_GOLD_ORE);
						break;
					case DIAMOND_ORE:
						addBlock(DIAMOND_ORE, ivec3(x, y, z), T_DIAMOND_ORE, T_DIAMOND_ORE, T_DIAMOND_ORE, T_DIAMOND_ORE, T_DIAMOND_ORE, T_DIAMOND_ORE);
						break;
					case GRASS: {
						const bool dry = _map->biomeMap && _map->biomeMap[z * CHUNK_SIZE + x] == SAVANNAH;
						const bool jungle = _map->biomeMap && _map->biomeMap[z * CHUNK_SIZE + x] == JUNGLE;
						const auto side = jungle ? T_JUNGLE_GRASS_SIDE : dry ? T_DRY_GRASS_SIDE : T_GRASS_SIDE;
						addBlock(GRASS, ivec3(x, y, z), T_DIRT, jungle ? T_JUNGLE_GRASS_TOP : dry ? T_DRY_GRASS_TOP : T_GRASS_TOP,
							side, side, side, side);
						break;
					}
					case GRAVEL:
						addBlock(GRAVEL, ivec3(x, y, z), T_GRAVEL, T_GRAVEL, T_GRAVEL, T_GRAVEL, T_GRAVEL, T_GRAVEL);
						break;
					case SAND:
						addBlock(SAND, ivec3(x, y, z), T_SAND, T_SAND, T_SAND, T_SAND, T_SAND, T_SAND);
						break;
					case LAVA:
					case LAVA_FLOW_1: case LAVA_FLOW_2: case LAVA_FLOW_3: case LAVA_FLOW_4:
					case LAVA_FLOW_5: case LAVA_FLOW_6: case LAVA_FLOW_7: case LAVA_FALLING: {
						char block=getBlock({x,y,z});
						TextureType texture=block==LAVA || block==LAVA_FALLING ? T_LAVA : TextureType(T_LAVA_FLOW_1+block-LAVA_FLOW_1);
						addBlock(block,ivec3(x,y,z),texture,texture,texture,texture,texture,texture,true);
						break;
					}
					case WATER_FLOW_1: case WATER_FLOW_2: case WATER_FLOW_3:
					case WATER_FLOW_4: case WATER_FLOW_5: case WATER_FLOW_6: case WATER_FLOW_7:
					case WATER_FALLING:
					case WATER:
						addBlock(WATER, ivec3(x, y, z), T_WATER, T_WATER, T_WATER, T_WATER, T_WATER, T_WATER, true);
						break;
					case ACACIA_PLANKS:
					case JUNGLE_PLANKS:
					case OAK_PLANKS:
					case SPRUCE_PLANKS: {
						const TextureType wood = block == ACACIA_PLANKS ? T_ACACIA_PLANKS
							: block == JUNGLE_PLANKS ? T_JUNGLE_PLANKS : block == SPRUCE_PLANKS ? T_SPRUCE_PLANKS : T_PLANKS;
						addBlock(block, ivec3(x, y, z), wood, wood, wood, wood, wood, wood);
						break;
					}
					case CRAFTING_TABLE:
						addBlock(CRAFTING_TABLE, ivec3(x, y, z), T_PLANKS, T_CRAFTING_TOP, T_CRAFTING_SIDE, T_CRAFTING_SIDE, T_CRAFTING_SIDE, T_CRAFTING_SIDE);
						break;
					case SNOW:
						addBlock(SNOW, ivec3(x, y, z), T_SNOW, T_SNOW, T_SNOW, T_SNOW, T_SNOW, T_SNOW);
						break;
					case SAVANNAH_LOG_X:
						addBlock(block, ivec3(x, y, z), T_ACACIA_HORIZONTAL, T_ACACIA_HORIZONTAL,
							T_ACACIA_HORIZONTAL, T_ACACIA_HORIZONTAL, T_SAVANNAH_TOP, T_SAVANNAH_TOP);
						break;
					case SAVANNAH_LOG_Z:
						addBlock(block, ivec3(x, y, z), T_SAVANNAH_SIDE, T_SAVANNAH_SIDE,
							T_SAVANNAH_TOP, T_SAVANNAH_TOP, T_ACACIA_HORIZONTAL, T_ACACIA_HORIZONTAL);
						break;
					case SAVANNAH_LOG:
						addBlock(block, ivec3(x, y, z), T_SAVANNAH_TOP, T_SAVANNAH_TOP,
							T_SAVANNAH_SIDE, T_SAVANNAH_SIDE, T_SAVANNAH_SIDE, T_SAVANNAH_SIDE);
						break;
					case JUNGLE_LOG:
						addBlock(block, ivec3(x, y, z), T_JUNGLE_TOP, T_JUNGLE_TOP,
							T_JUNGLE_SIDE, T_JUNGLE_SIDE, T_JUNGLE_SIDE, T_JUNGLE_SIDE);
						break;
					case OAK_LOG:
						addBlock(OAK_LOG, ivec3(x, y, z), T_OAK_LOG_TOP, T_OAK_LOG_TOP,
							T_OAK_LOG_SIDE, T_OAK_LOG_SIDE, T_OAK_LOG_SIDE, T_OAK_LOG_SIDE);
						break;
					case SPRUCE_LOG:
						addBlock(SPRUCE_LOG, ivec3(x, y, z), T_LOG_TOP, T_LOG_TOP, T_LOG_SIDE, T_LOG_SIDE, T_LOG_SIDE, T_LOG_SIDE);
						break;
					case LEAF:
					case JUNGLE_LEAF:
					case SAVANNAH_LEAF: {
						_meshHasLeaves = true;
						// Solid leaves (SubChunk.hpp) go to the solid pass: drawn once, merged
						// into big quads, and they hide what is behind them.
						const TextureType leaf = block == JUNGLE_LEAF ? T_JUNGLE_LEAF : block == LEAF ? T_LEAF : T_SAVANNAH_LEAF;
						addBlock(block, ivec3(x, y, z), leaf, leaf, leaf, leaf, leaf, leaf, !solidLeaves());
						break;
					}
					case CACTUS:
						addBlock(CACTUS, ivec3(x, y, z), T_CACTUS_TOP, T_CACTUS_TOP, T_CACTUS_SIDE, T_CACTUS_SIDE, T_CACTUS_SIDE, T_CACTUS_SIDE);
						break;
						// Route leaves to transparent pass (masked alpha). Always add all 6 faces.
						// addUpFace(   LEAF, ivec3(x, y, z), T_LEAF, true);
						// addDownFace( LEAF, ivec3(x, y, z), T_LEAF, true);
						// addNorthFace(LEAF, ivec3(x, y, z), T_LEAF, true);
						// addSouthFace(LEAF, ivec3(x, y, z), T_LEAF, true);
						// addWestFace( LEAF, ivec3(x, y, z), T_LEAF, true);
						// addEastFace( LEAF, ivec3(x, y, z), T_LEAF, true);
						// break;
					default :
						break;
				}
			}
		}
	}
	processFaces(false);
	processFaces(true);
	_meshResolution = _resolution;
	// The faces only feed the packed vertices: keeping their capacity cost ~1 GB at distance 63.
	for (int i = 0; i < 6; ++i) {
		std::vector<Face>().swap(_faces[i]);
		std::vector<Face>().swap(_transparentFaces[i]);
	}
	_hasSentFaces = true;
}

void SubChunk::addTextureVertex(Face face, std::vector<int> *vertexData)
{
	int x = face.position.x;
	int y = face.position.y;
	int z = face.position.z;
	int textureID = face.texture;
	int direction = face.direction;
	if (x < 0 || y < 0 || z < 0 || x >= CHUNK_SIZE || y >= CHUNK_SIZE || z >= CHUNK_SIZE || direction >= 6)
		return ;
	if (face.waterCorners) {
		uint32_t packed = uint32_t(x) | (uint32_t(y) << 5) | (uint32_t(z) << 10);
		vertexData->push_back(static_cast<int>(packed | face.waterCorners));
		return;
	}
	uint32_t newVertex = 0;
	int lengthX = face.size.x - 1;
	int lengthY = face.size.y - 1;

	if (face.direction == EAST || face.direction == WEST)
	{
		lengthX = face.size.y - 1;
		lengthY = face.size.x - 1;
	}

	newVertex |= (x & 0x1F) << 0;			// 5 bits for x
	newVertex |= (y & 0x1F) << 5;			// 5 bits for y
	newVertex |= (z & 0x1F) << 10;			// 5 bits for z
	// bits 15..19: lengthX (5)
	// bits 20..24: lengthY (5)
	// bits 25..31: atlas layer (solid faces) or mesh ID (transparent faces). The
	// direction is per draw, or for solid faces from the draw's header (terrain.vert).
	newVertex |= (lengthX & 0x1F) << 15;
	newVertex |= (lengthY & 0x1F) << 20;
	const int material = vertexData == &_vertexData || face.texture == T_SAVANNAH_LEAF || face.texture == T_JUNGLE_LEAF
		|| face.texture == T_ICE
		? blockTextureLayer(face.texture) : textureID;
	newVertex |= uint32_t(material) << 25;
	vertexData->push_back(static_cast<int>(newVertex));
}

// Same rectangles as process*Vertex (same rules per direction), from a grid instead
// of two sorts: runs along a first axis, then runs of equal length stacked along a
// second. Only the order of the packed faces differs. Log and cactus tops never merge;
// their sides merge vertically only.
void SubChunk::mergeOpaqueFaces(Direction dir, std::vector<Face>& faces, std::vector<int>& out)
{
	if (faces.empty()) return;
	constexpr int CELLS = CHUNK_SIZE*CHUNK_SIZE*CHUNK_SIZE;
	// Texture per cell, -1 = none; left empty after each call.
	// Never freed: see TLS_NO_DTOR in Core.hpp.
	static thread_local auto& cells = *new std::vector<int16_t>(CELLS, -1);
	static thread_local auto& strips = *new std::vector<int16_t>(CELLS, -1);
	static thread_local auto& lengths = *new std::vector<int16_t>(CELLS, 0);
	static thread_local auto& rows = *new std::vector<int>;
	static thread_local auto& groups = *new std::vector<int>;
	static thread_local auto& rowSeen = *new std::vector<uint8_t>(CHUNK_SIZE*CHUNK_SIZE, 0);
	static thread_local auto& groupSeen = *new std::vector<uint8_t>(CHUNK_SIZE*CHUNK_SIZE, 0);
	const int r = _resolution, n = CHUNK_SIZE / r;
	// Axes as ivec3 indices: the face plane P, the first merge axis A, then B.
	const bool vertical = dir == UP || dir == DOWN, ns = dir == NORTH || dir == SOUTH;
	const int P = vertical ? 1 : ns ? 2 : 0, A = vertical ? 2 : ns ? 0 : 1, B = vertical ? 0 : ns ? 1 : 2;
	auto isTop = [](int t) { return t == T_JUNGLE_TOP || t == T_LOG_TOP || t == T_CACTUS_TOP; };
	auto isSide = [](int t) { return t == T_JUNGLE_SIDE || t == T_LOG_SIDE || t == T_CACTUS_SIDE; };
	auto alone1 = [&](int t) { return vertical ? isTop(t) : ns && isSide(t); };
	auto alone2 = [&](int t) { return vertical ? isTop(t) : !ns && isSide(t); };

	rows.clear();
	for (const Face& face : faces) {
		const int p = face.position[P] / r, a = face.position[A] / r, b = face.position[B] / r;
		const int row = p*n + b;
		cells[row*n + a] = int16_t(face.texture);
		if (!rowSeen[row]) { rowSeen[row] = 1; rows.push_back(row); }
	}
	// Runs along A: strips stored by (p, start on A), indexed along B.
	groups.clear();
	for (int row : rows) {
		rowSeen[row] = 0;
		const int p = row / n, b = row % n;
		int16_t* line = &cells[size_t(row)*n];
		for (int a = 0; a < n;) {
			const int16_t t = line[a];
			if (t < 0) { ++a; continue; }
			int len = 1;
			if (!alone1(t)) while (a + len < n && line[a + len] == t) ++len;
			for (int i = 0; i < len; ++i) line[a + i] = -1;
			const int group = p*n + a;
			strips[size_t(group)*n + b] = t;
			lengths[size_t(group)*n + b] = int16_t(len);
			if (!groupSeen[group]) { groupSeen[group] = 1; groups.push_back(group); }
			a += len;
		}
	}
	// Strips of the same texture and length, contiguous along B, become one face.
	for (int group : groups) {
		groupSeen[group] = 0;
		const int p = group / n, a = group % n;
		int16_t* line = &strips[size_t(group)*n];
		int16_t* lens = &lengths[size_t(group)*n];
		for (int b = 0; b < n;) {
			const int16_t t = line[b];
			if (t < 0) { ++b; continue; }
			const int len = lens[b];
			int count = 1;
			if (!alone2(t)) while (b + count < n && line[b + count] == t && lens[b + count] == len) ++count;
			for (int i = 0; i < count; ++i) { line[b + i] = -1; lens[b + i] = 0; }
			Face face;
			face.position[P] = p*r; face.position[A] = a*r; face.position[B] = b*r;
			face.size = vertical ? ivec2(count*r, len*r) : ivec2(len*r, count*r);
			face.texture = TextureType(t);
			face.direction = dir;
			addTextureVertex(face, &out);
			b += count;
		}
	}
}

void SubChunk::processFaces(bool isTransparent)
{
	if (isTransparent)
	{
		std::vector<Face> waterFaces[6], lavaFaces[6];
		for (int dir = 0; dir < 6; ++dir) {
			auto& faces = _transparentFaces[dir];
			for (const auto& face : faces)
				if (face.waterCorners) {
					bool lava = face.texture == T_LAVA || (face.texture >= T_LAVA_FLOW_1 && face.texture <= T_LAVA_FLOW_7);
					(lava ? lavaFaces[dir] : waterFaces[dir]).push_back(face);
				}
			_lavaShapedCounts[dir] = int(lavaFaces[dir].size());
			faces.erase(std::remove_if(faces.begin(), faces.end(),
				[](const Face& f) { return f.waterCorners != 0; }), faces.end());
		}
		// Partition after merging so the rectangles and their UVs stay identical.
		// Shaped liquid heights can look like texture IDs, so append those last.
		auto pack = [&](Direction dir, auto process) {
			auto& out = _transparentVertexData;
			const size_t start = out.size();
			(this->*process)(_transparentFaces, &out);
			auto first = out.begin() + start;
			auto endLeaves = std::partition(first, out.end(), [](uint32_t face) {
				const int layer = face >> 25;
				return layer == T_LEAF || layer == blockTextureLayer(T_JUNGLE_LEAF)
					|| layer == blockTextureLayer(T_SAVANNAH_LEAF);
			});
			_leafCounts[dir] = int(endLeaves - first);
			for (const auto& face : waterFaces[dir]) addTextureVertex(face, &out);
			for (const auto& face : lavaFaces[dir]) addTextureVertex(face, &out);
			_transpDirCounts[dir] = int(out.size() - start);
		};
		pack(UP, &SubChunk::processUpVertex);
		pack(DOWN, &SubChunk::processDownVertex);
		pack(NORTH, &SubChunk::processNorthVertex);
		pack(SOUTH, &SubChunk::processSouthVertex);
		pack(EAST, &SubChunk::processEastVertex);
		pack(WEST, &SubChunk::processWestVertex);
	}
	else
	{
		// Emitted in Direction order: terrain.vert finds a face's direction from where
		// each direction starts (Chunk::snapshotDisplayData).
		const Direction order[6] = { NORTH, SOUTH, WEST, EAST, DOWN, UP };
		for (int d = 0; d < 6; ++d) {
			size_t before = _vertexData.size();
			mergeOpaqueFaces(order[d], _faces[order[d]], _vertexData);
			_dirCounts[d] = (int)(_vertexData.size() - before);
		}
	}
}

std::vector<int> &SubChunk::getVertices() {
	return _vertexData;
}

std::vector<int> &SubChunk::getTransparentVertices()
{
	return _transparentVertexData;
}

# define IS_TRANSPARENT true
# define IS_SOLID false

bool SubChunk::isNeighborTransparent(ivec3 position, Direction dir, char viewerBlock, int viewerResolution) {
    auto visible = [&](char block) {
        return faceDisplayCondition(viewerBlock, block, dir);
    };
    if (viewerResolution <= _resolution)
        return visible(getBlock(position));
    // Sample the entire touching face, not a fixed 2x2 patch or its volume.
    int widthX = (dir == EAST || dir == WEST) ? 1 : viewerResolution;
    int widthY = (dir == UP || dir == DOWN) ? 1 : viewerResolution;
    int widthZ = (dir == NORTH || dir == SOUTH) ? 1 : viewerResolution;
    for (int x = 0; x < widthX; x += _resolution)
        for (int y = 0; y < widthY; y += _resolution)
            for (int z = 0; z < widthZ; z += _resolution)
                if (visible(getBlock(position + ivec3(x,y,z))))
                    return IS_TRANSPARENT;
    return IS_SOLID;
}

