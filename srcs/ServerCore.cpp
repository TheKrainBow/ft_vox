#include "ServerCore.hpp"
#include "PlayerFootprint.hpp"
#include "WorldPosition.hpp"
#include "OceanUpdates.hpp"
#include "InventoryActions.hpp"
#include "Placement.hpp"
#include "Lightning.hpp"
#include "Utf8.hpp"
#include "Version.hpp"
#include "WorldSave.hpp"
#include <algorithm>
#include <ctime>
#include <random>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>

using namespace net;

namespace {
int floorDiv(int a, int b) { return a / b - ((a % b != 0) && ((a < 0) != (b < 0))); }
ivec2 columnOf(ivec3 p) { return {floorDiv(p.x, CHUNK_SIZE), floorDiv(p.z, CHUNK_SIZE)}; }
// Server thread only (localtime).
std::string timestamp(const char *format)
{
	const std::time_t now = std::time(nullptr);
	char text[32];
	std::strftime(text, sizeof text, format, std::localtime(&now));
	return text;
}
int regionOf(int column) { return floorDiv(column, save::REGION_COLUMNS); }
std::vector<Edits::Cell> toCells(ivec2 c, const std::vector<std::pair<ivec3, BlockType>> &edits)
{
	std::vector<Edits::Cell> cells;
	for (auto &[p, block] : edits)
		cells.push_back({uint8_t(p.x - c.x * CHUNK_SIZE), uint8_t(p.z - c.y * CHUNK_SIZE), p.y, uint8_t(block)});
	return cells;
}
// What a player may place: building blocks, plants and liquid sources.
bool placeable(BlockType b)
{
	switch (b) {
	case NETHERRACK: case QUARTZ_ORE: case QUARTZ_BLOCK: case NETHER_BRICKS: case SOUL_SAND: case GLOWSTONE:
	case GLASS: case FURNACE: case STONE: case SANDSTONE: case COBBLE: case OBSIDIAN: case DIRT: case GRASS: case SAND: case GRAVEL: case WATER: case LAVA:
	case SNOW: case SPRUCE_LOG: case OAK_LOG: case SAVANNAH_LOG: case SAVANNAH_LOG_X: case SAVANNAH_LOG_Z: case ACACIA_PLANKS:
	case JUNGLE_LOG: case JUNGLE_PLANKS: case LEAF: case SAVANNAH_LEAF: case JUNGLE_LEAF: case CACTUS: case OAK_PLANKS: case SPRUCE_PLANKS: case CRAFTING_TABLE: return true;
	default: return isFlower(b) || isOre(b) || oceanSolid(b);
	}
}
}

ServerCore::ServerCore(const ServerConfig &config, ServerWorld *world) : _config(config)
{
	_realm->_world = world;
	_ownPool = std::make_unique<ThreadPool>(std::max(2u, std::thread::hardware_concurrency()/2));
	_time = _config.time;
	if (!_realm->_world) {
		_ownWorld = std::make_unique<ServerChunks>(uint64_t(_config.seed), *_ownPool, _config.simulationDistance);
		_realm->_world = _ownWorld.get();
	}
	_nether = std::make_unique<ServerChunks>(uint64_t(config.seed), *_ownPool, std::min(config.simulationDistance,4),
		OreGenerationConfig{}, Dimension::Nether);
	_realms[1].id = Dimension::Nether;
	_realms[1]._world = _nether.get();
	load();
	loadOps();
	_thread = std::thread([this] { run(); });
}

ServerCore::~ServerCore()
{
	_running = false;
	_thread.join();
	save();
	for (auto &client : _clients) client->conn->close();
}

void ServerCore::load()
{
	if (_config.saveDir.empty()) return;
	_realms[0].dir = _config.saveDir;
	_realms[1].dir = _config.saveDir + "/nether";
	for (auto &realm : _realms) {
		_realm = &realm;
		loadRealm();
	}
	_realm = &_realms[0];
}

void ServerCore::loadRealm()
{
	if (_realm->dir.empty()) return;
	std::ifstream portals(_realm->dir+"/portals.txt");
	portal::Frame f;
	int axis;
	while (portals >> f.origin.x >> f.origin.y >> f.origin.z >> axis >> f.width >> f.height) {
		if ((axis!=PORTAL_X && axis!=PORTAL_Z) || f.width<2 || f.width>21 || f.height<3 || f.height>21
			|| f.origin.y<1 || f.origin.y+int64_t(f.height)>=settingsFor(_realm->id).height
			|| std::abs(double(f.origin.x))>worldPosition::LIMIT+32 || std::abs(double(f.origin.z))>worldPosition::LIMIT+32) continue;
		f.axis=char(axis);
		_realm->portals.push_back(f);
	}
	_realm->_drops.load(_realm->dir);
	std::ifstream gravity(_realm->dir + "/falling-blocks.txt");
	_realm->_blockGravity.load(gravity);
	// Only restore inventories at furnace positions present in the region edits.
	std::ifstream saved(_realm->dir + "/furnaces.txt");
	std::unordered_map<ivec3, Realm::Furnace, ivec3_hash> states;
	std::string line;
	while (std::getline(saved, line)) {
		std::istringstream row(line);
		ivec3 p;
		Realm::Furnace f;
		if (!(row >> p.x >> p.y >> p.z >> f.remainingMs >> f.durationMs >> f.progressMs)
			|| f.remainingMs > f.durationMs || f.durationMs > furnace::COAL_BLOCK || f.progressMs >= furnace::SMELT_MS) continue;
		bool valid = true;
		for (Slot &s : f.slots) {
			unsigned id, count;
			if (!(row >> id >> count) || id > 255 || count > unsigned(items::maxStack(id)) || (count && !inventory::isItem(id))) {
				valid = false;
				break;
			}
			if (count) s = inventory::item(id, count);
		}
		if (valid && (!f.slots[0].count || furnace::result(f.slots[0].block))
			&& (!f.slots[1].count || furnace::fuelMs(f.slots[1].block))) states[p] = f;
	}
	for (const Edits &e : save::readRegions(_realm->dir)) {
		std::vector<std::pair<ivec3, BlockType>> edits;
		for (const Edits::Cell &cell : e.cells)
			if (cell.x < CHUNK_SIZE && cell.z < CHUNK_SIZE)
				edits.push_back({{e.x * CHUNK_SIZE + cell.x, cell.y, e.z * CHUNK_SIZE + cell.z}, BlockType(cell.block)});
		for (auto &[p, block] : edits) {
			if (block==FIRE) _realm->fires[p]=40;
			if (!isFurnace(block)) continue;
			auto &f = _realm->_furnaces[p];
			if (auto it = states.find(p); it != states.end()) f = it->second;
			f.facing = furnaceFace(block);
			const char value = furnaceBlock(f.facing, f.remainingMs > 0);
			if (block != value) _realm->_unsaved.insert({e.x, e.z});
			block = value;
			if (f.remainingMs || (furnace::processableResult(f) && f.slots[1].count))
				_realm->_activeFurnaces.insert(p);
		}
		_realm->_world->restore({e.x, e.z}, e.version, edits);
	}
}

// shortcut: on the server thread, so a big save stalls one tick; move the file
// writes to a thread if players feel it.
void ServerCore::save()
{
	if (_config.saveDir.empty()) return;
	save::writeWorld(_config.saveDir, {_config.seed, GENERATOR_VERSION, _config.rules, _config.time,
		_config.weatherTicks, _config.weather, _config.weatherUntil, _config.skippedTime, _config.defaultGameMode});
	for (auto &realm : _realms) {
		_realm = &realm;
		saveRealm();
	}
	_realm = &_realms[0];
	for (auto &client : _clients) savePlayer(*client);
}

void ServerCore::saveRealm()
{
	std::error_code ec;
	std::filesystem::create_directories(_realm->dir, ec);
	std::ostringstream portals;
	for (auto &f : _realm->portals)
		portals << f.origin.x << ' ' << f.origin.y << ' ' << f.origin.z << ' ' << int(f.axis)
			<< ' ' << f.width << ' ' << f.height << '\n';
	save::writeFile(_realm->dir+"/portals.txt", portals.str());
	_realm->_drops.save(_realm->dir);
	std::unordered_set<ivec2, ivec2_hash> regions;
	for (ivec2 c : _realm->_unsaved) regions.insert({regionOf(c.x), regionOf(c.y)});
	_realm->_unsaved.clear();
	if (!regions.empty()) {
		std::unordered_map<ivec2, std::vector<Edits>, ivec2_hash> byRegion;
		for (ivec2 c : _realm->_world->editedColumns()) {
			const ivec2 r{regionOf(c.x), regionOf(c.y)};
			if (regions.count(r)) byRegion[r].push_back({c.x, c.y, _realm->_world->version(c), toCells(c, _realm->_world->edits(c))});
		}
		for (ivec2 r : regions) save::writeRegion(_realm->dir, r.x, r.y, byRegion[r]);
	}
	std::ostringstream furnaces;
	for (const auto &[p, f] : _realm->_furnaces) {
		furnaces << p.x << ' ' << p.y << ' ' << p.z << ' ' << f.remainingMs << ' ' << f.durationMs << ' ' << f.progressMs;
		for (const Slot &s : f.slots) furnaces << ' ' << int(s.block) << ' ' << int(s.count);
		furnaces << '\n';
	}
	save::writeFile(_realm->dir + "/furnaces.txt", furnaces.str());
	std::ostringstream gravity;
	_realm->_blockGravity.save(gravity, _tick);
	save::writeFile(_realm->dir + "/falling-blocks.txt", gravity.str());
}

void ServerCore::savePlayer(const Client &client)
{
	if (_config.saveDir.empty() || !client.joined || !client.hasState) return;
	save::PlayerSave p;
	const auto &state = client.departure ? client.departure->state : client.state;
	p.dimension = uint8_t(client.departure ? client.departure->dimension : client.dimension);
	p.position = state.position;
	p.yaw = state.headYaw;
	p.pitch = state.headPitch;
	p.flying = (state.flags & EntityState::FLAG_FLYING) != 0;
	p.gamemode = uint8_t(client.gamemode);
	p.inventory = client.inventory;
	inventory::close(p.inventory); // what the open screen holds is saved in the slots
	save::writePlayer(_config.saveDir, client.name, p);
}

void ServerCore::addConnection(std::unique_ptr<Connection> connection, bool host)
{
	auto client = std::make_unique<Client>();
	client->conn = std::move(connection);
	client->host = client->op = host;
	std::lock_guard<std::mutex> lock(_pendingMutex);
	_pending.push_back(std::move(client));
}

bool ServerCore::listen(uint16_t port, std::string &error)
{
	auto listener = net::TcpListener::open(port, error);
	if (!listener) return false;
	std::unique_ptr<VoiceRelay> voice;
	if (_config.voice) {
		std::string voiceError;
		voice = VoiceRelay::open(port, voiceError);
		log(voice ? "Voice chat on UDP port " + std::to_string(port) : "Voice chat off: " + voiceError);
	}
	std::lock_guard<std::mutex> lock(_pendingMutex);
	_listener = std::move(listener);
	if (voice) _newVoice = std::move(voice);
	_listeningPort = port;
	return true;
}

