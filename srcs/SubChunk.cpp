#include "Lava.hpp"
#include "DetMath.hpp"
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
	_heightMap = &perlinMap->heightMap;
	_treeMap = &perlinMap->treeMap;
	_biomeMap = &perlinMap->biomeMap;
	_grassMap = &perlinMap->grassMap;
	_flowerMask = &perlinMap->flowerMask;
	_flowerR = &perlinMap->flowerR;
	_flowerY = &perlinMap->flowerY;
	_flowerB = &perlinMap->flowerB;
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
				int maxHeight = (*_heightMap)[z*CHUNK_SIZE+x];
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
					if (!caveColumn || caveColumn[ly] == CaveKind::Solid)
						_blocks[columnIndex + size_t(ly)*plane] = STONE;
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
	for (int depth = 0; depth <= sandLayers + 4; ++depth)
		setBlockInLayer(x, ground - depth - bottom, z, depth <= sandLayers ? SAND : DIRT);
}

void SubChunk::plantSpruce(int x, int y, int z) {
	// vertical unit step in WORLD voxels
	const int trunkH = 10;
	const int totalH = 13;

	// World-space coordinates of the planting base
	const int baseWX = x + _position.x * CHUNK_SIZE;
	const int baseWY = y + _position.y * CHUNK_SIZE;
	const int baseWZ = z + _position.z * CHUNK_SIZE;

	// Pure check (docs/adr/0001-multiplayer.md): clients and server must plant the same
	// trees whatever is loaded, so the crown is tested against the noise terrain height,
	// never against neighbour chunks.
	// shortcut: ignores blocks above the terrain (another tree's leaves, plants); trees
	// overlap a little at chunk edges. Upgrade if two trunks ever show up glued together.
	NoiseGenerator terrain(_host.getCaveWaterGenerator().seed());
	auto isAir = [&](int wx, int wy, int wz) -> bool {
		return wy > (int)terrain.getHeight({wx, wz});
	};

	// Ensure the canopy envelope is above the terrain before planting
	for (int i = 4; i <= 10; ++i) {
		int wy = baseWY + i;
		if (!isAir(baseWX + 1, wy, baseWZ)) return;
		if (!isAir(baseWX - 1, wy, baseWZ)) return;
		if (!isAir(baseWX, wy, baseWZ + 1)) return;
		if (!isAir(baseWX, wy, baseWZ - 1)) return;
		if (i >= 5 && i <= 7) {
			if (!isAir(baseWX + 2, wy, baseWZ)) return;
			if (!isAir(baseWX - 2, wy, baseWZ)) return;
			if (!isAir(baseWX, wy, baseWZ + 2)) return;
			if (!isAir(baseWX, wy, baseWZ - 2)) return;
			if (!isAir(baseWX + 1, wy, baseWZ + 1)) return;
			if (!isAir(baseWX - 1, wy, baseWZ + 1)) return;
			if (!isAir(baseWX + 1, wy, baseWZ - 1)) return;
			if (!isAir(baseWX - 1, wy, baseWZ - 1)) return;
		}
	}

	// Place trunk and leaves
	for (int i = 0; i <= totalH; ++i) {
		int yy = y + i;                 // step = 1, not _resolution
		if (i <= trunkH) setBlock(x, yy, z, SPRUCE_LOG);
		else             setBlock(x, yy, z, LEAF);

		if (i >= 4 && i <= 10) {
			setBlock(x + 1, yy, z, LEAF);
			setBlock(x - 1, yy, z, LEAF);
			setBlock(x, yy, z + 1, LEAF);
			setBlock(x, yy, z - 1, LEAF);
		}
		if (i >= 5 && i <= 7) {
			setBlock(x + 2, yy, z, LEAF);
			setBlock(x - 2, yy, z, LEAF);
			setBlock(x, yy, z + 2, LEAF);
			setBlock(x, yy, z - 2, LEAF);
			setBlock(x + 1, yy, z + 1, LEAF);
			setBlock(x - 1, yy, z + 1, LEAF);
			setBlock(x + 1, yy, z - 1, LEAF);
			setBlock(x - 1, yy, z - 1, LEAF);
		}
	}
}

