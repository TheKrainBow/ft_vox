#pragma once
// GL-free core types, shared by the client and the headless server (docs/adr/0001-multiplayer.md).
#include "Water.hpp"
#include "Lava.hpp"

#include "glm/glm.hpp"
#include "glm/gtc/matrix_transform.hpp"
#include "glm/gtc/type_ptr.hpp" 
#include <iostream>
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
struct InstancePatch { uint32_t offset, count, data; }; // data: index into DisplayData::patchData

struct DisplayData {
	std::vector<vec4>                       ssboData;
	// fullInstances: vertexData is the whole instance buffer. Otherwise the
	// buffer keeps its content and only `patches` are copied into it.
	std::vector<int>                        vertexData;
	bool                                    fullInstances = true;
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
};

typedef char BlockType;

bool isWSL();
bool faceDisplayCondition(char blockToDisplay, char neighborBlock, Direction dir);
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
