#include "CaveGenerator.hpp"
#include <array>
#include <atomic>

namespace {
float smooth(float low, float high, float value) {
	float t = std::clamp((value - low) / (high - low), 0.0f, 1.0f);
	return t * t * (3 - 2 * t);
}
uint64_t mix(uint64_t v) {
	v += 0x9e3779b97f4a7c15ULL;
	v = (v ^ (v >> 30)) * 0xbf58476d1ce4e5b9ULL;
	v = (v ^ (v >> 27)) * 0x94d049bb133111ebULL;
	return v ^ (v >> 31);
}
}

CaveGenerator::CaveGenerator(uint64_t seed, CaveGenerationSettings settings)
	: m_settings(settings) {
	static std::atomic<uint64_t> nextId{1};
	m_cacheId = nextId.fetch_add(1, std::memory_order_relaxed);
	m_settings.noiseSampleStep = settings.noiseSampleStep >= 4 ? 4
		: settings.noiseSampleStep >= 2 ? 2 : 1;
	const auto& s = m_settings;
	m_boundary.resize(size_t(std::max(s.maxY, 0)) + 1);
	for (int y = 0; y < int(m_boundary.size()); ++y)
		m_boundary[y] = smooth(s.minY, s.minY + s.bottomProtectionHeight, y) *
			(1 - smooth(s.maxY - s.topProtectionHeight, s.maxY, y));
	// Both curves are flat past their high end, so the last entry serves every deeper voxel.
	m_depthCurves.resize(size_t(std::ceil(std::max({s.surfaceProtectionDepth, s.deepCaveDepth, 2.0f}))) + 1);
	for (int d = 0; d < int(m_depthCurves.size()); ++d)
		m_depthCurves[d] = {smooth(2, s.surfaceProtectionDepth, d), smooth(s.surfaceProtectionDepth, s.deepCaveDepth, d)};
	m_noise.reserve(FieldCount);
	for (unsigned int i = 0; i < FieldCount; ++i)
		m_noise.emplace_back(static_cast<unsigned int>(mix(seed + i)));
}