void SubChunk::loadPlaine(int x, int z, size_t ground)
{
	// --- ground shaping ---
	int y = ground - _position.y * CHUNK_SIZE;

	for (int i = 1; i <= 4; i++)
		if (getBlock({x, y - (i * _resolution), z}) != AIR)
			setBlock(x, y - (i * _resolution), z, DIRT);

	if (getBlock({x, y, z}) == AIR)
		return ;
	setBlock(x, y, z, GRASS);

	// --- deterministic RNG helpers (stable across reloads) ---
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
		// Convert 53 high bits to double in [0,1)
		return (hash2(WX, WZ, salt) >> 11) * (1.0 / 9007199254740992.0);
	};


	// --- world coords (for persistent RNG) ---
	const int WX = x + _position.x * CHUNK_SIZE;
	const int WZ = z + _position.z * CHUNK_SIZE;

	// --- sample maps (optional; guard for nullptrs) ---
	int idx = z * CHUNK_SIZE + x;

	double g  = 0.5; // fallback if maps missing
	double f  = 0.0;
	double rC = 0.33, yC = 0.33, bC = 0.34;

	if (_grassMap && *_grassMap)           g  = (*_grassMap)[idx];
	if (_flowerMask && *_flowerMask)       f  = (*_flowerMask)[idx];
	if (_flowerR && *_flowerR)             rC = (*_flowerR)[idx];
	if (_flowerY && *_flowerY)             yC = (*_flowerY)[idx];
	if (_flowerB && *_flowerB)             bC = (*_flowerB)[idx];

	// --- deterministic RNG draws ---
	double j0 = rand01(WX, WZ, 1); // grass gate
	double j1 = rand01(WX, WZ, 2); // flower gate in cluster
	double j2 = rand01(WX, WZ, 3); // flower color pick

	// --- biome weighting: default density for generic plains/forest behavior ---
	double biomeGrass = 0.6;

	// Deterministic Bernoulli for grass (no Perlin patchiness),
	// slightly modulated by g to add tiny variation.
	double grassProb = biomeGrass + 0.2 * (g - 0.5);
	if (grassProb < 0.0) grassProb = 0.0;
	if (grassProb > 1.0) grassProb = 1.0;
	bool spawnGrass = (j0 < grassProb);

	// Flower clusters: loosen threshold + small gate inside cluster
	bool inFlowerArea = (f > 0.4);
	bool spawnFlower  = inFlowerArea && (j1 < 0.08); // ~8% inside clusters

	// --- place plant above ground if air ---
	if (getBlock({x, y+1, z}) != AIR)
		return;

	if (g > 0.48 && rand01(WX, WZ, 19) < 0.026) {
		setBlock(x, y + 1, z, j2 < 0.45 ? RED_MUSHROOM : BROWN_MUSHROOM);
	} else if (spawnFlower) {
		// weighted color pick
		double sum = rC + yC + bC + 1e-6;
		double pr = rC / sum, py = yC / sum; // pb = rest
		char ftype = (j2 < pr) ? FLOWER_POPPY
				  : (j2 < pr + py) ? FLOWER_DANDELION
								   : FLOWER_CYAN;
		setBlock(x, y + 1, z, ftype);
	} else if (spawnGrass) {
		setBlock(x, y + 1, z, FLOWER_SHORT_GRASS);
	}
}

