#include "ServerCore.hpp"
#include <algorithm>

using namespace net;

ServerCore::ServerCore(const ServerConfig &config) : _config(config)
{
	_thread = std::thread([this] { run(); });
}

ServerCore::~ServerCore()
{
	_running = false;
	_thread.join();
	for (auto &client : _clients) client->conn->close();
}

void ServerCore::addConnection(std::unique_ptr<Connection> connection, bool host)
{
	auto client = std::make_unique<Client>();
	client->conn = std::move(connection);
	client->op = host;
	std::lock_guard<std::mutex> lock(_pendingMutex);
	_pending.push_back(std::move(client));
}

void ServerCore::run()
{
	auto next = Clock::now();
	auto nextSecond = next + std::chrono::seconds(1);
	while (_running) {
		{
			std::lock_guard<std::mutex> lock(_pendingMutex);
			for (auto &client : _pending) _clients.push_back(std::move(client));
			_pending.clear();
		}
		for (auto &client : _clients) receive(*client);
		const size_t before = _clients.size();
		_clients.erase(std::remove_if(_clients.begin(), _clients.end(),
			[](const std::unique_ptr<Client> &c) { return c->conn->closed(); }), _clients.end());
		_playerCount = std::count_if(_clients.begin(), _clients.end(), [](const auto &c) { return c->joined; });

		if (!_config.rules.pauseTime)
			_config.time = (_config.time + 6) % 86400; // the client's day cycle step per tick
		const auto now = Clock::now();
		if (now >= nextSecond || _clients.size() != before) {
			broadcast(encode(Time{_config.time}));
			broadcast(encode(playerList()));
			if (now >= nextSecond) nextSecond = now + std::chrono::seconds(1);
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
	default:
		return false;
	}
}

static bool validName(const std::string &name)
{
	if (name.empty() || name.size() > 16) return false;
	return std::all_of(name.begin(), name.end(), [](char c) {
		return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
	});
}

// False after a refusal: the connection closes once the Refuse is queued.
bool ServerCore::join(Client &client, const Hello &hello)
{
	std::string reason;
	if (hello.protocol != PROTOCOL_VERSION || hello.generator != GENERATOR_VERSION)
		reason = "Version mismatch: server protocol " + std::to_string(PROTOCOL_VERSION) + " generator "
			+ std::to_string(GENERATOR_VERSION) + ", client " + std::to_string(hello.protocol) + " / " + std::to_string(hello.generator);
	else if (!validName(hello.username))
		reason = "Invalid name: 1 to 16 letters, digits or _";
	else if (std::any_of(_clients.begin(), _clients.end(), [&](const auto &c) { return c->joined && c->name == hello.username; }))
		reason = "The name " + hello.username + " is already playing";
	else if (int(_playerCount) >= _config.maxPlayers)
		reason = "The server is full";
	if (!reason.empty()) {
		client.conn->send(encode(Refuse{reason}));
		return false;
	}
	client.joined = true;
	client.id = _nextId++;
	client.name = hello.username;
	++_playerCount;
	client.conn->send(encode(Welcome{_config.seed, client.id}));
	client.conn->send(encode(_config.rules));
	client.conn->send(encode(Time{_config.time}));
	broadcast(encode(playerList()));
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

PlayerList ServerCore::playerList() const
{
	PlayerList list;
	for (const auto &c : _clients)
		if (c->joined && !c->conn->closed()) // shortcut: ping is 0 until TCP (step 6) measures it
			list.players.push_back({c->id, c->name, 0, c->state.position});
	return list;
}

void ServerCore::broadcast(const std::vector<uint8_t> &bytes)
{
	for (auto &client : _clients)
		if (client->joined) client->conn->send(bytes);
}
