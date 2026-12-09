#include "ChunkLoader.hpp"
#include <cassert>
#include <iostream>

bool isWSL() { return false; }

namespace {
	constexpr ivec3 directions[] = {
		{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}
	};

	void checkMesh(Chunk& chunk, PerlinMap* map, ChunkLoader& loader) {
		SubChunk layer({0, 0, 0}, map, loader.getCaveGenerator(), chunk, loader);
		const std::array<char, 6> blocks{STONE, COAL_ORE, COAL_ORE, IRON_ORE, GOLD_ORE, DIAMOND_ORE};
		const std::array<TextureType, 6> textures{T_STONE, T_COAL_ORE, T_COAL_ORE, T_IRON_ORE, T_GOLD_ORE, T_DIAMOND_ORE};
		for (size_t i = 0; i < blocks.size(); ++i) layer.setBlockLocal(5 + int(i), 5, 5, blocks[i]);
		layer.markLoaded();
		layer.sendFacesToDisplay();
		assert(layer.getTransparentVertices().empty());
		assert(layer.getVertices().size() == 22); // Five material runs on four sides, two ends.
		std::array<bool, 6> tops{};
		for (uint32_t face : layer.getVertices()) {
			const int material = face >> 25;
			if (material % SOLID_FACE_DIRECTIONS != UP) continue;
			const size_t index = (face & 31u) - 5u;
			assert(index < blocks.size());
			assert(material / SOLID_FACE_DIRECTIONS == blockTextureLayer(textures[index]));
			assert(((face >> 15) & 31u) == unsigned(index == 1)); // Only the two coal blocks merge.
			tops[index] = true;
		}
		assert((tops == std::array<bool, 6>{true, true, false, true, true, true}));

		// A diamond completely enclosed in stone appears with all six sides in ore view.
		for (const auto delta : directions) {
			const ivec3 p = ivec3(20) + delta;
			layer.setBlockLocal(p.x, p.y, p.z, STONE);
		}
		layer.setBlockLocal(20, 20, 20, DIAMOND_ORE);
		auto countBuriedFaces = [&] {
			return std::count_if(layer.getVertices().begin(), layer.getVertices().end(), [](uint32_t face) {
				return (face & 0x7fffu) == (20u | (20u << 5) | (20u << 10));
			});
		};
		layer.sendFacesToDisplay(true);
		assert(countBuriedFaces() == 6);
		assert(layer.getTransparentVertices().empty());
		for (uint32_t face : layer.getVertices()) {
			const int texture = (face >> 25) / SOLID_FACE_DIRECTIONS;
			assert(texture >= blockTextureLayer(T_COAL_ORE) && texture <= blockTextureLayer(T_DIAMOND_ORE));
		}
		layer.sendFacesToDisplay();
		assert(countBuriedFaces() == 0 && layer.getBlock(ivec3(20)) == DIAMOND_ORE);
	}
}

int main() {
	Camera camera;
	ThreadPool serialPool(1), parallelPool(4);
	Chrono chrono;
	std::atomic_bool running(false);
	std::mutex drawMutex;
	std::queue<DisplayData*> solids, transparent;
	OreGenerationConfig noOres;
	noOres.ores.clear();
	ChunkLoader serial(42, camera, serialPool, chrono, &running, drawMutex, solids, transparent);
	ChunkLoader parallel(42, camera, parallelPool, chrono, &running, drawMutex, solids, transparent);
	ChunkLoader baseline(42, camera, serialPool, chrono, &running, drawMutex, solids, transparent, {}, {}, {}, noOres);
	NoiseGenerator terrain(42);
	struct Counts { size_t total = 0, sumY = 0; };
	std::map<char, Counts> counts;
	size_t exposed = 0, connectsBehindWall = 0, preservedLiquids = 0, preservedAir = 0;

	for (int cz = -3; cz <= 3; ++cz) for (int cx = -3; cx <= 3; ++cx) {
		ivec2 position{cx, cz};
		auto* map = terrain.getPerlinMap(position);
		Chunk reference(position, map, baseline.getCaveGenerator(), baseline, serialPool);
		Chunk forward(position, map, serial.getCaveGenerator(), serial, serialPool);
		Chunk reversed(position, map, parallel.getCaveGenerator(), parallel, parallelPool);
		constexpr int layers = 6;
		std::array<std::future<std::unique_ptr<SubChunk>>, layers> jobs;
		for (int layer = layers - 1; layer >= 0; --layer)
			jobs[layer] = parallelPool.enqueue([&reversed, layer] { return reversed.generateLayer(layer); });
		for (int layer = 0; layer < layers; ++layer) {
			auto actual = serialPool.enqueue([&forward, layer] { return forward.generateLayer(layer); }).get();
			auto original = reference.generateLayer(layer);
			auto concurrent = jobs[layer].get();
			for (int y = 0; y < CHUNK_SIZE; ++y) for (int z = 0; z < CHUNK_SIZE; ++z) for (int x = 0; x < CHUNK_SIZE; ++x) {
				const ivec3 p{x, y, z};
				const char ore = actual->getBlock(p), before = original->getBlock(p);
				assert(ore == concurrent->getBlock(p));
				preservedLiquids += isLiquid(before);
				preservedAir += before == AIR;
				if (!isOre(ore)) {
					assert(ore == before);
					continue;
				}
				assert(before == STONE);
				const int worldY = layer * CHUNK_SIZE + y;
				++counts[ore].total;
				counts[ore].sumY += worldY;
				if (worldY >= map->heightMap[z * CHUNK_SIZE + x] - 8) continue;
				bool open = false, companion = false;
				for (const auto delta : directions) {
					const auto n = p + delta;
					if (n.x < 0 || n.y < 0 || n.z < 0 || n.x >= CHUNK_SIZE || n.y >= CHUNK_SIZE || n.z >= CHUNK_SIZE) continue;
					const char neighbor = actual->getBlock(n);
					open |= neighbor == AIR;
					companion |= neighbor == ore;
				}
				exposed += open;
				connectsBehindWall += open && companion;
			}
		}
		if (cx == 0 && cz == 0) checkMesh(forward, map, serial);
	}
	assert(preservedLiquids > 0 && preservedAir > 0);
	assert(exposed > 0 && connectsBehindWall * 4 > exposed * 3);
	size_t lastCount = 0;
	double lastY = 0;
	const OreGenerationConfig config;
	for (const auto& ore : config.ores) {
		const auto count = counts.at(ore.block);
		const double meanY = double(count.sumY) / double(count.total);
		assert(count.total > lastCount && meanY > lastY);
		lastCount = count.total;
		lastY = meanY;
		std::cout << ore.block << " placed=" << count.total << " mean height=" << meanY << '\n';
	}
	std::cout << exposed << " cave-facing ore cells, " << connectsBehindWall
		<< " with a connected ore neighbor. Ore workers, host blocks and greedy meshes passed." << std::endl;
}
