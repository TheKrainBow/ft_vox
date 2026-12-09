#pragma once

#include "Core.hpp"

class NoiseGenerator;
class CaveGenerator;
class CaveWaterGenerator;
class LavaGenerator;
class OreGenerator;

// What chunk generation needs from the owner of the chunks: ChunkLoader on the
// client, ServerChunks on the server. GL-free.
class GenerationHost {
public:
	virtual ~GenerationHost() = default;
	virtual bool getIsRunning() = 0;
	virtual NoiseGenerator &getNoiseGenerator() = 0;
	virtual CaveGenerator &getCaveGenerator() = 0;
	virtual const CaveWaterGenerator &getCaveWaterGenerator() const = 0;
	virtual const LavaGenerator &getLavaGenerator() const = 0;
	virtual const OreGenerator &getOreGenerator() const = 0;
	// A generated block that lands in another column (tree parts past the edge).
	virtual void spillBlock(ivec2 chunkPos, ivec3 worldPos, BlockType block) = 0;
};