void ServerCore::setSimulationDistance(int distance)
{
	if (_ownWorld) _ownWorld->setSimulationDistance(distance);
	_nether->setSimulationDistance(std::min(distance, 4));
}

void ServerCore::reload(const ServerConfig &next)
{
	std::lock_guard<std::mutex> lock(_pendingMutex);
	_reload = next;
}

void ServerCore::setTime(int32_t time)
{
	std::lock_guard<std::mutex> lock(_pendingMutex);
	_setTime = time;
}

void ServerCore::teleport(const std::string &name, const std::string &toName, glm::dvec3 to)
{
	std::lock_guard<std::mutex> lock(_pendingMutex);
	_teleports.push_back({name, toName, to});
}

void ServerCore::command(const std::string &line)
{
	std::lock_guard<std::mutex> lock(_pendingMutex);
	_commands.push_back(line);
}

std::vector<std::string> ServerCore::takeHostCommands()
{
	std::lock_guard<std::mutex> lock(_pendingMutex);
	_hostTakesCommands = true;
	std::vector<std::string> lines;
	lines.swap(_hostCommands);
	return lines;
}

void ServerCore::kick(const std::string &name, const std::string &reason)
{
	std::lock_guard<std::mutex> lock(_pendingMutex);
	_kicks.push_back({name, reason});
}

std::vector<PlayerList::Entry> ServerCore::players() const
{
	std::lock_guard<std::mutex> lock(_snapshotMutex);
	return _snapshot.players;
}

static glm::dvec3 playerEye(const EntityState &state)
{
	const float drop = (state.flags & EntityState::FLAG_SNEAKING) ? SNEAK_EYE_DROP : 0.0f;
	return state.position + glm::dvec3(0.0f, EYE_HEIGHT - drop, 0.0f);
}

void ServerCore::run()
{
	auto next = Clock::now();
	auto nextSecond = next + std::chrono::seconds(1);
	auto nextSave = next + SAVE_INTERVAL;
	auto furnaceTime = next;
	while (_running) {
		++_tick;
		const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - furnaceTime);
		furnaceTime += elapsed;
		{
			std::lock_guard<std::mutex> lock(_pendingMutex);
			for (auto &client : _pending) _clients.push_back(std::move(client));
			_pending.clear();
			// Room for every player plus a few still saying Hello: a flood of idle
			// connections cannot grow without bound.
			while (_listener && _clients.size() < size_t(_config.maxPlayers) + 16)
				if (auto conn = _listener->accept()) {
					auto client = std::make_unique<Client>();
					client->conn = std::move(conn);
					_clients.push_back(std::move(client));
				} else
					break;
			for (auto &[name, reason] : _kicks)
				for (auto &client : _clients)
					if (client->joined && client->name == name) {
						client->leaveReason = "kicked: " + reason;
						client->conn->send(encode(Refuse{reason}));
						client->conn->close();
					}
			_kicks.clear();
			if (_reload) {
				Rules r = _reload->rules;
				r.tickRate = std::clamp<uint16_t>(r.tickRate, Rules::MIN_TICK_RATE, Rules::MAX_TICK_RATE);
				const Rules &o = _config.rules;
				const bool rulesChanged = r.pauseTime != o.pauseTime || r.gravity != o.gravity
					|| r.generation != o.generation || r.tickRate != o.tickRate;
				_config.rules = r;
				_config.maxPlayers = _reload->maxPlayers;
				_config.playerDistance = _reload->playerDistance;
				_config.motd = _reload->motd;
				_reload.reset();
				if (rulesChanged) broadcast(encode(_config.rules));
				log("Settings reloaded");
			}
			if (_newVoice) {
				_voice = std::move(_newVoice);
				for (auto &client : _clients)
					if (client->joined) sendVoiceSetup(*client);
			}
			for (const Teleport &t : _teleports) doTeleport(t, nullptr);
			_teleports.clear();
			if (_setTime) {
				jumpTime(*_setTime, true);
				_setTime.reset();
				broadcast(encode(timeMessage()));
				log("Time set to " + std::to_string(_config.time));
			}
		}
		std::vector<std::string> commands;
		{
			std::lock_guard<std::mutex> lock(_pendingMutex);
			commands.swap(_commands);
		}
		for (const std::string &line : commands) runCommand(line, nullptr);
		for (auto &client : _clients) {
			_realm = &_realms[int(client->dimension)];
			if (!client->deferred.empty()) retryDeferred(*client);
			receive(*client);
			if (!client->joined && Clock::now() - client->connected > HANDSHAKE_TIMEOUT) {
				client->leaveReason = "no Hello within " + std::to_string(HANDSHAKE_TIMEOUT.count()) + " s";
				client->conn->close();
			}
		}
		const size_t before = _clients.size();
		for (auto &client : _clients)
			if (client->conn->closed()) {
				savePlayer(*client);
				if (!client->statusQuery) logLeave(*client);
				if (client->joined) broadcast(encode(Chat{0, "", client->name + " left the server."}), client.get());
			}
		_clients.erase(std::remove_if(_clients.begin(), _clients.end(),
			[](const std::unique_ptr<Client> &c) { return c->conn->closed(); }), _clients.end());
		_playerCount = std::count_if(_clients.begin(), _clients.end(), [](const auto &c) { return c->joined; });
		for (auto &client : _clients)
			if (client->joined && client->hasState && !client->awaitingAck) stepTravel(*client);
		stepViews();
		for (auto &realm : _realms) {
			_realm = &realm;
			updateCenters();
			if (realm._centers.empty() && realm._outbox.empty()) continue;
			stepFire();
			stepFurnaces(elapsed.count());
			_realm->_drops.step(*_realm->_world, 1.0 / std::max<int>(1, _config.rules.tickRate));
			auto changed = _realm->_world->stepLiquids();
			// The host already sees the final block, and a new flow can cool before
			// clients ever see lava. Send the effect from the committed tick.
			for (auto &[p, block] : changed) {
				if (block != STONE && block != COBBLE && block != OBSIDIAN) continue;
				for (auto &client : _clients) {
					if (client->dimension!=realm.id || !client->joined || !client->hasState) continue;
					const glm::dvec3 d = playerEye(client->state) - (glm::dvec3(p) + 0.5);
					if (glm::dot(d, d) < 32 * 32)
						client->conn->send(encode(Extinguish{p.x, p.y, p.z}));
				}
			}
			_realm->_world->stepLeaves(changed);
			for (auto &[p, block] : changed) recordChange(p, block);
			stepBreaks();
			BlockGravity::Snapshot falling;
			for (auto &[p, block] : _realm->_blockGravity.step(*_realm->_world, _tick, falling)) recordChange(p, block);
			if (realm.id==Dimension::Overworld) stepLightning();
			flushEdits();
			for (auto &client : _clients) {
				if (client->dimension!=realm.id || !client->table || !isFurnace(openStation(*client))) continue;
				const ivec3 p = *client->table;
				client->conn->send(encode(FurnaceSync{p.x, p.y, p.z, _realm->_furnaces[p], client->clickSequence}));
			}
			sendFallingBlocks(falling);
			syncDrops();
		}
		_realm = &_realms[0];
		updateVoice();
		if (Clock::now() >= nextSave) {
			save();
			nextSave = Clock::now() + SAVE_INTERVAL;
		}

		if (!_config.rules.pauseTime) {
			_config.time = (_config.time + 6) % 86400; // the client's day cycle step per tick
			++_config.weatherTicks;
		}
		if (_config.weather && _config.weatherUntil && _config.weatherTicks >= _config.weatherUntil) {
			_config.weather = 0;
			_config.weatherUntil = 0;
			broadcast(encode(timeMessage()));
			log("The forced weather ended");
		}
		_time = _config.time;
		const auto now = Clock::now();
		if (now >= nextSecond || _clients.size() != before) {
			broadcast(encode(timeMessage()));
			const PlayerList list = playerList();
			broadcast(encode(list));
			{
				std::lock_guard<std::mutex> lock(_snapshotMutex);
				_snapshot = list;
			}
			if (now >= nextSecond) {
				nextSecond = now + std::chrono::seconds(1);
				for (auto &client : _clients)
					if (client->joined) {
						client->pingSent = now;
						client->conn->send(encode(Ping{++client->pingSequence}));
					}
			}
		}
		next += std::chrono::microseconds(1000000 / std::max<int>(1, _config.rules.tickRate));
		if (next < now) next = now; // after a stall, do not race to catch up
		std::this_thread::sleep_until(next);
	}
}

void ServerCore::receive(Client &client)
{
	std::vector<uint8_t> bytes;
	client.conn->receive(bytes);
	client.framer.push(bytes.data(), bytes.size());
	Msg type;
	std::vector<uint8_t> payload;
	for (;;) {
		const Framer::Result r = client.framer.next(type, payload);
		if (r == Framer::NONE) return;
		if (r == Framer::BAD || !handle(client, type, payload)) {
			if (client.leaveReason.empty()) client.leaveReason = "broke the protocol";
			client.conn->close();
			return;
		}
	}
}

