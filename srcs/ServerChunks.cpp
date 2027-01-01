#include "ServerChunks.hpp"
#include "Chunk.hpp"
#include <climits>

namespace {
int floorDiv(int a, int b) { return a / b - ((a % b != 0) && ((a < 0) != (b < 0))); }
int floorMod(int a, int b) { return a - floorDiv(a, b) * b; }
ivec2 columnOf(ivec3 p) { return {floorDiv(p.x, CHUNK_SIZE), floorDiv(p.z, CHUNK_SIZE)}; }
}

ServerChunks::ServerChunks(uint64_t seed, ThreadPool &pool, int simulationDistance, OreGenerationConfig oreConfig, Dimension dimension)
	: _pool(pool), _distance(simulationDistance), _noise(seed), _caves(seed), _water(seed), _lava(seed),
	_ores(seed, std::move(oreConfig))
{
	_noise.dimension = dimension;
	_worker = std::thread([this] { run(); });
}

ServerChunks::~ServerChunks()
{
	{
		std::lock_guard<std::mutex> lock(_mutex);
		_running = false;
	}
	_wake.notify_all();
	_worker.join();
}

void ServerChunks::setSimulationDistance(int distance)
{
	std::lock_guard<std::mutex> lock(_mutex);
	if (_distance == distance) return;
	_distance = distance;
	_wake.notify_all();
}

void ServerChunks::setCenters(const std::vector<ivec2> &centers)
{
	{
		std::lock_guard<std::mutex> lock(_mutex);
		_centers = centers;
	}
	_wake.notify_all();
}

// Portal windows keep only a bounded set of columns, independent of simulation distance.
void ServerChunks::setPreviewCenters(const std::vector<ivec2> &centers)
{
	std::lock_guard<std::mutex> lock(_mutex);
	if (_previews == centers) return;
	_previews = centers;
	_wake.notify_all();
}

bool ServerChunks::copyPreview(ivec3 corner, std::vector<uint8_t> &blocks)
{
	constexpr int side = 3 * CHUNK_SIZE;
	blocks.assign(side * side * side, AIR);
	std::lock_guard<std::mutex> lock(_mutex);
	auto column = columnOf(corner);
	for (int z = 0; z < 3; ++z)
		for (int x = 0; x < 3; ++x) {
			auto it = _columns.find(column + ivec2(x, z));
			if (it == _columns.end() || !it->second.chunk) return false;
			for (int y = 0; y < 3; ++y)
				if (auto layer = it->second.chunk->getSubChunk(corner.y / CHUNK_SIZE + y))
					layer->copyRows(blocks.data() + CHUNK_SIZE * ((y * side + z) * side + x), side);
		}
	return true;
}

bool ServerChunks::wanted(ivec2 c) const
{
	for (auto center : _previews)
		if (std::max(std::abs(c.x - center.x), std::abs(c.y - center.y)) <= 1) return true;
	for (const ivec2 &center : _centers)
		if (std::max(std::abs(c.x - center.x), std::abs(c.y - center.y)) <= _distance + 1)
			return true;
	return false;
}

bool ServerChunks::nearPlayer(ivec3 p) const
{
	const ivec2 c = columnOf(p);
	for (const ivec2 &center : _centers)
		if (std::max(std::abs(c.x - center.x), std::abs(c.y - center.y)) <= 2) return true;
	return false;
}

bool ServerChunks::generated(ivec2 c) const
{
	auto it = _columns.find(c);
	return it != _columns.end() && it->second.chunk;
}

std::optional<int> ServerChunks::surfaceY(ivec2 xz)
{
	std::lock_guard<std::mutex> lock(_mutex);
	const ivec2 c = columnOf({xz.x, 0, xz.y});
	if (!readyLocked(c)) return std::nullopt;
	const ivec2 local = xz - c * CHUNK_SIZE;
	return _columns.at(c).chunk->getTopBlock(local.x, local.y, true).height;
}

bool ServerChunks::isReady(ivec2 c)
{
	std::lock_guard<std::mutex> lock(_mutex);
	return readyLocked(c);
}

bool ServerChunks::readyLocked(ivec2 c) const
{
	for (int dz = -1; dz <= 1; ++dz)
		for (int dx = -1; dx <= 1; ++dx)
			if (!generated({c.x + dx, c.y + dz})) return false;
	return true;
}

