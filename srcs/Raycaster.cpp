#include "Raycaster.hpp"
#include "ChunkLoader.hpp"
#include "Placement.hpp"
#include "OceanUpdates.hpp"

Raycaster::Raycaster(ChunkLoader &chunkLoader, Camera &camera) : _chunkLoader(chunkLoader), _camera(camera) { }
Raycaster::~Raycaster() { }

static inline bool isSolidDeletable(BlockType b) {
	// Flowers are deletable but non-solid in physics; still considered here
	return (b != AIR && (!isLiquid(b) || waterlogged(b)) && b != BEDROCK);
}

// The DDA already bounds the other two axes. Check the point closest to
// the thin face between cell entry and the end of the reachable ray.
static bool hitsShape(BlockType block, const ivec3& cell, const dvec3& origin, const vec3& dir,
	float entry, const vec3& next, float reach)
{
	if (isTorch(block)) {
		vec3 low, size;
		placement::torchBounds(block,low,size);
		float exit = std::min({next.x,next.y,next.z,reach});
		for (int axis=0; axis<3; ++axis) {
			float a = float(cell[axis]-origin[axis])+low[axis], b = a+size[axis];
			if (dir[axis]==0) {
				if (a>0 || b<0) return false;
				continue;
			}
			a /= dir[axis];
			b /= dir[axis];
			entry = std::max(entry,std::min(a,b));
			exit = std::min(exit,std::max(a,b));
		}
		return entry<=exit;
	}
	if (block != SNOW_LAYER && !isVine(block)) return true;
	const int axis = block == SNOW_LAYER ? 1 : ((block - VINE) % 2) * 2;
	const bool high = isVine(block) && block >= VINE + 2;
	const float exit = std::min({next.x, next.y, next.z, reach});
	const float t = (high ? dir[axis] > 0 : dir[axis] < 0) ? exit : entry;
	const float local = (origin[axis] - cell[axis]) + dir[axis] * t;
	if (block == SNOW_LAYER) return local <= SNOW_LAYER_HEIGHT;
	return (high ? 1.0f - local : local) <= VINE_THICKNESS;
}

// Any plant-like block that obeys the flowerPlaceCondition rules
static inline bool isPlantPlaceable(BlockType b) {
	return isFlower(b) || b == CACTUS;
}

static inline bool flowerPlaceCondition(BlockType support, BlockType placing)
{
	if (placing==FIRE) return support!=AIR && !isLiquid(support) && !isFlower(support);
	if (placing == SNOW_BUSH) return support == SNOW;
	return (
		// Flowers and grass on grass block and dirt
		((support == GRASS || support == DIRT) &&
			(isFlower(placing) && placing != FLOWER_DEAD_BUSH))
		// Cactus and dead bush on sand
		|| ((support == SAND) &&
			(placing == FLOWER_DEAD_BUSH || placing == CACTUS))
		// Cactus on cactus
		|| ((support == CACTUS) &&
			(placing == CACTUS))
	);
}