// False: the peer broke the protocol, drop it.
bool ServerCore::handle(Client &client, Msg type, const std::vector<uint8_t> &payload)
{
	if (!client.joined) {
		if (type == Msg::Status && payload.empty()) {
			client.statusQuery = true;
			client.conn->send(encode(StatusReply{version::current(), _config.motd, uint16_t(_playerCount.load()),
				uint16_t(_config.maxPlayers)}));
			return false; // closes once the reply is queued, like a refusal
		}
		Hello hello;
		return type == Msg::Hello && decode(payload, hello) && join(client, hello);
	}
	_realm = &_realms[int(client.dimension)];
	// The stream is ordered. Gameplay input waits for acknowledgement,
	// but both dimension-scoped loaders can continue subscribing.
	if (type==Msg::Travel) {
		Travel m;
		if (!decode(payload,m) || m.dimension!=uint8_t(client.dimension)) return false;
		if (!client.awaitingAck) return false;
		client.awaitingAck=false;
		client.departure.reset();
		savePlayer(client);
		return true;
	}
	if (client.awaitingAck && type != Msg::Subscribe && type != Msg::Unsubscribe) return true;
	switch (type) {
	case Msg::CrossPortal: {
		CrossPortal cross;
		if (!decode(payload, cross)) return false;
		if (!crossPortal(client, cross)) {
			// A predicted crossing raced a broken frame. Keep the source
			// authoritative until the client restores its retained world.
			client.views = {};
			_refreshWindows = true;
			client.awaitingAck = true;
			client.conn->send(encode(Travel{uint8_t(client.dimension),client.state.position,client.state.headYaw}));
		}
		return true;
	}
	case Msg::EntityState: {
		EntityState state;
		if (!decode(payload, state)) return false;
		onState(client, state);
		return true;
	}
	case Msg::Time: {
		Time time;
		if (!decode(payload, time)) return false;
		if (client.op) {
			jumpTime(time.value, false); // the numpad: small steps either way
			broadcast(encode(timeMessage()));
		}
		return true;
	}
	case Msg::Rules: {
		Rules rules;
		if (!decode(payload, rules)) return false;
		if (client.op) {
			rules.tickRate = std::clamp<uint16_t>(rules.tickRate, Rules::MIN_TICK_RATE, Rules::MAX_TICK_RATE);
			_config.rules = rules;
			broadcast(encode(rules));
		}
		return true;
	}
	case Msg::Subscribe: {
		Subscribe m;
		if (!decode(payload, m)) return false;
		if (m.dimension > 1) return false;
		_realm = &_realms[m.dimension];
		auto &columns = m.dimension == uint8_t(client.dimension) ? client.subscribed : client.standby;
		const ivec2 c{m.x, m.z};
		if (!columns.insert(c).second) return true;
		if (columns.size() > MAX_SUBSCRIPTIONS) return false;
		const std::vector<Edits::Cell> cells = toCells(c, _realm->_world->edits(c));
		if (!cells.empty()) sendEdits(client, c, cells);
		return true;
	}
	case Msg::Unsubscribe: {
		Unsubscribe m;
		if (!decode(payload, m)) return false;
		if (m.dimension > 1) return false;
		auto &columns = m.dimension == uint8_t(client.dimension) ? client.subscribed : client.standby;
		columns.erase({m.x, m.z});
		return true;
	}
	case Msg::Ping: {
		Ping m;
		if (!decode(payload, m)) return false;
		if (m.sequence == client.pingSequence)
			client.pingMs = uint16_t(std::min<long long>(65535,
				std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - client.pingSent).count()));
		return true;
	}
	case Msg::Chat: {
		Chat m;
		if (!decode(payload, m)) return false;
		onChat(client, m.text);
		return true;
	}
	case Msg::SelectSlot: {
		SelectSlot m;
		if (!decode(payload, m)) return false;
		client.inventory.selected = m.slot % TOOLBAR_SLOTS;
		return true;
	}
	case Msg::InventoryClick: {
		InventoryClick m;
		if (!decode(payload, m)) return false;
		if (m.action == inventory::RESTORE) {
			if (!client.pendingBar.receive(client.inventory, m, client.gamemode == GameMode::CREATIVE)) {
				client.clickSequence = m.sequence;
				syncInventory(client);
			}
			return true;
		}
		client.pendingBar.next = 0;
		const auto station = openStation(client);
		auto *oven = isFurnace(station) ? &_realm->_furnaces[*client.table] : nullptr;
		inventory::Screen screen{client.inventory, client.gamemode == GameMode::CREATIVE, station == CRAFTING_TABLE, oven};
		Slot dropped;
		const bool dropping = m.action == inventory::DROP_ONE || m.action == inventory::DROP_STACK;
		if ((!dropping || (client.hasState && std::abs(client.state.position.y) < 1e7)) && screen.apply(m, dropped)) {
			if (oven) _realm->_activeFurnaces.insert(*client.table);
			if (dropped.count) {
				const double yaw = glm::radians(double(client.state.headYaw)), pitch = glm::radians(double(client.state.headPitch));
				const glm::dvec3 dir(-std::cos(pitch) * std::sin(yaw), std::sin(pitch), -std::cos(pitch) * std::cos(yaw));
				_realm->_drops.toss(playerEye(client.state), dir, dropped);
				client.throwPending = true;
			}
		}
		if (m.action == inventory::CLOSE) client.table.reset();
		client.clickSequence = m.sequence;
		syncInventory(client); // also when refused: the client's guess is replaced
		return true;
	}
	case Msg::BreakStart: {
		BreakStart m;
		if (!decode(payload, m)) return false;
		const ivec3 p{m.x, m.y, m.z};
		if (client.breaking != p) {
			client.breaking = p;
			client.breakingSince = _tick;
		}
		return true;
	}
	case Msg::OpenTable: {
		OpenTable m;
		if (!decode(payload, m)) return false;
		client.table = ivec3{m.x, m.y, m.z}; // checked at each click (openStation)
		return true;
	}
	case Msg::BreakStop: {
		BreakStop m;
		if (!decode(payload, m)) return false;
		client.breaking.reset();
		return true;
	}
	case Msg::DebugLog:
	case Msg::DebugInfo: {
		DebugLog m; // DebugInfo has the same fields
		if (!decode(payload, m)) return false;
		if (_config.debugLogs) writeDebug(client, m.lines, type == Msg::DebugInfo);
		return true;
	}
	case Msg::EditRequest: {
		EditRequest m;
		if (!decode(payload, m)) return false;
		if (m.dimension!=uint8_t(client.dimension)) return true;
		onEdit(client, m);
		return true;
	}
	default:
		return false;
	}
}

// False after a refusal: the connection closes once the Refuse is queued.
bool ServerCore::join(Client &client, const Hello &hello)
{
	std::string reason;
	if (hello.protocol != PROTOCOL_VERSION)
		reason = "Version mismatch: this server runs " + version::current() + ", you have 1." + std::to_string(hello.protocol)
			+ ".x: start a 1." + std::to_string(PROTOCOL_VERSION) + ".x version from the launcher";
	else if (!validUsername(hello.username))
		reason = "Invalid name: 1 to 16 letters, digits or _";
	else if (std::any_of(_clients.begin(), _clients.end(), [&](const auto &c) { return c->joined && c->name == hello.username; }))
		reason = "The name " + hello.username + " is already playing";
	else if (int(_playerCount) >= _config.maxPlayers)
		reason = "The server is full";
	if (!reason.empty()) {
		client.leaveReason = "refused: " + reason;
		client.conn->send(encode(Refuse{reason}));
		return false;
	}
	client.joined = true;
	client.id = _nextId++;
	client.name = hello.username;
	client.op = client.host || _ops.count(client.name);
	++_playerCount;
	Welcome welcome;
	bool flying = false;
	welcome.seed = _config.seed;
	welcome.playerId = client.id;
	client.gamemode = _config.defaultGameMode;
	client.inventory = inventory::defaultInventory();
	if (!_config.saveDir.empty())
		if (auto saved = save::readPlayer(_config.saveDir, client.name)) {
			welcome.saved = true;
			welcome.dimension = saved->dimension;
			client.dimension = Dimension(saved->dimension);
			welcome.position = worldPosition::bounded(saved->position);
			welcome.yaw = saved->yaw;
			welcome.pitch = saved->pitch;
			flying = saved->flying;
			if (saved->hasInventory) client.inventory = inventory::sanitize(saved->inventory);
			// shortcut: spectator loads as creative until it is played (docs/TODO.md)
			client.gamemode = saved->gamemode == uint8_t(GameMode::SURVIVAL) ? GameMode::SURVIVAL : GameMode::CREATIVE;
		}
	welcome.gamemode = uint8_t(client.gamemode);
	welcome.inventory = client.inventory;
	client.conn->send(encode(welcome));
	if (client.op) client.conn->send(encode(Op{true}));
	client.conn->send(encode(_config.rules));
	if (flying) client.conn->send(encode(Fly{true}));
	client.conn->send(encode(timeMessage()));
	std::random_device random;
	client.voiceToken = (uint64_t(random()) << 32) ^ random();
	sendVoiceSetup(client);
	broadcast(encode(playerList()));
	broadcast(encode(Chat{0, "", client.name + " joined the server."}), &client);
	log(client.name + " joined with " + version::name(hello.protocol, hello.patch == 0xFFFF ? -1 : hello.patch)
		+ " from " + client.conn->describe() + " (" + std::to_string(_playerCount) + "/"
		+ std::to_string(_config.maxPlayers) + ")");
	return true;
}

BlockType ServerCore::openStation(const Client &client) const
{
	if (!client.table || !client.hasState || !_realm->_world->isReady(columnOf(*client.table))) return AIR;
	if (glm::length(glm::dvec3(*client.table) + 0.5 - playerEye(client.state)) > REACH) return AIR;
	return _realm->_world->getBlock(*client.table);
}

void ServerCore::stepFurnaces(uint64_t elapsedMs)
{
	for (auto it = _realm->_activeFurnaces.begin(); it != _realm->_activeFurnaces.end();) {
		const ivec3 p = *it;
		auto &f = _realm->_furnaces.at(p);
		const bool lit = f.remainingMs > 0;
		furnace::advance(f, elapsedMs);
		if (lit != (f.remainingMs > 0)) {
			const char block = furnaceBlock(f.facing, f.remainingMs > 0);
			_realm->_world->setBlock(p, block);
			publishBlock(p, block);
		}
		if (f.remainingMs || !elapsedMs) ++it;
		else it = _realm->_activeFurnaces.erase(it);
	}
}

void ServerCore::onState(Client &client, EntityState state)
{
	state.position = worldPosition::bounded(state.position);
	state.id = client.id;
	state.type = 0;
	const Inventory &inv = client.inventory;
	state.held = inv.slots[inv.selected].block;
	for (int i = 0; i < BELT_SLOTS; ++i) state.belt[i] = inv.belt[i].block;
	for (int i = 0; i < ARMOR_SLOTS; ++i) state.armor[i] = inv.armor[i].block;
	const int sword = inventory::bestSword(inv);
	state.back = sword >= 0 && sword != inv.selected ? inv.slots[sword].block : 0;
	if (state.beltInUse > BELT_SLOTS) state.beltInUse = 0;
	const auto now = Clock::now();
	if (client.hasState) {
		const float dt = std::chrono::duration<float>(now - client.stateTime).count();
		if (glm::length(state.position - client.state.position) > MAX_SPEED * (dt + SPEED_SLACK_SECONDS)) {
			client.conn->send(encode(client.state)); // snap back to the last accepted position
			return;
		}
	}
	state.flags &= ~EntityState::FLAG_THROW;
	if (client.throwPending) {
		state.flags |= EntityState::FLAG_THROW;
		client.throwPending = false;
	}
	client.state = state;
	client.hasState = true;
	client.stateTime = now;
	const std::vector<uint8_t> bytes = encode(state);
	for (auto &other : _clients)
		if (other->dimension==client.dimension && other.get() != &client && other->joined && other->hasState
			&& glm::length(other->state.position - state.position) <= _config.playerDistance)
			other->conn->send(bytes);
}

// Checks the request (docs/adr/0001-multiplayer.md): reach, column loaded here, a
// placed block touches a non-air block. Refused: the sender gets the real block back.
// The host's edits are not checked: it owns the server, and its edit is already in
// the blocks the server shares with it (HostWorld); it is only recorded.
// In order; an edit whose column is still missing holds back the ones after it.
// shortcut: one that times out is dropped and the client keeps its guess until it
// reloads the column; only if the server cannot generate a column in 10 s.
void ServerCore::retryDeferred(Client &client)
{
	const auto now = Clock::now();
	size_t done = 0;
	for (; done < client.deferred.size(); ++done) {
		const auto &[m, until] = client.deferred[done];
		if (!_realm->_world->isReady(columnOf({m.x, m.y, m.z}))) {
			if (now < until) break;
			continue;
		}
		const EditRequest request = m;
		onEdit(client, request);
	}
	client.deferred.erase(client.deferred.begin(), client.deferred.begin() + done);
}