bool ServerChunks::withGravityColumn(ivec2 column, const ColumnStep &step)
{
	std::lock_guard<std::mutex> lock(_mutex);
	if (!readyLocked(column)) return false;
	step([&](ivec3 p) { return blockAt(p); },
		[&](ivec3 p, BlockType block) { setBlockLocked(p, block); });
	return true;
}

size_t ServerChunks::generatedCount()
{
	std::lock_guard<std::mutex> lock(_mutex);
	size_t n = 0;
	for (auto &entry : _columns) n += entry.second.chunk != nullptr;
	return n;
}

void ServerChunks::write(Chunk &chunk, ivec3 p, BlockType block)
{
	const int layer = floorDiv(p.y, CHUNK_SIZE);
	if (layer < 0) return;
	if (SubChunk *sc = chunk.getOrCreateSubChunk(layer, /*generate=*/false))
		sc->setBlockLocal(floorMod(p.x, CHUNK_SIZE), floorMod(p.y, CHUNK_SIZE), floorMod(p.z, CHUNK_SIZE), block);
}

char ServerChunks::blockAt(ivec3 p)
{
	auto it = _columns.find(columnOf(p));
	if (it == _columns.end() || !it->second.chunk) return WATER_UNKNOWN;
	SubChunk *sc = it->second.chunk->getSubChunk(floorDiv(p.y, CHUNK_SIZE));
	if (!sc) return AIR;
	return sc->getBlock({floorMod(p.x, CHUNK_SIZE), floorMod(p.y, CHUNK_SIZE), floorMod(p.z, CHUNK_SIZE)});
}

std::optional<char> ServerChunks::leafBlock(ivec3 p)
{
	if (p.y < 0) return AIR;
	const char b = blockAt(p);
	if (b == WATER_UNKNOWN) return std::nullopt;
	return b;
}

BlockType ServerChunks::getBlock(ivec3 p)
{
	std::lock_guard<std::mutex> lock(_mutex);
	const char b = blockAt(p);
	return b == WATER_UNKNOWN ? AIR : b;
}

void ServerChunks::setBlock(ivec3 p, BlockType block)
{
	std::lock_guard<std::mutex> lock(_mutex);
	setBlockLocked(p, block);
}

void ServerChunks::applyEdit(Chunk &chunk, ivec3 p, BlockType block)
{
	const char previous = blockAt(p);
	write(chunk, p, block);
	if (LeafDecay::treeBlock(previous) || LeafDecay::treeBlock(block))
		_leaves.changed(p, [this](ivec3 q) { return leafBlock(q); });
}

void ServerChunks::setBlockLocked(ivec3 p, BlockType block)
{
	Column &col = _columns[columnOf(p)];
	col.edits[p] = block;
	++col.version;
	if (!col.chunk) return;
	applyEdit(*col.chunk, p, block);
	scheduleLiquid(p);
	for (auto d : WATER_SIDES) scheduleLiquid({p.x + d[0], p.y, p.z + d[2]});
	scheduleLiquid({p.x, p.y + 1, p.z});
	scheduleLiquid({p.x, p.y - 1, p.z});
}

void ServerChunks::scheduleLiquid(ivec3 p)
{
	const char b = blockAt(p);
	if (isLiquid(b)) _liquids.schedule({p.x, p.y, p.z}, isLava(b) ? settingsFor(_noise.dimension).lavaTicks : WATER_TICK_DELAY, nearPlayer(p));
}