// Plains variant: only rare short grass, no flowers
void SubChunk::loadPlainsRare(int x, int z, size_t ground)
{
	// Ground shaping identical to loadPlaine
	int y = ground - _position.y * CHUNK_SIZE;
	for (int i = 1; i <= 4; i++)
		if (getBlock({x, y - (i * _resolution), z}) != AIR)
			setBlock(x, y - (i * _resolution), z, DIRT);
	if (getBlock({x, y, z}) == AIR)
		return;
	setBlock(x, y, z, GRASS);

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
	int idx = z * CHUNK_SIZE + x;
	double g  = 0.5;
	if (_grassMap && *_grassMap) g = (*_grassMap)[idx];

	// Only rare short grass, modulated very slightly by g
	double j0 = rand01(WX, WZ, 11);
	double grassProb = 0.02 + 0.02 * (g - 0.5); // ~2% baseline
	if (grassProb < 0.0) grassProb = 0.0;
	if (grassProb > 1.0) grassProb = 1.0;

	// place plant above ground if air
	if (getBlock({x, y+1, z}) != AIR)
		return;
	if (j0 < grassProb)
		setBlock(x, y + 1, z, FLOWER_SHORT_GRASS);
}

// Plains with clustered patches of grass/flowers + sparse singles
void SubChunk::loadPlainsPatches(int x, int z, size_t ground, bool shaded)
{
	// --- ground shaping (same as plains) ---
	int y = ground - _position.y * CHUNK_SIZE;
	for (int i = 1; i <= 4; i++)
		if (getBlock({x, y - (i * _resolution), z}) != AIR)
			setBlock(x, y - (i * _resolution), z, DIRT);
	if (getBlock({x, y, z}) == AIR)
		return;
	setBlock(x, y, z, GRASS);

	if (shaded) return;

	// Deterministic RNG helpers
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

	// World coordinates and map samples
	const int WX = x + _position.x * CHUNK_SIZE;
	const int WZ = z + _position.z * CHUNK_SIZE;
	const int idx = z * CHUNK_SIZE + x;

	double g  = 0.5; // grass noise (fine scale)
	double f  = 0.0; // low-frequency flower/patch mask
	double rC = 0.33, yC = 0.33, bC = 0.34; // flower color weights
	if (_grassMap && *_grassMap)     g  = (*_grassMap)[idx];
	if (_flowerMask && *_flowerMask) f  = (*_flowerMask)[idx];
	if (_flowerR && *_flowerR)       rC = (*_flowerR)[idx];
	if (_flowerY && *_flowerY)       yC = (*_flowerY)[idx];
	if (_flowerB && *_flowerB)       bC = (*_flowerB)[idx];

	// Only place if above is empty
	if (getBlock({x, y + 1, z}) != AIR)
		return;

	// --- Cluster centers and neighborhood membership (organic blobs) ---
	// Select sparse centers, then compute a distance-weighted influence with jittered radii.
	// This produces soft, rounded patches instead of rigid 3x3 squares.
	double baseCenter = 0.010;                         // ~1.0% base
	double centerProb = baseCenter + 0.010 * std::max(0.0, f - 0.5) + 0.004 * (g - 0.5);
	// Slightly raise the minimum so patches appear a bit more consistently
	centerProb = std::clamp(centerProb, 0.004, 0.030);

	double patchScore = 0.0;
	// Wider search window to allow larger patches
	for (int dz = -6; dz <= 6; ++dz)
	for (int dx = -6; dx <= 6; ++dx)
	{
		double sC = rand01(WX + dx, WZ + dz, 401);
		if (sC >= centerProb) continue; // not a center

		// Randomized radius per center (in blocks)
		double R = 2.4 + 4.8 * rand01(WX + dx, WZ + dz, 402); // ~2.4 .. 7.2 (bigger max)
		double d = std::sqrt(double(dx*dx + dz*dz));
		if (d > R + 0.75) continue; // quick reject
		double k = std::max(0.0, 1.0 - (d / std::max(0.001, R)));

		// Small anisotropic jitter to break symmetry
		double jitter = 0.85 + 0.30 * rand01(WX + dx * 7, WZ + dz * 13, 406); // 0.85..1.15
		k *= jitter;

		if (k > patchScore) patchScore = k;
	}

	// Edge threshold with local jitter and slight bias from f
	double tEdge = 0.50;
	tEdge -= 0.10 * std::clamp(f - 0.5, -0.5, 0.5); // flowery areas slightly expand patches
	tEdge += 0.06 * rand01(WX, WZ, 405); // slightly less jitter -> more coherent edges
	bool inPatch = (patchScore > tEdge);

	// --- Singles probabilities (kept low to preserve patch feel) ---
	double jG = rand01(WX, WZ, 11);
	double jF = rand01(WX, WZ, 12);
	double jT = rand01(WX, WZ, 13); // type pick in patch

	// Singles: increase baseline grass to avoid deadlands, keep flowers modest
	double singleGrassP  = 0.100 + 0.100 * (g - 0.5);                 // ~10% avg, 5–15% from noise
	double singleFlowerP = (0.008 + 0.012 * std::max(0.0, f - 0.3));  // ~0.8–2.0%
	singleGrassP  = std::clamp(singleGrassP,  0.060, 0.28);
	singleFlowerP = std::clamp(singleFlowerP, 0.004, 0.03);

	// Normalize flower color weights
	double sumC = rC + yC + bC + 1e-6;
	double pr = rC / sumC, py = yC / sumC; // pb = 1 - pr - py

	auto placeFlower = [&](double pick){
		char ftype = (pick < pr) ? FLOWER_POPPY
					: (pick < pr + py) ? FLOWER_DANDELION
									   : FLOWER_CYAN;
		setBlock(x, y + 1, z, ftype);
	};

	if (inPatch) {
		// Inside a patch: mostly grass with some flowers, and a little chance of holes
		// Bias with f so flowery regions get more flowers
		double flowerBias = 0.20 + 0.35 * std::clamp(f - 0.4, 0.0, 0.6); // ~20–41%
		double holeP = 0.06; // fewer holes -> patches look fuller
		if (jT < holeP) return; // leave empty
		if (jT < holeP + flowerBias) {
			placeFlower(rand01(WX, WZ, 502));
		} else {
			setBlock(x, y + 1, z, FLOWER_SHORT_GRASS);
		}
	} else {
		// Sparse singles outside patches
		if (jF < singleFlowerP) {
			placeFlower(rand01(WX, WZ, 503));
		} else if (jG < singleGrassP) {
			setBlock(x, y + 1, z, FLOWER_SHORT_GRASS);
		}
	}
}