bool Raycaster::raycastHit(const glm::dvec3& originWorld,
						const glm::vec3& dirWorld,
						float maxDistance,
						glm::ivec3& outBlock)
{
	if (maxDistance <= 0.0f) return false;

	glm::vec3 dir = dirWorld;
	float dlen = glm::length(dir);
	if (dlen < 1e-8f) return false;
	dir /= dlen;

	glm::dvec3 ro = originWorld + glm::dvec3(dir) * 0.001; // nudge
	glm::ivec3 voxel(
		(int)std::floor(ro.x),
		(int)std::floor(ro.y),
		(int)std::floor(ro.z)
	);

	glm::ivec3 step(
		(dir.x > 0.f) ? 1 : (dir.x < 0.f) ? -1 : 0,
		(dir.y > 0.f) ? 1 : (dir.y < 0.f) ? -1 : 0,
		(dir.z > 0.f) ? 1 : (dir.z < 0.f) ? -1 : 0
	);

	const float INF = std::numeric_limits<float>::infinity();
	glm::vec3 tDelta(
		(step.x != 0) ? 1.0f / std::abs(dir.x) : INF,
		(step.y != 0) ? 1.0f / std::abs(dir.y) : INF,
		(step.z != 0) ? 1.0f / std::abs(dir.z) : INF
	);

	auto firstBoundaryT = [&](double r, int v, int s, float d) -> float {
		if (s > 0) return ((float(v) + 1.0f) - r) / d;
		if (s < 0) return (r - float(v)) / -d;
		return INF;
	};
	glm::vec3 tMaxV(
		firstBoundaryT(ro.x, voxel.x, step.x, dir.x),
		firstBoundaryT(ro.y, voxel.y, step.y, dir.y),
		firstBoundaryT(ro.z, voxel.z, step.z, dir.z)
	);

	float t = 0.0f;
	const int MAX_STEPS = 512;

	for (int i = 0; i < MAX_STEPS; ++i) {
		// Each cell, the start one included: the camera inside a block hits that block.
		ivec2 chunkPos(
			(int)std::floor((float)voxel.x / (float)CHUNK_SIZE),
			(int)std::floor((float)voxel.z / (float)CHUNK_SIZE)
		);
		BlockType b = _chunkLoader.getBlock(chunkPos, voxel);
		if (isSolidDeletable(b) && hitsShape(b, voxel, ro, dir, t, tMaxV, maxDistance)) {
			outBlock = voxel;
			return true;
		}
		// step to next voxel
		if (tMaxV.x < tMaxV.y) {
			if (tMaxV.x < tMaxV.z)	{ voxel.x += step.x; t = tMaxV.x; tMaxV.x += tDelta.x; }
			else					{ voxel.z += step.z; t = tMaxV.z; tMaxV.z += tDelta.z; }
		} else {
			if (tMaxV.y < tMaxV.z)	{ voxel.y += step.y; t = tMaxV.y; tMaxV.y += tDelta.y; }
			else					{ voxel.z += step.z; t = tMaxV.z; tMaxV.z += tDelta.z; }
		}
		if (t > maxDistance) return false;
	}
	return false;
}

BlockType Raycaster::raycastHitFetch(const glm::dvec3& originWorld,
						const glm::vec3& dirWorld,
						float maxDistance,
						glm::ivec3& outBlock,
						bool includeWaterSources)
{
	if (maxDistance <= 0.0f) return AIR;

	glm::vec3 dir = dirWorld;
	float dlen = glm::length(dir);
	if (dlen < 1e-8f) return AIR;
	dir /= dlen;

	glm::dvec3 ro = originWorld + glm::dvec3(dir) * 0.001; // nudge
	glm::ivec3 voxel(
		(int)std::floor(ro.x),
		(int)std::floor(ro.y),
		(int)std::floor(ro.z)
	);

	glm::ivec3 step(
		(dir.x > 0.f) ? 1 : (dir.x < 0.f) ? -1 : 0,
		(dir.y > 0.f) ? 1 : (dir.y < 0.f) ? -1 : 0,
		(dir.z > 0.f) ? 1 : (dir.z < 0.f) ? -1 : 0
	);

	const float INF = std::numeric_limits<float>::infinity();
	glm::vec3 tDelta(
		(step.x != 0) ? 1.0f / std::abs(dir.x) : INF,
		(step.y != 0) ? 1.0f / std::abs(dir.y) : INF,
		(step.z != 0) ? 1.0f / std::abs(dir.z) : INF
	);

	auto firstBoundaryT = [&](double r, int v, int s, float d) -> float {
		if (s > 0) return ((float(v) + 1.0f) - r) / d;
		if (s < 0) return (r - float(v)) / -d;
		return INF;
	};
	glm::vec3 tMaxV(
		firstBoundaryT(ro.x, voxel.x, step.x, dir.x),
		firstBoundaryT(ro.y, voxel.y, step.y, dir.y),
		firstBoundaryT(ro.z, voxel.z, step.z, dir.z)
	);

	float t = 0.0f;
	const int MAX_STEPS = 512;

	for (int i = 0; i < MAX_STEPS; ++i) {
		// Each cell, the start one included: the camera inside a block hits that block.
		ivec2 chunkPos(
			(int)std::floor((float)voxel.x / (float)CHUNK_SIZE),
			(int)std::floor((float)voxel.z / (float)CHUNK_SIZE)
		);
		BlockType b = _chunkLoader.getBlock(chunkPos, voxel);
		if ((isSolidDeletable(b) || (includeWaterSources && (b == WATER || isLava(b)))) &&
			hitsShape(b, voxel, ro, dir, t, tMaxV, maxDistance)) {
			outBlock = voxel;
			return b;
		}
		// step to next voxel
		if (tMaxV.x < tMaxV.y) {
			if (tMaxV.x < tMaxV.z)	{ voxel.x += step.x; t = tMaxV.x; tMaxV.x += tDelta.x; }
			else					{ voxel.z += step.z; t = tMaxV.z; tMaxV.z += tDelta.z; }
		} else {
			if (tMaxV.y < tMaxV.z)	{ voxel.y += step.y; t = tMaxV.y; tMaxV.y += tDelta.y; }
			else					{ voxel.z += step.z; t = tMaxV.z; tMaxV.z += tDelta.z; }
		}
		if (t > maxDistance) return AIR;
	}
	return AIR;
}

