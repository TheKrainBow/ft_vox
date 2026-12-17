#include "Lava.hpp"
#include "DetMath.hpp"
#include "Jungle.hpp"
#include "Woodland.hpp"
#include "SubChunk.hpp"
#include "Chunk.hpp"
#include "GenerationHost.hpp"
#include "CaveGenerator.hpp"
#include "CaveWaterGenerator.hpp"
#include "LavaGenerator.hpp"
#include "OreGenerator.hpp"
#include <optional>
#include <unordered_map>

SubChunk::SubChunk(ivec3 position,
	PerlinMap *perlinMap,
	CaveGenerator &caveGen,
	Chunk &chunk,
	GenerationHost &host,
	int resolution)
: _host(host), _chunk(chunk), _caveGen(caveGen)
{
	_position = position;
	_resolution = resolution;
	adoptMap(perlinMap);
	_chunkSize = CHUNK_SIZE / resolution;
	size_t size = _chunkSize * _chunkSize * _chunkSize;
	_blocks = std::make_unique<uint8_t[]>(size);
	std::fill_n(_blocks.get(), size, 0);
	_memorySize = sizeof(*this) + size;
	_isFullyLoaded = false;
}

size_t SubChunk::getMemorySize() {
	return _memorySize;
}

void SubChunk::loadHeight(int prevResolution)
{
	(void)prevResolution;

	{
		// One lock protects both initial generation and rebuilding a live LOD.
		// These writes are already local; avoid world routing and a lock per voxel.
		std::lock_guard<std::mutex> lock(_dataMutex);
		const size_t plane = size_t(_chunkSize)*_chunkSize;
		// Caves of the whole layer at once: their noise lattice is shared by its columns.
		static thread_local auto& caves = *new std::vector<CaveKind>; // never freed: see TLS_NO_DTOR in Core.hpp
		const bool hasCaves = CAVES && _resolution == 1;
		if (hasCaves) {
			caves.resize(size_t(CHUNK_SIZE)*CHUNK_SIZE*CHUNK_SIZE);
			_caveGen.classifyBlock(_position.x*CHUNK_SIZE, _position.y*CHUNK_SIZE, _position.z*CHUNK_SIZE,
				_chunk.caveColumns(), CHUNK_SIZE, caves.data());
		}
		for (int lz = 0; lz < _chunkSize; ++lz)
		{
			int z = lz*_resolution;
			for (int lx = 0; lx < _chunkSize; ++lx)
			{
				int x = lx*_resolution;
				const int index = z * CHUNK_SIZE + x;
				const char rock = _map->biomeMap[index] == DESERT ? SANDSTONE : STONE;
				const int maxHeight = int(_map->heightMap[index]);
				const auto& gaps = _map->gapsAt(index);
				const CaveKind* caveColumn = hasCaves && _position.y*CHUNK_SIZE <= maxHeight
					? &caves[size_t(lz*CHUNK_SIZE + lx)*CHUNK_SIZE] : nullptr;
				const size_t columnIndex = size_t(lx) + size_t(lz)*_chunkSize;
				for (int ly = 0; ly < _chunkSize; ++ly)
				{
					int globalY = ly*_resolution + _position.y*CHUNK_SIZE;
					if (globalY <= 0) {
						if (globalY == 0) _blocks[columnIndex + size_t(ly)*plane] = BEDROCK;
						continue;
					}
					if (globalY > maxHeight) break;
					if (!inSurfaceGap(gaps, globalY) && (!caveColumn || caveColumn[ly] == CaveKind::Solid))
						_blocks[columnIndex + size_t(ly)*plane] = rock;
				}
			}
		}
	}
}

// Ocean and beach run on every layer of their column and their blocks depend only
// on the column, so each layer writes its own slice. Writing the rest would spill
// into sibling layers through the pending-edit queue (millions of replays).
void SubChunk::setBlockInLayer(int x, int y, int z, char block)
{
	if (y >= 0 && y < CHUNK_SIZE) setBlock(x, y, z, block);
}

void SubChunk::scanLiquids()
{
	if (_resolution != 1) return;
	auto at = [&](int x, int y, int z) {
		return char(_blocks[x + z*CHUNK_SIZE + y*CHUNK_SIZE*CHUNK_SIZE]);
	};
	for (int y = 0; y < CHUNK_SIZE; ++y)
	for (int z = 0; z < CHUNK_SIZE; ++z)
	for (int x = 0; x < CHUNK_SIZE; ++x) {
		char b = at(x, y, z);
		uint16_t index = uint16_t(x + z*CHUNK_SIZE + y*CHUNK_SIZE*CHUNK_SIZE);
		if (isLava(b)) lavaCells.push_back(index);
		if (!isLiquid(b)) continue;
		bool active = b != (isLava(b) ? LAVA : WATER) || x == 0 || z == 0 ||
			x == CHUNK_SIZE-1 || z == CHUNK_SIZE-1;
		auto open = [&](char n) { return waterReplaceable(n) && !isWater(n); };
		// Neighbors outside the column are skipped, as in the install-time scan.
		if (x+1 < CHUNK_SIZE) active = active || open(at(x+1, y, z));
		if (x > 0) active = active || open(at(x-1, y, z));
		if (z+1 < CHUNK_SIZE) active = active || open(at(x, y, z+1));
		if (z > 0) active = active || open(at(x, y, z-1));
		if (y > 0) active = active || open(at(x, y-1, z));
		if (active || y == 0) liquidCells.push_back({index, active});
	}
	liquidsScanned = true;
}

