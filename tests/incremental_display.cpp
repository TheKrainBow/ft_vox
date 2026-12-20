// Display builds hand the renderer only the columns remeshed since the last
// build (InstanceArena.hpp). Replayed onto a CPU copy of the GPU instance
// buffer, every build must draw exactly the columns' current meshes: through
// slot copies, slot moves, buffer growth, merged (skipped) builds and full rebuilds.
#include "ChunkLoader.hpp"
#include <algorithm>
#include <cassert>
#include <iostream>
#include <tuple>

bool isWSL() { return false; }

struct IncrementalDisplayTest {
	using Draw = std::tuple<float, float, float, float, uint32_t, std::vector<int>>; // origin, direction|lava, instances

	struct Gpu {
		std::vector<int> solid, transparent;
		void apply(std::vector<int>& buffer, const DisplayData& d) {
			if (d.fullInstances) { buffer = d.vertexData; return; }
			// Grown or packed layout: a new buffer filled from the old one (the renderer's GPU copy).
			if (!d.moves.empty() || d.instanceCapacity > buffer.size()) {
				std::vector<int> grown(d.instanceCapacity, 0);
				if (d.moves.empty()) std::copy(buffer.begin(), buffer.end(), grown.begin());
				for (const auto& m : d.moves) {
					assert(m.from + m.count <= buffer.size() && m.to + m.count <= grown.size());
					std::copy(buffer.begin() + m.from, buffer.begin() + m.from + m.count, grown.begin() + m.to);
				}
				buffer = std::move(grown);
			}
			for (const auto& p : d.patches) {
				assert(p.offset + p.count <= buffer.size());
				std::copy(d.patchData.begin() + p.data, d.patchData.begin() + p.data + p.count, buffer.begin() + p.offset);
			}
		}
	};

	static std::vector<Draw> drawn(const DisplayData& d, const std::vector<int>& buffer) {
		std::vector<Draw> draws;
		for (size_t i = 0; i < d.indirectBufferData.size(); ++i) {
			const auto& cmd = d.indirectBufferData[i];
			assert(cmd.baseInstance + cmd.instanceCount <= buffer.size());
			const vec4 o = d.ssboData[i];
			draws.emplace_back(o.x, o.y, o.z, o.w, d.drawMeta[i] & 0xFu,
				std::vector<int>(buffer.begin() + cmd.baseInstance, buffer.begin() + cmd.baseInstance + cmd.instanceCount));
		}
		std::sort(draws.begin(), draws.end());
		return draws;
	}

	static void expected(ChunkLoader& loader, std::vector<Draw>& solid, std::vector<Draw>& transparent) {
		solid.clear(); transparent.clear();
		for (auto& [pos, chunk] : loader._displayedChunks) {
			if (!chunk->revealed) continue;
			DisplayData s, t;
			chunk->snapshotDisplayData(s.vertexData, s.indirectBufferData, s.ssboData, t.vertexData,
				t.indirectBufferData, t.ssboData, s.drawMeta, t.drawMeta);
			for (auto& draw : drawn(s, s.vertexData)) solid.push_back(draw);
			for (auto& draw : drawn(t, t.vertexData)) transparent.push_back(draw);
		}
		std::sort(solid.begin(), solid.end());
		std::sort(transparent.begin(), transparent.end());
	}

	static void check(ChunkLoader& loader, Gpu& gpu, const DisplayData& s, const DisplayData& t) {
		std::vector<Draw> solid, transparent;
		expected(loader, solid, transparent);
		assert(!solid.empty());
		assert(drawn(s, gpu.solid) == solid);
		assert(drawn(t, gpu.transparent) == transparent);
	}

