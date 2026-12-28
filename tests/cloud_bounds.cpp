// weather::heightBounds: the heights the cloud raymarch may skip must never hide a cloud.
#include "Weather.hpp"
#include <cassert>
#include <iostream>

int main()
{
	using namespace weather;
	// At midnight this region has ground fog. Forcing rain or a storm
	// must move the precipitation source above the ground.
	RegionMap regions(42);
	for (auto force : {Force::RAIN, Force::STORM}) {
		auto r = regions.at(-31,-9,{43200,force});
		assert(r.precip==Precip::RAINS && r.base>r.ground);
	}
	Region clear; // what a clear region holds: a cirrus layer with no cover
	clear.type = CloudType::CIRRUS, clear.base = 2464, clear.top = 2494;
	std::vector<Region> map(MAP_SIZE * MAP_SIZE, clear);
	const auto at = [&](int x, int z) -> Region & { return map[size_t(z * MAP_SIZE + x)]; };
	Region &cumulus = at(5, 5);
	cumulus.cover = 0.5f, cumulus.type = CloudType::CUMULUS, cumulus.base = 200, cumulus.top = 300;
	Region &cirrus = at(6, 5);
	cirrus.cover = 0.3f;
	Region &bare = at(7, 5); // no cover: its own layer still counts next to covered ones
	bare.type = CloudType::ALTOCUMULUS, bare.base = 964, bare.top = 1024;
	Region &fog = at(12, 12);
	fog.fog = 0.5f, fog.ground = 70, fog.fogDepth = 23;

	const std::vector<HeightBounds> b = heightBounds(map);
	const auto bAt = [&](int x, int z) { return b[size_t(z * MAP_SIZE + x)]; };
	// The cumulus reaches every region of its 3x3, and no farther.
	for (int z = 4; z <= 6; ++z)
		for (int x = 4; x <= 6; ++x)
			assert(bAt(x, z).lowMin == 200 && bAt(x, z).lowMax == 300);
	assert(bAt(7, 5).lowMin > bAt(7, 5).lowMax);
	assert(bAt(9, 9).highMin > bAt(9, 9).highMax); // no cover near: nothing at all
	// Layers stay apart: the kilometres between them are skippable.
	assert(bAt(6, 5).highMin == 2464 && bAt(6, 5).highMax == 2494 && bAt(6, 5).lowMax == 300);
	assert(bAt(6, 5).midMin == 964 && bAt(6, 5).midMax == 1024); // cirrus' cover blends over the bare region
	assert(bAt(9, 5).midMin > bAt(9, 5).midMax);
	// Fog: valleys under the mean ground up to the flat top.
	assert(bAt(11, 13).fogMin == -10 && bAt(11, 13).fogMax == 93);
	assert(bAt(10, 12).fogMin > bAt(10, 12).fogMax);
	// Map edges clamp.
	assert(bAt(0, 0).lowMin > bAt(0, 0).lowMax);
	std::cout << "cloud bounds: 3x3 reach, separate layers, fog, edges" << std::endl;
}