void ServerCore::onEdit(Client &client, const EditRequest &m)
{
	const ivec3 p{m.x, m.y, m.z};
	const BlockType block = isFurnace(BlockType(m.block)) ? FURNACE : BlockType(m.block);
	const BlockType placed = block == FURNACE ? furnaceBlock(placement::furnaceFacing(p, client.state.position)) : block;
	const ivec2 c = columnOf(p);
	const bool creative = client.gamemode == GameMode::CREATIVE;
	Slot &held = client.inventory.slots[client.inventory.selected];
	// Survival places what the selected slot holds and breaks only by hitting (BreakStart).
	const uint8_t item = uint8_t(isTorch(block) ? TORCH : oceanItem(block));
	const bool owned = (creative || (block != AIR &&
									 held.block == (isVine(block)		 ? VINE
													: isAcaciaLog(block) ? SAVANNAH_LOG
																		 : item) &&
									 !inventory::empty(held))) &&
					   (block == AIR || inventory::isBlock(item)); // items are never placed
	auto use = [&] {
		if (creative || block == AIR) return;
		if (--held.count == 0) held = {};
		syncInventory(client);
	};
	const bool occupied = block != AIR && (_realm->_blockGravity.occupies(p) ||
		std::any_of(_clients.begin(), _clients.end(), [&](const auto &other) {
			return other->dimension==client.dimension && other->joined && other->hasState && placement::playerOccupies(p, other->state.position,
				(other->state.flags & EntityState::FLAG_SNEAKING) ? SNEAK_HEIGHT : PLAYER_HEIGHT);
		}));
	if (client.host && client.dimension==Dimension::Overworld && block!=FIRE && !isPortal(block) && !isTorch(block)
		&& (!_ownWorld || client.subscribed.empty())) {
		// Legacy local hosts without subscriptions report edits directly.
		if (block != AIR && (occupied || !client.hasState)) {
			if (!creative) syncInventory(client);
			return;
		}
		edit(p, placed);
		if (block == AIR) dropUnsupported(p);
		if (owned) use();
		return;
	}
	// Not generated here yet (a player edits right after joining): checked once it is.
	if (!_realm->_world->isReady(c)) {
		if (client.deferred.size() < MAX_DEFERRED) client.deferred.push_back({m, Clock::now() + DEFER_TIMEOUT});
		return;
	}
	const BlockType current = _realm->_world->getBlock(p);
	const glm::dvec3 eye = playerEye(client.state);
	bool reachable = client.hasState && p.y>0 && p.y<settingsFor(client.dimension).height
		&& (client.dimension==Dimension::Overworld || current!=BEDROCK) && glm::length(glm::dvec3(p)+0.5-eye)<=REACH;
	if (reachable && block==FIRE && inventory::usable(held)==items::FLINT_STEEL && ignite(client,p)) return;
	if (reachable && isWater(block) && settingsFor(client.dimension).evaporate) {
		sendToColumn(c,encode(Extinguish{p.x,p.y,p.z}));
		reachable=false;
	}
	bool ok = owned && reachable && block!=FIRE && !isPortal(block);
	if (block == AIR)
		ok = ok && current != AIR && (!isLiquid(current) || waterlogged(current));
	else {
		bool touches = false;
		for (ivec3 d : {ivec3(1, 0, 0), ivec3(-1, 0, 0), ivec3(0, 1, 0), ivec3(0, -1, 0), ivec3(0, 0, 1), ivec3(0, 0, -1)})
			touches = touches || _realm->_world->getBlock(p + d) != AIR;
		if (isTorch(block)) {
			const auto support = p-placement::torchNormals[torchFace(block)];
			ok = ok && current==AIR && ocean::substrate(_realm->_world->getBlock(support));
		}
		ok = ok && !occupied && (placeable(block) || block == BEDROCK) && touches && (current == AIR || isLiquid(current) || isFlower(current));
	}
	if (!ok) {
		sendEdits(client, c, {{uint8_t(p.x - c.x * CHUNK_SIZE), uint8_t(p.z - c.y * CHUNK_SIZE), p.y, uint8_t(current)}});
		if (!creative) syncInventory(client); // undoes the client's guess
		return;
	}
	edit(p, placed);
	if (block == AIR) dropUnsupported(p);
	use();
}

// Survival breaking: each block hit gains 1 / (breakSeconds x tick rate) per player
// hitting it each tick. The first hitter's tool determines the world drop.
// Progress ends when nobody hits it. Stages go to the column's subscribers.
void ServerCore::stepBreaks()
{
	std::unordered_map<ivec3, std::vector<Client *>, ivec3_hash> hitters;
	for (auto &client : _clients) {
		if (client->dimension!=_realm->id || !client->breaking) continue;
		const ivec3 p = *client->breaking;
		const glm::dvec3 eye = playerEye(client->state);
		if (!client->joined || client->gamemode != GameMode::SURVIVAL || !client->hasState
			|| !_realm->_world->isReady(columnOf(p)) || glm::length(glm::dvec3(p) + 0.5 - eye) > REACH
			|| inventory::breakSeconds(_realm->_world->getBlock(p)) < 0.0f)
			continue; // kept: it may come in reach or load
		hitters[p].push_back(client.get());
	}
	auto progress = [this](ivec3 p, uint8_t stage) {
		sendToColumn(columnOf(p), encode(BreakProgress{p.x, p.y, p.z, stage}));
	};
	for (auto it = _realm->_breaks.begin(); it != _realm->_breaks.end();)
		if (!hitters.count(it->first)) {
			progress(it->first, BreakProgress::NONE);
			it = _realm->_breaks.erase(it);
		} else
			++it;
	for (auto &[p, who] : hitters) {
		const BlockType block = _realm->_world->getBlock(p);
		Realm::Break &b = _realm->_breaks[p];
		if (b.block != block && !(isFurnace(b.block) && isFurnace(block))) b = {block, 0.0f, BreakProgress::NONE};
		// Each hitter adds what its own tool gives.
		for (const Client *c : who) {
			const float seconds = inventory::breakSeconds(block, inventory::toolIdFor(c->inventory, block));
			b.progress += seconds <= 0.0f ? 1.0f : 1.0f / (seconds * std::max<int>(1, _config.rules.tickRate));
		}
		if (b.progress < 1.0f) {
			const uint8_t stage = uint8_t(std::min<int>(BreakProgress::STAGES - 1, int(b.progress * BreakProgress::STAGES)));
			if (stage != b.stage) progress(p, b.stage = stage);
			continue;
		}
		FurnaceState contents;
		if (isFurnace(block)) contents = _realm->_furnaces[p];
		edit(p, AIR);
		dropUnsupported(p, true);
		progress(p, BreakProgress::NONE);
		_realm->_breaks.erase(p);
		Client *first = *std::min_element(who.begin(), who.end(),
			[](const Client *a, const Client *b) { return a->breakingSince < b->breakingSince; });
		for (Client *c : who) c->breaking.reset(); // each starts the next block itself
		// The first hitter's tool (in the hand or from the belt) decides the drop and wears.
		int belt;
		Slot &tool = inventory::toolFor(first->inventory, block, belt);
		const uint8_t id = inventory::usable(tool);
		uint8_t drop = inventory::canHarvest(block, id) ? inventory::dropOf(block) : uint8_t(AIR);
		const int uses = inventory::wearOf(block, id);
		inventory::wear(tool, uses, belt >= 0);
		if (block==GRAVEL && _lightningRandom()%10==0) drop=items::FLINT;
		if (drop != AIR) _realm->_drops.mined(p, inventory::item(drop, block==GLOWSTONE ? 2+_lightningRandom()%3 : 1));
		for (const Slot &s : contents.slots)
			if (!inventory::empty(s)) _realm->_drops.mined(p, s);
		if (uses) syncInventory(*first);
	}
}

void ServerCore::syncInventory(Client &client, bool pickup)
{
	client.conn->send(encode(InventorySync{client.inventory, client.clickSequence, pickup}));
}

void ServerCore::setGameMode(Client &who, GameMode mode)
{
	who.pendingBar.next = 0;
	who.gamemode = mode;
	who.breaking.reset();
	who.conn->send(encode(GameModeSet{uint8_t(mode)}));
	syncInventory(who);
}

// The host shares the server's blocks, so it subscribes to nothing: it gets them all.
void ServerCore::sendToColumn(ivec2 c, const std::vector<uint8_t> &bytes)
{
	for (auto &client : _clients)
		if (client->dimension==_realm->id && client->joined && (client->host || client->subscribed.count(c))) client->conn->send(bytes);
}

// Side effects of a break: a cactus column or a plant above it loses its support
// (plants stand only on sand, dirt, grass or cactus, so no need to know what broke).
void ServerCore::dropUnsupported(ivec3 broken, bool survival)
{
	ivec3 q = broken + ivec3(0, 1, 0);
	const BlockType above = _realm->_world->getBlock(q);
	auto remove = [&] {
		edit(q, AIR);
		if (survival && inventory::dropOf(above)) _realm->_drops.mined(q, inventory::item(inventory::dropOf(above)));
	};
	if (above == CACTUS)
		for (; _realm->_world->getBlock(q) == CACTUS; ++q.y) remove();
	else if (isFlower(above) && !isTorch(above) && !isVine(above) && !oceanDecoration(above))
		remove();
}

void ServerCore::edit(ivec3 p, BlockType block)
{
	if (block == AIR || block == WATER || oceanDecoration(block))
		block = ocean::placed(block, _realm->_world->getBlock(p));
	if (block == TALL_BASE) {
		const ivec3 top = p + ivec3(0, 1, 0);
		if (_realm->_world->getBlock(top) != WATER) return;
		_realm->_world->setBlock(p, block);
		_realm->_world->setBlock(top, TALL_TOP);
		recordChange(top, TALL_TOP);
	} else
		_realm->_world->setBlock(p, block);
	recordChange(p, block);
}

void ServerCore::publishBlock(ivec3 p, BlockType block)
{
	const ivec2 col = columnOf(p);
	_realm->_unsaved.insert(col);
	_realm->_outbox[col].push_back({uint8_t(p.x - col.x * CHUNK_SIZE), uint8_t(p.z - col.y * CHUNK_SIZE), p.y, uint8_t(block)});
}

void ServerCore::recordChange(ivec3 p, BlockType block)
{
	// Only frame sides and interior cells participate. Erase before clearing
	// the interior so a replacement (including flowing water) survives.
	if (!_realm->portals.empty()) {
		for (auto it=_realm->portals.begin(); it!=_realm->portals.end(); ++it) {
			if (!it->contains(p,true) || block==(it->contains(p) ? it->axis : OBSIDIAN)) continue;
			auto frame=*it;
			_realm->portals.erase(it);
			frame.each([&](ivec3 q, char value) {
				if (q==p || value==OBSIDIAN) return;
				_realm->_world->setBlock(q,AIR);
				publishBlock(q,AIR);
			});
			break;
		}
	}
	if (block==FIRE && _realm->_world->getBlock(p-ivec3(0,1,0))!=NETHERRACK)
		_realm->fires[p]=_tick+40+_tick%60;
	else _realm->fires.erase(p);
	if (isFurnace(block)) _realm->_furnaces[p].facing = furnaceFace(block);
	else if (_realm->_furnaces.erase(p)) _realm->_activeFurnaces.erase(p);
	if (_realm->_spawnFeetY && p.y >= *_realm->_spawnFeetY - 1 && p.x >= -1 && p.x <= 0 && p.z >= -1 && p.z <= 0)
		_realm->_spawnFeetY.reset();
	_realm->_blockGravity.notify(p, _tick);
	const ivec2 c = columnOf(p);
	publishBlock(p, block);
	ocean::update(
		p,
		[&](ivec3 q) -> char {
			if (columnOf(q) != c && !_realm->_world->isReady(columnOf(q))) return WATER_UNKNOWN;
			return _realm->_world->getBlock(q);
		},
		[&](ivec3 q, char value) {
			if (isTorch(_realm->_world->getBlock(q)))
				_realm->_drops.mined(q, inventory::item(uint8_t(TORCH)));
			_realm->_world->setBlock(q, value);
			_realm->_blockGravity.notify(q, _tick);
			publishBlock(q, value);
		});
}

