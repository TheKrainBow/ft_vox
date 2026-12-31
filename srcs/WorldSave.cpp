#include "Version.hpp"
#include "WorldSave.hpp"
#include "Lava.hpp"
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>

namespace fs = std::filesystem;

namespace save {

namespace {

constexpr char REGION_MAGIC[] = "FVR2";
constexpr char LEGACY_REGION_MAGIC[] = "FVR1";

bool readFile(const fs::path &path, std::string &out)
{
	std::ifstream in(path, std::ios::binary);
	if (!in) return false;
	std::ostringstream ss;
	ss << in.rdbuf();
	out = ss.str();
	return true;
}

}

// Through a temporary file, so a crash mid-write leaves the old file whole.
bool writeFile(const std::string &file, const std::string &bytes)
{
	const fs::path path(file);
	std::error_code ec;
	if (path.has_parent_path()) fs::create_directories(path.parent_path(), ec);
	const fs::path tmp = path.string() + ".tmp";
	{
		std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
		if (!out.write(bytes.data(), std::streamsize(bytes.size())) || !out.flush()) {
			std::cerr << "Cannot write " << tmp.string() << std::endl;
			return false;
		}
	}
	fs::rename(tmp, path, ec);
	if (ec) {
		// shortcut: not atomic; only where rename cannot replace a file (some Windows runtimes).
		fs::remove(path, ec);
		fs::rename(tmp, path, ec);
	}
	if (ec) std::cerr << "Cannot write " << path.string() << ": " << ec.message() << std::endl;
	return !ec;
}

std::map<std::string, std::string> readKeys(const std::string &path)
{
	std::map<std::string, std::string> keys;
	std::string text, line;
	if (!readFile(path, text)) return keys;
	std::istringstream in(text);
	while (std::getline(in, line)) {
		if (!line.empty() && line.back() == '\r') line.pop_back();
		const size_t eq = line.find('=');
		if (eq != std::string::npos) keys[line.substr(0, eq)] = line.substr(eq + 1);
	}
	return keys;
}

bool validWorldName(const std::string &name)
{
	if (name.empty() || name.size() > 32 || name.find_first_not_of(' ') == std::string::npos) return false;
	return std::all_of(name.begin(), name.end(), [](char c) {
		return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '-' || c == '_';
	});
}

std::string worldDir(const std::string &name) { return (fs::path(version::dataPath(WORLDS_DIR)) / name).string(); }

std::vector<std::string> listWorlds()
{
	std::vector<std::pair<fs::file_time_type, std::string>> found;
	std::error_code ec;
	for (const auto &entry : fs::directory_iterator(version::dataPath(WORLDS_DIR), ec)) {
		const fs::path cfg = entry.path() / "world.cfg";
		const std::string name = entry.path().filename().string();
		if (validWorldName(name) && fs::exists(cfg, ec)) found.push_back({fs::last_write_time(cfg, ec), name});
	}
	std::sort(found.begin(), found.end(), [](auto &a, auto &b) { return a.first > b.first; });
	std::vector<std::string> names;
	for (auto &f : found) names.push_back(f.second);
	return names;
}

bool deleteWorld(const std::string &name)
{
	if (!validWorldName(name)) return false; // never a path outside WORLDS_DIR
	std::error_code ec;
	fs::remove_all(worldDir(name), ec);
	return !ec;
}

bool readWorld(const std::string &dir, WorldInfo &out)
{
	const auto keys = readKeys((fs::path(dir) / "world.cfg").string());
	if (!keys.count("seed")) return false;
	readNumber(keys, "seed", out.seed);
	readNumber(keys, "generator", out.generator);
	const auto mode = keys.find("defaultGameMode");
	out.defaultGameMode = mode != keys.end() && mode->second == "creative" ? net::GameMode::CREATIVE : net::GameMode::SURVIVAL;
	readNumber(keys, "time", out.time);
	out.time = (out.time % 86400 + 86400) % 86400;
	readNumber(keys, "weatherTicks", out.weatherTicks);
	unsigned weather = out.weather;
	readNumber(keys, "weather", weather);
	out.weather = weather < 8 ? uint8_t(weather) : 0; // weather::Force::COUNT
	readNumber(keys, "weatherUntil", out.weatherUntil);
	readNumber(keys, "skippedTime", out.skippedTime);
	int flag;
	flag = out.rules.pauseTime; readNumber(keys, "pauseTime", flag); out.rules.pauseTime = flag != 0;
	flag = out.rules.gravity; readNumber(keys, "gravity", flag); out.rules.gravity = flag != 0;
	flag = out.rules.generation; readNumber(keys, "generation", flag); out.rules.generation = flag != 0;
	readNumber(keys, "tickRate", out.rules.tickRate);
	out.rules.tickRate = std::clamp<uint16_t>(out.rules.tickRate, net::Rules::MIN_TICK_RATE, net::Rules::MAX_TICK_RATE);
	return true;
}

bool writeWorld(const std::string &dir, const WorldInfo &info)
{
	std::ostringstream out;
	out << "seed=" << info.seed << "\n"
		<< "defaultGameMode=" << (info.defaultGameMode == net::GameMode::CREATIVE ? "creative" : "survival") << "\n"
		<< "generator=" << info.generator << "\n"
		<< "time=" << info.time << "\n"
		<< "weatherTicks=" << info.weatherTicks << "\n"
		<< "weather=" << unsigned(info.weather) << "\n"
		<< "weatherUntil=" << info.weatherUntil << "\n"
		<< "skippedTime=" << info.skippedTime << "\n"
		<< "pauseTime=" << info.rules.pauseTime << "\n"
		<< "gravity=" << info.rules.gravity << "\n"
		<< "generation=" << info.rules.generation << "\n"
		<< "tickRate=" << info.rules.tickRate << "\n";
	return writeFile((fs::path(dir) / "world.cfg").string(), out.str());
}

std::vector<net::Edits> readRegions(const std::string &dir)
{
	std::vector<net::Edits> columns;
	std::error_code ec;
	for (const auto &entry : fs::directory_iterator(fs::path(dir) / "regions", ec)) {
		if (entry.path().extension() != ".bin") continue;
		std::string bytes;
		if (!readFile(entry.path(), bytes) || bytes.size() < 4 || (bytes.compare(0, 4, REGION_MAGIC) != 0 && bytes.compare(0, 4, LEGACY_REGION_MAGIC) != 0)) {
			std::cerr << "Skipping unreadable region " << entry.path().string() << std::endl;
			continue;
		}
		std::vector<net::Edits> region;
		net::Reader r{reinterpret_cast<const uint8_t *>(bytes.data()) + 4, reinterpret_cast<const uint8_t *>(bytes.data()) + bytes.size()};
		// world.cfg can be newer than an untouched region. Each region needs
		// its own terrain version before its simulated flow is safe to replay.
		uint16_t generator = 0;
		if (bytes.compare(0, 4, REGION_MAGIC) == 0) r(generator);
		r(region);
		if (!r.ok || r.p != r.end) {
			std::cerr << "Skipping corrupt region " << entry.path().string() << std::endl;
			continue;
		}
		for (auto &column : region) {
			if (generator != net::GENERATOR_VERSION) {
				auto &cells = column.cells;
				cells.erase(std::remove_if(cells.begin(), cells.end(), [](const net::Edits::Cell &cell) {
					char b = char(cell.block);
					return isLiquid(b) && b != WATER && b != LAVA;
				}), cells.end());
			}
			columns.push_back(std::move(column));
		}
	}
	return columns;
}

bool writeRegion(const std::string &dir, int rx, int rz, const std::vector<net::Edits> &columns)
{
	net::Writer w;
	std::vector<net::Edits> copy = columns; // Writer takes non-const vectors
	w(net::GENERATOR_VERSION);
	w(copy);
	std::string bytes(REGION_MAGIC, 4);
	bytes.append(w.bytes.begin(), w.bytes.end());
	return writeFile((fs::path(dir) / "regions" / ("r." + std::to_string(rx) + "." + std::to_string(rz) + ".bin")).string(), bytes);
}

std::optional<PlayerSave> readPlayer(const std::string &dir, const std::string &username)
{
	const auto keys = readKeys((fs::path(dir) / "players" / (username + ".cfg")).string());
	if (!keys.count("x") || !keys.count("y") || !keys.count("z")) return std::nullopt;
	PlayerSave p;
	readNumber(keys, "x", p.position.x);
	readNumber(keys, "y", p.position.y);
	readNumber(keys, "z", p.position.z);
	readNumber(keys, "yaw", p.yaw);
	readNumber(keys, "pitch", p.pitch);
	// Through int: a uint8_t would be read as a character.
	auto byte = [&keys](const std::string &key, uint8_t &value) {
		int v = value;
		readNumber(keys, key.c_str(), v);
		if (v >= 0 && v <= 255) value = uint8_t(v);
	};
	byte("gamemode", p.gamemode);
	int flying = 0;
	readNumber(keys, "flying", flying);
	p.flying = flying == 1;
	byte("dimension", p.dimension);
	if (p.dimension > 1) p.dimension = 0;
	p.hasInventory = keys.count("slot0");
	for (int i = 0; i < net::INVENTORY_SLOTS; ++i) { // saves of the creative toolbar have 9
		byte("slot" + std::to_string(i), p.inventory.slots[i].block);
		byte("count" + std::to_string(i), p.inventory.slots[i].count);
	}
	// Wear and armour: saves older than crafting have none (new, nothing worn).
	auto word = [&keys](const std::string &key, uint16_t &value) {
		int v = value;
		readNumber(keys, key.c_str(), v);
		if (v >= 0 && v <= 65535) value = uint16_t(v);
	};
	for (int i = 0; i < net::INVENTORY_SLOTS; ++i)
		word("damage" + std::to_string(i), p.inventory.slots[i].damage);
	for (int i = 0; i < net::ARMOR_SLOTS; ++i) {
		byte("armor" + std::to_string(i), p.inventory.armor[i].block);
		p.inventory.armor[i].count = p.inventory.armor[i].block ? 1 : 0;
		word("armorDamage" + std::to_string(i), p.inventory.armor[i].damage);
	}
	for (int i = 0; i < net::BELT_SLOTS; ++i) {
		byte("belt" + std::to_string(i), p.inventory.belt[i].block);
		p.inventory.belt[i].count = p.inventory.belt[i].block ? 1 : 0;
		word("beltDamage" + std::to_string(i), p.inventory.belt[i].damage);
	}
	for (int i = 0; i <= net::CRAFT_SLOTS; ++i) {
		auto &s = i == net::CRAFT_SLOTS ? p.inventory.cursor : p.inventory.craft[i];
		const auto key = "overflow" + std::to_string(i);
		byte(key, s.block);
		byte(key + "count", s.count);
		word(key + "damage", s.damage);
	}
	byte("selected", p.inventory.selected);
	if (!std::isfinite(p.position.x) || !std::isfinite(p.position.y) || !std::isfinite(p.position.z)) return std::nullopt;
	return p;
}

bool writePlayer(const std::string &dir, const std::string &username, const PlayerSave &p)
{
	std::ostringstream out;
	out.precision(17);
	out << "x=" << p.position.x << "\ny=" << p.position.y << "\nz=" << p.position.z
		<< "\nyaw=" << p.yaw << "\npitch=" << p.pitch << "\ngamemode=" << int(p.gamemode)
		<< "\nflying=" << p.flying << "\ndimension=" << int(p.dimension) << "\n";
	for (int i = 0; i < net::INVENTORY_SLOTS; ++i)
		out << "slot" << i << "=" << int(p.inventory.slots[i].block) << "\ncount" << i << "=" << int(p.inventory.slots[i].count)
			<< "\ndamage" << i << "=" << p.inventory.slots[i].damage << "\n";
	for (int i = 0; i < net::ARMOR_SLOTS; ++i)
		out << "armor" << i << "=" << int(p.inventory.armor[i].block) << "\narmorDamage" << i << "=" << p.inventory.armor[i].damage << "\n";
	for (int i = 0; i < net::BELT_SLOTS; ++i)
		out << "belt" << i << "=" << int(p.inventory.belt[i].block) << "\nbeltDamage" << i << "=" << p.inventory.belt[i].damage << "\n";
	for (int i = 0; i <= net::CRAFT_SLOTS; ++i) {
		const auto &s = i == net::CRAFT_SLOTS ? p.inventory.cursor : p.inventory.craft[i];
		if (!s.count) continue;
		const auto key = "overflow" + std::to_string(i);
		out << key << "=" << int(s.block) << "\n" << key << "count=" << int(s.count)
			<< "\n" << key << "damage=" << s.damage << "\n";
	}
	out << "selected=" << int(p.inventory.selected) << "\n";
	return writeFile((fs::path(dir) / "players" / (username + ".cfg")).string(), out.str());
}

}
