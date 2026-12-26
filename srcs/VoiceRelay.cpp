#include "VoiceRelay.hpp"
#include "Voice.hpp"
#include <algorithm>

std::unique_ptr<VoiceRelay> VoiceRelay::open(uint16_t port, std::string &error)
{
	auto socket = net::UdpSocket::open(port, error);
	if (!socket) return nullptr;
	auto relay = std::unique_ptr<VoiceRelay>(new VoiceRelay());
	relay->_socket = std::move(socket);
	relay->_thread = std::thread([r = relay.get()] { r->run(); });
	return relay;
}

VoiceRelay::~VoiceRelay()
{
	_running = false;
	if (_thread.joinable()) _thread.join();
}

void VoiceRelay::setPeers(const std::vector<Peer> &peers, float distance)
{
	std::lock_guard<std::mutex> lock(_mutex);
	_peers = peers;
	_distance = distance;
	for (auto it = _addresses.begin(); it != _addresses.end();)
		it = std::any_of(peers.begin(), peers.end(), [&](const Peer &p) { return p.token == it->first; })
			? std::next(it) : _addresses.erase(it);
}

void VoiceRelay::run()
{
	uint8_t buf[2048];
	while (_running) {
		if (!_socket->wait(50)) continue; // wakes up to see _running
		net::Endpoint from;
		for (int n; (n = _socket->receive(buf, sizeof buf, from)) >= 0;)
			handle(buf, size_t(n), from);
	}
}

// Anything from the network: only exact sizes with a known token count.
void VoiceRelay::handle(const uint8_t *data, size_t size, const net::Endpoint &from)
{
	if (size < voice::HELLO_SIZE || data[0] != voice::MAGIC) return;
	const uint8_t kind = data[1];
	if (!(kind == voice::HELLO && size == voice::HELLO_SIZE) && !(kind == voice::UP && size == voice::UP_SIZE)) return;
	const uint64_t token = voice::get(data + 2, 8);
	std::lock_guard<std::mutex> lock(_mutex);
	const auto speaker = std::find_if(_peers.begin(), _peers.end(), [&](const Peer &p) { return p.token == token; });
	if (speaker == _peers.end()) return;
	Address &address = _addresses[token];
	address.endpoint = from; // the last address it used: a NAT may move it
	address.known = true;
	if (kind == voice::HELLO) {
		const uint8_t ack[voice::ACK_SIZE] = {voice::MAGIC, voice::ACK};
		_socket->sendTo(from, ack, sizeof ack);
		return;
	}
	const auto now = std::chrono::steady_clock::now();
	address.tokens = std::min(FRAME_BURST, address.tokens
		+ std::chrono::duration<float>(now - address.refill).count() * FRAMES_PER_SECOND);
	address.refill = now;
	if (address.tokens < 1.0f) return; // faster than real time: dropped
	address.tokens -= 1.0f;

	uint8_t out[voice::DOWN_SIZE];
	out[0] = voice::MAGIC;
	out[1] = voice::DOWN;
	voice::put(out + 2, speaker->id, 4);
	std::memcpy(out + 6, data + 10, 2); // the speaker's sequence number
	out[8] = speaker->broadcast ? voice::FLAG_BROADCAST : 0;
	std::memcpy(out + 9, data + 12, voice::FRAME);
	for (const Peer &listener : _peers) {
		if (listener.token == token) continue;
		const auto it = _addresses.find(listener.token);
		if (it == _addresses.end() || !it->second.known) continue;
		const bool inRange = speaker->dimension == listener.dimension && speaker->hasPosition && listener.hasPosition
			&& glm::distance(speaker->position, listener.position) <= _distance;
		if (speaker->broadcast || inRange) _socket->sendTo(it->second.endpoint, out, sizeof out);
	}
}