void SubChunk::loadMountain(int x, int z, size_t ground)
{
	int y = ground - _position.y * CHUNK_SIZE;

	if (getBlock({x, y, z}) != AIR)
		setBlock(x, y, z, SNOW);
	for (int i = 1; i <= 5; i++)
		if (getBlock({x, y - (i * _resolution), z}) != AIR)
			setBlock(x, y - (i * _resolution), z, SNOW);
}

void SubChunk::loadDesert(int x, int z, size_t ground)
{
	int y = ground - _position.y * CHUNK_SIZE;

	if (getBlock({x, y, z}) != AIR)
		setBlock(x, y, z, SAND);
	for (int i = 1; i <= 4; i++)
		if (getBlock({x, y - (i * _resolution), z}) != AIR)
			setBlock(x, y - (i * _resolution), z, SAND);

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

	// Decorations must be generated by the layer containing both the sand and
	// the plant cell.  At a vertical boundary getBlock() treats the adjacent
	// layer as out of range, so every layer could otherwise independently place
	// a plant and a cactus from one layer could overwrite a dead bush in the
	// next one.
	if (y < 0 || y + 1 >= CHUNK_SIZE)
		return;

	if (getBlock({x, y+1, z}) != AIR)
		return;

	double rCac = rand01(WX, WZ, 101);
	double rBush = rand01(WX, WZ, 102);

	// Try cactus first (sparser)
	if (rCac < 0.006) {
		int h = 2 + (int)std::floor(rand01(WX, WZ, 103) * 3.0); // 2..4
		// Ensure vertical clearance
		for (int i = 1; i <= h; ++i) {
			if (y + i >= CHUNK_SIZE) { h = i - 1; break; }
			if (getBlock({x, y + i, z}) != AIR) { h = i - 1; break; }
		}
		if (h >= 1) {
			for (int i = 1; i <= h; ++i) setBlock(x, y + i, z, CACTUS);
			return;
		}
	}
	// Otherwise, small chance for dead bush
	if (rBush < 0.012) {
		setBlock(x, y + 1, z, FLOWER_DEAD_BUSH);
	}
}

