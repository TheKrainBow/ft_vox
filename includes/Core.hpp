#pragma once
// GL-free core types, shared by the client and the headless server (docs/adr/0001-multiplayer.md).
#include "Water.hpp"
#include "Lava.hpp"

#include "glm/glm.hpp"
#include "glm/gtc/matrix_transform.hpp"
#include "glm/gtc/type_ptr.hpp" 
#include <iostream>
#include <chrono>
#include "PerfLog.hpp"
#include <fstream>
#include <sstream>
#include <vector>
#include <unordered_set>
#include <map>
#include <string>
#include <array>
#include <limits>
#include <random>
#include <algorithm>
#include <iomanip>
#include <queue>
#include <mutex>
#include <thread>
#include <atomic>
#include <condition_variable>
#include <stdexcept>
#include <list>
#include <future>
#include <type_traits>
#include <cmath>
#include <memory>
#include <tuple>

using namespace glm;

enum Direction {
	NORTH,
	SOUTH,
	WEST,
	EAST,
	DOWN,
	UP,
};

struct TopBlock {
	int height = 0;
	char type = 0;
	ivec2 pos = {0, 0};
};

typedef  struct {
	uint  count;
	uint  instanceCount;
	uint  first;
	uint  baseInstance;
} DrawArraysIndirectCommand;

// The terrain commands as the GPU draws them (ChunkRenderer::gpuCommands).
typedef  struct {
	uint  count;
	uint  instanceCount;
	uint  firstIndex;
	int   baseVertex;
	uint  baseInstance;
} DrawElementsIndirectCommand;

// Instances copied into one column's slot of the GPU buffer (InstanceArena.hpp).
// TLS_NO_DTOR: a thread_local with a destructor crashed worker threads on exit
// under MinGW (its storage was freed before the destructor ran: quit crashed with
// 0xc0000005). Thread-local buffers are heap objects that are never freed instead.
// shortcut: threads that restart per world (chunk, display) leak their buffers
// (tens of KB) on each world join; fine unless worlds are joined thousands of times.
// Teardown trace: where quitting spends its time; after a freeze, the last line is the step that hangs.
inline void quitStep(const char *step)
{
	if (!perf::enabled()) return; // ft_voxDebug.exe or FT_VOX_PERF=1
	static const auto start = std::chrono::steady_clock::now();
	std::cout << "[quit] " << std::chrono::duration_cast<std::chrono::milliseconds>(
		std::chrono::steady_clock::now() - start).count() << " ms: " << step << std::endl;
}

struct InstancePatch { uint32_t offset, count, data; }; // data: index into DisplayData::patchData
struct InstanceMove { uint32_t from, to, count; }; // a GPU copy from the old instance buffer

// Snapshot only. Replaced by the reveal timestamp when building DisplayData.
constexpr uint32_t LEAF_DRAW = 1u << 4;

struct DisplayData {
	uint32_t leafDraws = 0; // final commands, nearest layers first
	std::vector<vec4>                       ssboData;
	// fullInstances: vertexData is the whole instance buffer. Otherwise the
	// buffer keeps its content and only `patches` are copied into it.
	std::vector<int>                        vertexData;
	bool                                    fullInstances = true;
	// Not full: the buffer first becomes instanceCapacity instances long; with
	// `moves`, a new buffer holding only those runs of the old one (sorted by from).
	uint32_t                                instanceCapacity = 0;
	std::vector<InstanceMove>               moves;
	std::vector<InstancePatch>              patches;
	std::vector<int>                        patchData;
	std::vector<DrawArraysIndirectCommand>  indirectBufferData;
	// Per-draw metadata (one uint per DrawArraysIndirectCommand).
	// bit 0..2: face direction (0..5)
	// bit 3: lava (transparent liquids)
	// bit 4..31: column rise start on revealClockMs(), 0 = no animation (Reveal.hpp)
	std::vector<uint32_t>                   drawMeta;
	// Bumped each time a build reveals new columns: the shadow map redraws for it.
	uint64_t                                revealRevision = 0;
	// Holds a player edit: swapped in at once, not at the next throttled shadow redraw.
	bool                                    urgent = false;
	// Columns whose geometry this build changed (remeshed, new, removed or still
	// rising): the shadow map redraws only their area. All: no such list.
	std::vector<glm::ivec2>                 changedColumns;
	bool                                    allColumnsChanged = true;
};

typedef char BlockType;

bool isWSL();
inline bool isTransparent(char block)
{
	// Treat CACTUS like LOG for face-visibility decisions so ground caps render
	// under the inset mesh (prevents a visible ring gap around the base).
	return block == AIR || block==SOUL_SAND || block==ICE || block == GLASS || isLiquid(block) || block == LOG || block == CACTUS || isLeaf(block) || isFlower(block);
}

// Display logs only if sides. Inline: the mesher calls it for every face of every block.
inline bool faceDisplayCondition(char blockToDisplay, char neighborBlock, Direction dir)
{
	// Common case first (stone against stone): an opaque neighbour hides an ordinary
	// block. Same answer as the last line; liquids, leaves, logs and cacti have rules below.
	if (!isTransparent(neighborBlock) && !isLiquid(blockToDisplay) && !isLeaf(blockToDisplay)
		&& blockToDisplay != LOG && blockToDisplay != CACTUS)
		return false;
	if (isLava(blockToDisplay) && dir == UP) return !isLava(neighborBlock);
	if (isLava(blockToDisplay) && isLava(neighborBlock)) return false;
	if (isWater(blockToDisplay) && dir == UP)
		return !isWater(neighborBlock) && neighborBlock != ICE && neighborBlock != PACKED_ICE && neighborBlock != BLUE_ICE;
	if (isWater(blockToDisplay) && isWater(neighborBlock)) return false;
	// For leaves: always show faces, but if neighbor is also a leaf, only
	// emit the face for positive-axis directions to avoid z-fighting between
	// coincident quads (keep one of the two faces).
	if (isLeaf(blockToDisplay))
	{
		if (isLeaf(neighborBlock))
		{
			return (dir == EAST || dir == UP || dir == SOUTH);
		}
		return true; // non-leaf neighbor: show the face regardless
	}

	// Apply the same neighboring-face rule used for logs to cactuses:
	// always render side faces even when adjacent to the same block type.
	const bool isLogOrCactus = (blockToDisplay == LOG || blockToDisplay == CACTUS);
	if (isLogOrCactus && dir <= EAST)
		return true;

	return (isTransparent(neighborBlock) && blockToDisplay != neighborBlock);
}
// static glm::mat4 makeObliqueProjection(const glm::mat4& proj,
// 	const glm::mat4& view,
// 	const glm::vec4& planeWorld);

struct ivec2_hash {
	std::size_t operator () (const ivec2 vec) const {
		auto h1 = std::hash<int>{}(vec.x);
		auto h2 = std::hash<int>{}(vec.y);
		return h1 ^ (h2 << 1);
	}
};

struct ivec3_hash {
	std::size_t operator () (const ivec3 vec) const {
		return (std::size_t(uint32_t(vec.x)) * 73856093u) ^ (std::size_t(uint32_t(vec.y)) * 19349663u)
			^ (std::size_t(uint32_t(vec.z)) * 83492791u);
	}
};