	static void run() {
		Camera camera;
		ThreadPool pool(2);
		Chrono chrono;
		std::atomic_bool running(true);
		std::mutex drawMutex;
		std::queue<DisplayData*> solids, transparents;
		ChunkLoader loader(42, camera, pool, chrono, &running, drawMutex, solids, transparents);
		for (int z = -1; z <= 1; ++z) for (int x = -1; x <= 1; ++x) loader.loadChunk(x, z, 0, {0, 0}, 1);
		std::lock_guard<std::mutex> buildLock(loader._displayBuildMutex);
		loader.flushDirtyChunks();
		loader.forgetDisplayLayout();
		Gpu gpu;
		auto build = [&](DisplayData& s, DisplayData& t) {
			loader.flushDirtyChunks();
			loader.buildFacesToDisplay(&s, &t, true);
		};
		auto apply = [&](const DisplayData& s, const DisplayData& t) {
			gpu.apply(gpu.solid, s);
			gpu.apply(gpu.transparent, t);
			check(loader, gpu, s, t);
		};
		auto top = [&](int x, int z) { return loader.findTopBlockY({int(std::floor(x / 32.0)), int(std::floor(z / 32.0))}, {x, z}).height; };

		{ // first build: whole buffer
			DisplayData s, t; build(s, t);
			assert(s.fullInstances && t.fullInstances);
			apply(s, t);
		}
		{ // an edit: only its column(s) are copied, into their slots
			const int y = top(5, 5);
			assert(loader.setBlock({0, 0}, {5, y + 1, 5}, STONE, true));
			DisplayData s, t; build(s, t);
			assert(!s.fullInstances && !s.patches.empty());
			const auto slot = loader._columnMeshes.at({0, 0}).solid;
			for (const auto& patch : s.patches)
				assert(patch.offset >= slot.offset && patch.offset + patch.count <= slot.offset + slot.capacity);
			apply(s, t);
		}
		{ // water appears (transparent) and a column grows past its slot: moved to the end
			for (int x = -20; x <= -10; ++x) for (int z = 4; z <= 14; z += 2) {
				const int y = top(x, z);
				assert(loader.setBlock({-1, 0}, {x, y + 3 + (x & 1), z}, (x + z) % 3 ? STONE : WATER, true));
			}
			auto& moved = loader._columnMeshes[{-1, 0}];
			const uint32_t before = moved.solid.offset;
			moved.solid.capacity = 0; // too small now: the column must move
			DisplayData s, t; build(s, t);
			assert(!s.fullInstances);
			assert((loader._columnMeshes[{-1, 0}].solid.offset != before));
			apply(s, t);
		}
		{ // a build the renderer skips is merged into the next one
			const int y = top(-5, -5);
			assert(loader.setBlock({-1, -1}, {-5, y + 1, -5}, STONE, true));
			DisplayData s1, t1; build(s1, t1);
			assert(loader.setBlock({0, -1}, {5, top(5, -5) + 1, -5}, WATER, true));
			assert(loader.setBlock({-1, -1}, {-5, y + 1, -5}, AIR, true));
			DisplayData s2, t2; build(s2, t2);
			mergeDisplayData(s2, s1);
			mergeDisplayData(t2, t1);
			apply(s2, t2);
		}
		{ // a full buffer grows: the GPU copies it, only the remeshed column is sent
			loader._solidArena.capacity = loader._solidArena.end;
			const uint32_t before = loader._solidArena.capacity;
			loader._columnMeshes[{0, 0}].solid.capacity = 0; // its next mesh needs new room
			const int y = top(20, 20);
			for (int x = 16; x <= 30; x += 2) for (int z = 16; z <= 30; z += 2)
				assert(loader.setBlock({0, 0}, {x, y + 4, z}, STONE, true));
			DisplayData s, t; build(s, t);
			assert(!s.fullInstances && !t.fullInstances && s.moves.empty());
			assert(s.instanceCapacity > before && !s.patches.empty());
			apply(s, t);
		}
		{ // merging a later patch into a skipped full build gives a full build
			loader.forgetDisplayLayout(); // a full build (F3+A, render distance change)
			assert(loader.setBlock({0, 0}, {16, top(16, 16) + 1, 16}, STONE, true));
			DisplayData s1, t1; build(s1, t1);
			assert(s1.fullInstances);
			assert(loader.setBlock({1, 1}, {40, top(40, 40) + 1, 40}, STONE, true));
			DisplayData s2, t2; build(s2, t2);
			assert(!s2.fullInstances);
			mergeDisplayData(s2, s1);
			mergeDisplayData(t2, t1);
			assert(s2.fullInstances);
			apply(s2, t2);
		}
		{ // A leaf distance change only dirties layers whose mesh contains leaves.
			camera.reset();
			const int y = top(8, 8) + 4;
			for (auto [x, block] : std::vector<std::pair<int, char>>{
					{8, JUNGLE_LEAF}, {9, LEAF}, {10, SAVANNAH_LEAF}, {11, ICE}, {12, WATER}})
				assert(loader.setBlock({0, 0}, {x, y, 8}, block, true));
			assert(loader.setBlock({1, 0}, {40, top(40, 8) + 4, 8}, JUNGLE_LEAF, true));
			loader.setLeafDistance(0);
			loader.updateLeafColumns();
			DisplayData s0, t0; build(s0, t0);
			apply(s0, t0);
			assert(!t0.leafDraws);
			const ivec2 center(0, 0);
			auto layers = loader.getChunk(center)->leafLayers();
			assert(layers.count(y / CHUNK_SIZE));
			loader.markChunkDirty({1, 0});
			loader.setLeafDistance(1);
			loader.updateLeafColumns();
			assert(loader._dirtyLayers.at(center) == layers);
			assert(!loader._dirtyLayers.count({1, 0})); // whole column stays dirty
			DisplayData s, t; build(s, t);
			apply(s, t);
			assert(t.leafDraws && t.leafDraws < t.drawMeta.size());
			float last = -1;
			for (size_t i = 0; i < t.drawMeta.size(); ++i) {
				const bool leaf = i >= t.drawMeta.size() - t.leafDraws;
				if (leaf) {
					const vec3 delta = vec3(t.ssboData[i]) + vec3(CHUNK_SIZE * 0.5f);
					assert(dot(delta, delta) >= last);
					last = dot(delta, delta);
				}
				const auto& cmd = t.indirectBufferData[i];
				for (uint32_t j = 0; j < cmd.instanceCount; ++j) {
					const int id = uint32_t(gpu.transparent[cmd.baseInstance + j]) >> 25;
					assert(leaf == (id == 11 || id == 26 || id == 31));
				}
			}
			loader.setLeafDistance(0);
			loader.updateLeafColumns();
			DisplayData s1, t1; build(s1, t1);
			apply(s1, t1);
			assert(!t1.leafDraws);
		}
		std::cout << "incremental display: slot copies, moves, merges and full rebuilds draw the current meshes" << std::endl;
	}
};

int main() {
	IncrementalDisplayTest::run();
	return 0;
}