void SubChunk::loadBeach(int x, int z, size_t ground)
{
	// Nudge beaches up to meet sea level to avoid lower-than-water beaches
	int beachTopWorldY = std::max((int)ground, (int)OCEAN_HEIGHT);

	// Fill from existing ground up to beachTopWorldY with sand
	for (int wy = (int)ground; wy <= beachTopWorldY; ++wy)
		setBlockInLayer(x, wy - _position.y * CHUNK_SIZE, z, SAND);

	// Add a little thickness below
	for (int i = 1; i <= 2; ++i)
		setBlockInLayer(x, (beachTopWorldY - i) - _position.y * CHUNK_SIZE, z, SAND);
}

void SubChunk::loadSnowy(int x, int z, size_t ground)
{
	int y = ground - _position.y * CHUNK_SIZE;

	// Snow on top, frozen soil below
	if (getBlock({x, y, z}) != AIR)
		setBlock(x, y, z, SNOW);
	for (int i = 1; i <= 5; i++)
		if (getBlock({x, y - (i * _resolution), z}) != AIR)
			setBlock(x, y - (i * _resolution), z, SNOW);
}

// Tree probability at a local (x, z), which may lie outside this chunk. The map holds
// only every _resolution-th cell at LOD; other cells come from the noise, so the
// spacing test is the same whatever chunks exist (docs/adr/0001-multiplayer.md).
float SubChunk::treeProbabilityAt(int x, int z, std::unique_ptr<NoiseGenerator>& noise) {
	if (x >= 0 && x < CHUNK_SIZE && z >= 0 && z < CHUNK_SIZE && x % _resolution == 0 && z % _resolution == 0)
		return (*_treeMap)[z * CHUNK_SIZE + x];
	if (!noise)
		noise = std::make_unique<NoiseGenerator>(_host.getCaveWaterGenerator().seed());
	return (float)noise->getTreeProbability({x + _position.x * CHUNK_SIZE, z + _position.z * CHUNK_SIZE});
}

void SubChunk::loadSnowForest(int x, int z, size_t ground)
{
	loadSnowy(x, z, ground);

	// Denser than plains, but enforce spacing via local maxima
	const int groundSnap = (int)ground - ((int)ground % _resolution);
	const int yLocal = groundSnap - _position.y * CHUNK_SIZE;
	if (yLocal < 0 || yLocal >= CHUNK_SIZE) return;

	if (getBlock({x, yLocal, z}) != SNOW) return;

	const double treeP = (*_treeMap)[z * CHUNK_SIZE + x];
	if (treeP <= 0.64) {
		if (_resolution == 1) {
			uint32_t wx = _position.x * CHUNK_SIZE + x;
			uint32_t wz = _position.z * CHUNK_SIZE + z;
			uint64_t cell = (uint64_t(wx) << 32) | wz;
			if (detmath::splitmix64(cell ^ _host.getCaveWaterGenerator().seed()) % 128 == 0)
				setBlock(x, yLocal + 1, z, SNOW_BUSH);
		}
		return;
	}

	// Softer spacing: enforce a small local-maximum radius with tolerance
	// to avoid trees being glued together, but not as restrictive as before.
	// Radius 2 (~5x5) with 0.02 tolerance produces natural spacing.
	{
		const int radius = 2;
		const double tol = 0.02; // allow near-equal neighbors
		std::unique_ptr<NoiseGenerator> noise;
		for (int dz = -radius; dz <= radius; ++dz) {
			int nz = z + dz;
			for (int dx = -radius; dx <= radius; ++dx) {
				int nx = x + dx;
				if (dx == 0 && dz == 0) continue;
				if (treeProbabilityAt(nx, nz, noise) > treeP + tol)
					return; // a clearly stronger neighbor nearby -> skip here
			}
		}
	}

	plantSpruce(x, yLocal + 1, z);
}

