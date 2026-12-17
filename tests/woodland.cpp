#include "Woodland.hpp"
#include <cassert>
#include <set>
#include <unordered_map>

using namespace woodland;

// Replay the full, unclipped tree. As in SubChunk::treeMerge, a branch
// takes priority over any leaf from a neighboring lobe.
template<class Tree>
static uint64_t check(const Tree& tree, int reach, int thickness, char wood, bool branching)
{
	std::unordered_map<ivec3, char, ivec3_hash> cells;
	int height = 0;
	tree.grow([&](ivec2 d, int h, char block) {
		assert(std::abs(d.x) <= reach && std::abs(d.y) <= reach);
		assert(h > 0 && h <= CHUNK_SIZE && (block == wood || block == LEAF));
		height = std::max(height,h);
		auto& cell = cells[ivec3(d.x,h,d.y)];
		if (cell != wood) cell = block;
	});
	assert(height > tree.trunk);
	for (int z = 0; z < thickness; ++z)
	for (int x = 0; x < thickness; ++x)
	{
		for (int h = 1; h <= tree.trunk; ++h) assert(cells.at({x,h,z}) == wood);
		if (wood == SPRUCE_LOG) assert(cells.at({x,tree.trunk+1,z}) == LEAF);
	}

	// Visit wood from the base, then flood through leaves for exactly the
	// same distance the live decay search can traverse.
	constexpr ivec3 sides[] = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
	std::vector<ivec3> queue{{0,1,0}};
	cells.erase(queue.front());
	size_t head = 0;
	uint64_t hash = 0;
	auto expand = [&](char block, size_t limit) {
		while (head < limit) {
			const auto p = queue[head++];
			for (auto d : sides) {
				const ivec3 q = p+d;
				auto it = cells.find(q);
				if (it == cells.end() || it->second != block) continue;
				queue.push_back(q);
				hash = detmath::splitmix64(hash ^ (q.x+8) ^ ((q.z+8)<<5) ^ (q.y<<10) ^ (block<<16));
				cells.erase(it);
			}
		}
	};
	while (head < queue.size()) expand(wood, queue.size());
	const int trunkBlocks = tree.trunk * thickness * thickness;
	assert(branching ? int(queue.size()) > trunkBlocks : int(queue.size()) == trunkBlocks);
	head = 0;
	for (int i = 0; i < LeafDecay::RANGE; ++i) expand(LEAF, queue.size());
	assert(cells.empty());
	return hash;
}

int main()
{
	std::array<std::set<uint64_t>,7> shapes;
	int fancy = 0, balloons = 0, young = 0, old = 0;
	for (int seed = 0; seed < 1000; ++seed) {
		const Oak oak(seed,false);
		assert(Oak(seed,true).kind != Oak::Balloon);
		if (oak.kind == Oak::Regular) assert(oak.trunk >= 4 && oak.trunk <= 6);
		fancy += oak.kind == Oak::Fancy;
		balloons += oak.kind == Oak::Balloon;
		shapes[oak.kind].insert(check(oak,oakReach,1,OAK_LOG,oak.kind == Oak::Fancy));

		const Spruce tree(seed,true,1.0);
		old += tree.thickness() == 2;
		young += Spruce(seed,true,0.0).thickness() == 2;
		if (tree.thickness() == 2) assert(tree.trunk >= 14 && tree.trunk <= 30);
		if (tree.kind == Spruce::Regular) assert(tree.trunk >= 5 && tree.trunk <= 12);
		if (tree.kind == Spruce::Pine) assert(tree.bare >= tree.trunk/2);
		if (tree.kind == Spruce::MegaPine) assert(tree.trunk - tree.bare <= 8);
		shapes[3+tree.kind].insert(check(tree,spruceReach,tree.thickness(),SPRUCE_LOG,false));
	}
	assert(fancy >= 75 && fancy <= 140 && balloons > 0 && balloons < 60);
	assert(old > young * 5 && old < 350);
	for (const auto& variants : shapes) assert(variants.size() > 10);
	std::cout << "2,000 trees across seven variants passed trunk, canopy and decay checks\n";
}