// After generation: the liquids that may move (as ChunkLoader::waterChunkLoaded).
// Inner sources with no open side or hole below cannot; boundary cells always tick,
// as their neighbour column is not read here.
void ServerChunks::scanLiquids(ivec2 c, Chunk &chunk)
{
	std::vector<int> layers;
	chunk.getSubIndices(layers);
	for (int layer : layers) {
		SubChunk *sc = chunk.getSubChunk(layer);
		if (!sc) continue;
		for (int y = 0; y < CHUNK_SIZE; ++y)
		for (int z = 0; z < CHUNK_SIZE; ++z)
		for (int x = 0; x < CHUNK_SIZE; ++x) {
			const char b = sc->getBlock({x, y, z});
			if (!isLiquid(b)) continue;
			const ivec3 p{c.x * CHUNK_SIZE + x, layer * CHUNK_SIZE + y, c.y * CHUNK_SIZE + z};
			bool active = (!waterlogged(b) && b != (isLava(b) ? LAVA : WATER)) || x == 0 || z == 0 || x == CHUNK_SIZE - 1 || z == CHUNK_SIZE - 1;
			for (ivec3 d : {ivec3(1, 0, 0), ivec3(-1, 0, 0), ivec3(0, 0, 1), ivec3(0, 0, -1), ivec3(0, -1, 0)}) {
				if (active) break;
				const char n = blockAt(p + d);
				active = liquidNeedsTick(b, n);
			}
			if (active) _liquids.schedule({p.x, p.y, p.z}, isLava(b) ? settingsFor(_noise.dimension).lavaTicks : WATER_TICK_DELAY, nearPlayer(p));
		}
	}
	if (auto it = _liquidsWaiting.find(c); it != _liquidsWaiting.end()) {
		for (WaterPos p : it->second) scheduleLiquid({p[0], p[1], p[2]});
		_liquidsWaiting.erase(it);
	}
}

std::vector<std::pair<ivec3, BlockType>> ServerChunks::stepLiquids()
{
	std::lock_guard<std::mutex> lock(_mutex);
	std::vector<std::pair<ivec3, BlockType>> changed;
	for (WaterPos p : _liquids.advance()) {
		std::map<WaterPos, char> cache, changes;
		std::unordered_set<ivec2, ivec2_hash> missing;
		auto read = [&](WaterPos q) -> char {
			if (q[1] <= 0) return BEDROCK;
			auto found = cache.find(q);
			if (found != cache.end()) return found->second;
			const char b = blockAt({q[0], q[1], q[2]});
			if (b == WATER_UNKNOWN) missing.insert(columnOf({q[0], q[1], q[2]}));
			return cache[q] = b;
		};
		auto write = [&](WaterPos q, char b) { changes[q] = b; cache[q] = b; };
		if (isLava(read(p))) processLavaTick(read, write, p);
		else processWaterTick(read, write, p);
		if (!missing.empty()) {
			for (ivec2 c : missing) _liquidsWaiting[c].insert(p);
			continue;
		}
		for (auto [q, b] : changes) {
			setBlockLocked({q[0], q[1], q[2]}, b);
			changed.push_back({{q[0], q[1], q[2]}, b});
		}
	}
	return changed;
}

void ServerChunks::stepLeaves(std::vector<std::pair<ivec3, BlockType>> &changed)
{
	std::lock_guard<std::mutex> lock(_mutex);
	_leaves.step([this](ivec3 p) { return leafBlock(p); },
		[this](ivec3 p) { return _columns.at(columnOf(p)).edits.count(p); },
		[&](ivec3 p) { setBlockLocked(p, AIR); changed.emplace_back(p, AIR); });
}

uint32_t ServerChunks::version(ivec2 c)
{
	std::lock_guard<std::mutex> lock(_mutex);
	auto it = _columns.find(c);
	return it == _columns.end() ? 0 : it->second.version;
}

std::vector<std::pair<ivec3, BlockType>> ServerChunks::edits(ivec2 c)
{
	std::lock_guard<std::mutex> lock(_mutex);
	auto it = _columns.find(c);
	if (it == _columns.end()) return {};
	return {it->second.edits.begin(), it->second.edits.end()};
}

std::vector<ivec2> ServerChunks::editedColumns()
{
	std::lock_guard<std::mutex> lock(_mutex);
	std::vector<ivec2> out;
	for (auto &[c, col] : _columns)
		if (!col.edits.empty()) out.push_back(c);
	return out;
}

void ServerChunks::restore(ivec2 c, uint32_t version, const std::vector<std::pair<ivec3, BlockType>> &edits)
{
	std::lock_guard<std::mutex> lock(_mutex);
	Column &col = _columns[c];
	for (auto &[p, block] : edits) {
		col.edits[p] = block;
		if (col.chunk) applyEdit(*col.chunk, p, block);
	}
	col.version = std::max(col.version, version);
}

