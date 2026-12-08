// ft_vox_server: the headless dedicated server (docs/adr/0001-multiplayer.md),
// built without GLFW or GL by `make server`. For now it only generates:
// `--gen-hash <seed>` prints the hash of the blocks around the client's spawn,
// to check that two machines (Linux, Windows) generate the same world.
#include "ServerChunks.hpp"
#include "Seed.hpp"
#include <chrono>
#include <cstdio>
#include <iostream>
#include <thread>

bool isWSL() { return false; } // only the client's window code asks

int main(int argc, char **argv)
{
	std::optional<int> seed;
	if (argc == 3 && std::string(argv[1]) == "--gen-hash")
		seed = parseSeed(argv[2]);
	if (!seed) {
		std::cerr << "usage: " << argv[0] << " --gen-hash <seed>" << std::endl;
		return 1;
	}
	// The client's default spawn column; with radius 4 this is the area of
	// tests/determinism.cpp, so seed 42 gives its golden hash.
	const ivec2 center{18, -4};
	const int radius = 4;
	ThreadPool pool(std::max(2u, std::thread::hardware_concurrency()));
	ServerChunks world(uint64_t(int64_t(*seed)), pool, radius);
	world.setCenters({center});
	for (bool ready = false; !ready;) {
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
		ready = true;
		for (int dz = -radius; dz <= radius && ready; ++dz)
			for (int dx = -radius; dx <= radius && ready; ++dx)
				ready = world.isReady({center.x + dx, center.y + dz});
	}
	std::printf("%016llx\n", (unsigned long long)world.areaHash(center, radius));
	return 0;
}
