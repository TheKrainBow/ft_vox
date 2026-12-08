#include "ServerCore.hpp"
#include "WorldSave.hpp"
#include <algorithm>
#include <ctime>
#include <iostream>

using namespace net;

namespace {
int floorDiv(int a, int b) { return a / b - ((a % b != 0) && ((a < 0) != (b < 0))); }
ivec2 columnOf(ivec3 p) { return {floorDiv(p.x, CHUNK_SIZE), floorDiv(p.z, CHUNK_SIZE)}; }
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
	case STONE: case COBBLE: case DIRT: case GRASS: case SAND: case WATER: case LAVA:
	case SNOW: case LOG: case LEAF: case CACTUS: return true;
	default: return isFlower(b);
	}
}
}

ServerCore::ServerCore(const ServerConfig &config, ServerWorld *world) : _config(config), _world(world)
{
	_time = _config.time;
	if (!_world) {
		_ownPool = std::make_unique<ThreadPool>(std::max(2u, std::thread::hardware_concurrency()));
		_ownWorld = std::make_unique<ServerChunks>(uint64_t(_config.seed), *_ownPool, _config.simulationDistance);
		_world = _ownWorld.get();
	}
	load();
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
	for (const Edits &e : save::readRegions(_config.saveDir)) {
		std::vector<std::pair<ivec3, BlockType>> edits;
		for (const Edits::Cell &cell : e.cells)
			if (cell.x < CHUNK_SIZE && cell.z < CHUNK_SIZE)
				edits.push_back({{e.x * CHUNK_SIZE + cell.x, cell.y, e.z * CHUNK_SIZE + cell.z}, BlockType(cell.block)});
		_world->restore({e.x, e.z}, e.version, edits);
	}
}

// shortcut: on the server thread, so a big save stalls one tick; move the file
// writes to a thread if players feel it.
void ServerCore::save()
{
	if (_config.saveDir.empty()) return;
	save::writeWorld(_config.saveDir, {_config.seed, GENERATOR_VERSION, _config.rules, _config.time});
	std::unordered_set<ivec2, ivec2_hash> regions;
	for (ivec2 c : _unsaved) regions.insert({regionOf(c.x), regionOf(c.y)});
	_unsaved.clear();
	if (!regions.empty()) {
		std::unordered_map<ivec2, std::vector<Edits>, ivec2_hash> byRegion;
		for (ivec2 c : _world->editedColumns()) {
			const ivec2 r{regionOf(c.x), regionOf(c.y)};
			if (regions.count(r)) byRegion[r].push_back({c.x, c.y, _world->version(c), toCells(c, _world->edits(c))});
		}
		for (ivec2 r : regions) save::writeRegion(_config.saveDir, r.x, r.y, byRegion[r]);
	}
	for (auto &client : _clients) savePlayer(*client);
}