void ServerCore::sendEdits(Client &client, ivec2 c, const std::vector<Edits::Cell> &cells, uint32_t version)
{
	// A column can hold more edits than one message carries.
	constexpr size_t PER_MESSAGE = 100000;
	for (size_t i = 0; i < cells.size(); i += PER_MESSAGE) {
		Edits m{c.x, c.y, version, {}, uint8_t(_realm->id)};
		m.cells.assign(cells.begin() + i, cells.begin() + std::min(cells.size(), i + PER_MESSAGE));
		client.conn->send(encode(m));
	}
}

void ServerCore::syncDrops()
{
	for (auto &c : _clients)
		if (c->dimension == _realm->id && c->joined && c->hasState && _realm->_drops.collect(c->state.position, c->inventory))
			syncInventory(*c, true);
	for (auto &c : _clients) {
		if (c->dimension!=_realm->id || !c->joined || !c->hasState) continue;
		auto visible = _realm->_drops.visible(c->state.position);
		if (visible == c->lastDrops) continue; // settled piles need no traffic
		c->lastDrops = std::move(visible);
		ItemDrops batch;
		auto it = c->lastDrops.begin();
		do {
			const auto end = it + std::min<ptrdiff_t>(4096, c->lastDrops.end() - it);
			batch.instances.assign(it, end);
			c->conn->send(encode(batch));
			batch.first = false;
			it = end;
		} while (it != c->lastDrops.end());
	}
}

void ServerCore::sendFallingBlocks(const BlockGravity::Snapshot &snapshot)
{
	for (auto &client : _clients) {
		if (client->dimension!=_realm->id || !client->joined) continue;
		FallingBlocks batch;
		constexpr size_t batchSize = 4096;
		for (const auto &[column, instances] : snapshot) {
			if ((!client->host || _ownWorld) && !client->subscribed.count(column)) continue;
			for (const auto &instance : instances) {
				batch.instances.push_back(instance);
				if (batch.instances.size() == batchSize) {
					client->conn->send(encode(batch));
					batch.first = false;
					batch.instances.clear();
				}
			}
		}
		const bool visible = !batch.first || !batch.instances.empty();
		if (!batch.instances.empty() || (!visible && client->sawFallingBlocks))
			client->conn->send(encode(batch));
		client->sawFallingBlocks = visible;
	}
}

void ServerCore::flushEdits()
{
	for (auto &[c, cells] : _realm->_outbox)
		for (auto &client : _clients)
			if (client->joined && (client->dimension == _realm->id ? client->subscribed : client->standby).count(c))
				sendEdits(*client, c, cells, std::max(1u, _realm->_world->version(c)));
	_realm->_outbox.clear();
}

// The server generates (and flows liquids) around every player.
namespace {
// At exactly (0,0) the player's feet straddle four blocks. Standing above
// the highest surface leaves the entire hitbox clear, including the head.
const ivec2 spawnFootprint[] = {{0, 0}, {-1, 0}, {0, -1}, {-1, -1}};

std::optional<int> spawnFeetY(ServerWorld &world)
{
	int feet = 0;
	for (ivec2 xz : spawnFootprint) {
		const auto top = world.surfaceY(xz);
		if (!top) return std::nullopt;
		feet = std::max(feet, *top + 1);
	}
	return feet;
}
}

void ServerCore::updateCenters()
{
	std::vector<ivec2> centers;
	bool loadingSpawn = false;
	for (const auto &c : _clients) {
		if (!c->joined) continue;
		if (c->dimension!=_realm->id) {
			if (c->journey) {
				auto p = ivec3(glm::floor(c->journey->ideal));
				for (int dx : {-20,0,20}) for (int dz : {-20,0,20})
					centers.push_back(columnOf(p+ivec3(dx,0,dz)));
				for (auto &f : _realm->portals) {
					auto delta = f.nearest(c->journey->ideal)-c->journey->ideal;
					if (glm::length(glm::dvec2(delta.x,delta.z)) > (_realm->id==Dimension::Nether ? 16 : 128)) continue;
					centers.push_back(columnOf(f.cell(-1,0)));
					centers.push_back(columnOf(f.cell(f.width,0)));
				}
			}
			continue;
		}
		if (c->awaitingSpawn && !loadingSpawn) {
			if (!_realm->_spawnFeetY) _realm->_spawnFeetY = spawnFeetY(*_realm->_world);
			if (_realm->_spawnFeetY) doTeleport({c->name, "", {0, *_realm->_spawnFeetY, 0}}, c.get());
			else loadingSpawn = true;
		}
		if (c->hasState)
			centers.push_back({int(std::floor(c->state.position.x / CHUNK_SIZE)), int(std::floor(c->state.position.z / CHUNK_SIZE))});
	}
	// Ask the generation worker for the origin even if everyone is far away.
	if (loadingSpawn) {
		if (_config.simulationDistance == 0)
			centers.insert(centers.end(), std::begin(spawnFootprint), std::end(spawnFootprint));
		else
			centers.push_back({0, 0});
	}
	if (centers == _realm->_centers) return;
	_realm->_centers = centers;
	_realm->_world->setCenters(centers);
}

PlayerList ServerCore::playerList() const
{
	PlayerList list;
	for (const auto &c : _clients)
		if (c->joined && !c->conn->closed())
			list.players.push_back({c->id, c->name, c->pingMs, c->state.position});
	return list;
}

// Appends to logs/<name>/<session start>.log, each line stamped with the server's time.
void ServerCore::writeDebug(Client &client, const std::vector<std::string> &lines, bool info)
{
	if (client.debugFull) return;
	if (!client.debugLog.is_open()) {
		// Safe in a path: join() let only names of letters, digits and _ in (validUsername).
		const std::filesystem::path dir = std::filesystem::path(_config.logDir) / client.name;
		std::error_code ec;
		std::filesystem::create_directories(dir, ec);
		client.debugLog.open(dir / (timestamp("%Y-%m-%d_%H-%M-%S") + ".log"), std::ios::app);
		if (!client.debugLog) {
			client.debugFull = true;
			return log("Cannot write the debug log of " + client.name + " in " + dir.string());
		}
		log(client.name + " sends debug logs to " + dir.string());
	}
	const std::string stamp = "[" + timestamp("%H:%M:%S") + "] ";
	std::string text;
	if (info) text += stamp + "==== debug info ====\n";
	for (const std::string &line : lines) text += stamp + utf8::clean(line, MAX_STRING) + "\n";
	if (info) text += stamp + "====\n";
	if (client.debugBytes + text.size() > _config.debugLogCap) {
		client.debugFull = true;
		text = stamp + "[truncated: the session's debug log is full]\n";
	}
	client.debugBytes += text.size();
	client.debugLog << text << std::flush; // flushed: readable with tail -f
}

// Valid UTF-8 without control characters, trimmed, at most Chat::MAX_TEXT bytes.
void ServerCore::onChat(Client &client, std::string text)
{
	const auto now = Clock::now();
	client.chatTokens = std::min(CHAT_BURST, client.chatTokens + std::chrono::duration<float>(now - client.chatTime).count());
	client.chatTime = now;
	text = utf8::clean(text, Chat::MAX_TEXT);
	text.erase(0, text.find_first_not_of(' '));
	text.erase(text.find_last_not_of(' ') + 1);
	if (text.empty()) return;
	if (client.chatTokens < 1.0f) return reply(&client, "You are sending messages too fast");
	client.chatTokens -= 1.0f;
	if (text[0] == '/') {
		if (!client.op) return reply(&client, "Only ops can use commands");
		log(client.name + " ran " + text);
		return runCommand(text.substr(1), &client);
	}
	log("<" + client.name + "> " + text);
	broadcast(encode(Chat{client.id, client.name, text, client.op}));
}

void ServerCore::reply(Client *to, const std::string &line)
{
	if (to) to->conn->send(encode(Chat{0, "", line}));
	else log(line);
}

ServerCore::Client *ServerCore::findPlayer(const std::string &name)
{
	for (auto &client : _clients)
		if (client->joined && !client->conn->closed() && client->name == name) return client.get();
	return nullptr;
}

