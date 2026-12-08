#include "ServerChunks.hpp"
#include "Chunk.hpp"
#include <climits>

namespace {
int floorDiv(int a, int b) { return a / b - ((a % b != 0) && ((a < 0) != (b < 0))); }
int floorMod(int a, int b) { return a - floorDiv(a, b) * b; }
ivec2 columnOf(ivec3 p) { return {floorDiv(p.x, CHUNK_SIZE), floorDiv(p.z, CHUNK_SIZE)}; }
}

ServerChunks::ServerChunks(uint64_t seed, ThreadPool &pool, int simulationDistance)
	: _pool(pool), _distance(simulationDistance), _noise(seed), _caves(seed), _water(seed), _lava(seed)
{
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

void ServerChunks::setCenters(const std::vector<ivec2> &centers)
{
	{
		std::lock_guard<std::mutex> lock(_mutex);
		_centers = centers;
	}
	_wake.notify_all();
}

bool ServerChunks::wanted(ivec2 c) const
{
	for (const ivec2 &center : _centers)
		if (std::max(std::abs(c.x - center.x), std::abs(c.y - center.y)) <= _distance + 1)
			return true;
	return false;
}

bool ServerChunks::generated(ivec2 c) const
{
	auto it = _columns.find(c);
	return it != _columns.end() && it->second.chunk;
}

bool ServerChunks::isReady(ivec2 c)
{
	std::lock_guard<std::mutex> lock(_mutex);
	for (int dz = -1; dz <= 1; ++dz)
		for (int dx = -1; dx <= 1; ++dx)
			if (!generated({c.x + dx, c.y + dz})) return false;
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

BlockType ServerChunks::getBlock(ivec3 p)
{
	std::lock_guard<std::mutex> lock(_mutex);
	auto it = _columns.find(columnOf(p));
	if (it == _columns.end() || !it->second.chunk) return AIR;
	SubChunk *sc = it->second.chunk->getSubChunk(floorDiv(p.y, CHUNK_SIZE));
	if (!sc) return AIR;
	return BlockType(sc->getBlock({floorMod(p.x, CHUNK_SIZE), floorMod(p.y, CHUNK_SIZE), floorMod(p.z, CHUNK_SIZE)}));
}

void ServerChunks::setBlock(ivec3 p, BlockType block)
{
	std::lock_guard<std::mutex> lock(_mutex);
	Column &col = _columns[columnOf(p)];
	col.edits[p] = block;
	++col.version;
	if (col.chunk) write(*col.chunk, p, block);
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
	_spills[c][p] = block;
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
		for (auto &[p, block] : col.edits) write(*chunk, p, block);
		col.chunk = std::move(chunk);
	}
}