float CaveGenerator::interpolatedSample(Field field, float x, float y, float z, float xzScale, float yScale) const {
	const int step = m_settings.noiseSampleStep;
	const int slot = latticeSlot(field);
	if (slot < 0) return rawSample(field, x, y, z, xzScale, yScale);
	// Settings normalize to powers of two; avoid runtime float/integer divides
	// in the per-voxel path.
	const float inverseStep = step == 4 ? 0.25f : 0.5f;
	const int cy = int(std::floor(y*inverseStep));
	struct Segment {
		uint64_t owner = 0;
		float x = 0, z = 0, low = 0, high = 0;
		int y = 0;
	};
	static thread_local std::array<Segment,LATTICE_FIELDS> segments;
	auto& segment = segments[slot];
	if (segment.owner == m_cacheId && segment.x == x && segment.z == z && segment.y == cy)
		return segment.low + (y-float(cy)*step)*inverseStep*(segment.high-segment.low);
	// Share lattice vertices inside 32-block tiles. Neighboring cells reuse
	// their corners; caching eight independently evaluated corners per cell
	// can cost more noise calls than exact sampling, especially at step 2.
	struct Tile {
		uint64_t owner = 0;
		int x = 0, y = 0, z = 0;
		std::vector<float> values;
		std::vector<uint64_t> valid;
	};
	struct Cache {
		std::array<Tile,8> tiles;
		size_t last = 0, next = 0;
	};
	static thread_local Cache& cache = *new Cache; // never freed: see TLS_NO_DTOR in Core.hpp
	const int cells = step == 4 ? 8 : 16, side = cells+1;
	const size_t nodes = size_t(side)*side*side, words = (nodes+63)/64;
	int cx = int(std::floor(x*inverseStep)), cz = int(std::floor(z*inverseStep));
	int tileX = int(std::floor(x/32.0f)), tileY = int(std::floor(y/32.0f)), tileZ = int(std::floor(z/32.0f));
	auto matches = [&](const Tile& t) {
		return t.owner == m_cacheId && t.x == tileX && t.y == tileY && t.z == tileZ;
	};
	if (!matches(cache.tiles[cache.last])) {
		size_t found = 0;
		while (found < cache.tiles.size() && !matches(cache.tiles[found])) ++found;
		if (found == cache.tiles.size()) {
			found = cache.next;
			cache.next = (cache.next+1)%cache.tiles.size();
			auto& t = cache.tiles[found];
			t.owner = m_cacheId; t.x = tileX; t.y = tileY; t.z = tileZ;
			t.values.resize(LATTICE_FIELDS*nodes);
			t.valid.assign(LATTICE_FIELDS*words,0);
		}
		cache.last = found;
	}
	auto& tile = cache.tiles[cache.last];
	const int lx = cx-tileX*cells, ly = cy-tileY*cells, lz = cz-tileZ*cells;
	auto lerp = [](float a, float b, float t) { return a + t*(b-a); };
	float tx = (x-float(cx)*step)*inverseStep, tz = (z-float(cz)*step)*inverseStep;
	auto slice = [&](int dy) {
		auto vertex = [&](int dx, int dz) {
			size_t node = size_t(lx+dx) + size_t(side)*(size_t(ly+dy) + size_t(side)*(lz+dz));
			auto& bits = tile.valid[slot*words+node/64];
			uint64_t bit = uint64_t(1) << (node%64);
			auto& value = tile.values[slot*nodes+node];
			if (!(bits & bit)) {
				value = rawSample(field,float(cx)*step+dx*step,float(cy)*step+dy*step,
					float(cz)*step+dz*step,xzScale,yScale);
				bits |= bit;
			}
			return value;
		};
		float near = lerp(vertex(0,0),vertex(1,0),tx);
		float far = lerp(vertex(0,1),vertex(1,1),tx);
		return lerp(near,far,tz);
	};
	bool sameColumn = segment.owner == m_cacheId && segment.x == x && segment.z == z;
	// Adjacent vertical segments share a whole interpolated endpoint too.
	float low = sameColumn && segment.y+1 == cy ? segment.high : slice(0);
	float high = sameColumn && segment.y-1 == cy ? segment.low : slice(1);
	// Interpolate signed fields before thresholding, never a stone/air decision.
	segment = {m_cacheId,x,z,low,high,cy};
	return lerp(low,high,(y-float(cy)*step)*inverseStep);
}

CaveGenerator::Column CaveGenerator::prepareColumn(int x, int z, int surfaceY) const {
	const auto& s = m_settings;
	auto exact = [this](Field f, float x, float y, float z, float a, float b) { return sample(f, x, y, z, a, b); };
	float entrance = surfaceY >= s.entranceMinSurfaceY
		? smooth(s.entranceThreshold, s.entranceThreshold + s.entranceRegionFade,
			sample(Entrance, x, 0, z, s.entranceScale, 0)) : 0;
	float pillar = tunnelDistance(exact, PillarA, PillarB, x, 0, z, s.pillarScale, 0);
	return {x, z, surfaceY, entrance, pillar};
}

template <class Sample>
float CaveGenerator::tunnelDistance(Sample& sample, Field a, Field b, float x, float y, float z,
	float xzScale, float yScale) const {
	// Each zero set is a surface. Two independent surfaces intersect along
	// winding curves; thickening their intersection produces tubes, not blobs.
	return std::max(std::abs(sample(a, x, y, z, xzScale, yScale)),
		std::abs(sample(b, x, y, z, xzScale, yScale)));
}

template <class Sample>
bool CaveGenerator::isCheese(Sample& sample, const Column& column, float x, float y, float z,
	float protection, float depth) const {
	const auto& s = m_settings;
	float base = sample(Cheese, x, y, z, s.cheeseScaleXZ, s.cheeseScaleY);
	// Each gradient uses two offsets of magnitude <=1, and interpolation
	// is convex. Use the conservative bound 2, including custom frequencies.
	float minimumThreshold = s.cheeseThreshold - 2*std::abs(s.cheeseThresholdVariation)
		- s.cheeseDepthBonus * depth + (1 - protection);
	if (base + s.cheeseDetailStrength <= minimumThreshold) return false;
	float threshold = s.cheeseThreshold + s.cheeseThresholdVariation *
		sample(Region, x, y, z, s.cheeseRegionScale, s.cheeseRegionScale)
		- s.cheeseDepthBonus * depth + (1 - protection);
	if (base + s.cheeseDetailStrength <= threshold) return false;
	float field = base + s.cheeseDetailStrength *
		sample(Detail, x, y, z, s.cheeseDetailScale, s.cheeseDetailScale);
	if (field <= threshold) return false;
	// Two 2D zero sets leave scattered columns, rather than long stone walls.
	// Slowly changing radius and the chamber boundary blend them into the rock.
	float radius = s.pillarThickness + s.pillarVariation *
		sample(PillarY, x, y, z, s.pillarScale, s.pillarYScale);
	return column.pillar >= radius;
}

