// ft_vox_server: the headless dedicated server (docs/adr/0001-multiplayer.md),
// built without GLFW or GL by `make server`. Settings in server.cfg (written with
// defaults on first run), the world in worlds/<world>/, console commands on stdin.
// `--gen-hash <seed>` prints the hash of the blocks around the client's spawn, to
// check that two machines (Linux, Windows) generate the same world.
#include "ServerCore.hpp"
#include "Seed.hpp"
#include "WorldSave.hpp"
#include <chrono>
#include <csignal>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <random>
#include <sstream>
#include <thread>

bool isWSL() { return false; } // only the client's window code asks

namespace {

constexpr const char *CONFIG_FILE = "server.cfg";
constexpr const char *COMMANDS = "stop, list, kick <name>, reload, time get, time set day|night|<0-86399>, tp <player> <player>|<x y z>";
// Times of day of the client's cycle (DayNightCycle.hpp): 0 sunset, 21000 midnight,
// 42000 sunrise, 64200 noon. "day" is a new world's morning.
constexpr int32_t DAY = 52000, NIGHT = 21000;
std::atomic_bool stopRequested{false};

int genHash(int seed)
{
	// The client's default spawn column; with radius 4 this is the area of
	// tests/determinism.cpp, so seed 42 gives its golden hash.
	const ivec2 center{18, -4};
	const int radius = 4;
	ThreadPool pool(std::max(2u, std::thread::hardware_concurrency()));
	ServerChunks world(uint64_t(int64_t(seed)), pool, radius);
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

struct Settings {
	int port = net::DEFAULT_PORT;
	int maxPlayers = 8;
	std::string world = "world";
	std::string seed; // empty: random, for a new world only
	net::Rules rules;
	float playerDistance = 512.0f;
	int simulationDistance = 8;
	std::string opPassword;
};

Settings readSettings()
{
	Settings s;
	if (!std::filesystem::exists(CONFIG_FILE)) {
		std::ostringstream out;
		out << "# ft_vox_server settings, read at start. --port and --seed override them.\n"
			<< "port=" << s.port << "\n"
			<< "maxPlayers=" << s.maxPlayers << "\n"
			<< "# The world folder under worlds/; created if missing.\n"
			<< "world=" << s.world << "\n"
			<< "# Seed of a new world; empty: random. An existing world keeps its own.\n"
			<< "seed=\n"
			<< "pauseTime=" << s.rules.pauseTime << "\n"
			<< "gravity=" << s.rules.gravity << "\n"
			<< "generation=" << s.rules.generation << "\n"
			<< "tickRate=" << s.rules.tickRate << "\n"
			<< "# Blocks: other players are seen this far.\n"
			<< "playerDistance=" << s.playerDistance << "\n"
			<< "# Columns of 32 blocks around each player where water and lava flow.\n"
			<< "simulationDistance=" << s.simulationDistance << "\n"
			<< "# Players who enter it in game become op (change the rules); empty: nobody.\n"
			<< "opPassword=\n";
		if (save::writeFile(CONFIG_FILE, out.str())) std::cout << "Wrote " << CONFIG_FILE << " with defaults" << std::endl;
	}
	const auto keys = save::readKeys(CONFIG_FILE);
	save::readNumber(keys, "port", s.port);
	save::readNumber(keys, "maxPlayers", s.maxPlayers);
	if (keys.count("world")) s.world = keys.at("world");
	if (keys.count("seed")) s.seed = keys.at("seed");
	int flag;
	flag = s.rules.pauseTime; save::readNumber(keys, "pauseTime", flag); s.rules.pauseTime = flag != 0;
	flag = s.rules.gravity; save::readNumber(keys, "gravity", flag); s.rules.gravity = flag != 0;
	flag = s.rules.generation; save::readNumber(keys, "generation", flag); s.rules.generation = flag != 0;
	save::readNumber(keys, "tickRate", s.rules.tickRate);
	s.rules.tickRate = std::clamp<uint16_t>(s.rules.tickRate, net::Rules::MIN_TICK_RATE, net::Rules::MAX_TICK_RATE);
	save::readNumber(keys, "playerDistance", s.playerDistance);
	save::readNumber(keys, "simulationDistance", s.simulationDistance);
	s.maxPlayers = std::clamp(s.maxPlayers, 1, 256);
	s.simulationDistance = std::clamp(s.simulationDistance, 0, 32);
	if (keys.count("opPassword")) s.opPassword = keys.at("opPassword");
	return s;
}

bool parsePort(const std::string &text, int &port)
{
	if (text.empty() || text.size() > 5 || text.find_first_not_of("0123456789") != std::string::npos) return false;
	port = std::stoi(text);
	return port >= 1 && port <= 65535;
}

// The whole word as a finite number.
bool parseCoordinate(const std::string &text, float &out)
{
	try {
		size_t used = 0;
		out = std::stof(text, &used);
		return used == text.size() && std::isfinite(out) && std::abs(out) < 1e7f;
	} catch (const std::exception &) { return false; }
}

int usage(const char *name)
{
	std::cerr << "usage: " << name << " [--port <port>] [--seed <seed>]\n"
		<< "       " << name << " --gen-hash <seed>" << std::endl;
	return 1;
}

}

int main(int argc, char **argv)
{
	if (argc == 3 && std::string(argv[1]) == "--gen-hash") {
		const auto seed = parseSeed(argv[2]);
		return seed ? genHash(*seed) : usage(argv[0]);
	}
	Settings settings = readSettings();
	const Settings fromFile = settings; // before --port/--seed: what `reload` compares with
	for (int i = 1; i < argc; i += 2) {
		const std::string arg = argv[i];
		if (i + 1 >= argc) return usage(argv[0]);
		if (arg == "--port" && parsePort(argv[i + 1], settings.port)) continue;
		if (arg == "--seed" && parseSeed(argv[i + 1])) { settings.seed = argv[i + 1]; continue; }
		return usage(argv[0]);
	}
	if (!save::validWorldName(settings.world)) {
		std::cerr << "Invalid world name in " << CONFIG_FILE << ": letters, digits, space, - and _ only" << std::endl;
		return 1;
	}

	ServerConfig config;
	config.rules = settings.rules;
	config.maxPlayers = settings.maxPlayers;
	config.playerDistance = settings.playerDistance;
	config.simulationDistance = settings.simulationDistance;
	config.opPassword = settings.opPassword;
	config.saveDir = save::worldDir(settings.world);
	save::WorldInfo info;
	if (save::readWorld(config.saveDir, info)) {
		if (info.generator != net::GENERATOR_VERSION) {
			std::cerr << "World " << settings.world << " was made by generator " << info.generator
				<< ", this server has " << net::GENERATOR_VERSION << std::endl;
			return 1;
		}
		if (!settings.seed.empty() && parseSeed(settings.seed) != std::optional<int>(int(info.seed)))
			std::cout << "World " << settings.world << " exists: keeping its seed " << info.seed << std::endl;
		config.seed = info.seed;
		config.time = info.time;
	} else {
		if (!settings.seed.empty() && !parseSeed(settings.seed)) {
			std::cerr << "Invalid seed in " << CONFIG_FILE << ": " << settings.seed << std::endl;
			return 1;
		}
		std::random_device random;
		config.seed = settings.seed.empty() ? std::uniform_int_distribution<int>(INT_MIN, INT_MAX)(random) : *parseSeed(settings.seed);
		info.seed = config.seed;
		info.rules = config.rules;
		if (!save::writeWorld(config.saveDir, info)) return 1;
		std::cout << "Created world " << settings.world << std::endl;
	}

	ServerCore server(config);
	std::string error;
	if (!server.listen(uint16_t(settings.port), error)) {
		std::cerr << error << std::endl;
		return 1;
	}
	std::cout << "World " << settings.world << " (seed " << config.seed << ") on port " << settings.port
		<< ". Commands: " << COMMANDS << std::endl;

	std::signal(SIGINT, [](int) { stopRequested = true; });
	std::signal(SIGTERM, [](int) { stopRequested = true; });
	// stdin on its own thread: a blocking read would hold the signals' check back.
	std::mutex linesMutex;
	std::deque<std::string> lines;
	std::thread([&] {
		for (std::string line; std::getline(std::cin, line);) {
			std::lock_guard<std::mutex> lock(linesMutex);
			lines.push_back(line);
		}
	}).detach();

	while (!stopRequested) {
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
		std::deque<std::string> todo;
		{
			std::lock_guard<std::mutex> lock(linesMutex);
			todo.swap(lines);
		}
		for (std::string line : todo) {
			if (!line.empty() && line.back() == '\r') line.pop_back();
			if (line == "stop") stopRequested = true;
			else if (line == "list") {
				const auto players = server.players();
				std::cout << players.size() << "/" << config.maxPlayers << " players" << std::endl;
				for (const auto &p : players)
					std::cout << "  " << p.name << "  " << p.pingMs << " ms  (" << int(std::floor(p.position.x)) << ", "
						<< int(std::floor(p.position.y)) << ", " << int(std::floor(p.position.z)) << ")" << std::endl;
			} else if (line.rfind("kick ", 0) == 0) {
				server.kick(line.substr(5), "Kicked by the server");
				std::cout << "Kicking " << line.substr(5) << std::endl;
			} else if (line == "reload") {
				const Settings next = readSettings();
				ServerConfig live = config;
				live.rules = next.rules;
				live.maxPlayers = next.maxPlayers;
				live.playerDistance = next.playerDistance;
				live.opPassword = next.opPassword;
				server.reload(live);
				config = live;
				std::string restart;
				if (next.port != fromFile.port) restart += " port";
				if (next.world != fromFile.world) restart += " world";
				if (next.seed != fromFile.seed) restart += " seed";
				if (next.simulationDistance != fromFile.simulationDistance) restart += " simulationDistance";
				std::cout << "Reloaded " << CONFIG_FILE << ": rules, maxPlayers, playerDistance, opPassword" << std::endl;
				if (!restart.empty()) std::cout << "Changed, applied at the next start:" << restart << std::endl;
			} else if (line.rfind("tp ", 0) == 0) {
				std::istringstream in(line.substr(3));
				std::vector<std::string> words;
				for (std::string w; in >> w;) words.push_back(w);
				glm::vec3 to(0.0f);
				if (words.size() == 2) server.teleport(words[0], words[1], to);
				else if (words.size() == 4 && parseCoordinate(words[1], to.x) && parseCoordinate(words[2], to.y) && parseCoordinate(words[3], to.z))
					server.teleport(words[0], "", to);
				else std::cout << "Usage: tp <player> <player>  or  tp <player> <x> <y> <z>" << std::endl;
			} else if (line == "time get" || line == "time") {
				const int32_t t = server.time();
				std::cout << "Time " << t << " (" << (t >= 42000 ? "day" : "night") << "; 0 sunset, 21000 midnight, 42000 sunrise, 64200 noon)" << std::endl;
			} else if (line.rfind("time set ", 0) == 0) {
				const std::string arg = line.substr(9);
				int32_t t = -1;
				if (arg == "day") t = DAY;
				else if (arg == "night") t = NIGHT;
				else if (!arg.empty() && arg.size() <= 5 && arg.find_first_not_of("0123456789") == std::string::npos)
					t = std::stoi(arg);
				if (t < 0 || t >= 86400) std::cout << "Usage: time set day|night|<0-86399>" << std::endl;
				else server.setTime(t); // logged by the server at the next tick
			} else if (!line.empty())
				std::cout << "Unknown command. Commands: " << COMMANDS << std::endl;
		}
	}
	std::cout << "Saving and stopping" << std::endl;
	return 0; // ~ServerCore saves the world and the players
}
