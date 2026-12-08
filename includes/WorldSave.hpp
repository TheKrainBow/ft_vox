#pragma once

// A saved world on disk (docs/adr/0001-multiplayer.md), GL-free:
//   <dir>/world.cfg                 seed, generator version, rules, time (key=value)
//   <dir>/regions/r.<rx>.<rz>.bin   the edits of the columns of 32x32 columns
//   <dir>/players/<username>.cfg    last position and look (key=value)
// Every file is written to a temporary name, then renamed over the old one.
#include "Protocol.hpp"
#include <optional>
#include <string>
#include <vector>

namespace save {

constexpr int REGION_COLUMNS = 32;
constexpr const char *WORLDS_DIR = "worlds";

struct WorldInfo {
	int64_t seed = 0;
	uint16_t generator = net::GENERATOR_VERSION;
	net::Rules rules;
	int32_t time = 52000;
};

struct PlayerSave {
	glm::vec3 position{0.0f}; // feet, world
	float yaw = 0.0f, pitch = 0.0f; // camera angles
};

// 1 to 32 letters, digits, spaces, '-' or '_', not only spaces: a folder name on Linux and Windows.
bool validWorldName(const std::string &name);
std::string worldDir(const std::string &name);
// The worlds under WORLDS_DIR, last played first.
std::vector<std::string> listWorlds();
bool deleteWorld(const std::string &name);

bool readWorld(const std::string &dir, WorldInfo &out);
bool writeWorld(const std::string &dir, const WorldInfo &info);
// Every saved column (x, z, version, cells).
std::vector<net::Edits> readRegions(const std::string &dir);
bool writeRegion(const std::string &dir, int rx, int rz, const std::vector<net::Edits> &columns);
std::optional<PlayerSave> readPlayer(const std::string &dir, const std::string &username);
bool writePlayer(const std::string &dir, const std::string &username, const PlayerSave &player);

}