uint64_t ServerChunks::areaHash(ivec2 center, int radius)
{
	uint64_t h = 1469598103934665603ull;
	for (int cz = center.y - radius; cz <= center.y + radius; ++cz)
	for (int cx = center.x - radius; cx <= center.x + radius; ++cx)
	for (int z = 0; z < CHUNK_SIZE; ++z) for (int x = 0; x < CHUNK_SIZE; ++x) for (int y = 0; y < 320; ++y)
		h = (h ^ (uint8_t)getBlock({cx * CHUNK_SIZE + x, y, cz * CHUNK_SIZE + z})) * 1099511628211ull;
	return h;
}

void ServerChunks::spillBlock(ivec2 c, ivec3 p, BlockType block)
{
	std::lock_guard<std::mutex> lock(_mutex);
	auto [spill, fresh] = _spills[c].try_emplace(p, block);
	if (!fresh) spill->second = block = SubChunk::treeMerge(spill->second, block);
	auto it = _columns.find(c);
	if (it != _columns.end() && it->second.chunk && !it->second.edits.count(p))
		write(*it->second.chunk, p, block);
}

void ServerChunks::evict()
{
	for (auto it = _columns.begin(); it != _columns.end();) {
		if (wanted(it->first)) { ++it; continue; }
		if (it->second.chunk) {
			it->second.chunk.reset();
			_noise.removePerlinMap(it->first.x, it->first.y);
		}
		// Edits outlive the blocks (saved to disk from step 5 on).
		if (it->second.edits.empty()) it = _columns.erase(it);
		else ++it;
	}
	// Spills are needed while the column or a neighbour that wrote them is generated:
	// a regenerated column gets the trees of neighbours that stayed loaded.
	for (auto it = _spills.begin(); it != _spills.end();) {
		bool keep = false;
		for (int dz = -1; dz <= 1 && !keep; ++dz)
			for (int dx = -1; dx <= 1 && !keep; ++dx)
				keep = generated({it->first.x + dx, it->first.y + dz});
		if (keep) ++it;
		else it = _spills.erase(it);
	}
	// A waiting liquid whose own column is gone is found again by the scan when it
	// comes back; one still generated keeps waiting for the column it reads.
	for (auto it = _liquidsWaiting.begin(); it != _liquidsWaiting.end();) {
		auto &waiting = it->second;
		for (auto p = waiting.begin(); p != waiting.end();)
			p = generated(columnOf({(*p)[0], (*p)[1], (*p)[2]})) ? std::next(p) : waiting.erase(p);
		if (waiting.empty()) it = _liquidsWaiting.erase(it);
		else ++it;
	}
}

// shortcut: one column at a time (its layers run in parallel on the pool);
// add workers with an in-progress set if 32 players outrun it.
void ServerChunks::run()
{
	std::unique_lock<std::mutex> lock(_mutex);
	while (_running) {
		evict();
		// Nearest missing column to any center, ring by ring.
		bool found = false;
		ivec2 next{};
		for (int r = 0; r <= _distance + 1 && !found; ++r)
			for (const ivec2 &center : _centers) {
				for (int dz = -r; dz <= r && !found; ++dz)
					for (int dx = -r; dx <= r && !found; ++dx) {
						if (std::max(std::abs(dx), std::abs(dz)) != r) continue;
						ivec2 c{center.x + dx, center.y + dz};
						if (!generated(c)) { next = c; found = true; }
					}
				if (found) break;
			}
		if (!found) {
			for (auto center : _previews) {
				for (int z = -1; z <= 1 && !found; ++z)
					for (int x = -1; x <= 1 && !found; ++x) {
						next = center + ivec2(x,z);
						found = !generated(next);
					}
				if (found) break;
			}
		}
		if (!found) {
			_wake.wait(lock);
			continue;
		}
		auto chunk = std::make_unique<Chunk>(next, _noise.getPerlinMap(next, 1), _caves, *this, _pool, 1);
		lock.unlock();
		chunk->loadBlocks(); // its spills (into itself too) land in _spills
		lock.lock();
		if (!_running) break;
		Column &col = _columns[next];
		if (auto it = _spills.find(next); it != _spills.end())
			for (auto &[p, block] : it->second) write(*chunk, p, block);
		col.chunk = std::move(chunk);
		_leaves.loaded(next);
		// Replay through the same invalidation path. A save can contain a
		// broken trunk whose canopy had not finished decaying at shutdown.
		for (auto &[p, block] : col.edits) applyEdit(*col.chunk, p, block);
		scanLiquids(next, *col.chunk);
	}
}