void SubChunk::loadOcean(int x, int z, int ground, int seaLevel)
{
	const int bottom = _position.y * CHUNK_SIZE;
	const int top = std::min(seaLevel, bottom + CHUNK_SIZE - _resolution);
	for (int y = std::max(ground + _resolution, bottom); y <= top; y += _resolution)
		setBlockInLayer(x, y - bottom, z, WATER);

	// Sediment is measured in world blocks, including at coarse resolutions.
	int sandLayers = std::clamp((seaLevel - ground) / 3, 1, 2);
	const auto& gaps = _map->gapsAt(z * CHUNK_SIZE + x);
	for (int depth = 0; depth <= sandLayers + 4; depth += _resolution) {
		const int y = ground - depth;
		if (inSurfaceGap(gaps, y)) break;
		if (y < _resolution) break;
		if (depth == 0 || (y >= bottom && y < bottom + CHUNK_SIZE && isTerrainRock(getBlock({x,y-bottom,z}))))
			setBlockInLayer(x, y - bottom, z, depth <= sandLayers ? SAND : DIRT);
	}
}

void SubChunk::loadSpruces()
{
	const int bottom = _position.y * CHUNK_SIZE;
	for (const auto& site : _map->spruces) {
		const ivec3 root = site.ground;
		const auto& tree = site.tree;
		if (root.y < OCEAN_HEIGHT - OCEAN_HEIGHT % _resolution) continue;
		// Logs win over leaves in a shared coarse voxel. Keep the cap in
		// the next voxel, even when it belongs to the layer above this one.
		const int topLog = root.y + tree.trunk;
		const int cap = topLog - topLog % _resolution + _resolution;
		if (root.y >= bottom + CHUNK_SIZE || std::max(cap, topLog + tree.tip) < bottom) continue;
		if (CAVES && _resolution == 1) {
			bool supported = true;
			for (int dz = 0; dz < tree.thickness(); ++dz)
			for (int dx = 0; dx < tree.thickness(); ++dx)
				if (_caveGen.isAir(_position.x * CHUNK_SIZE + root.x + dx, root.y,
					_position.z * CHUNK_SIZE + root.z + dz, root.y)) supported = false;
			if (!supported) continue;
		}
		tree.grow([&](ivec2 offset, int h, char block) {
			const int x = root.x + offset.x, z = root.z + offset.y;
			const int y = (h > tree.trunk && tree.trunk >= _resolution
				? std::max(cap, root.y + h) : root.y + h) - bottom;
			if (x < 0 || x >= CHUNK_SIZE || z < 0 || z >= CHUNK_SIZE || y < 0 || y >= CHUNK_SIZE) return;
			const int index = (z - z % _resolution) * CHUNK_SIZE + x - x % _resolution;
			if (bottom + y - y % _resolution > _map->groundAt(index, _resolution))
				setBlock(x, y, z, block);
		});
	}
}

void SubChunk::loadGroundCover(int x, int z, int ground, bool shaded)
{
	const int y = ground - _position.y * CHUNK_SIZE;
	if (y + 1 < 0 || y + 1 >= CHUNK_SIZE || getBlock({x, y + 1, z}) != AIR) return;

	const int index = z * CHUNK_SIZE + x;
	const bool forest = _map->biomeMap[index] == FOREST;
	const double grass = _map->grassMap ? _map->grassMap[index] : 0.5;
	const uint32_t wx = _position.x * CHUNK_SIZE + x;
	const uint32_t wz = _position.z * CHUNK_SIZE + z;
	const uint64_t cell = (uint64_t(wx) << 32) | wz;
	auto draw = [cell](uint64_t salt) {
		const uint64_t hash = detmath::splitmix64(cell ^ (salt * 0x9e3779b97f4a7c15ULL));
		return (hash >> 11) * (1.0 / 9007199254740992.0);
	};
	if (_map->biomeMap[index] == JUNGLE) {
		if (draw(37) < glm::smoothstep(0.25, 0.75, grass) * 0.68 + 0.08)
			setBlock(x, y + 1, z, draw(38) < (shaded ? 0.69 : 0.32) ? FERN : FLOWER_SHORT_GRASS);
		return;
	}
	if (forest && grass > 0.48 && draw(19) < 0.026) {
		setBlock(x, y + 1, z, draw(3) < 0.45 ? RED_MUSHROOM : BROWN_MUSHROOM);
		return;
	}
	if (shaded) return;
	if (_map->biomeMap[index] == SAVANNAH && draw(102) < 0.012) {
		setBlock(x, y + 1, z, FLOWER_DEAD_BUSH);
		return;
	}

	// Sparse singles lead into soft patch edges. Even the thickest patches
	// leave gaps, and the broader flower map varies the mix between patches.
	const double patch = glm::smoothstep(0.55, 0.66, grass);
	constexpr double singles = 0.012;
	const double density = singles + (forest ? 0.38 : 0.48) * patch;
	const double roll = draw(11);
	if (roll >= 2.0 * density) return;
	const double flowers = _map->flowerMask ? _map->flowerMask[index] : 0.5;
	// Flower plains shift the patch interiors toward blossoms, keeping
	// scattered plants in the gaps as sparse as ordinary plains.
	const double bloom = _map->biomeMap[index] == FLOWER_PLAINS ? patch : 0.0;
	const double flowerShare = glm::mix(0.07 + 0.18 * glm::smoothstep(0.42, 0.62, flowers), 0.58, bloom);
	if (draw(12) >= flowerShare) {
		setBlock(x, y + 1, z, FLOWER_SHORT_GRASS);
		return;
	}

	if (roll >= density * (1.0 + bloom)) return;
	// Replace 60% of patch flowers with grass, preserving scattered singles.
	if (_map->biomeMap[index] == SAVANNAH && roll >= singles && draw(13) < 0.60) {
		setBlock(x, y + 1, z, FLOWER_SHORT_GRASS);
		return;
	}
	const double red = _map->flowerR ? _map->flowerR[index] : 0.33;
	const double yellow = _map->flowerY ? _map->flowerY[index] : 0.33;
	const double blue = _map->flowerB ? _map->flowerB[index] : 0.34;
	const double pick = draw(502) * (red + yellow + blue);
	const char flower = pick < red ? FLOWER_POPPY : pick < red + yellow ? FLOWER_DANDELION : FLOWER_CYAN;
	setBlock(x, y + 1, z, flower);
}