// Each 16-block square has one seeded candidate in its central five blocks.
// A crown fits inside its square, so neighboring trees always have breathing room.
void SubChunk::loadPlainsOaks(std::array<bool, CHUNK_SIZE * CHUNK_SIZE>& shade)
{
	constexpr int spacing = 16, radius = 5;
	const int bottom = _position.y * CHUNK_SIZE;
	for (int z = 0; z < CHUNK_SIZE; z += spacing)
	for (int x = 0; x < CHUNK_SIZE; x += spacing) {
		uint32_t wx = _position.x * CHUNK_SIZE + x, wz = _position.z * CHUNK_SIZE + z;
		uint64_t hash = detmath::splitmix64(((uint64_t(wx) << 32) | wz) ^ _host.getCaveWaterGenerator().seed());
		int cx = x + 6 + int(hash % 5), cz = z + 6 + int((hash >> 8) % 5);
		cx -= cx % _resolution;
		cz -= cz % _resolution;
		const int i = cz * CHUNK_SIZE + cx;
		if ((*_biomeMap)[i] != PLAINS || !*_flowerMask || (*_flowerMask)[i] < 0.48f) continue;
		const int ground = int((*_heightMap)[i]) / _resolution * _resolution;
		const int height = 17 + int((hash >> 16) % 4);
		if (bottom > ground + height || bottom + CHUNK_SIZE < ground + _resolution) continue;
		if (CAVES && _resolution == 1 && _chunk.surfaceCave(cx, cz)) continue;

		// Generate only this layer's slice, even when the crown crosses a layer
		// boundary. The two rising boughs fork into a broad, rounded crown.
		const int fork = height - 10;
		const int signX = (hash & (1ull << 24)) ? 1 : -1;
		const int signZ = (hash & (1ull << 25)) ? 1 : -1;
		const int extent = radius / _resolution * _resolution;
		for (int dz = -extent; dz <= extent; dz += _resolution)
		for (int dx = -extent; dx <= extent; dx += _resolution) {
			int px = cx + dx, pz = cz + dz;
			if (px < 0 || pz < 0 || px >= CHUNK_SIZE || pz >= CHUNK_SIZE) continue;
			if (dx * dx + dz * dz <= radius * radius) shade[pz * CHUNK_SIZE + px] = true;
			int surface = int((*_heightMap)[pz * CHUNK_SIZE + px]);
			for (int y = std::max(bottom, ground + _resolution); y < bottom + CHUNK_SIZE && y <= ground + height; y += _resolution) {
				if (y <= surface) continue;
				int h = y - ground, dy = h - (height - 5);
				int branch = dx == 0 ? dz * signZ : dz == 0 ? dx * signX : 0;
				if ((dx == 0 && dz == 0 && h <= height - 3) ||
					(branch >= 1 && branch <= 3 && h >= fork + branch - 1 && h <= fork + branch))
					setBlockInLayer(px, y - bottom, pz, OAK_LOG);
				else if (4 * (dx*dx + dz*dz) + 3 * dy*dy <= 106 && h >= fork)
					setBlockInLayer(px, y - bottom, pz, LEAF);
			}
		}
	}
}

void SubChunk::markLoaded(bool loaded) {
	_isFullyLoaded = loaded;
}