CaveKind CaveGenerator::classify(const Column& column, int y) const {
	return classifyWith(column, y, [this](Field f, float x, float y, float z, float a, float b) {
		return sample(f, x, y, z, a, b);
	});
}

template <class Sample>
CaveKind CaveGenerator::classifyWith(const Column& column, int y, Sample&& sample) const {
	const auto& s = m_settings;
	if (y <= s.minY || y >= s.maxY || y > column.surfaceY) return CaveKind::Solid;
	float depth = column.surfaceY - y;
	float boundary = smooth(s.minY, s.minY + s.bottomProtectionHeight, y) *
		(1 - smooth(s.maxY - s.topProtectionHeight, s.maxY, y));
	float surface = smooth(2, s.surfaceProtectionDepth, depth);
	bool entrance = column.entrance > 0 && depth < s.entranceMaxDepth;
	if (surface == 0 && !entrance) return CaveKind::Solid;
	float x = column.x, wy = y, z = column.z;
	if (s.warpStrength != 0) {
		x += s.warpStrength * sample(WarpX, column.x, y, column.z, s.warpScale, s.warpScale);
		wy += s.warpStrength * sample(WarpY, column.x, y, column.z, s.warpScale, s.warpScale);
		z += s.warpStrength * sample(WarpZ, column.x, y, column.z, s.warpScale, s.warpScale);
	}
	float deep = smooth(s.surfaceProtectionDepth, s.deepCaveDepth, depth);
	float protection = surface * boundary;
	// Entrances reuse the backbone's curves so their lower ends overlap real
	// tunnels. The regional gate fades away as ordinary surface protection lifts.
	float entranceLimit = entrance ? s.entranceThickness * column.entrance * boundary *
		(1 - smooth(s.surfaceProtectionDepth, s.entranceMaxDepth, depth)) : 0;
	float maximumWidth = s.spaghettiThickness + s.spaghettiDepthBonus * deep + 2*std::abs(s.spaghettiThicknessVariation);
	float spaghettiLimit = (maximumWidth + s.spaghettiRoughnessStrength) * protection;
	// distance = max(|A|, |B|) only passes tests below these limits: when |A| alone
	// fails them all, B cannot change the result, so it is not sampled.
	float limit = std::max(entranceLimit, spaghettiLimit);
	// Cave mouths stay exact: the lattice would move them on the visible surface.
	auto tunnel = [&](Field f) {
		return std::abs(entrance ? rawSample(f, x, wy, z, s.spaghettiScaleXZ, s.spaghettiScaleY)
			: sample(f, x, wy, z, s.spaghettiScaleXZ, s.spaghettiScaleY));
	};
	float a = limit > 0 ? tunnel(SpaghettiA) : limit;
	if (a < limit) {
		float distance = std::max(a, tunnel(SpaghettiB));
		if (distance < entranceLimit) return CaveKind::Entrance;
		if (distance < spaghettiLimit) {
			float width = s.spaghettiThickness + s.spaghettiDepthBonus * deep +
				s.spaghettiThicknessVariation * sample(Thickness, x, wy, z, s.thicknessScale, s.thicknessScale);
			if (distance < (width + s.spaghettiRoughnessStrength) * protection) {
				float roughness = sample(Roughness, x, wy, z, s.spaghettiRoughnessScale, s.spaghettiRoughnessScale);
				if (distance < (width - roughness * s.spaghettiRoughnessStrength) * protection)
					return CaveKind::Spaghetti;
			}
		}
	}
	if (protection == 0) return CaveKind::Solid;
	if (isCheese(sample, column, x, wy, z, protection, deep)) return CaveKind::Cheese;
	float mask = smooth(s.noodleRegionThreshold, s.noodleRegionThreshold + s.noodleRegionFade,
		sample(NoodleRegion, x, wy, z, s.noodleRegionScale, s.noodleRegionScale));
	if (mask <= 0) return CaveKind::Solid;
	// Same as tunnelDistance < width, but B is skipped when |A| alone fails.
	const float noodleWidth = s.noodleThickness * mask * protection;
	if (std::abs(sample(NoodleA, x, wy, z, s.noodleScaleXZ, s.noodleScaleY)) < noodleWidth
		&& std::abs(sample(NoodleB, x, wy, z, s.noodleScaleXZ, s.noodleScaleY)) < noodleWidth) return CaveKind::Noodle;
	return CaveKind::Solid;
}