void SubChunk::loadDesert(int x, int z, size_t ground)
{
	int y = ground - _position.y * CHUNK_SIZE;

	// Decorations: cactus columns and rare dead bushes
	// Deterministic RNG
	auto splitmix64 = [](uint64_t v) {
		v += 0x9e3779b97f4a7c15ULL;
		v = (v ^ (v >> 30)) * 0xbf58476d1ce4e5b9ULL;
		v = (v ^ (v >> 27)) * 0x94d049bb133111ebULL;
		return v ^ (v >> 31);
	};
	auto hash2 = [&](int WX, int WZ, uint64_t salt){
		uint64_t k = (uint64_t)((uint32_t)WX) << 32 | (uint32_t)WZ;
		k ^= salt * 0x9e3779b97f4a7c15ULL;
		return splitmix64(k);
	};
	auto rand01 = [&](int WX, int WZ, uint64_t salt){
		return (hash2(WX, WZ, salt) >> 11) * (1.0 / 9007199254740992.0);
	};

	const int WX = x + _position.x * CHUNK_SIZE;
	const int WZ = z + _position.z * CHUNK_SIZE;

	if (rand01(WX, WZ, 101) < 0.006) {
		const int h = 2 + int(rand01(WX, WZ, 103) * 3);
		for (int i = 1; i <= h; ++i) setBlockInLayer(x, y + i, z, CACTUS);
	} else if (rand01(WX, WZ, 102) < 0.012) {
		setBlockInLayer(x, y + 1, z, FLOWER_DEAD_BUSH);
	}
}

void SubChunk::loadSnowForest(int x, int z, size_t ground)
{
	const int y = int(ground) - _position.y * CHUNK_SIZE;
	if (y + 1 < 0 || y + 1 >= CHUNK_SIZE || getBlock({x, y + 1, z}) != AIR) return;
	if (_map->treeMap[z * CHUNK_SIZE + x] > 0.64) return;
	const uint32_t wx = _position.x * CHUNK_SIZE + x;
	const uint32_t wz = _position.z * CHUNK_SIZE + z;
	const uint64_t cell = (uint64_t(wx) << 32) | wz;
	if (detmath::splitmix64(cell ^ _host.getCaveWaterGenerator().seed()) % 128 == 0)
		setBlock(x, y + 1, z, SNOW_BUSH);
}

// Build in local forward/side coordinates, then rotate the whole silhouette.
// Each chunk draws only its own slice, including crowns rooted across a border.
void SubChunk::loadSavannahTree(const TreeSite& site, std::array<bool, CHUNK_SIZE * CHUNK_SIZE>& shade)
{
	const uint64_t shape = site.variant;
	constexpr ivec2 directions[] = {{0,-1}, {1,0}, {0,1}, {-1,0}};
	const ivec2 forward = directions[shape & 3];
	const ivec2 side(-forward.y, forward.x);
	const int fork = 3 + int((shape >> 2) % 3);
	const int length = 3 + int((shape >> 5) % 3);
	const int bend = (shape & 256) ? 1 : -1;
	const int ground = site.ground.y - site.ground.y % _resolution;
	const int bottom = _position.y * CHUNK_SIZE;
	auto put = [&](int along, int across, int h, char block, bool requireLeafBelow = false) {
		const ivec2 cell = ivec2(site.ground.x, site.ground.z) + along * forward + across * side;
		if (cell.x < 0 || cell.y < 0 || cell.x >= CHUNK_SIZE || cell.y >= CHUNK_SIZE) return;
		const int x = cell.x - cell.x % _resolution, z = cell.y - cell.y % _resolution;
		const int index = z * CHUNK_SIZE + x;
		const int lowest = ground + h - (requireLeafBelow ? 1 : 0);
		if (lowest <= _map->groundAt(index, _resolution)) return;
		shade[index] = true;
		setBlockInLayer(x, ground + h - bottom, z, block);
	};
	auto crown = [&](int along, int across, int h, int radius) {
		for (int layer = 0; layer < 2; ++layer) {
			const int r = radius - layer;
			for (int dz = -r; dz <= r; ++dz)
			for (int dx = -r; dx <= r; ++dx) {
				const int d = dx*dx + dz*dz;
				if (d > r*r + 1) continue;
				const uint64_t edge = detmath::splitmix64(shape ^ uint64_t((dx+5)*32 + dz+5 + layer*512));
				if (d > 1 && d >= r*r - 1 && (edge & 3) == 0) continue;
				put(along + dx, across + dz + layer * bend, h + layer, SAVANNAH_LEAF);
			}
		}
		// The center and its four direct neighbors always have leaves underneath.
		const uint64_t cap = detmath::splitmix64(shape ^ uint64_t(along));
		const int direction = cap & 3;
		auto tip = [&](ivec2 offset) {
			put(along + offset.x, across + bend + offset.y, h + 2, SAVANNAH_LEAF, true);
		};
		tip({0, 0});
		tip(directions[direction]);
		if (cap & 4) tip(directions[(direction + 1 + (cap >> 3) % 3) % 4]);
	};
	for (int h = 1; h <= fork; ++h) put(0, 0, h, SAVANNAH_LOG);
	auto branch = [&](int direction, int reach, int rise, int drift, int radius) {
		int h = fork, offset = 0;
		for (int step = 1; step <= reach; ++step) {
			const int along = direction * step;
			put(along, offset, h, SAVANNAH_LOG);
			if (step == 2 && drift) {
				offset = drift;
				put(along, offset, h, SAVANNAH_LOG);
			}
			const int next = fork + step * rise / reach;
			while (h < next) put(along, offset, ++h, SAVANNAH_LOG);
		}
		crown(direction * reach, offset, h, radius);
	};
	const bool split = (shape >> 10) % 5 < 2;
	branch(1, length, 3 + int((shape >> 14) & 1), (shape & 512) ? bend : 0, split ? 3 : 4);
	if (split) branch(-1, 3 + int((shape >> 15) & 1), 2, -bend, 2 + int((shape >> 16) & 1));
}

