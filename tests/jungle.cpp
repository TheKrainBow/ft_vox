#include "ServerChunks.hpp"
#include "Jungle.hpp"
#include <cassert>
#include <iostream>
#include <set>

bool isWSL() { return false; }

static void trees()
{
	std::set<int> heights;
	for (int seed = 0; seed < 256; ++seed) {
		std::unordered_map<ivec3, char, ivec3_hash> cells;
		std::vector<ivec3> frontier;
		int height = 0, feet = 0, branches = 0;
		jungle::grow(seed, false, [&](ivec2 d, int h, char b) {
			assert(h >= 1 && h <= jungle::maxHeight);
			assert(std::abs(d.x) <= jungle::reach && std::abs(d.y) <= jungle::reach);
			const ivec3 p(d.x,h,d.y);
			assert(!cells.count(p));
			cells[p] = b;
			height = std::max(height,h);
			if (b == JUNGLE_LOG) {
				frontier.push_back(p);
				if (h == 1) ++feet;
				if (d.x < 0 || d.x > 1 || d.y < 0 || d.y > 1) ++branches;
			}
		});
		heights.insert(height);
		if (height >= 15) assert(feet == 4 && branches > 0);
		else assert(feet == 1);
		// Flood from the wood up to the decay distance, through faces only.
		for (int step = 0; step < LeafDecay::RANGE; ++step) {
			std::vector<ivec3> next;
			for (ivec3 p : frontier)
			for (ivec3 d : {ivec3(1,0,0), {-1,0,0}, {0,1,0}, {0,-1,0}, {0,0,1}, {0,0,-1}}) {
				auto it = cells.find(p+d);
				if (it == cells.end() || !isLeaf(it->second)) continue;
				next.push_back(p+d);
				cells.erase(it);
			}
			frontier.swap(next);
		}
		for (auto [p,b] : cells) assert(!isLeaf(b));
	}
	assert(heights.count(5) && heights.count(12) && heights.count(15) && heights.count(31));
}

static uint64_t forest(int workers)
{
	ThreadPool pool(workers);
	ServerChunks world(42, pool, 1);
	const ivec2 c(196,0);
	world.setCenters({c});
	for (int i = 0; i < 3000 && !world.isReady(c); ++i)
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	assert(world.isReady(c));
	int logs = 0, leaves = 0, vines = 0, ferns = 0, seam = 0;
	for (int z = 0; z < CHUNK_SIZE; ++z)
	for (int x = 0; x < CHUNK_SIZE; ++x)
	for (int y = OCEAN_HEIGHT; y < 200; ++y) {
		const ivec3 p(c.x*CHUNK_SIZE+x,y,z);
		const char b = world.getBlock(p);
		logs += b == JUNGLE_LOG;
		leaves += b == JUNGLE_LEAF;
		vines += isVine(b);
		ferns += b == FERN;
		if (x == 0 && b == JUNGLE_LEAF && world.getBlock(p-ivec3(1,0,0)) == b) ++seam;
	}
	std::cout << logs << " logs, " << leaves << " leaves, " << vines << " vines, "
		<< ferns << " ferns, " << seam << " leaves across seam" << std::endl;
	assert(logs && leaves && vines && ferns && seam);
	const auto hash = world.areaHash(c, 0);
	// A natural leaf on the far side of the border supports a two-cell
	// strand. Removing its log should eventually take all three cells.
	const ivec3 leaf(c.x*CHUNK_SIZE-1, 320, 8), log = leaf - ivec3(1,0,0);
	const ivec3 vineTop = leaf + ivec3(1,0,0), tip = vineTop - ivec3(0,1,0);
	world.spillBlock(LeafDecay::column(leaf), leaf, JUNGLE_LEAF);
	world.setBlock(log, JUNGLE_LOG);
	world.setBlock(vineTop, VINE);
	world.setBlock(tip, VINE);
	std::vector<std::pair<ivec3, BlockType>> changed;
	for (int i = 0; i < 1100; ++i) world.stepLeaves(changed);
	assert(world.getBlock(leaf) == JUNGLE_LEAF && world.getBlock(tip) == VINE);
	world.setBlock(log, AIR);
	for (int i = 0; i < 1100; ++i) world.stepLeaves(changed);
	assert(world.getBlock(leaf) == AIR && world.getBlock(vineTop) == AIR && world.getBlock(tip) == AIR);
	return hash;
}

int main()
{
	trees();
	const auto hash = forest(1);
	assert(hash == forest(4));
	std::cout << "Jungle hash " << std::hex << hash << std::endl;
}