void CaveGenerator::classifyBlock(int ox, int oy, int oz, const Column* columns, int size, CaveKind* out) const {
	const auto& s = m_settings;
	const int step = s.noiseSampleStep;
	int top = oy - 1;
	for (int i = 0; i < size*size; ++i) top = std::max(top, columns[i].surfaceY);
	const int lastY = std::min(oy + size - 1, std::min(top, s.maxY));
	if (step == 1 || s.warpStrength != 0 || ox % step || oy % step || oz % step) {
		for (int i = 0; i < size*size; ++i) for (int y = 0; y < size; ++y)
			out[size_t(i)*size + y] = oy + y <= lastY ? classify(columns[i], oy + y) : CaveKind::Solid;
		return;
	}
	// Same arithmetic as interpolatedSample, so both paths agree bit for bit:
	// nodes on world multiples of step, bilinear in x then z per node row, then linear in y.
	const float inverseStep = step == 4 ? 0.25f : 0.5f;
	const int nodes = size/step + 1;
	const int rows = lastY < oy ? 0 : (lastY - oy)/step + 2;
	auto lerp = [](float a, float b, float t) { return a + t*(b-a); };
	// Never freed: see TLS_NO_DTOR in Core.hpp.
	static thread_local auto& nodeValues = *new std::array<std::vector<float>,LATTICE_FIELDS>;
	static thread_local auto& columnRows = *new std::array<std::vector<float>,LATTICE_FIELDS>;
	bool nodesReady[LATTICE_FIELDS] = {}, rowsReady[LATTICE_FIELDS] = {};
	auto nodesOf = [&](int slot, Field field, float xzScale, float yScale) -> const float* {
		std::vector<float>& values = nodeValues[slot];
		if (nodesReady[slot]) return values.data();
		nodesReady[slot] = true;
		values.resize(size_t(nodes)*nodes*rows);
		for (int j = 0; j < rows; ++j) for (int k = 0; k < nodes; ++k) for (int i = 0; i < nodes; ++i)
			values[(size_t(j)*nodes + k)*nodes + i] = rawSample(field, float(ox + i*step),
				float(oy + j*step), float(oz + k*step), xzScale, yScale);
		return values.data();
	};
	auto rowsOf = [&](int slot, Field field, float xzScale, float yScale) -> const float* {
		std::vector<float>& rowValues = columnRows[slot];
		if (rowsReady[slot]) return rowValues.data();
		rowsReady[slot] = true;
		const float* nodeData = nodesOf(slot, field, xzScale, yScale);
		rowValues.resize(size_t(size)*size*rows);
		for (int lz = 0; lz < size; ++lz) for (int lx = 0; lx < size; ++lx) {
			float x = float(ox + lx), z = float(oz + lz);
			int cx = int(std::floor(x*inverseStep)), cz = int(std::floor(z*inverseStep));
			float tx = (x-float(cx)*step)*inverseStep, tz = (z-float(cz)*step)*inverseStep;
			int i = cx - ox/step, k = cz - oz/step;
			for (int j = 0; j < rows; ++j) {
				const float* n = &nodeData[(size_t(j)*nodes + k)*nodes + i];
				float near = lerp(n[0], n[1], tx);
				float far = lerp(n[nodes], n[nodes + 1], tx);
				rowValues[(size_t(lz)*size + lx)*rows + j] = lerp(near, far, tz);
			}
		}
		return rowValues.data();
	};
	// Interpolation stays within a cell's 8 corner values, so a cell's corners can rule
	// out cave kinds for any depth and protection: those samples are then skipped.
	enum : uint8_t { NoTunnel = 1, NoCheese = 2, NoNoodle = 4, AllSolid = 7 };
	const int cellsXZ = size/step, cellsY = std::max(rows - 1, 0);
	static thread_local auto& cellFlags = *new std::vector<uint8_t>; // never freed: see TLS_NO_DTOR in Core.hpp
	cellFlags.assign(size_t(cellsXZ)*cellsXZ*cellsY, 0);
	if (cellsY > 0) {
		constexpr float margin = 1e-4f; // Float rounding can step an interpolated value past a corner.
		const float* tunnelA = nodesOf(latticeSlot(SpaghettiA), SpaghettiA, s.spaghettiScaleXZ, s.spaghettiScaleY);
		const float* tunnelB = nodesOf(latticeSlot(SpaghettiB), SpaghettiB, s.spaghettiScaleXZ, s.spaghettiScaleY);
		const float* cheese = nodesOf(latticeSlot(Cheese), Cheese, s.cheeseScaleXZ, s.cheeseScaleY);
		const float* region = nodesOf(latticeSlot(Region), Region, s.cheeseRegionScale, s.cheeseRegionScale);
		const float* noodleRegion = nodesOf(latticeSlot(NoodleRegion), NoodleRegion, s.noodleRegionScale, s.noodleRegionScale);
		const float tunnelLimit = s.spaghettiThickness + std::max(0.0f, s.spaghettiDepthBonus)
			+ 2*std::abs(s.spaghettiThicknessVariation) + s.spaghettiRoughnessStrength;
		struct Range { float low = 1e9f, high = -1e9f; void add(float v) { low = std::min(low, v); high = std::max(high, v); } };
		auto distance = [](Range r) { return r.low > 0 ? r.low : r.high < 0 ? -r.high : 0.0f; };
		for (int ck = 0; ck < cellsXZ; ++ck) for (int ci = 0; ci < cellsXZ; ++ci) {
			bool entrance = false; // Mouths sample exact noise, not the lattice.
			for (int dz = 0; dz < step && !entrance; ++dz) for (int dx = 0; dx < step; ++dx)
				entrance |= columns[size_t(ck*step + dz)*size + ci*step + dx].entrance > 0;
			if (entrance) continue;
			for (int cj = 0; cj < cellsY; ++cj) {
				Range a, b, c, r, nr;
				for (int corner = 0; corner < 8; ++corner) {
					size_t n = (size_t(cj + (corner >> 2))*nodes + ck + ((corner >> 1) & 1))*nodes + ci + (corner & 1);
					a.add(tunnelA[n]); b.add(tunnelB[n]); c.add(cheese[n]); r.add(region[n]); nr.add(noodleRegion[n]);
				}
				// isCheese's first two tests with every Detail, depth and protection at their most cave-friendly.
				float cheeseLimit = s.cheeseThreshold + std::min(s.cheeseThresholdVariation*r.low,
					s.cheeseThresholdVariation*r.high) - std::max(0.0f, s.cheeseDepthBonus) - s.cheeseDetailStrength;
				cellFlags[(size_t(cj)*cellsXZ + ck)*cellsXZ + ci] =
					(std::max(distance(a), distance(b)) >= tunnelLimit + margin ? NoTunnel : 0)
					| (c.high + margin <= cheeseLimit ? NoCheese : 0)
					| (nr.high + margin <= s.noodleRegionThreshold ? NoNoodle : 0);
			}
		}
	}
	// Per-layer and per-column constants, then a cheap pass that settles most voxels as
	// solid with classifyWith's own first tests; any voxel that might be a cave takes the full path.
	std::vector<int> cellJ(size); std::vector<float> cellT(size);
	for (int ly = 0; ly < size; ++ly) {
		const int cy = int(std::floor(float(oy + ly)*inverseStep));
		cellJ[ly] = cy - oy/step;
		cellT[ly] = (float(oy + ly)-float(cy)*step)*inverseStep;
	}
	const float* tunnelRows = rowsOf(latticeSlot(SpaghettiA), SpaghettiA, s.spaghettiScaleXZ, s.spaghettiScaleY);
	const float* cheeseRows = rowsOf(latticeSlot(Cheese), Cheese, s.cheeseScaleXZ, s.cheeseScaleY);
	const float* regionRows = rowsOf(latticeSlot(Region), Region, s.cheeseRegionScale, s.cheeseRegionScale);
	const float* noodleRows = rowsOf(latticeSlot(NoodleRegion), NoodleRegion, s.noodleRegionScale, s.noodleRegionScale);
	const int lastTable = int(m_depthCurves.size()) - 1;
	for (int i = 0; i < size*size; ++i) {
		const Column& column = columns[i];
		const uint8_t* columnFlags = &cellFlags[(size_t(i/size)/step)*cellsXZ + (i%size)/step];
		const size_t layerStride = size_t(cellsXZ)*cellsXZ;
		CaveKind* columnOut = out + size_t(i)*size;
		for (int ly = 0; ly < size; ++ly) {
			const int y = oy + ly, depth = column.surfaceY - y;
			if (y > lastY || y <= s.minY || y >= s.maxY || depth < 0) { columnOut[ly] = CaveKind::Solid; continue; }
			const int j = cellJ[ly];
			const float ty = cellT[ly];
			const uint8_t flags = columnFlags[j*layerStride];
			if (flags == AllSolid) { columnOut[ly] = CaveKind::Solid; continue; }
			if (y >= 0 && !(column.entrance > 0 && depth < s.entranceMaxDepth)) {
				const DepthCurves& curve = m_depthCurves[std::min(depth, lastTable)];
				if (curve.surface == 0) { columnOut[ly] = CaveKind::Solid; continue; }
				const float protection = curve.surface * m_boundary[y];
				float maximumWidth = s.spaghettiThickness + s.spaghettiDepthBonus * curve.deep + 2*std::abs(s.spaghettiThicknessVariation);
				float limit = std::max(0.0f, (maximumWidth + s.spaghettiRoughnessStrength) * protection);
				const size_t row = size_t(i)*rows + j;
				bool maybeCave = !(flags & NoTunnel) && limit > 0
					&& std::abs(lerp(tunnelRows[row], tunnelRows[row + 1], ty)) < limit;
				if (!maybeCave && protection == 0) { columnOut[ly] = CaveKind::Solid; continue; }
				float minimumThreshold = s.cheeseThreshold - 2*std::abs(s.cheeseThresholdVariation)
					- s.cheeseDepthBonus * curve.deep + (1 - protection);
				if (!maybeCave && !(flags & NoCheese)) {
					float cheese = lerp(cheeseRows[row], cheeseRows[row + 1], ty) + s.cheeseDetailStrength;
					maybeCave = cheese > minimumThreshold && cheese > s.cheeseThreshold + s.cheeseThresholdVariation *
						lerp(regionRows[row], regionRows[row + 1], ty) - s.cheeseDepthBonus * curve.deep + (1 - protection);
				}
				maybeCave = maybeCave || (!(flags & NoNoodle)
					&& lerp(noodleRows[row], noodleRows[row + 1], ty) > s.noodleRegionThreshold);
				if (!maybeCave) { columnOut[ly] = CaveKind::Solid; continue; }
			}
			columnOut[ly] = classifyWith(column, y,
				[&](Field f, float x, float fy, float z, float xzScale, float yScale) {
					// A ruled-out kind gets a value that fails its first test, as the real one would.
					if ((flags & NoTunnel) && f == SpaghettiA) return 1e9f;
					if ((flags & NoCheese) && f == Cheese) return -1e9f;
					if ((flags & NoNoodle) && f == NoodleRegion) return -1e9f;
					const int slot = latticeSlot(f);
					if (slot < 0) return rawSample(f, x, fy, z, xzScale, yScale);
					const float* row = rowsOf(slot, f, xzScale, yScale) + size_t(i)*rows + j;
					return lerp(row[0], row[1], ty);
				});
		}
	}
}