void SubChunk::loadBroadleafTrees(std::array<bool, CHUNK_SIZE * CHUNK_SIZE>& shade)
{
	const int bottom = _position.y * CHUNK_SIZE;
	for (const TreeSite& site : _map->broadleafSites) {
		const int cx = site.ground.x, cz = site.ground.z;
		const int ground = site.ground.y - site.ground.y % _resolution;
		if (ground < OCEAN_HEIGHT - OCEAN_HEIGHT % _resolution) continue;
		// Keep the original height distribution for oaks mixed into jungles.
		constexpr int exposedLogs[] = {1, 2, 2, 2, 2, 3, 3, 4};
		const bool oak = site.kind == TreeSite::Oak || site.kind == TreeSite::PlainsOak;
		const int height = oak ? woodland::oakHeight
			: site.kind == TreeSite::Jungle ? jungle::maxHeight
			: site.kind == TreeSite::Bush ? 2 : site.kind == TreeSite::Savannah ? 11
			: exposedLogs[(site.variant >> 16) % 8] + 4;
		if (bottom > ground + height || bottom + CHUNK_SIZE <= ground) continue;
		if (CAVES && _resolution == 1) {
			const auto column = _caveGen.prepareColumn(_position.x * CHUNK_SIZE + cx,
				_position.z * CHUNK_SIZE + cz, ground);
			if (_caveGen.classify(column, ground) != CaveKind::Solid) continue;
		}

		if (oak || site.kind == TreeSite::Jungle || site.kind == TreeSite::Bush) {
			auto put = [&](ivec2 offset, int h, char block) {
				int x = cx + offset.x, z = cz + offset.y;
				if (x < 0 || z < 0 || x >= CHUNK_SIZE || z >= CHUNK_SIZE) return;
				if (_resolution != 1 && isVine(block)) return;
				x -= x % _resolution;
				z -= z % _resolution;
				const int i = z * CHUNK_SIZE + x;
				const int y = ground + h - h % _resolution;
				if (y <= _map->groundAt(i, _resolution) || y <= OCEAN_HEIGHT) return;
				if (isLeaf(block)) shade[i] = true;
				setBlockInLayer(x, y - bottom, z, block);
			};
			if (oak) woodland::Oak(site.variant, site.kind == TreeSite::PlainsOak).grow(put);
			else jungle::grow(site.variant, site.kind == TreeSite::Bush, put);
			continue;
		}
		if (site.kind == TreeSite::Savannah) {
			loadSavannahTree(site, shade);
			continue;
		}

		// Half the crowns lose a single outer leaf on one of the three tiers.
		const int clippedTier = (site.variant & 1) ? 1 + int((site.variant >> 1) % 3) : -1;
		constexpr ivec2 edges[] = {{1,0}, {-1,0}, {0,1}, {0,-1}};
		const ivec2 edge = edges[(site.variant >> 8) % 4];
		for (int h = 1; h <= height; ++h) {
			const int y = ground + h - bottom;
			if (y < 0 || y > CHUNK_SIZE || y % _resolution) continue;
			const int belowTop = height - h;
			const int radius = belowTop <= TreeSite::oakRadius ? belowTop : 0;
			for (int dz = -radius; dz <= radius; ++dz)
			for (int dx = -radius; dx <= radius; ++dx) {
				if (dx*dx + dz*dz > radius*radius + radius) continue;
				if (belowTop == clippedTier && ivec2(dx, dz) == edge * radius) continue;
				int x = cx + dx, z = cz + dz;
				if (x < 0 || z < 0 || x >= CHUNK_SIZE || z >= CHUNK_SIZE) continue;
				x -= x % _resolution;
				z -= z % _resolution;
				const int index = z * CHUNK_SIZE + x;
				if (ground + h <= _map->groundAt(index, _resolution)) continue;
				shade[index] = true;
				const bool trunk = belowTop >= 2 && x <= cx && cx < x + _resolution && z <= cz && cz < z + _resolution;
				setBlockInLayer(x, y, z, trunk ? OAK_LOG : LEAF);
			}
		}
	}
}

void SubChunk::markLoaded(bool loaded) {
	_isFullyLoaded = loaded;
}