bool Raycaster::raycastDeleteOne(const glm::dvec3& originWorld,
				const glm::vec3& dirWorld,
				float maxDistance)
{
	glm::ivec3 hit;
	if (!raycastHit(originWorld, dirWorld, maxDistance, hit))
		return false;

	// Chunk that owns the hit voxel
	ivec2 chunkPos(
		(int)std::floor((float)hit.x / (float)CHUNK_SIZE),
		(int)std::floor((float)hit.z / (float)CHUNK_SIZE)
	);

	// Fetch block type before deletion (for cascading behavior)
	BlockType hitTypeBefore = _chunkLoader.getBlock(chunkPos, hit);

	// Try to apply immediately (falls back to queue if chunk not ready)
	_chunkLoader.playerSetBlock(chunkPos, hit, AIR);
	if (_chunkLoader.serverLinked()) return true; // the server drops the plants it held up

	// If the broken block was a support block, handle any plant sitting above
	if (hitTypeBefore == SAND || hitTypeBefore == DIRT || hitTypeBefore == GRASS || hitTypeBefore == SNOW)
	{
		glm::ivec3 above = hit + glm::ivec3(0, 1, 0);
		ivec2 aboveChunk(
			(int)std::floor((float)above.x / (float)CHUNK_SIZE),
			(int)std::floor((float)above.z / (float)CHUNK_SIZE)
		);
		BlockType aboveType = _chunkLoader.getBlock(aboveChunk, above);

		if (hitTypeBefore == SAND && aboveType == CACTUS)
		{
			// Cascade remove the entire cactus column above the broken sand
			glm::ivec3 cur = above;
			while (true)
			{
				ivec2 curChunk(
					(int)std::floor((float)cur.x / (float)CHUNK_SIZE),
					(int)std::floor((float)cur.z / (float)CHUNK_SIZE)
				);
				BlockType curType = _chunkLoader.getBlock(curChunk, cur);
				if (curType != CACTUS) break;

				_chunkLoader.setBlockOrQueue(curChunk, cur, AIR, /*byPlayer=*/true);

				// Move upward
				cur.y += 1;
			}

			// Coalesce display update once
			_chunkLoader.scheduleDisplayUpdate();
		}
		else if (isFlower(aboveType) && !isTorch(aboveType) && !isVine(aboveType) && !oceanDecoration(aboveType))
		{
			// Remove a single billboard plant above when breaking its support
			_chunkLoader.setBlockOrQueue(aboveChunk, above, AIR, /*byPlayer=*/true);
		}
	}

	// If we directly broke a cactus block, cascade-remove all cactus blocks above it
	if (hitTypeBefore == CACTUS)
	{
		glm::ivec3 cur = hit + glm::ivec3(0, 1, 0);
		while (true)
		{
			ivec2 curChunk(
				(int)std::floor((float)cur.x / (float)CHUNK_SIZE),
				(int)std::floor((float)cur.z / (float)CHUNK_SIZE)
			);
			BlockType curType = _chunkLoader.getBlock(curChunk, cur);
			if (curType != CACTUS) break;

			_chunkLoader.setBlockOrQueue(curChunk, cur, AIR, /*byPlayer=*/true);

			cur.y += 1;
		}

		_chunkLoader.scheduleDisplayUpdate();
	}
	return true;
}

