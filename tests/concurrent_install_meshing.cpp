// Layer installs (Chunk::installLayer, SubChunk::adoptGeneratedBlocks) run without
// _displayBuildMutex, so a display pass can mesh a chunk while one of its layers
// is installed. Checks that this never corrupts the meshes, and that once the
// installs are done and the dirty columns flushed, every chunk's mesh equals the
// mesh of the same world generated with no concurrent meshing.
// Usage: /tmp/ft_vox-concurrent-install-meshing-test [iterations]
#include "ChunkLoader.hpp"
#include <cstdlib>
#include <iostream>
#include <thread>

bool isWSL() { return false; }

namespace {
std::atomic_int failures{0};
void check(bool ok, const std::string& what) {
	if (ok) return;
	if (++failures <= 20) std::cerr << "FAIL: " << what << std::endl;
}
}

struct ConcurrentInstallMeshingTest {
	struct Mesh {
		std::vector<int> sVerts, tVerts;
		std::vector<DrawArraysIndirectCommand> sCmds, tCmds;
		std::vector<vec4> ssboS, ssboT;
		std::vector<uint32_t> metaS, metaT;
	};
	// One headless world. Not running: the loader's own display worker stays idle,
	// so the test's mesher is the only display pass, as in production.
	struct World {
		Camera camera;
		ThreadPool pool{1};
		Chrono chrono;
		std::atomic_bool running{false};
		std::mutex drawMutex;
		std::queue<DisplayData*> solids, transparent;
		ChunkLoader loader{1234, camera, pool, chrono, &running, drawMutex, solids, transparent};
	};
	struct Task { Chunk* chunk; int layer; };

	static std::vector<glm::ivec2> columns() {
		std::vector<glm::ivec2> out;
		for (int z = -1; z <= 1; ++z) for (int x = -1; x <= 1; ++x) out.push_back({x, z});
		return out;
	}

	// Column metadata, then spilled edits on odd layers so their install goes
	// through adoptGeneratedBlocks (even layers insert a new subchunk).
	static std::vector<Task> prepare(ChunkLoader& loader) {
		std::vector<Task> tasks;
		std::vector<Chunk*> chunks;
		for (auto pos : columns()) chunks.push_back(loader.prepareStreamingChunk(pos, RESOLUTION));
		int maxLayer = 0;
		for (auto* c : chunks) maxLayer = std::max(maxLayer, c->maxGenerationLayer());
		for (auto* c : chunks) {
			auto p = c->getPosition();
			for (int layer = 1; layer <= c->maxGenerationLayer(); layer += 2)
				loader.setBlock(p, {p.x * CHUNK_SIZE + 5, layer * CHUNK_SIZE + 20, p.y * CHUNK_SIZE + 7}, STONE, false);
		}
		// Layer-major order interleaves columns, so neighbours install mid-mesh.
		for (int layer = 0; layer <= maxLayer; ++layer)
			for (auto* c : chunks)
				if (c->needsGeneration(layer)) tasks.push_back({c, layer});
		return tasks;
	}

	// Same steps as ChunkLoader::loadChunks for one finished generation job.
	static void install(ChunkLoader& loader, const Task& task) {
		auto generated = task.chunk->generateLayer(task.layer);
		std::lock_guard<std::recursive_mutex> editLock(loader._blockEditMutex);
		size_t before = task.chunk->getMemorySize();
		task.chunk->installLayer(task.layer, std::move(generated));
		loader._chunksMemoryUsage.fetch_add(task.chunk->getMemorySize() - before);
		loader.waterChunkLoaded(*task.chunk, task.layer);
		loader.applyPendingFor(task.chunk->getPosition());
	}

	static void flushAll(ChunkLoader& loader) {
		std::lock_guard<std::mutex> buildLock(loader._displayBuildMutex);
		loader.flushDirtyChunks(false);
		std::lock_guard<std::mutex> lock(loader._dirtyMutex);
		check(loader._dirtyChunks.empty() && loader._urgentLayers.empty(), "dirty columns left after flush");
	}

	static Mesh snapshot(ChunkLoader& loader, glm::ivec2 pos) {
		Mesh m;
		auto* c = loader.getChunk(pos);
		if (c) c->snapshotDisplayData(m.sVerts, m.sCmds, m.ssboS, m.tVerts, m.tCmds, m.ssboT, m.metaS, m.metaT);
		return m;
	}