void ServerCore::runCommand(const std::string &line, Client *from)
{
	std::istringstream in(line);
	std::vector<std::string> words;
	for (std::string w; in >> w;) words.push_back(w);
	if (words.empty()) return;
	const std::string &cmd = words[0];
	const std::string by = from ? from->name : "the server";
	auto number = [](const std::string &text, auto &out) {
		try {
			size_t used = 0;
			out = std::stod(text, &used);
			return used == text.size() && std::isfinite(out) && std::abs(out) < 1e7f;
		} catch (const std::exception &) { return false; }
	};
	if (cmd=="lightning" && from && from->dimension==Dimension::Nether)
		return reply(from,"There are no storms here.");
	if (cmd=="dimension" && from && from->hasState && std::abs(from->state.position.y)<1e6) {
		from->journey = Client::Journey{portal::convert(from->state.position, from->dimension==Dimension::Overworld),
			0, Clock::now()+std::chrono::seconds(30)};
		return;
	}
	if (cmd == "list") {
		reply(from, std::to_string(_playerCount) + "/" + std::to_string(_config.maxPlayers) + " players");
		for (const auto &c : _clients)
			if (c->joined && !c->conn->closed())
				reply(from, "  " + c->name + (c->op ? " (op)" : "") + "  " + std::to_string(c->pingMs) + " ms  ("
					+ std::to_string(int(std::floor(c->state.position.x))) + ", " + std::to_string(int(std::floor(c->state.position.y)))
					+ ", " + std::to_string(int(std::floor(c->state.position.z))) + ")");
	} else if (cmd == "say" && words.size() > 1) {
		const std::string text = line.substr(line.find("say") + 4);
		log("[" + by + "] " + text);
		broadcast(encode(Chat{0, "", "[" + by + "] " + text}));
	} else if (cmd == "kick" && words.size() == 2) {
		Client *who = findPlayer(words[1]);
		if (!who) return reply(from, "No player named " + words[1]);
		if (who->host) return reply(from, "The host cannot be kicked");
		const std::string reason = "Kicked by " + by;
		who->leaveReason = "kicked: " + reason;
		who->conn->send(encode(Refuse{reason}));
		who->conn->close();
		if (from) reply(from, "Kicked " + who->name);
	} else if ((cmd == "op" || cmd == "deop") && words.size() == 2) {
		setOp(words[1], cmd == "op", from);
	} else if (cmd == "fly" && words.size() == 2) {
		Client *who = findPlayer(words[1]);
		if (!who) return reply(from, "No player named " + words[1]);
		const bool on = !(who->state.flags & EntityState::FLAG_FLYING);
		who->conn->send(encode(Fly{on}));
		log(by + (on ? " made " : " stopped ") + who->name + (on ? " fly" : " flying"));
		if (from && from != who) reply(from, who->name + (on ? " can fly" : " no longer flies"));
	} else if (cmd == "gamemode" && (words.size() == 3 || (words.size() == 2 && from))) {
		if (words[1] != "survival" && words[1] != "creative") return reply(from, "Usage: gamemode survival|creative [name]");
		Client *who = words.size() == 3 ? findPlayer(words[2]) : from;
		if (!who) return reply(from, "No player named " + words[2]);
		setGameMode(*who, words[1] == "survival" ? GameMode::SURVIVAL : GameMode::CREATIVE);
		log(by + " set " + who->name + " to " + words[1]);
		who->conn->send(encode(Chat{0, "", "Your gamemode is now " + words[1]}));
		if (from && from != who) reply(from, who->name + " is now in " + words[1]);
	} else if (cmd == "time" && (words.size() == 1 || (words.size() == 2 && words[1] == "get"))) {
		const int32_t t = _config.time;
		reply(from, "Time " + std::to_string(t) + " (" + (t >= 42000 ? "day" : "night") + "; 0 sunset, 21000 midnight, 42000 sunrise, 64200 noon)");
	} else if (cmd == "time" && words.size() == 3 && words[1] == "set") {
		// The client's cycle (DayNightCycle.hpp): "day" is a new world's morning.
		const std::string &arg = words[2];
		int32_t t = -1;
		if (arg == "day") t = 52000;
		else if (arg == "night") t = 21000;
		else if (arg.size() <= 5 && arg.find_first_not_of("0123456789") == std::string::npos) t = std::stoi(arg);
		if (t < 0 || t >= 86400) return reply(from, "Usage: time set day|night|<0-86399>");
		jumpTime(t, true);
		_time = t;
		broadcast(encode(timeMessage()));
		log("Time set to " + std::to_string(t) + " by " + by);
		if (from) reply(from, "Time set to " + std::to_string(t));
	} else if (cmd == "weather" && words.size() == 1) {
		std::string line = "Weather " + std::string(weather::forceName(weather::Force(_config.weather)));
		if (_config.weather && _config.weatherUntil)
			line += " for " + std::to_string((_config.weatherUntil - _config.weatherTicks) / (60 * weather::TICKS_PER_SECOND) + 1) + " more min";
		line += ", clock " + std::to_string(_config.weatherTicks / weather::TICKS_PER_SECOND) + " s";
		if (from && from->hasState) {
			const weather::Clock clock{_config.weatherTicks, weather::Force(_config.weather), _config.weatherUntil};
			const glm::vec3 p = from->state.position;
			line += "; here: " + weather::describe(weatherMap().at(weather::regionOf(p.x), weather::regionOf(p.z), clock));
		}
		reply(from, line);
	} else if (cmd == "weather" && (words.size() == 2 || words.size() == 3)) {
		int force = -1;
		for (int f = 0; f < int(weather::Force::COUNT); ++f)
			if (words[1] == weather::forceName(weather::Force(f))) force = f;
		float minutes = 0.0f;
		if (force < 0 || (words.size() == 3 && (force == 0 || !number(words[2], minutes) || minutes <= 0.0f || minutes > 100000.0f)))
			return reply(from, "Usage: weather [clear|cloudy|rain|storm|cumulus|stratus|altocumulus [minutes]|auto]");
		_config.weather = uint8_t(force);
		_config.weatherUntil = words.size() == 3 ? _config.weatherTicks + uint64_t(minutes * 60.0f * weather::TICKS_PER_SECOND) : 0;
		broadcast(encode(timeMessage()));
		const std::string what = force ? std::string(words[1]) + (words.size() == 3 ? " for " + words[2] + " min" : "") : "auto";
		log("Weather set to " + what + " by " + by);
		if (from) reply(from, "Weather set to " + what);
	} else if (cmd == "spawn" && words.size() == 1) {
		if (!from) return reply(from, "spawn is for players");
		from->awaitingSpawn = true;
	} else if (cmd == "tp" && words.size() == 3) {
		doTeleport({words[1], words[2], {}}, from);
	} else if (cmd == "tp") {
		const bool self = words.size() == 4 && from;
		const size_t i = self ? 1 : 2;
		glm::dvec3 to;
		if (words.size() != i + 3 || !number(words[i], to.x) || !number(words[i + 1], to.y) || !number(words[i + 2], to.z))
			return reply(from, from ? "Usage: tp <player> <player>  or  tp [player] <x> <y> <z>"
			                        : "Usage: tp <player> <player>  or  tp <player> <x> <y> <z>");
		doTeleport({self ? from->name : words[1], "", to}, from);
	} else if (cmd == "lightning" && (words.size() <= 2 || words.size() == 4)) {
		glm::ivec3 block;
		std::string where;
		if (words.size() == 1) { // the block the op aims at
			if (!from) return reply(from, "Usage: lightning <name>  or  lightning <x> <y> <z>");
			const float yaw = glm::radians(from->state.headYaw), pitch = glm::radians(from->state.headPitch);
			const glm::vec3 dir(-std::cos(pitch) * std::sin(yaw), std::sin(pitch), -std::cos(pitch) * std::cos(yaw)); // Camera::getDirection
			if (!lightning::aimedBlock([&](int bx, int by, int bz) { return int(_realm->_world->getBlock({bx, by, bz})); },
					playerEye(from->state), dir, lightning::AIM_DISTANCE, block))
				return reply(from, "No block in sight");
			where = "the block " + from->name + " aims at";
		} else if (words.size() == 2) { // on the player: the bolt ends at their feet
			const Client *target = findPlayer(words[1]);
			if (!target) return reply(from, "No player named " + words[1]);
			block = glm::ivec3(glm::floor(target->state.position)) - glm::ivec3(0, 1, 0);
			where = target->name;
		} else { // a position, as tp takes it: the bolt ends there
			glm::vec3 at;
			if (!number(words[1], at.x) || !number(words[2], at.y) || !number(words[3], at.z) || at.y < -64.0f || at.y > 2000.0f)
				return reply(from, "Usage: lightning <x> <y> <z>");
			block = glm::ivec3(glm::floor(at)) - glm::ivec3(0, 1, 0);
			where = words[1] + " " + words[2] + " " + words[3];
		}
		commandStrike(block);
		log("Lightning on " + where + " by " + by);
		if (from) reply(from, "Lightning on " + where);
	} else if (cmd == "broadcast" && words.size() == 1) {
		if (!from) return reply(from, "broadcast is for players: their voice to everyone");
		from->broadcasting = !from->broadcasting;
		log(from->name + (from->broadcasting ? " broadcasts their voice" : " stopped broadcasting"));
		reply(from, from->broadcasting ? "Broadcast on: everyone hears you" : "Broadcast off: only players near you hear you");
	} else if ((cmd == "stop" || cmd == "reload") && words.size() == 1 && from) {
		std::lock_guard<std::mutex> lock(_pendingMutex);
		if (!_hostTakesCommands) return reply(from, cmd + " works on a dedicated server only");
		_hostCommands.push_back(cmd);
		reply(from, cmd == "stop" ? "Stopping the server" : "Reloading server.cfg");
	} else
		reply(from, "Commands: " + COMMANDS);
}

net::Time ServerCore::timeMessage() const
{
	return Time{_config.time, _config.weatherTicks, _config.weather, _config.weatherUntil, _config.skippedTime};
}

// forward: to the next such time (/time set day skips to the coming morning);
// otherwise the shortest way, back or forth.
void ServerCore::jumpTime(int32_t to, bool forward)
{
	to = (to % 86400 + 86400) % 86400;
	int32_t jump = ((to - _config.time) % 86400 + 86400) % 86400;
	if (!forward && jump >= 43200) jump -= 86400;
	// The weather follows the jump either way (6 units a tick), down to its clock's
	// start; what it cannot take (the remainder, before 0) the moon phase counts alone.
	const int64_t ticks = std::max<int64_t>(jump / 6, -int64_t(_config.weatherTicks));
	_config.weatherTicks = uint64_t(int64_t(_config.weatherTicks) + ticks);
	_config.skippedTime += jump - ticks * 6;
	_config.time = to;
}

void ServerCore::doTeleport(const Teleport &t, Client *from)
{
	Client *who = findPlayer(t.name);
	const Client *target = t.toName.empty() ? nullptr : findPlayer(t.toName);
	if (!who) return reply(from, "tp: no player named " + t.name);
	if (!t.toName.empty() && (!target || !target->hasState)) return reply(from, "tp: no player named " + t.toName + " in game");
	if (target && target->dimension!=who->dimension) return reply(from,"That player is in another dimension.");
	const glm::dvec3 to = worldPosition::bounded(target ? target->state.position : t.to);
	who->awaitingSpawn = false;
	who->state.id = who->id;
	who->state.position = to;
	who->state.velocity = glm::vec3(0.0f);
	who->hasState = true;
	who->stateTime = Clock::now();
	// Its own id: the client moves there, as for a refused move. States it sent
	// before getting this fail the speed check and are snapped back here.
	who->conn->send(encode(who->state));
	const std::string where = (target ? target->name + " " : "") + "(" + std::to_string(int(std::floor(to.x))) + ", "
		+ std::to_string(int(std::floor(to.y))) + ", " + std::to_string(int(std::floor(to.z))) + ")";
	log("Teleported " + who->name + " to " + where + (from ? " (by " + from->name + ")" : ""));
	if (from) reply(from, "Teleported " + who->name + " to " + where);
}

// Ops are kept by name, also for players who are not here.
void ServerCore::setOp(const std::string &name, bool op, Client *from)
{
	if (!validUsername(name)) return reply(from, "Invalid name: " + name);
	Client *who = findPlayer(name);
	if (!op && who && who->host) return reply(from, "The host is always op");
	if (op) _ops.insert(name);
	else _ops.erase(name);
	saveOps();
	if (who && who->op != op) {
		who->op = op;
		who->conn->send(encode(Op{op}));
		who->conn->send(encode(Chat{0, "", op ? "You are now op" : "You are no longer op"}));
	}
	const std::string by = from ? " by " + from->name : "";
	log(name + (op ? " is now op" : " is no longer op") + by);
	if (from) reply(from, name + (op ? " is now op" : " is no longer op"));
}

void ServerCore::loadOps()
{
	if (_config.saveDir.empty()) return;
	std::ifstream in(_config.saveDir + "/ops.txt");
	for (std::string name; std::getline(in, name);) {
		if (!name.empty() && name.back() == '\r') name.pop_back();
		if (validUsername(name)) _ops.insert(name);
	}
}

void ServerCore::saveOps() const
{
	if (_config.saveDir.empty()) return;
	std::string text;
	for (const std::string &name : _ops) text += name + "\n";
	save::writeFile(_config.saveDir + "/ops.txt", text);
}

void ServerCore::log(const std::string &line) const
{
	std::cout << "[" << timestamp("%H:%M:%S") << "] " << line << std::endl;
}

void ServerCore::logLeave(const Client &client) const
{
	const std::string who = client.joined ? client.name + " (" + client.conn->describe() + ")" : client.conn->describe();
	if (client.joined)
		log(who + " left: " + (client.leaveReason.empty() ? "connection closed" : client.leaveReason));
	else
		log(who + " disconnected before joining: " + (client.leaveReason.empty() ? "connection closed" : client.leaveReason));
}