bool Raycaster::raycastPlaceOne(const glm::dvec3& originWorld,
				const glm::vec3& dirWorld,
				float maxDistance,
				BlockType block,
				glm::ivec3& outPlaced)
{
	// Perform a DDA raycast and place the block on the empty voxel
		// in front of the hit block (the voxel before entering
	// the solid block), matching Minecraft behavior.

	if (maxDistance <= 0.0f) return false;

	// Normalize direction
	glm::vec3 dir = dirWorld;
	float dlen = glm::length(dir);
	if (dlen < 1e-8f) return false;
	dir /= dlen;

	// Nudge origin slightly to avoid self-intersection at boundaries
	glm::dvec3 ro = originWorld + glm::dvec3(dir) * 0.001;

		// Current voxel and the previous voxel before stepping
	glm::ivec3 voxel(
		(int)std::floor(ro.x),
		(int)std::floor(ro.y),
		(int)std::floor(ro.z)
	);
	glm::ivec3 prev = voxel;

	// Step for each axis
	glm::ivec3 step(
		(dir.x > 0.f) ? 1 : (dir.x < 0.f) ? -1 : 0,
		(dir.y > 0.f) ? 1 : (dir.y < 0.f) ? -1 : 0,
		(dir.z > 0.f) ? 1 : (dir.z < 0.f) ? -1 : 0
	);

	const float INF = std::numeric_limits<float>::infinity();
	glm::vec3 tDelta(
		(step.x != 0) ? 1.0f / std::abs(dir.x) : INF,
		(step.y != 0) ? 1.0f / std::abs(dir.y) : INF,
		(step.z != 0) ? 1.0f / std::abs(dir.z) : INF
	);

	auto firstBoundaryT = [&](double r, int v, int s, float d) -> float {
		if (s > 0) return ((float(v) + 1.0f) - r) / d;
		if (s < 0) return (r - float(v)) / -d;
		return INF;
	};

	glm::vec3 tMaxV(
		firstBoundaryT(ro.x, voxel.x, step.x, dir.x),
		firstBoundaryT(ro.y, voxel.y, step.y, dir.y),
		firstBoundaryT(ro.z, voxel.z, step.z, dir.z)
	);

	float t = 0.0f;
	const int MAX_STEPS = 512;

	for (int i = 0; i < MAX_STEPS; ++i) {
			// Step to next voxel and record the previous voxel
		if (tMaxV.x < tMaxV.y) {
			if (tMaxV.x < tMaxV.z) { prev = voxel; voxel.x += step.x; t = tMaxV.x; tMaxV.x += tDelta.x; }
			else                   { prev = voxel; voxel.z += step.z; t = tMaxV.z; tMaxV.z += tDelta.z; }
		} else {
			if (tMaxV.y < tMaxV.z) { prev = voxel; voxel.y += step.y; t = tMaxV.y; tMaxV.y += tDelta.y; }
			else                   { prev = voxel; voxel.z += step.z; t = tMaxV.z; tMaxV.z += tDelta.z; }
		}

		if (t > maxDistance) return false;

		ivec2 chunkPos(
			(int)std::floor((float)voxel.x / (float)CHUNK_SIZE),
			(int)std::floor((float)voxel.z / (float)CHUNK_SIZE)
		);
		BlockType b = _chunkLoader.getBlock(chunkPos, voxel);

		if (b != BEDROCK && !isSolidDeletable(b)) continue;
		if (!hitsShape(b, voxel, ro, dir, t, tMaxV, maxDistance)) continue;
		const bool replaceFlower = isFlower(b) && block != AIR && !isFlower(block);
		const ivec3 target = replaceFlower ? voxel : prev;
		const ivec2 placeChunk(glm::floor(glm::dvec2(target.x, target.z) / double(CHUNK_SIZE)));
		if (placementOccupied ? placementOccupied(target) :
			placement::playerOccupies(target, _camera.getWorldPosition() - dvec3(0, EYE_HEIGHT, 0))) return false;

		if (!replaceFlower) {
			const BlockType current = _chunkLoader.getBlock(placeChunk, target);
			if (oceanDecoration(block)) {
				const ivec3 d = target - voxel;
				if (current != AIR && current != WATER) return false;
				if (wallFan(block)) {
					if (d.y || !ocean::substrate(b)) return false;
					block = orientedFan(oceanItem(block) - WALL_FAN, d.x > 0   ? 0
																	 : d.z > 0 ? 1
																	 : d.x < 0 ? 2
																			   : 3);
				} else {
					char support = _chunkLoader.getBlock(placeChunk, target - ivec3(0, 1, 0));
					if (!ocean::substrate(support) && !(kelp(block) && kelp(support))) return false;
					if (block == TALL_BASE &&
						_chunkLoader.getBlock(placeChunk, target + ivec3(0, 1, 0)) != WATER)
						return false;
					if (block == TALL_TOP) block = TALL_BASE;
					if (waterlogged(block) && !wetCoral(block) && !pickle(block) && current != WATER)
						return false;
				}
			} else if (isTorch(block)) {
				const ivec3 d = target - voxel;
				if (current != AIR || !ocean::substrate(b) || d.y<0) return false;
				block = char(byteId(TORCH) + (d.y ? 0 : d.x>0 ? 1 : d.z>0 ? 2 : d.x<0 ? 3 : 4));
			} else if (isVine(block)) {
				const ivec3 d = target - voxel;
				if (current != AIR || d.y || isFlower(b)) return false;
				block = VINE + (d.x > 0 ? 0 : d.z > 0 ? 1 : d.x < 0 ? 2 : 3);
			} else if (isPlantPlaceable(block)) {
				const BlockType support = _chunkLoader.getBlock(placeChunk, target - ivec3(0,1,0));
				if (current != AIR || !flowerPlaceCondition(support, block)) return false;
			} else if (current != AIR && !isLiquid(current))
				return false;
		}
		if (block == FURNACE) block = furnaceBlock(placement::furnaceFacing(target, originWorld));
		if (block == SAVANNAH_LOG && !replaceFlower) {
			const ivec3 d = target - voxel;
			if (d.x) block = SAVANNAH_LOG_X;
			if (d.z) block = SAVANNAH_LOG_Z;
		}
		_chunkLoader.playerSetBlock(placeChunk, target, block);
		outPlaced = target;
		return true;
	}
	return false;
}

bool Raycaster::raycastPlaceOne(const glm::dvec3& originWorld,
				const glm::vec3& dirWorld,
				float maxDistance,
				BlockType block)
{
	glm::ivec3 dummy;
	return raycastPlaceOne(originWorld, dirWorld, maxDistance, block, dummy);
}