// A shallow basin fits inside a single column. Every vertical layer reconstructs
// the same shoreline and waterline from the unmodified terrain.
void SubChunk::loadSavannahPool(std::array<bool, CHUNK_SIZE * CHUNK_SIZE>& pool)
{
	if (_resolution != 1) return;
	const uint64_t key = (uint64_t(uint32_t(_position.x)) << 32) | uint32_t(_position.z);
	const uint64_t hash = detmath::splitmix64(key ^ _host.getCaveWaterGenerator().seed() ^ 0xb48f2319ULL);
	if (hash % 12 != 0) return;
	const int cx = 6 + int((hash >> 8) % (CHUNK_SIZE - 12));
	const int cz = 6 + int((hash >> 16) % (CHUNK_SIZE - 12));
	const int center = cz * CHUNK_SIZE + cx;
	if (_map->biomeMap[center] != SAVANNAH) return;
	const int bottom = _position.y * CHUNK_SIZE;
	const int height = int(_map->heightMap[center]);
	if (height + 2 < bottom || height - 4 >= bottom + CHUNK_SIZE) return;
	const int rx = 3 + int((hash >> 24) % 2);
	const int rz = 2 + int((hash >> 32) % 3);
	for (const TreeSite& tree : _map->broadleafSites)
		if (std::abs(tree.ground.x - cx) <= rx + 1 && std::abs(tree.ground.z - cz) <= rz + 1) return;

	// Use the lowest bank as the waterline and reject steep sites or open caves.
	int level = height, highest = height;
	for (int z = cz - rz - 1; z <= cz + rz + 1; ++z)
	for (int x = cx - rx - 1; x <= cx + rx + 1; ++x) {
		const int i = z * CHUNK_SIZE + x;
		if (_map->biomeMap[i] != SAVANNAH || !_map->gapsAt(i).empty()) return;
		level = std::min(level, int(_map->heightMap[i]));
		highest = std::max(highest, int(_map->heightMap[i]));
		if (level < OCEAN_HEIGHT || highest - level > 2) return;
	}
	if (CAVES) {
		for (int z = cz - rz - 1; z <= cz + rz + 1; ++z)
		for (int x = cx - rx - 1; x <= cx + rx + 1; ++x) {
			const auto& column = _chunk.caveColumn(x, z);
			for (int y = level - 2; y <= column.surfaceY; ++y)
				if (_caveGen.classify(column, y) != CaveKind::Solid) return;
		}
	}
	for (int dz = -rz; dz <= rz; ++dz)
	for (int dx = -rx; dx <= rx; ++dx) {
		const int x = cx + dx, z = cz + dz, i = z * CHUNK_SIZE + x;
		const double distance = double(dx*dx) / (rx*rx) + double(dz*dz) / (rz*rz);
		const double edge = 0.85 + 0.03 * (detmath::splitmix64(hash ^ i) & 15);
		if (distance > edge) continue;
		pool[i] = true;
		const int bed = level - (distance < 0.35 ? 2 : 1);
		setBlockInLayer(x, bed - bottom, z, SAND);
		for (int y = bed + 1; y <= int(_map->heightMap[i]); ++y)
			setBlockInLayer(x, y - bottom, z, y <= level ? WATER : AIR);
	}
}