void SubChunk::loadBiome(int prevResolution)
{
	(void)prevResolution;
	std::array<bool, CHUNK_SIZE * CHUNK_SIZE> shade{};
	loadPlainsOaks(shade);
	for (int x = 0; x < CHUNK_SIZE ; x += _resolution)
	{
		for (int z = 0; z < CHUNK_SIZE ; z += _resolution)
		{
			Biome biome = (*_biomeMap)[z * CHUNK_SIZE + x];
			// Keep at least one seafloor cell above the bedrock cell, even for
			// an unusually low height sample or a coarse LOD.
			int surfaceLevel = std::max(_resolution, int((*_heightMap)[z * CHUNK_SIZE + x]));
			surfaceLevel -= surfaceLevel % _resolution;
			int adjustOceanHeight = OCEAN_HEIGHT - (OCEAN_HEIGHT % _resolution);
			// These biomes only touch their local cap (trees require local grass).
			// Other layers would just query out-of-range AIR five or six times.
			if (biome == PLAINS || biome == FOREST || biome == SNOW_FOREST || biome == MOUNTAINS || biome == SNOWY) {
				int bottom = _position.y*CHUNK_SIZE;
				if (surfaceLevel < bottom-(_resolution-1) || surfaceLevel-5*_resolution >= bottom+CHUNK_SIZE)
					continue;
			}
			if (CAVES && _resolution == 1 && biome != OCEAN && biome != RIVER && _chunk.surfaceCave(x,z))
				continue;
			switch (biome)
			{
				case PLAINS:
					// Plains: clustered patches of grass/flowers + sparse singles
					loadPlainsPatches(x, z, surfaceLevel, shade[z * CHUNK_SIZE + x]);
					break ;
				case DESERT:
					loadDesert(x, z, surfaceLevel);
					break;
				case MOUNTAINS:
					loadMountain(x, z, surfaceLevel);
					break;
				case SNOWY:
					loadSnowy(x, z, surfaceLevel);
					break;
				case FOREST:
					loadPlaine(x, z, surfaceLevel);
					break;
				case SNOW_FOREST:
					loadSnowForest(x, z, surfaceLevel);
					break;
				case STONE_PLATEAU:
					break; // Base terrain already exposes stone here.
				case RIVER:
				case OCEAN:
					loadOcean(x, z, surfaceLevel, adjustOceanHeight);
					break;
				case BEACH:
					loadBeach(x, z, surfaceLevel);
					break;
				default :
					break;
			}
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
			struct GeometryColumn { CaveGenerator::Column cave; int openBottom; };
			std::unordered_map<CaveWaterPos,GeometryColumn,CaveWaterPosHash> columns;
			CaveWaterGrid voxels; // CaveWaterVoxel + 1, 0 = not sampled yet
			auto sample = [&](CaveWaterPos p) {
				if (uint8_t cached = voxels.get(p)) return CaveWaterVoxel(cached - 1);
				CaveWaterPos coord{p.x,0,p.z};
				auto it = columns.find(coord);
				if (it == columns.end()) {
					int x = p.x-origin.x, z = p.z-origin.z;
					bool local = x >= 0 && x < CHUNK_SIZE && z >= 0 && z < CHUNK_SIZE;
					if (!local && !terrain) terrain = std::make_unique<NoiseGenerator>(water.seed());
					auto c = local ? _chunk.caveColumn(x,z)
						: _caveGen.prepareColumn(p.x,p.z,int(terrain->getHeight({p.x,p.z})));
					int height = c.surfaceY;
					int bottom = height+1;
					while (bottom > 1 && _caveGen.classify(c,bottom-1) != CaveKind::Solid) --bottom;
					it = columns.emplace(coord,GeometryColumn{c,bottom}).first;
				}
				const auto& c = it->second;
				auto voxel = p.y >= c.cave.surfaceY-settings.minimumUndergroundDepth || p.y >= c.openBottom
					? CaveWaterVoxel::Protected
					: _caveGen.classify(c.cave,p.y) == CaveKind::Solid ? CaveWaterVoxel::Solid : CaveWaterVoxel::Air;
				voxels.set(p, uint8_t(voxel) + 1);
				return voxel;
			};
			for (auto p : water.generate(origin,{origin.x+CHUNK_SIZE,origin.y+CHUNK_SIZE,origin.z+CHUNK_SIZE},sample,cacheFeatures)) {
				int x=p.x-origin.x, y=p.y-origin.y, z=p.z-origin.z;
				char block = getBlock({x,y,z});
				if (block == AIR || block == STONE) setBlockLocal(x,y,z,WATER);
			}
			for (auto p : _host.getLavaGenerator().caves(origin,{origin.x+32,origin.y+32,origin.z+32},sample,water,cacheFeatures)) {
				int x=p.x-origin.x,y=p.y-origin.y,z=p.z-origin.z;
				char block=getBlock({x,y,z});
				if (block==AIR || block==STONE) setBlockLocal(x,y,z,LAVA);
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
	std::array<std::optional<CaveGenerator::Column>, 64> borderColumns;
	auto sample = [&](ivec3 p) {
		if (p.y <= 0) return OreTerrain::Other;
		const int x = p.x - origin.x, z = p.z - origin.z;
		const CaveGenerator::Column* column;
		if (x >= 0 && x < CHUNK_SIZE && z >= 0 && z < CHUNK_SIZE) {
			column = &_chunk.caveColumn(x, z);
		} else {
			// World geometry beyond this column comes from the same height
			// function as the local map. The small cache lives on this worker.
			if (!terrain) terrain.emplace(ores.seed());
			const size_t index = (uint32_t(p.x) * 73856093u ^ uint32_t(p.z) * 83492791u) % borderColumns.size();
			auto& cached = borderColumns[index];
			if (!cached || cached->x != p.x || cached->z != p.z)
				cached = _caveGen.prepareColumn(p.x, p.z, int(terrain->getHeight({p.x, p.z})));
			column = &*cached;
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
			if (_blocks[index] == STONE) _blocks[index] = vein.block;
		}
	}, sample);
}


// void SubChunk::loadBiome(int prevResolution)
// {
// 	(void)prevResolution
// ;	NoiseGenerator &noisegen = _host.getNoiseGenerator();
// 	noisegen.setNoiseData({
// 		1.0, 0.9, 0.02, 0.5, 12
// 	});

// 	const int adjustOceanHeight = OCEAN_HEIGHT - (OCEAN_HEIGHT % _resolution);

// 	for (int x = 0; x < CHUNK_SIZE ; x += _resolution)
// 	{
// 		for (int z = 0; z < CHUNK_SIZE ; z += _resolution)
// 		{
// 			double ground = (*_heightMap)[z * CHUNK_SIZE + x];
// 			ground = ground - (int(ground) % _resolution);
		
// 			if (ground <= OCEAN_HEIGHT)
// 				loadOcean(x, z, ground + 3, adjustOceanHeight);
// 			else if (ground >= MOUNT_HEIGHT + (noisegen.noise(x + _position.x * CHUNK_SIZE, z + _position.z * CHUNK_SIZE) * 15))
// 				loadMountain(x, z, ground);
// 			else if (ground)
// 				loadPlaine(x, z, ground);
// 		}
// 	}

// 	for (int x = 0; x < CHUNK_SIZE; ++x) {
// 		for (int z = 0; z < CHUNK_SIZE; ++z) {
// 			const int ground = (int)(*_heightMap)[z * CHUNK_SIZE + x];

// 			// snap to the same quantization used during terrain write
// 			const int groundSnap = ground - (ground % _resolution);

// 			// local to this subchunk
// 			const int yLocal = groundSnap - _position.y * CHUNK_SIZE;
// 			if (yLocal < 0 || yLocal >= CHUNK_SIZE) continue;

// 			// only plant on grass
// 			if (getBlock({x, yLocal, z}) != GRASS) continue;

// 			const double treeP = (*_treeMap)[z * CHUNK_SIZE + x];
// 			if (treeP <= 0.72) continue;

// 			// base just above groundSnap
// 			plantSpruce(x, yLocal + 1, z);
// 		}
// 	}
// 	_isFullyLoaded = true;
// }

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
	_heightMap = &perlinMap->heightMap;
	_biomeMap  = &perlinMap->biomeMap;
	_treeMap   = &perlinMap->treeMap;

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

