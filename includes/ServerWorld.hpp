#pragma once

// The blocks the server core owns (docs/adr/0001-multiplayer.md): ServerChunks on a
// dedicated server, HostWorld (the host client's own ChunkLoader) when a client
// hosts, so the host's world is generated and kept once. GL-free.
#include "Core.hpp"
#include <optional>
#include <utility>
#include <functional>
#include <vector>

class ServerWorld {
public:
	// Run a vertical sweep and its resulting writes under the same lock as eviction.
	using ReadCell = std::function<BlockType(ivec3)>;
	using WriteCell = std::function<void(ivec3, BlockType)>;
	using ColumnStep = std::function<void(const ReadCell &, const WriteCell &)>;
	virtual bool withGravityColumn(ivec2 column, const ColumnStep &step) = 0;
	virtual ~ServerWorld() = default;
	// Column coordinates of the players: the columns to keep at full resolution.
	virtual void setPreviewCenters(const std::vector<ivec2> &) {}
	virtual bool copyPreview(ivec3, std::vector<uint8_t> &) { return false; }
	virtual void setCenters(const std::vector<ivec2> &centers) = 0;
	// The column and its blocks are there: edits in it can be checked.
	virtual bool isReady(ivec2 column) = 0;
	// Top block including liquids, once the column is ready.
	virtual std::optional<int> surfaceY(ivec2 xz) = 0;
	// AIR when the column is not there.
	virtual BlockType getBlock(ivec3 worldPos) = 0;
	// A validated edit: written, kept (also across eviction), bumps the column version.
	virtual void setBlock(ivec3 worldPos, BlockType block) = 0;
	virtual uint32_t version(ivec2 column) = 0;
	virtual std::vector<std::pair<ivec3, BlockType>> edits(ivec2 column) = 0;
	// One game tick of water and lava: the changed blocks, already applied as edits.
	virtual std::vector<std::pair<ivec3, BlockType>> stepLiquids() = 0;
	// Append this tick's natural leaf removals to the same outgoing edits.
	virtual void stepLeaves(std::vector<std::pair<ivec3, BlockType>> &changed) = 0;
	// Saving (WorldSave.hpp): the columns that have edits; a saved column put back
	// before any player joins.
	virtual std::vector<ivec2> editedColumns() = 0;
	virtual void restore(ivec2 column, uint32_t version, const std::vector<std::pair<ivec3, BlockType>> &edits) = 0;
};