void SubChunk::loadBiome(int prevResolution)
{
	(void)prevResolution;
	std::array<bool, CHUNK_SIZE * CHUNK_SIZE> shade{};
	loadBroadleafTrees(shade);
	loadSpruces();
	std::array<bool, CHUNK_SIZE * CHUNK_SIZE> pool{};
	loadSavannahPool(pool);
	for (int x = 0; x < CHUNK_SIZE ; x += _resolution)
	{
		for (int z = 0; z < CHUNK_SIZE ; z += _resolution)
		{
			const int i = z * CHUNK_SIZE + x;
			if (pool[i]) continue;
			const Biome biome = _map->biomeMap[i];
			const int ground = std::max(_resolution, _map->groundAt(i, _resolution));
			const int seaLevel = OCEAN_HEIGHT - OCEAN_HEIGHT % _resolution;
			const int bottom = _position.y * CHUNK_SIZE;
			for (const auto& gap : _map->gapsAt(i)) {
				const int first = std::max(bottom, (gap.first + _resolution - 1) / _resolution * _resolution);
				const int last = std::min({seaLevel, gap.last, bottom + CHUNK_SIZE - 1});
				for (int y = first; y <= last; y += _resolution) setBlockInLayer(x, y-bottom, z, WATER);
			}
			if (biome == OCEAN || biome == RIVER || ground < seaLevel) {
				loadOcean(x, z, ground, seaLevel);
				continue;
			}
			// Each layer writes its own slice of the soil and plants, including
			// a cactus or flower whose supporting block is in the layer below.
			if (ground + 4 < bottom || ground - 5 >= bottom + CHUNK_SIZE) continue;
			if (CAVES && _resolution == 1 && _chunk.surfaceCave(x,z)) continue;
			const bool snow = biome == MOUNTAINS || biome == SNOWY || isSnowForest(biome);
			const char cap = snow ? SNOW : (biome == DESERT || biome == BEACH) ? SAND : GRASS;
			// Soil follows sky-facing rock. Leave sheltered floors and the
			// underside of thin ledges bare, even across a vertical chunk seam.
			int base = ground - (snow ? 5 : 4);
			for (const auto& gap : _map->gapsAt(i)) {
				if (gap.first > ground) break;
				base = std::max(base, std::min(ground, gap.last + 2));
			}
			for (int y = ground; y >= base; y -= _resolution) {
				const int local = y - bottom;
				if (local >= 0 && local < CHUNK_SIZE && isTerrainRock(getBlock({x,local,z})))
					setBlock(x, local, z, (y == ground || cap != GRASS) ? cap : DIRT);
			}
			if (_resolution != 1) continue;
			if (cap == GRASS) loadGroundCover(x, z, ground, shade[i]);
			else if (biome == DESERT) loadDesert(x, z, ground);
			else if (isSnowForest(biome)) loadSnowForest(x, z, ground);
		}
	}
	// Cave water is isolated from the surface biome pass and regenerated at LOD 1.
	if (CAVES && _resolution == 1) {
		const auto& water = _host.getCaveWaterGenerator();
		bool cacheFeatures = &_caveGen == &_host.getCaveGenerator();
		const auto& settings = water.settings();
		CaveWaterPos origin{_position.x*CHUNK_SIZE, _position.y*CHUNK_SIZE, _position.z*CHUNK_SIZE};
		const auto& lavaSettings=_host.getLavaGenerator().settings();
		if (origin.y < std::max(settings.caveWaterMaxY,lavaSettings.caveMaxY) &&
			origin.y+CHUNK_SIZE > std::min(settings.caveWaterMinY,lavaSettings.caveMinY)) {
			// getHeight changes its noise settings. Use a private sampler rather than
			// racing the loader's terrain sampler on generation workers.
			std::unique_ptr<NoiseGenerator> terrain;
			struct GeometryColumn { CaveGenerator::Column cave; int protectedFrom; };
			std::unordered_map<CaveWaterPos,GeometryColumn,CaveWaterPosHash> columns;
			CaveWaterGrid voxels; // CaveWaterVoxel + 1, 0 = not sampled yet
			auto sample = [&](CaveWaterPos p) {
				if (uint8_t cached = voxels.get(p)) return CaveWaterVoxel(cached - 1);
				CaveWaterPos coord{p.x,0,p.z};
				auto it = columns.find(coord);
				if (it == columns.end()) {
					int x = p.x-origin.x, z = p.z-origin.z;
					bool local = x >= 0 && x < CHUNK_SIZE && z >= 0 && z < CHUNK_SIZE;
					SurfaceColumn border{};
					if (!local) {
						if (!terrain) terrain = std::make_unique<NoiseGenerator>(water.seed());
						border = terrain->getSurfaceColumn({p.x,p.z});
					}
					const auto c = local ? _chunk.caveColumn(x,z) : _caveGen.prepareColumn(p.x,p.z,border.top);
					const auto& gaps = local ? _map->gapsAt(z*CHUNK_SIZE+x) : border.gaps;
					const int floor = gaps.empty() ? c.surfaceY : gaps.front().first - 1;
					int bottom = floor + 1;
					while (bottom > 1 && _caveGen.classify(c,bottom-1) != CaveKind::Solid) --bottom;
					it = columns.emplace(coord, GeometryColumn{c, std::min(bottom, floor - settings.minimumUndergroundDepth)}).first;
				}
				const auto& c = it->second;
				auto voxel = p.y >= c.protectedFrom
					? CaveWaterVoxel::Protected
					: _caveGen.classify(c.cave,p.y) == CaveKind::Solid ? CaveWaterVoxel::Solid : CaveWaterVoxel::Air;
				voxels.set(p, uint8_t(voxel) + 1);
				return voxel;
			};
			for (auto p : water.generate(origin,{origin.x+CHUNK_SIZE,origin.y+CHUNK_SIZE,origin.z+CHUNK_SIZE},sample,cacheFeatures)) {
				int x=p.x-origin.x, y=p.y-origin.y, z=p.z-origin.z;
				char block = getBlock({x,y,z});
				if (block == AIR || isTerrainRock(block)) setBlockLocal(x,y,z,WATER);
			}
			for (auto p : _host.getLavaGenerator().caves(origin,{origin.x+32,origin.y+32,origin.z+32},sample,water,cacheFeatures)) {
				int x=p.x-origin.x,y=p.y-origin.y,z=p.z-origin.z;
				char block=getBlock({x,y,z});
				if (block==AIR || isTerrainRock(block)) setBlockLocal(x,y,z,LAVA);
			}

		}
	}
	loadOres();
	_isFullyLoaded = true;
}

void SubChunk::loadOres()
{
	// Underground detail follows cave and fluid LOD. Refinement regenerates
	// these layers from the same world seed as the full-detail server.
	if (_resolution != 1) return;
	const auto& ores = _host.getOreGenerator();
	const ivec3 origin = _position * CHUNK_SIZE;
	std::optional<NoiseGenerator> terrain;
	struct BorderColumn { CaveGenerator::Column cave; SurfaceGaps gaps; };
	std::array<std::optional<BorderColumn>, 64> borderColumns;
	auto sample = [&](ivec3 p) {
		if (p.y <= 0) return OreTerrain::Other;
		const int x = p.x - origin.x, z = p.z - origin.z;
		const CaveGenerator::Column* column;
		if (x >= 0 && x < CHUNK_SIZE && z >= 0 && z < CHUNK_SIZE) {
			if (inSurfaceGap(_map->gapsAt(z * CHUNK_SIZE + x), p.y)) return OreTerrain::Other;
			column = &_chunk.caveColumn(x, z);
		} else {
			// World geometry beyond this column comes from the same height
			// function as the local map. The small cache lives on this worker.
			if (!terrain) terrain.emplace(ores.seed());
			const size_t index = (uint32_t(p.x) * 73856093u ^ uint32_t(p.z) * 83492791u) % borderColumns.size();
			auto& cached = borderColumns[index];
			if (!cached || cached->cave.x != p.x || cached->cave.z != p.z) {
				auto surface = terrain->getSurfaceColumn({p.x, p.z});
				cached = BorderColumn{_caveGen.prepareColumn(p.x, p.z, surface.top), std::move(surface.gaps)};
			}
			if (inSurfaceGap(cached->gaps, p.y)) return OreTerrain::Other;
			column = &cached->cave;
		}
		if (p.y > column->surfaceY) return OreTerrain::Other;
		return CAVES && _caveGen.classify(*column, p.y) != CaveKind::Solid ? OreTerrain::Cave : OreTerrain::Stone;
	};
	std::lock_guard<std::mutex> lock(_dataMutex);
	ores.forEachVein(origin, origin + ivec3(CHUNK_SIZE), [&](const OreVein& vein) {
		for (int i = 0; i < vein.size; ++i) {
			const ivec3 p = vein.cells[i] - origin;
			if (p.x < 0 || p.x >= CHUNK_SIZE || p.y < 0 || p.y >= CHUNK_SIZE || p.z < 0 || p.z >= CHUNK_SIZE) continue;
			const size_t index = p.x + CHUNK_SIZE * (p.z + CHUNK_SIZE * p.y);
			if (isTerrainRock(_blocks[index])) _blocks[index] = vein.block;
		}
	}, sample);
}