	// Structural integrity of a mesh observed at any time, even mid-install.
	static bool wellFormed(const Mesh& m) {
		// Solid draws start after a header of SOLID_DRAW_HEADER ints: where face
		// directions 1..5 start in the draw, never decreasing, within its faces.
		auto fits = [](const std::vector<DrawArraysIndirectCommand>& cmds, const std::vector<int>& verts, size_t header) {
			size_t next = 0;
			for (auto& c : cmds) {
				if (c.count != 4 || c.instanceCount == 0 || c.baseInstance != next + header
					|| c.baseInstance + c.instanceCount > verts.size()) return false;
				const int* starts = verts.data() + (c.baseInstance - header);
				for (size_t i = 0; i < header; ++i)
					if (starts[i] < (i ? starts[i - 1] : 0) || starts[i] > int(c.instanceCount)) return false;
				next = c.baseInstance + c.instanceCount;
			}
			return next == verts.size();
		};
		return fits(m.sCmds, m.sVerts, SOLID_DRAW_HEADER) && fits(m.tCmds, m.tVerts, 0) &&
		       m.ssboS.size() == m.sCmds.size() && m.metaS.size() == m.sCmds.size() &&
		       m.ssboT.size() == m.tCmds.size() && m.metaT.size() == m.tCmds.size();
	}

	static bool same(const Mesh& a, const Mesh& b) {
		auto cmds = [](const std::vector<DrawArraysIndirectCommand>& x, const std::vector<DrawArraysIndirectCommand>& y) {
			if (x.size() != y.size()) return false;
			for (size_t i = 0; i < x.size(); ++i)
				if (x[i].count != y[i].count || x[i].instanceCount != y[i].instanceCount ||
				    x[i].first != y[i].first || x[i].baseInstance != y[i].baseInstance) return false;
			return true;
		};
		return a.sVerts == b.sVerts && a.tVerts == b.tVerts && cmds(a.sCmds, b.sCmds) &&
		       cmds(a.tCmds, b.tCmds) && a.ssboS == b.ssboS && a.ssboT == b.ssboT &&
		       a.metaS == b.metaS && a.metaT == b.metaT;
	}

	static std::string describe(const Mesh& m) {
		return std::to_string(m.sVerts.size()) + " solid verts/" + std::to_string(m.sCmds.size()) + " cmds, " +
		       std::to_string(m.tVerts.size()) + " transparent verts/" + std::to_string(m.tCmds.size()) + " cmds";
	}

	static std::vector<Mesh> sequential() {
		auto world = std::make_unique<World>();
		for (auto& task : prepare(world->loader)) install(world->loader, task);
		flushAll(world->loader);
		std::vector<Mesh> out;
		for (auto pos : columns()) out.push_back(snapshot(world->loader, pos));
		return out;
	}

	// Returns the number of display passes that overlapped the installs.
	static size_t concurrent(const std::vector<Mesh>& reference, int iteration) {
		auto world = std::make_unique<World>();
		auto& loader = world->loader;
		auto tasks = prepare(loader);
		std::vector<Chunk*> chunks;
		for (auto pos : columns()) chunks.push_back(loader.getChunk(pos));
		std::atomic_bool done{false};
		size_t passes = 0;
		// Display worker stand-in: full remeshes plus incremental dirty flushes.
		std::thread mesher([&] {
			while (!done.load()) {
				std::lock_guard<std::mutex> buildLock(loader._displayBuildMutex);
				for (auto* c : chunks) {
					c->sendFacesToDisplay();
					Mesh m;
					c->snapshotDisplayData(m.sVerts, m.sCmds, m.ssboS, m.tVerts, m.tCmds, m.ssboT, m.metaS, m.metaT);
					check(wellFormed(m), "malformed mesh mid-install, iteration " + std::to_string(iteration));
				}
				loader.flushDirtyChunks(true);
				++passes;
			}
		});
		for (auto& task : tasks) install(loader, task);
		done = true;
		mesher.join();
		flushAll(loader);
		auto cols = columns();
		for (size_t i = 0; i < cols.size(); ++i) {
			auto m = snapshot(loader, cols[i]);
			check(wellFormed(m), "malformed final mesh");
			check(same(m, reference[i]), "iteration " + std::to_string(iteration) + ", chunk (" +
			      std::to_string(cols[i].x) + "," + std::to_string(cols[i].y) + "): final mesh " +
			      describe(m) + " differs from reference " + describe(reference[i]));
		}
		return passes;
	}

	static void run(int iterations) {
		auto reference = sequential();
		auto again = sequential();
		bool deterministic = true;
		for (size_t i = 0; i < reference.size(); ++i) deterministic = deterministic && same(reference[i], again[i]);
		check(deterministic, "sequential generation is not deterministic: the comparison is meaningless");
		check(!reference[4].sCmds.empty(), "reference centre chunk has no solid draws");
		for (auto& m : reference) check(wellFormed(m), "malformed reference mesh");
		if (failures) return;
		size_t passes = 0;
		for (int i = 0; i < iterations; ++i) passes += concurrent(reference, i);
		std::cout << iterations << " iterations, " << passes << " concurrent display passes" << std::endl;
		check(passes > 0, "meshing never overlapped installs");
	}
};

int main(int argc, char** argv) {
	int iterations = argc > 1 ? std::atoi(argv[1]) : 20;
	ConcurrentInstallMeshingTest::run(iterations);
	if (failures) {
		std::cerr << failures << " failure(s)" << std::endl;
		return 1;
	}
	std::cout << "concurrent install meshing: OK" << std::endl;
	return 0;
}