weather::RegionMap &ServerCore::weatherMap()
{
	if (!_weatherMap) _weatherMap = std::make_unique<weather::RegionMap>(_config.seed);
	return *_weatherMap;
}

// Each second: the cumulonimbus regions within STORM_RADIUS of a player. Each tick:
// the active one flashes with a chance of one per MEAN_FLASH_SECONDS.
void ServerCore::stepLightning()
{
	const int rate = std::max<int>(1, _config.rules.tickRate);
	if (_tick % uint64_t(rate) == 0) {
		_storms.clear();
		std::set<std::pair<int64_t, int64_t>> seen;
		const weather::Clock clock{_config.weatherTicks, weather::Force(_config.weather), _config.weatherUntil};
		for (const auto &c : _clients) {
			if (c->dimension!=Dimension::Overworld || !c->joined || c->conn->closed()) continue;
			const int64_t px = weather::regionOf(c->state.position.x), pz = weather::regionOf(c->state.position.z);
			for (int64_t rz = pz - lightning::STORM_RADIUS; rz <= pz + lightning::STORM_RADIUS; ++rz)
				for (int64_t rx = px - lightning::STORM_RADIUS; rx <= px + lightning::STORM_RADIUS; ++rx) {
					if (!seen.insert({rx, rz}).second) continue;
					const weather::Region r = weatherMap().at(rx, rz, clock);
					if (r.type == weather::CloudType::CUMULONIMBUS && r.cover > 0.3f)
						_storms.push_back({rx, rz, r.base, r.top, r.ground});
				}
		}
	}
	std::vector<glm::vec2> players;
	for (const auto &c : _clients)
		if (c->dimension==Dimension::Overworld && c->joined && !c->conn->closed())
			players.push_back({float(c->state.position.x), float(c->state.position.z)});
	if (_storms.empty() || players.empty())
		return;
	const float regionSize = float(weather::REGION_SIZE);
	// The player nearest a storm cell's centre, and how many regions away.
	auto nearest = [&](const Storm &s, glm::vec2 &player) {
		const glm::vec2 centre = (glm::vec2(float(s.rx), float(s.rz)) + 0.5f) * regionSize;
		float best = INFINITY;
		for (const glm::vec2 &p : players)
			if (glm::distance(p, centre) < best)
				best = glm::distance(p, centre), player = p;
		return best / regionSize;
	};
	glm::vec2 player = players[0];
	// One storm cell flashes at a time, for STORM_CELL_SECONDS; the cells over the
	// players are picked most.
	// shortcut: one cell for the whole server, so players far apart share it; one per player group if that shows.
	auto active = std::find_if(_storms.begin(), _storms.end(), [&](const Storm &s) { return s.rx == _cellX && s.rz == _cellZ; });
	if (active == _storms.end() || _tick >= _cellUntil) {
		std::vector<float> weights;
		for (const Storm &s : _storms)
			weights.push_back(lightning::cellWeight(nearest(s, player)));
		active = _storms.begin() + std::discrete_distribution<size_t>(weights.begin(), weights.end())(_lightningRandom);
		_cellX = active->rx, _cellZ = active->rz;
		_cellUntil = _tick + uint64_t(rate) * uint64_t(lightning::STORM_CELL_SECONDS);
	}
	std::uniform_real_distribution<float> unit(0.0f, 1.0f);
	if (unit(_lightningRandom) >= 1.0f / (lightning::MEAN_FLASH_SECONDS * float(rate)))
		return;
	const Storm &s = *active;
	const bool ground = unit(_lightningRandom) < lightning::GROUND_SHARE;
	glm::vec2 at = (glm::vec2(float(s.rx), float(s.rz)) + glm::vec2(unit(_lightningRandom), unit(_lightningRandom))) * regionSize;
	if (nearest(s, player) < lightning::NEAR_PLAYER_REGIONS) { // around the player under it, now and then on them
		const float u1 = unit(_lightningRandom), u2 = unit(_lightningRandom);
		at = ground && unit(_lightningRandom) < lightning::DIRECT_HIT_SHARE ? player : lightning::nearPoint(player, u1, u2);
	}
	flash(s, ground, at.x, at.y);
}

void ServerCore::commandStrike(glm::ivec3 block)
{
	// From the storm over it if there is one (its cloud gathers the charge), else from
	// a cloud base made up 80 blocks over the block.
	const weather::Clock clock{_config.weatherTicks, weather::Force(_config.weather), _config.weatherUntil};
	const int64_t rx = weather::regionOf(float(block.x)), rz = weather::regionOf(float(block.z));
	const weather::Region r = weatherMap().at(rx, rz, clock);
	const bool cloud = r.cover > 0.3f && r.base > float(block.y) + 20.0f && r.base - float(block.y) < 1000.0f;
	const float base = cloud ? r.base : std::max(float(block.y) + 80.0f, float(OCEAN_HEIGHT + 120));
	flash({rx, rz, base, cloud ? r.top : base + 300.0f, float(block.y)}, true, float(block.x) + 0.5f, float(block.z) + 0.5f,
		block.y, lightning::COMMAND_LEAD_MS);
}

void ServerCore::flash(const Storm &storm, bool ground, float x, float z, std::optional<int> block, uint16_t leadMs)
{
	std::uniform_real_distribution<float> unit(0.0f, 1.0f);
	net::Lightning l;
	l.kind = ground ? net::Lightning::GROUND : net::Lightning::IN_CLOUD;
	l.x = int32_t(std::floor(x)), l.z = int32_t(std::floor(z));
	l.cloudBase = storm.base;
	l.seed = uint32_t(_lightningRandom());
	if (ground) {
		const int from = int(std::floor(storm.base));
		l.y = block ? *block : lightning::strikeHeight([&](int bx, int by, int bz) { return int(_realm->_world->getBlock({bx, by, bz})); },
			l.x, l.z, from, int(std::lround(storm.ground)));
		l.leadMs = leadMs ? leadMs : uint16_t(2000.0f + 1000.0f * unit(_lightningRandom)); // time to see it coming and run
	} else {
		l.y = int32_t(storm.base + (0.2f + 0.5f * unit(_lightningRandom)) * (storm.top - storm.base));
		l.leadMs = uint16_t(150.0f + 650.0f * unit(_lightningRandom));
	}
	const std::vector<uint8_t> bytes = encode(l);
	for (auto &client : _clients) {
		if (!client->joined || client->dimension!=Dimension::Overworld) continue;
		const glm::vec2 d(client->state.position.x - x, client->state.position.z - z);
		if (glm::length(d) < lightning::SEND_DISTANCE) client->conn->send(bytes);
	}
}

void ServerCore::broadcast(const std::vector<uint8_t> &bytes, const Client *except)
{
	for (auto &client : _clients)
		if (client->joined && client.get() != except) client->conn->send(bytes);
}

void ServerCore::sendVoiceSetup(Client &client)
{
	if (_voice) client.conn->send(encode(VoiceSetup{_voice->port(), client.voiceToken, uint16_t(_config.voiceDistance)}));
}

// Who the voice relay serves, each tick.
void ServerCore::updateVoice()
{
	if (!_voice) return;
	std::vector<VoiceRelay::Peer> peers;
	for (const auto &client : _clients)
		if (client->joined && !client->conn->closed())
			peers.push_back({client->id, client->voiceToken, client->state.position, client->hasState, client->broadcasting, uint8_t(client->dimension)});
	_voice->setPeers(peers, _config.voiceDistance);
}

void ServerCore::activate(const portal::Frame &frame)
{
	frame.each([&](ivec3 p, char b) {
		if (_realm->_world->getBlock(p) != b) edit(p, b);
	});
	_realm->portals.push_back(frame);
}

bool ServerCore::ignite(Client &client, ivec3 p)
{
	auto read = [&](ivec3 q) { return _realm->_world->getBlock(q); };
	if (read(p) != AIR) return false;
	char support = read(p - ivec3(0, 1, 0));
	if (support == AIR || isFlower(support) || isLiquid(support)) return false;
	if (auto frame = portal::detect(p, read))
		activate(*frame);
	else
		edit(p, FIRE);
	if (client.gamemode != GameMode::CREATIVE) {
		inventory::wear(client.inventory.slots[client.inventory.selected], 1, false);
		syncInventory(client);
	}
	return true;
}

void ServerCore::stepFire()
{
	if (_tick % 10) return;
	std::vector<ivec3> expired;
	for (auto it = _realm->fires.begin(); it != _realm->fires.end();) {
		auto p = it->first;
		if (it->second > _tick || !_realm->_world->isReady(columnOf(p))) {
			++it;
			continue;
		}
		if (_realm->_world->getBlock(p) == FIRE && _realm->_world->getBlock(p - ivec3(0, 1, 0)) != NETHERRACK)
			expired.push_back(p);
		it = _realm->fires.erase(it);
	}
	for (auto p : expired)
		edit(p, AIR);
}

bool ServerCore::crossPortal(Client &c, const CrossPortal &m)
{
	if (!c.hasState || c.journey || m.dimension != uint8_t(c.dimension)) return false;
	const auto dt = std::chrono::duration<double>(Clock::now()-c.stateTime).count();
	if (glm::length(m.before-c.state.position) + glm::length(m.after-m.before) > MAX_SPEED*(dt+SPEED_SLACK_SECONDS)
		|| glm::length(m.after-m.before) > 8.) return false;
	auto &source = _realms[int(c.dimension)];
	auto &target = _realms[1-int(c.dimension)];
	auto find = [](Realm &r, glm::dvec3 center) -> const portal::Frame* {
		for (auto &f : r.portals) if (f.center() == center) {
			bool valid = true;
			f.each([&](ivec3 p,char b) { if (r._world->getBlock(p) != b) valid = false; });
			if (valid) return &f;
		}
		return nullptr;
	};
	const auto *from = find(source,m.entrance), *to = find(target,m.destination);
	const double height = c.state.flags & EntityState::FLAG_SNEAKING ? SNEAK_HEIGHT : PLAYER_HEIGHT;
	if (!from || !to || !portal::crosses(*from,m.before,m.after,height)) return false;
	if (std::none_of(c.views.begin(),c.views.end(),[&](const auto &v) {
		return v && v->entrance == m.entrance && v->exit == m.destination &&
			v->axis == from->axis && v->exitAxis == to->axis;
	})) return false;
	// isReady includes the eight neighbouring columns. Even the widest
	// gate plus the maximum step fits in that area. Requiring another
	// ring around each foot would reject a step straddling a chunk seam.
	if (!target._world->isReady(columnOf(ivec3(glm::floor(to->center()))))) return false;
	const auto feet = portal::through(*from,*to,m.after,height);
	PlayerFootprint bounds(feet);
	for (int x=bounds.x0;x<=bounds.x1;++x) for (int z=bounds.z0;z<=bounds.z1;++z)
		for (int y=int(std::floor(feet.y+EPS)); y<feet.y+height-.0001; ++y) {
			ivec3 p{x,y,z};
			auto b = target._world->getBlock(p);
			if (!playerPassable(b) || isLava(b)) return false;
		}
	_realm = &target;
	c.state.headYaw = m.yaw;
	transfer(c,feet,portal::turn(from->axis,to->axis),true);
	return true;
}