void ServerCore::savePlayer(const Client &client)
{
	if (_config.saveDir.empty() || !client.joined || !client.hasState) return;
	save::writePlayer(_config.saveDir, client.name, {client.state.position, client.state.headYaw, client.state.headPitch});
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
	std::lock_guard<std::mutex> lock(_pendingMutex);
	_listener = std::move(listener);
	_listeningPort = port;
	return true;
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

void ServerCore::teleport(const std::string &name, const std::string &toName, glm::vec3 to)
{
	std::lock_guard<std::mutex> lock(_pendingMutex);
	_teleports.push_back({name, toName, to});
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

void ServerCore::run()
{
	auto next = Clock::now();
	auto nextSecond = next + std::chrono::seconds(1);
	auto nextSave = next + SAVE_INTERVAL;
	while (_running) {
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
					log("Connection from " + client->conn->describe());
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
				_config.opPassword = _reload->opPassword;
				_reload.reset();
				if (rulesChanged) broadcast(encode(_config.rules));
				log("Settings reloaded");
			}
			for (const Teleport &t : _teleports) {
				auto find = [&](const std::string &name) -> Client * {
					for (auto &client : _clients)
						if (client->joined && client->name == name) return client.get();
					return nullptr;
				};
				Client *who = find(t.name);
				const Client *target = t.toName.empty() ? nullptr : find(t.toName);
				if (!who) { log("tp: no player named " + t.name); continue; }
				if (!t.toName.empty() && (!target || !target->hasState)) { log("tp: no player named " + t.toName + " in game"); continue; }
				const glm::vec3 to = target ? target->state.position : t.to;
				who->state.id = who->id;
				who->state.position = to;
				who->state.velocity = glm::vec3(0.0f);
				who->hasState = true;
				who->stateTime = Clock::now();
				// Its own id: the client moves there, as for a refused move. States it sent
				// before getting this fail the speed check and are snapped back here.
				who->conn->send(encode(who->state));
				log("Teleported " + who->name + " to " + (target ? target->name + " " : "") + "("
					+ std::to_string(int(std::floor(to.x))) + ", " + std::to_string(int(std::floor(to.y))) + ", "
					+ std::to_string(int(std::floor(to.z))) + ")");
			}
			_teleports.clear();
			if (_setTime) {
				_config.time = (*_setTime % 86400 + 86400) % 86400;
				_setTime.reset();
				broadcast(encode(Time{_config.time}));
				log("Time set to " + std::to_string(_config.time));
			}
		}
		for (auto &client : _clients) {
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
				logLeave(*client);
			}
		_clients.erase(std::remove_if(_clients.begin(), _clients.end(),
			[](const std::unique_ptr<Client> &c) { return c->conn->closed(); }), _clients.end());
		_playerCount = std::count_if(_clients.begin(), _clients.end(), [](const auto &c) { return c->joined; });
		updateCenters();
		for (auto &[p, block] : _world->stepLiquids()) {
			const ivec2 c = columnOf(p);
			_outbox[c].push_back({uint8_t(p.x - c.x * CHUNK_SIZE), uint8_t(p.z - c.y * CHUNK_SIZE), p.y, uint8_t(block)});
			_unsaved.insert(c);
		}
		flushEdits();
		if (Clock::now() >= nextSave) {
			save();
			nextSave = Clock::now() + SAVE_INTERVAL;
		}

		if (!_config.rules.pauseTime)
			_config.time = (_config.time + 6) % 86400; // the client's day cycle step per tick
		_time = _config.time;
		const auto now = Clock::now();
		if (now >= nextSecond || _clients.size() != before) {
			broadcast(encode(Time{_config.time}));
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
		Hello hello;
		return type == Msg::Hello && decode(payload, hello) && join(client, hello);
	}
	switch (type) {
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
			_config.time = (time.value % 86400 + 86400) % 86400;
			broadcast(encode(Time{_config.time}));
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
		const ivec2 c{m.x, m.z};
		if (!client.subscribed.insert(c).second) return true;
		if (client.subscribed.size() > MAX_SUBSCRIPTIONS) return false;
		const std::vector<Edits::Cell> cells = toCells(c, _world->edits(c));
		if (!cells.empty()) sendEdits(client, c, cells);
		return true;
	}
	case Msg::Unsubscribe: {
		Unsubscribe m;
		if (!decode(payload, m)) return false;
		client.subscribed.erase({m.x, m.z});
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
	case Msg::Op: {
		Op m;
		if (!decode(payload, m)) return false;
		const auto now = Clock::now();
		if (!client.op && now >= client.nextOpTry && !_config.opPassword.empty()) {
			client.nextOpTry = now + std::chrono::seconds(1);
			// Every byte compared, so the time taken does not tell how much matched.
			unsigned diff = unsigned(m.password.size() ^ _config.opPassword.size());
			for (size_t i = 0; i < m.password.size(); ++i)
				diff |= unsigned(uint8_t(m.password[i]) ^ uint8_t(_config.opPassword[i % _config.opPassword.size()]));
			client.op = diff == 0;
		}
		client.conn->send(encode(Op{"", client.op}));
		return true;
	}
	case Msg::EditRequest: {
		EditRequest m;
		if (!decode(payload, m)) return false;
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
	if (hello.protocol != PROTOCOL_VERSION || hello.generator != GENERATOR_VERSION)
		reason = "Version mismatch: server protocol " + std::to_string(PROTOCOL_VERSION) + " generator "
			+ std::to_string(GENERATOR_VERSION) + ", client " + std::to_string(hello.protocol) + " / " + std::to_string(hello.generator);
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
	++_playerCount;
	Welcome welcome{_config.seed, client.id};
	if (!_config.saveDir.empty())
		if (auto saved = save::readPlayer(_config.saveDir, client.name)) {
			welcome.saved = true;
			welcome.position = saved->position;
			welcome.yaw = saved->yaw;
			welcome.pitch = saved->pitch;
		}
	client.conn->send(encode(welcome));
	if (client.op) client.conn->send(encode(Op{"", true}));
	client.conn->send(encode(_config.rules));
	client.conn->send(encode(Time{_config.time}));
	broadcast(encode(playerList()));
	log(client.name + " joined from " + client.conn->describe() + " (" + std::to_string(_playerCount) + "/"
		+ std::to_string(_config.maxPlayers) + ")");
	return true;
}

void ServerCore::onState(Client &client, EntityState state)
{
	state.id = client.id;
	state.type = 0;
	const auto now = Clock::now();
	if (client.hasState) {
		const float dt = std::chrono::duration<float>(now - client.stateTime).count();
		if (glm::length(state.position - client.state.position) > MAX_SPEED * (dt + SPEED_SLACK_SECONDS)) {
			client.conn->send(encode(client.state)); // snap back to the last accepted position
			return;
		}
	}
	client.state = state;
	client.hasState = true;
	client.stateTime = now;
	const std::vector<uint8_t> bytes = encode(state);
	for (auto &other : _clients)
		if (other.get() != &client && other->joined && other->hasState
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
		if (!_world->isReady(columnOf({m.x, m.y, m.z}))) {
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
	const BlockType block = BlockType(m.block);
	const ivec2 c = columnOf(p);
	if (client.host) {
		edit(p, block);
		if (block == AIR) dropUnsupported(p);
		return;
	}
	// Not generated here yet (a player edits right after joining): checked once it is.
	if (!_world->isReady(c)) {
		if (client.deferred.size() < MAX_DEFERRED) client.deferred.push_back({m, Clock::now() + DEFER_TIMEOUT});
		return;
	}
	const BlockType current = _world->getBlock(p);
	const glm::vec3 eye = client.state.position + glm::vec3(0.0f, EYE_HEIGHT, 0.0f);
	bool ok = client.hasState && p.y > 0 && glm::length(glm::vec3(p) + 0.5f - eye) <= REACH;
	if (block == AIR)
		ok = ok && current != AIR && current != BEDROCK && !isLiquid(current);
	else {
		bool touches = false;
		for (ivec3 d : {ivec3(1, 0, 0), ivec3(-1, 0, 0), ivec3(0, 1, 0), ivec3(0, -1, 0), ivec3(0, 0, 1), ivec3(0, 0, -1)})
			touches = touches || _world->getBlock(p + d) != AIR;
		ok = ok && placeable(block) && touches && (current == AIR || isLiquid(current) || isFlower(current));
	}
	if (!ok) {
		sendEdits(client, c, {{uint8_t(p.x - c.x * CHUNK_SIZE), uint8_t(p.z - c.y * CHUNK_SIZE), p.y, uint8_t(current)}});
		return;
	}
	edit(p, block);
	if (block == AIR) dropUnsupported(p);
}

// Side effects of a break: a cactus column or a plant above it loses its support
// (plants stand only on sand, dirt, grass or cactus, so no need to know what broke).
void ServerCore::dropUnsupported(ivec3 broken)
{
	ivec3 q = broken + ivec3(0, 1, 0);
	const BlockType above = _world->getBlock(q);
	if (above == CACTUS)
		for (; _world->getBlock(q) == CACTUS; ++q.y) edit(q, AIR);
	else if (isFlower(above))
		edit(q, AIR);
}

void ServerCore::edit(ivec3 p, BlockType block)
{
	_world->setBlock(p, block);
	const ivec2 c = columnOf(p);
	_unsaved.insert(c);
	_outbox[c].push_back({uint8_t(p.x - c.x * CHUNK_SIZE), uint8_t(p.z - c.y * CHUNK_SIZE), p.y, uint8_t(block)});
}

void ServerCore::sendEdits(Client &client, ivec2 c, const std::vector<Edits::Cell> &cells)
{
	// A column can hold more edits than one message carries.
	constexpr size_t PER_MESSAGE = 100000;
	const uint32_t version = _world->version(c);
	for (size_t i = 0; i < cells.size(); i += PER_MESSAGE) {
		Edits m{c.x, c.y, version, {}};
		m.cells.assign(cells.begin() + i, cells.begin() + std::min(cells.size(), i + PER_MESSAGE));
		client.conn->send(encode(m));
	}
}

void ServerCore::flushEdits()
{
	for (auto &[c, cells] : _outbox)
		for (auto &client : _clients)
			if (client->joined && client->subscribed.count(c)) sendEdits(*client, c, cells);
	_outbox.clear();
}

// The server generates (and flows liquids) around every player.
void ServerCore::updateCenters()
{
	std::vector<ivec2> centers;
	for (const auto &c : _clients)
		if (c->joined && c->hasState)
			centers.push_back({int(std::floor(c->state.position.x / CHUNK_SIZE)), int(std::floor(c->state.position.z / CHUNK_SIZE))});
	if (centers == _centers) return;
	_centers = centers;
	_world->setCenters(centers);
}

PlayerList ServerCore::playerList() const
{
	PlayerList list;
	for (const auto &c : _clients)
		if (c->joined && !c->conn->closed())
			list.players.push_back({c->id, c->name, c->pingMs, c->state.position});
	return list;
}

void ServerCore::log(const std::string &line) const
{
	const std::time_t now = std::time(nullptr);
	char stamp[16];
	std::strftime(stamp, sizeof stamp, "%H:%M:%S", std::localtime(&now)); // server thread only
	std::cout << "[" << stamp << "] " << line << std::endl;
}

void ServerCore::logLeave(const Client &client) const
{
	const std::string who = client.joined ? client.name + " (" + client.conn->describe() + ")" : client.conn->describe();
	if (client.joined)
		log(who + " left: " + (client.leaveReason.empty() ? "connection closed" : client.leaveReason));
	else
		log(who + " disconnected before joining: " + (client.leaveReason.empty() ? "connection closed" : client.leaveReason));
}

void ServerCore::broadcast(const std::vector<uint8_t> &bytes)
{
	for (auto &client : _clients)
		if (client->joined) client->conn->send(bytes);
}