SubChunk::~SubChunk()
{
	_loaded = false;
}

void SubChunk::setBlock(int x, int y, int z, char block)
{
	// x,y,z are subchunk-local voxel coords (can be outside [0..CHUNK_SIZE) to spill into neighbors)

	// Convert to absolute world voxel coordinates
	const int wx = x + _position.x * CHUNK_SIZE;
	const int wy = y + _position.y * CHUNK_SIZE;
	const int wz = z + _position.z * CHUNK_SIZE;

	// loadHeight owns the bottom cell. A coarse cell covers [0, resolution).
	if (wy < _resolution) return;

	// floor-div that works with negatives
	auto fdiv = [](int a, int b) -> int {
		return (int)std::floor((double)a / (double)b);
	};

	// Which chunk column / subchunk does this absolute voxel land in?
	const ivec2 targetChunk = { fdiv(wx, CHUNK_SIZE), fdiv(wz, CHUNK_SIZE) };
	const int   targetSubY  = fdiv(wy, CHUNK_SIZE);

	// Is it inside THIS subchunk?
	const bool inThisChunk = (targetChunk.x == _position.x && targetChunk.y == _position.z);
	const bool inThisSubY  = (targetSubY     == _position.y);

	if (inThisChunk && inThisSubY)
	{
		if (_chunkSize <= 0) return;

		// Write guarded to avoid races with LOD changes
		{
			std::lock_guard<std::mutex> lk(_dataMutex);
			if (!ensureBlocks())
				return;

			// Local indices inside this subchunk’s voxel grid (in world voxel space)
			int lx = (wx % CHUNK_SIZE + CHUNK_SIZE) % CHUNK_SIZE;
			int ly = (wy % CHUNK_SIZE + CHUNK_SIZE) % CHUNK_SIZE;
			int lz = (wz % CHUNK_SIZE + CHUNK_SIZE) % CHUNK_SIZE;

			// Downscale to this subchunk’s resolution
			lx /= _resolution;
			ly /= _resolution;
			lz /= _resolution;

			if (lx >= 0 && ly >= 0 && lz >= 0 &&
				lx < _chunkSize && ly < _chunkSize && lz < _chunkSize)
			{
				const size_t plane = static_cast<size_t>(_chunkSize) * static_cast<size_t>(_chunkSize);
				const size_t idx = static_cast<size_t>(lx)
					+ static_cast<size_t>(lz) * static_cast<size_t>(_chunkSize)
					+ static_cast<size_t>(ly) * plane;
				_blocks[idx] = treeMerge(_blocks[idx], block);
			}
		}
		return;
	}

	// Otherwise, delegate to World using ABSOLUTE world coords
	_host.spillBlock(targetChunk, { wx, wy, wz }, static_cast<BlockType>(block));
}

// Keep the placeholder's address stable for concurrent block readers. Edits
// spilled into this layer before terrain arrived take precedence over terrain.
void SubChunk::adoptGeneratedBlocks(SubChunk& generated)
{
	std::lock_guard<std::mutex> lock(_dataMutex);
	generated.ensureBlocks(); // not shared yet: no lock needed
	ensureBlocks();
	const size_t size = size_t(_chunkSize) * _chunkSize * _chunkSize;
	for (size_t i = 0; i < size; ++i)
		if (_blocks[i] != AIR) generated._blocks[i] = treeMerge(generated._blocks[i], _blocks[i]);
	_blocks = std::move(generated._blocks);
	_isFullyLoaded = true;
	_hasSentFaces = false; // a placeholder's mesh does not show the generated terrain
}

void SubChunk::adoptResolution(SubChunk& generated, PerlinMap *map)
{
	{
		std::lock_guard<std::mutex> lock(_dataMutex);
		_blocks = std::move(generated._blocks);
		_uniformBlock = generated._uniformBlock;
		_resolution = generated._resolution;
		_chunkSize = generated._chunkSize;
		_memorySize = generated._memorySize;
		adoptMap(map);
		liquidCells = std::move(generated.liquidCells);
		lavaCells = std::move(generated.lavaCells);
		liquidsScanned = generated.liquidsScanned;
	}
	_isFullyLoaded = true;
	_hasSentFaces = false;
}

void SubChunk::setBlockLocal(int x, int y, int z, char block)
{
	// Direct write for pre-localized coordinates. Used by ChunkLoader to
	// avoid re-dispatching and recursion when the target subchunk is known.
	std::lock_guard<std::mutex> lk(_dataMutex);
	if (!ensureBlocks())
		return;

	int lx = x / _resolution;
	int ly = y / _resolution;
	int lz = z / _resolution;
	if (lx < 0 || ly < 0 || lz < 0 || lx >= _chunkSize || ly >= _chunkSize || lz >= _chunkSize)
		return;

	const size_t plane = static_cast<size_t>(_chunkSize) * static_cast<size_t>(_chunkSize);
	const size_t idx = static_cast<size_t>(lx)
		+ static_cast<size_t>(lz) * static_cast<size_t>(_chunkSize)
		+ static_cast<size_t>(ly) * plane;
	_blocks[idx] = treeMerge(_blocks[idx], block);
}


