#include "FallingBlocks.hpp"
#include "Placement.hpp"

namespace {
constexpr int CHECK_DELAY = 2;
constexpr double ACCELERATION = 0.04, DRAG = 0.98;
bool passable(BlockType b) { return b == AIR || isLiquid(b) || isFlower(b); }

ivec2 columnOf(ivec3 p) {
	auto div = [](int v) { return v / CHUNK_SIZE - (v % CHUNK_SIZE < 0); };
	return {div(p.x), div(p.z)};
}
}

bool BlockGravity::occupies(ivec3 cell) const
{
	auto it = _columns.find(columnOf(cell));
	if (it == _columns.end()) return false;
	for (const FallingBlock &b : it->second.blocks)
		if (placement::fallingBlockOccupies(cell, b.x, b.y, b.z)) return true;
	return false;
}

void BlockGravity::notify(ivec3 pos, uint64_t tick)
{
	static constexpr ivec3 offsets[] = {{0,0,0}, {1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0,0,1}, {0,0,-1}};
	for (ivec3 d : offsets) {
		const ivec3 p = pos + d;
		if (p.y > 0) _columns[columnOf(p)].checks[tick + CHECK_DELAY].insert(p);
	}
}

void BlockGravity::detach(Column &work, const ServerWorld::ReadCell &read, const ServerWorld::WriteCell &edit)
{
	Cells due;
	due.swap(work.ready);
	// Observe support before any removal in this tick. Neighbours of a removed
	// block get their own two-tick delay even when a batch updates the stack.
	std::vector<FallingBlock> spawn;
	for (ivec3 p : due) {
		const BlockType type = read(p);
		if (!affectedByGravity(type) && type != WATER_UNKNOWN) continue;
		const BlockType below = read(p - ivec3(0,1,0));
		if (type == WATER_UNKNOWN || below == WATER_UNKNOWN)
			work.ready.insert(p); // streamed column with a layer still generating
		else if (passable(below))
			spawn.push_back({p.x, p.z, double(p.y), 0.0, type});
	}
	for (const FallingBlock &b : spawn) {
		const ivec3 p{b.x, int(b.y), b.z};
		edit(p, AIR);
		ivec3 above = p + ivec3(0,1,0);
		while (read(above) == CACTUS) { edit(above, AIR); ++above.y; }
		if (isFlower(read(above)) && !isTorch(read(above)) && !oceanDecoration(read(above)) && !isVine(read(above))) edit(above, AIR);
		work.blocks.push_back(b);
	}
}

// Returns true when the entity lands or falls out of the world. The read and edit
// callbacks share a column lock, so the support cannot disappear between them.
bool BlockGravity::advance(FallingBlock &b, const ServerWorld::ReadCell &read, const ServerWorld::WriteCell &edit)
{
	const double velocity = b.velocity - ACCELERATION;
	const double next = b.y + velocity;
	// Sweep all voxel tops crossed by the bottom face, including one-block shelves.
	for (int y = int(std::ceil(b.y)) - 1; y >= 0 && double(y) + 1 >= next; --y) {
		const BlockType hit = read({b.x, y, b.z});
		if (hit == WATER_UNKNOWN) return false;
		if (passable(hit)) continue;
		// Another world update can fill the cell during descent.
		if (double(y) + 1 > b.y) return true;
		const ivec3 landing{b.x, y + 1, b.z};
		const BlockType target = read(landing);
		if (target == WATER_UNKNOWN) return false;
		// Send the last (clipped) segment to the renderer. At the end of that
		// tick, recheck both cells before replacing the entity with its voxel.
		if (!passable(target)) return true;
		if (b.y > landing.y) {
			b.y = landing.y;
			b.velocity = 0;
			return false;
		}
		edit(landing, b.type);
		return true;
	}
	if (next < 0) return true;
	b.y = next;
	b.velocity = velocity * DRAG;
	return false;
}

std::vector<BlockGravity::Change> BlockGravity::step(ServerWorld &world, uint64_t tick, Snapshot &snapshot)
{
	std::vector<Change> changes;
	snapshot.clear();
	for (auto it = _columns.begin(); it != _columns.end();) {
		auto &[column, work] = *it;
		while (!work.checks.empty() && work.checks.begin()->first <= tick) {
			work.ready.merge(work.checks.begin()->second);
			work.checks.erase(work.checks.begin());
		}
		if (!work.blocks.empty() || !work.ready.empty()) {
			world.withGravityColumn(column, [&](const auto &read, const auto &write) {
				ServerWorld::WriteCell edit = [&](ivec3 p, BlockType type) {
					write(p, type);
					changes.emplace_back(p, type);
				};
				detach(work, read, edit);
				auto end = std::remove_if(work.blocks.begin(), work.blocks.end(), [&](FallingBlock &b) {
					const float previous = float(b.y);
					if (advance(b, read, edit)) return true;
					snapshot[column].push_back({b.x, b.z, previous, float(b.y), uint8_t(b.type)});
					return false;
				});
				work.blocks.erase(end, work.blocks.end());
			});
		}
		if (work.blocks.empty() && work.checks.empty() && work.ready.empty()) it = _columns.erase(it);
		else ++it;
	}
	return changes;
}

// Persist only scheduled checks and entities. Loading terrain alone never wakes sand.
void BlockGravity::save(std::ostream &out, uint64_t tick) const
{
	out << std::setprecision(std::numeric_limits<double>::max_digits10);
	for (const auto &entry : _columns) {
		for (ivec3 p : entry.second.ready)
			out << "Q " << p.x << ' ' << p.y << ' ' << p.z << " 0\n";
		for (const auto &[due, cells] : entry.second.checks)
			for (ivec3 p : cells)
				out << "Q " << p.x << ' ' << p.y << ' ' << p.z << ' ' << (due > tick ? due - tick : 0) << '\n';
		for (const FallingBlock &b : entry.second.blocks)
			out << "F " << b.x << ' ' << b.z << ' ' << b.y << ' ' << b.velocity << ' ' << int(b.type) << '\n';
	}
}

void BlockGravity::load(std::istream &in)
{
	char tag;
	while (in >> tag) {
		if (tag == 'Q') {
			ivec3 p;
			unsigned delay;
			if (!(in >> p.x >> p.y >> p.z >> delay)) break;
			if (p.y > 0) _columns[columnOf(p)].checks[std::min(delay, unsigned(CHECK_DELAY))].insert(p);
		} else if (tag == 'F') {
			FallingBlock b{};
			int type;
			if (!(in >> b.x >> b.z >> b.y >> b.velocity >> type)) break;
			b.type = BlockType(type);
			if (affectedByGravity(b.type) && b.y >= 0 && b.y < INT32_MAX && b.velocity <= 0 && b.velocity >= -2)
				_columns[columnOf({b.x, 0, b.z})].blocks.push_back(b);
		} else break;
	}
}