// The development command still supports an arbitrary cold destination.
void ServerCore::stepTravel(Client &c)
{
	if (!c.journey) return;
	if (Clock::now() > c.journey->deadline) {
		c.journey.reset();
		reply(&c, "No safe destination was ready. Leave the portal and try again.");
		return;
	}
	_realm = &_realms[c.dimension == Dimension::Overworld ? 1 : 0];
	arrive(c);
}

// Preload nearby exits even before first contact. The registry and safe-site
// search are shared with travel. Only changed exit volumes go over the wire.
void ServerCore::stepViews()
{
	// On a crossing send the reverse window in the same tick, before
	// updateCenters can evict the terrain behind the player.
	if (!_refreshWindows && _tick % std::max(1, int(_config.rules.tickRate) / 3)) return;
	_refreshWindows = false;
	static_assert(PortalView::SIDE == CHUNK_SIZE * 3);
	std::vector<ivec2> centers[2];
	for (auto &client : _clients) {
		auto &c = *client;
		if (!c.joined || !c.hasState) continue;
		auto &source = _realms[int(c.dimension)];
		const int target = 1 - int(c.dimension);
		_realm = &_realms[target];
		auto &world = *_realm->_world;
		std::vector<std::pair<double, size_t>> nearby;
		for (size_t i = 0; i < source.portals.size(); ++i) {
			auto &f = source.portals[i];
			double d = glm::length(f.nearest(c.state.position) - c.state.position);
			if (d <= 48.) nearby.emplace_back(d, i);
		}
		std::sort(nearby.begin(), nearby.end());
		for (int slot = 0; slot < PortalView::SLOTS; ++slot) {
			auto &cache = c.views[slot];
			PortalView msg;
			msg.slot = slot;
			msg.dimension = uint8_t(c.dimension);
			auto release = [&] {
				if (cache) c.conn->send(encode(msg));
				cache.reset();
			};
			if (size_t(slot) >= nearby.size()) {
				release();
				continue;
			}
			auto &f = source.portals[nearby[slot].second];
			const auto ideal = portal::convert(f.center(), target == 1);
			auto keep = [&](ivec3 p) {
				auto col = columnOf(p);
				auto &list = centers[target];
				if (std::find(list.begin(), list.end(), col) == list.end()) list.push_back(col);
			};
			bool candidate = false;
			for (auto &other : _realm->portals) {
				auto delta = other.nearest(ideal) - ideal;
				if (glm::length(glm::dvec2(delta.x,delta.z)) > (target ? 16 : 128)) continue;
				candidate = true;
				keep(other.cell(-1,0));
				keep(other.cell(other.width,0));
			}
			if (!candidate) {
				ivec3 p(glm::floor(ideal));
				for (int dx : {-20,0,20}) for (int dz : {-20,0,20}) keep(p + ivec3(dx,0,dz));
			}
			auto dest = destination(ideal, f.axis, c.state.headYaw);
			if (!dest) {
				release();
				continue;
			}
			keep(ivec3(glm::floor(dest->center())));
			ivec3 corner = (ivec3(glm::floor(dest->center() / double(CHUNK_SIZE))) - 1) * CHUNK_SIZE;
			Client::View key{f.center(), dest->center(), f.axis, dest->axis, f.width, f.height, {}};
			for (int i = 0; i < 9; ++i)
				key.versions[i] = world.version(columnOf(corner) + ivec2(i%3, i/3));
			if (cache && cache->same(key)) continue;
			std::vector<uint8_t> blocks;
			if (!world.copyPreview(corner, blocks)) {
				release();
				continue;
			}
			msg.entrance = f.center();
			msg.destination = dest->center();
			msg.exitWidth = dest->width;
			msg.exitHeight = dest->height;
			msg.exit = dest->center() - glm::dvec3(corner);
			msg.axis = f.axis;
			msg.exitAxis = dest->axis;
			msg.width = f.width;
			msg.height = f.height;
			for (size_t i = 0; i < blocks.size();) {
				size_t j = i + 1;
				while (j < blocks.size() && blocks[j] == blocks[i]) ++j;
				msg.runs.push_back({uint32_t((j - i) << 8) | blocks[i]});
				i = j;
			}
			c.conn->send(encode(std::move(msg)));
			cache = key;
		}
	}
	for (int i = 0; i < 2; ++i) _realms[i]._world->setPreviewCenters(centers[i]);
}

std::optional<portal::Frame> ServerCore::destination(glm::dvec3 ideal, char axis, float yaw)
{
	auto &world = *_realm->_world;
	const int limit = settingsFor(_realm->id).height;
	const int radius = _realm->id == Dimension::Nether ? 16 : 128;
	std::optional<portal::Frame> best;
	double distance = 1e30;
	for (const auto &f : _realm->portals) {
		auto delta = f.nearest(ideal) - ideal;
		if (delta.x * delta.x + delta.z * delta.z > radius * radius || glm::dot(delta, delta) >= distance) continue;
		if (!world.isReady(columnOf(f.cell(-1, 0))) || !world.isReady(columnOf(f.cell(f.width, 0)))) return {};
		bool valid = true;
		f.each([&](ivec3 p, char b) {
			if (world.getBlock(p) != b) valid = false;
		});
		if (valid && worldPosition::bounded(f.nearest(ideal)) == f.nearest(ideal)) {
			best = f;
			distance = glm::dot(delta, delta);
		}
	}
	if (!best) {
		// Generation runs on the destination worker. Keep the player in the
		// source until every column that the search can touch is resident.
		auto center = ivec3(glm::floor(ideal));
		center.y = std::clamp(center.y, 6, limit - 10);
		center.x = std::clamp(center.x, -4999996, 4999996);
		center.z = std::clamp(center.z, -4999996, 4999996);
		for (int x : {-20, 0, 20})
			for (int z : {-20, 0, 20})
				if (!world.isReady(columnOf(center + ivec3(x, 0, z)))) return {};
		const bool eastWest = std::abs(std::sin(glm::radians(yaw))) > .707f;
		portal::Frame f{center, axis ? axis : (eastWest ? PORTAL_Z : PORTAL_X)};
		auto clear = [&](bool fallback) {
			for (int i = -1; i <= 2; ++i)
				for (int k = -1; k <= 1; ++k)
					for (int j = -1; j <= 3; ++j) {
						char b = world.getBlock(f.cell(i, j, k));
						if (b == BEDROCK || isPortal(b) || isFurnace(b) || b == OBSIDIAN || isLiquid(b) || b == FIRE)
							return false;
						if (!fallback && (j < 0 ? b == AIR || isFlower(b) || affectedByGravity(b) : b != AIR))
							return false;
					}
			// Don't open a pocket into a spring or remove the floor under a
			// gravel deposit. A platform can bridge air outside the doorway.
			for (int i = -1; i <= 2; ++i)
				for (int k = -1; k <= 1; ++k) {
					auto above = world.getBlock(f.cell(i, 4, k));
					if (isLiquid(above) || affectedByGravity(above)) return false;
					for (int j = 0; j <= 3; ++j) {
						if (k && isLiquid(world.getBlock(f.cell(i, j, 2 * k)))) return false;
						if ((i == -1 || i == 2) && isLiquid(world.getBlock(f.cell(i == -1 ? -2 : 3, j, k))))
							return false;
					}
				}
			return true;
		};
		// Prefer a walkable cavern floor even when the converted Y is in
		// the roof. Test a single floor/air pair before the whole volume.
		const int range = _realm->id == Dimension::Nether ? limit : 96;
		for (int r = 0; r <= 16 && !best; ++r)
			for (int dx = -r; dx <= r && !best; ++dx)
				for (int dz = -r; dz <= r && !best; ++dz) {
					if (std::max(std::abs(dx), std::abs(dz)) != r || dx * dx + dz * dz > 256) continue;
					for (int step = 0; step <= range * 2; ++step) {
						f.origin = center + ivec3(dx, (step % 2 ? -1 : 1) * ((step + 1) / 2), dz);
						if (f.origin.y < 2 || f.origin.y >= limit - 4 || std::abs(f.origin.x) > 4999996 ||
							std::abs(f.origin.z) > 4999996)
							continue;
						if (world.getBlock(f.origin) != AIR || world.getBlock(f.cell(0, -1)) == AIR) continue;
						if (clear(false)) {
							best = f;
							break;
						}
					}
				}
		if (!best) {
			// Try open air before excavating. Keep the whole edit bounded.
			const int low = settingsFor(_realm->id).sea + 4;
			center.y = std::clamp(center.y, low, limit - 10);
			for (bool excavate : {false, true}) {
				for (int step = 0; step <= 2 * range && !best; ++step) {
					f.origin = center + ivec3(0, (step % 2 ? -1 : 1) * ((step + 1) / 2), 0);
					if (f.origin.y < low || f.origin.y >= limit - 5) continue;
					if (!excavate && world.getBlock(f.origin) != AIR) continue;
					if (clear(true)) best = f;
				}
			}
			if (!best) return {};
			for (int i = -1; i <= 2; ++i)
				for (int k = -1; k <= 1; ++k)
					for (int j = -1; j <= 3; ++j) {
						auto p = best->cell(i, j, k);
						if (j < 0)
							edit(p, OBSIDIAN);
						else if (world.getBlock(p) != AIR)
							edit(p, AIR);
					}
		}
		activate(*best);
	}
	return best;
}

void ServerCore::arrive(Client &c)
{
	const auto &trip = *c.journey;
	const auto ideal = trip.ideal;
	auto best = destination(ideal, trip.axis, c.state.headYaw);
	if (!best) return;
	auto exit = best->nearest(ideal);
	exit.y = best->origin.y;
	transfer(c,exit,0,false);
}

void ServerCore::transfer(Client &c, glm::dvec3 exit, int turn, bool seamless)
{
	auto &world = *_realm->_world;
	c.views = {};
	c.departure = Client::Departure{c.dimension, c.state};
	c.state.headYaw -= 90.f*turn;
	c.state.bodyYaw -= 90.f*turn;
	c.state.position = exit;
	c.state.velocity = seamless ? portal::rotate(c.state.velocity,turn) : glm::vec3(0);
	c.stateTime = Clock::now();
	c.dimension = _realm->id;
	if (seamless) c.subscribed.swap(c.standby);
	else { c.subscribed.clear(); c.standby.clear(); }
	c.deferred.clear();
	c.lastDrops.clear();
	c.breaking.reset();
	c.table.reset();
	c.journey.reset();
	c.awaitingAck = true;
	c.conn->send(encode(Travel{uint8_t(c.dimension), exit, c.state.headYaw}));
	if (seamless) { _refreshWindows = true; return; }
	// Send collision edits before the first movement frame, including a
	// generated platform that may not be present in the procedural terrain.
	auto col = columnOf(ivec3(glm::floor(exit)));
	for (int z = -1; z <= 1; ++z)
		for (int x = -1; x <= 1; ++x) {
			auto q = col + ivec2(x, z);
			sendEdits(c, q, toCells(q, world.edits(q)));
		}
	c.conn->send(encode(TerrainReady{uint8_t(c.dimension)}));
	if (!_config.saveDir.empty()) save();
}