// While a thread meshes a subchunk, its own reads of that subchunk go to a copy
// taken once under _dataMutex instead of locking per voxel. Other threads (water,
// edits) keep reading the live blocks. Holding the lock for the whole mesh would
// deadlock: neighboring columns mesh in parallel and read each other.
namespace {
	thread_local const SubChunk* t_meshing = nullptr;
	thread_local auto& t_meshBlocks = *new std::vector<uint8_t>; // never freed: see TLS_NO_DTOR in Core.hpp
	thread_local int t_meshSize = 0;
}

void SubChunk::setMeshSnapshot(bool on)
{
	if (!on) { t_meshing = nullptr; _meshSnapshot = nullptr; return; }
	{
		std::lock_guard<std::mutex> lock(_dataMutex);
		t_meshSize = std::max(0, _chunkSize);
		size_t count = size_t(t_meshSize) * t_meshSize * t_meshSize;
		if (_blocks) t_meshBlocks.assign(_blocks.get(), _blocks.get() + count);
		else t_meshBlocks.assign(count, _uniformBlock);
	}
	t_meshing = this;
	if (_resolution == 1 && t_meshSize == CHUNK_SIZE) _meshSnapshot = t_meshBlocks.data();
}

char SubChunk::getBlock(ivec3 position)
{
	if (t_meshing == this)
		return lookupBlock(t_meshBlocks.data(), t_meshSize, position);
	// Guard concurrent mutations of _blocks / _chunkSize
	std::lock_guard<std::mutex> lk(_dataMutex);
	return lookupBlock(_blocks.get(), _chunkSize, position);
}

void SubChunk::findFlowers(int step, std::vector<std::pair<ivec3, BlockType>>& out)
{
	std::lock_guard<std::mutex> lk(_dataMutex);
	for (int z = 0; z < CHUNK_SIZE; z += step)
		for (int y = 0; y < CHUNK_SIZE; y += step)
			for (int x = 0; x < CHUNK_SIZE; x += step) {
				char b = lookupBlock(_blocks.get(), _chunkSize, {x, y, z});
				if (isFlower(b)) out.emplace_back(ivec3(x, y, z), BlockType(b));
			}
}

char SubChunk::lookupBlock(const uint8_t* blocks, int chunkSize, ivec3 position) const
{
	if (chunkSize <= 0)
		return AIR;

	int x = position.x;
	int y = position.y;
	int z = position.z;

	// Convert to local cell coordinates at this subchunk's resolution
	// (skipped at full detail: three integer divisions per lookup showed in meshing profiles)
	if (_resolution != 1) {
		x /= _resolution;
		y /= _resolution;
		z /= _resolution;
	}
	if (x < 0 || y < 0 || z < 0 || x >= chunkSize || y >= chunkSize || z >= chunkSize)
		return AIR;

	const size_t plane = static_cast<size_t>(chunkSize) * static_cast<size_t>(chunkSize);
	const size_t idx = static_cast<size_t>(x)
		+ static_cast<size_t>(z) * static_cast<size_t>(chunkSize)
		+ static_cast<size_t>(y) * plane;
	const size_t maxSize = plane * static_cast<size_t>(chunkSize);
	if (idx >= maxSize)
		return AIR;
	return blocks ? blocks[idx] : _uniformBlock;
}

// Caller holds _dataMutex. Gives a single-type layer its array back before a write.
bool SubChunk::ensureBlocks()
{
	if (_blocks) return true;
	if (_chunkSize <= 0) return false;
	const size_t size = size_t(_chunkSize) * _chunkSize * _chunkSize;
	_blocks.reset(new uint8_t[size]);
	std::fill_n(_blocks.get(), size, _uniformBlock);
	_memorySize += size;
	return true;
}

// A layer of one block type (deep stone, open air) keeps a single byte instead of
// its array: about 12% of the block memory at render distance 63.
void SubChunk::compactIfUniform()
{
	std::lock_guard<std::mutex> lock(_dataMutex);
	if (!_blocks || _chunkSize <= 0) return;
	const size_t size = size_t(_chunkSize) * _chunkSize * _chunkSize;
	const uint8_t first = _blocks[0];
	if (!std::all_of(_blocks.get(), _blocks.get() + size, [first](uint8_t b) { return b == first; })) return;
	_uniformBlock = first;
	_blocks.reset();
	_memorySize -= size;
}

ivec3 SubChunk::getPosition()
{
	return _position;
}

void SubChunk::updateResolution(int resolution, PerlinMap *perlinMap)
{
	// Prevent readers during rebuild
	markLoaded(false);

	int prevResolution = _resolution;
	adoptMap(perlinMap);

	// Prepare fresh storage for new LOD, then atomically publish shape + buffer
	int newChunkSize = CHUNK_SIZE / std::max(1, resolution);
	size_t newSize = static_cast<size_t>(newChunkSize) * static_cast<size_t>(newChunkSize) * static_cast<size_t>(newChunkSize);
	std::unique_ptr<uint8_t[]> fresh(new uint8_t[newSize]()); // zero-initialize
	{
		std::lock_guard<std::mutex> lk(_dataMutex);
		_resolution = std::max(1, resolution);
		_chunkSize = newChunkSize;
		_blocks.swap(fresh);
		_memorySize = sizeof(*this) + newSize;
	}

	// Rebuild content at the new resolution
	loadHeight(prevResolution);
	loadBiome(prevResolution);
}

