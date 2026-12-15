#pragma once

#include "ServerWorld.hpp"
#include "Protocol.hpp"
#include <unordered_map>

// Owned by the server tick thread. Only edited neighbourhoods enter the queue.
// Stored coordinates survive eviction; no references into a chunk escape a step.
class BlockGravity {
public:
	using Change = std::pair<ivec3, BlockType>;
	using Snapshot = std::unordered_map<ivec2, std::vector<net::FallingBlocks::Instance>, ivec2_hash>;

	bool occupies(ivec3 cell) const;
	void notify(ivec3 pos, uint64_t tick);
	std::vector<Change> step(ServerWorld &world, uint64_t tick, Snapshot &snapshot);
	void save(std::ostream &out, uint64_t tick) const;
	void load(std::istream &in);

private:
	struct FallingBlock {
		int x, z;
		double y, velocity; // bottom face in blocks, velocity in blocks per game tick
		BlockType type;
	};
	using Cells = std::unordered_set<ivec3, ivec3_hash>;
	struct Column {
		std::map<uint64_t, Cells> checks;
		Cells ready; // due cells deduplicated even while the column is unloaded
		std::vector<FallingBlock> blocks;
	};
	std::unordered_map<ivec2, Column, ivec2_hash> _columns;
	static void detach(Column &work, const ServerWorld::ReadCell &read, const ServerWorld::WriteCell &edit);
	static bool advance(FallingBlock &block, const ServerWorld::ReadCell &read, const ServerWorld::WriteCell &edit);
};
