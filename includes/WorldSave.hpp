#pragma once

// A saved world on disk (docs/adr/0001-multiplayer.md), GL-free:
//   <dir>/world.cfg                 seed, generator version, rules, time, weather clock (key=value)
//   <dir>/regions/r.<rx>.<rz>.bin   the edits of the columns of 32x32 columns
//   <dir>/furnaces.txt              slots and burn/cook timers by block position
//   <dir>/players/<username>.cfg    last position and look, flight, gamemode, inventory (key=value)
// Every file is written to a temporary name, then renamed over the old one.
#include "Protocol.hpp"
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace save {

constexpr int REGION_COLUMNS = 32;
constexpr const char *WORLDS_DIR = "worlds";

// Player edits replay over current terrain. Simulated flow requires matching terrain.
constexpr bool supportsGenerator(uint16_t version) {
	return version >= 1 && version <= net::GENERATOR_VERSION;
}

struct WorldInfo {
	int64_t seed = 0;
	uint16_t generator = net::GENERATOR_VERSION;
	net::Rules rules;
	int32_t time = 52000;
	uint64_t weatherTicks = 0; // the weather clock and /weather (Weather.hpp)
	uint8_t weather = 0;
	uint64_t weatherUntil = 0;
	int64_t skippedTime = 0;   // time jumps, for the moon phase (ServerConfig)
	net::GameMode defaultGameMode = net::GameMode::SURVIVAL;
};

struct PlayerSave {
	glm::dvec3 position{0.0}; // feet, world
	float yaw = 0.0f, pitch = 0.0f; // camera angles
	uint8_t gamemode = uint8_t(net::GameMode::CREATIVE); // saves older than the inventory: all creative
	net::Inventory inventory{}; // includes crafting and cursor overflow; as read: sanitize it (Inventory.hpp) before use
	uint8_t dimension = 0;
	bool hasInventory = false; // saves older than the inventory have none
	bool flying = false;
};

// 1 to 32 letters, digits, spaces, '-' or '_', not only spaces: a folder name on Linux and Windows.
bool validWorldName(const std::string &name);
std::string worldDir(const std::string &name);
// The worlds under WORLDS_DIR, last played first.
std::vector<std::string> listWorlds();
bool deleteWorld(const std::string &name);

// key=value lines (also server.cfg); empty when the file is missing.
std::map<std::string, std::string> readKeys(const std::string &path);
// The number under `key`; missing or invalid: keeps `value`.
template <class T> void readNumber(const std::map<std::string, std::string> &keys, const char *key, T &value)
{
	auto it = keys.find(key);
	if (it == keys.end()) return;
	std::istringstream in(it->second);
	T v;
	if (in >> v && in.eof()) value = v;
}
// Through `<path>.tmp` and a rename.
bool writeFile(const std::string &path, const std::string &bytes);

bool readWorld(const std::string &dir, WorldInfo &out);
bool writeWorld(const std::string &dir, const WorldInfo &info);
// Every saved column (x, z, version, cells).
std::vector<net::Edits> readRegions(const std::string &dir);
bool writeRegion(const std::string &dir, int rx, int rz, const std::vector<net::Edits> &columns);
std::optional<PlayerSave> readPlayer(const std::string &dir, const std::string &username);
bool writePlayer(const std::string &dir, const std::string &username, const PlayerSave &player);

}
