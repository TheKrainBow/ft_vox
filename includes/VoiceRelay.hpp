#pragma once

// The server's voice chat (Voice.hpp): one UDP socket and its own thread, so a frame
// goes out as soon as it arrives instead of waiting for a tick. ServerCore tells it
// who plays, where, and who broadcasts. GL-free.
#include "Net.hpp"
#include <glm/glm.hpp>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

class VoiceRelay {
public:
	struct Peer {
		uint32_t id = 0;
		uint64_t token = 0;
		glm::vec3 position{0.0f};
		bool hasPosition = false; // no state yet: hears and is heard only through broadcast
		bool broadcast = false;   // heard by everyone
		uint8_t dimension = 0;
	};
	// Frames a player may send in a burst, then 50 a second (one per 20 ms).
	static constexpr float FRAME_BURST = 10.0f, FRAMES_PER_SECOND = 50.0f;

	// Null with `error` when the UDP port cannot be opened.
	static std::unique_ptr<VoiceRelay> open(uint16_t port, std::string &error);
	~VoiceRelay();
	// Thread-safe: the players, each tick. A token not listed any more is forgotten.
	void setPeers(const std::vector<Peer> &peers, float distance);
	uint16_t port() const { return _socket->port(); }

private:
	struct Address {
		net::Endpoint endpoint;
		bool known = false;
		float tokens = FRAME_BURST;
		std::chrono::steady_clock::time_point refill = std::chrono::steady_clock::now();
	};
	std::unique_ptr<net::UdpSocket> _socket;
	std::mutex _mutex;
	std::vector<Peer> _peers;                          // under _mutex
	std::unordered_map<uint64_t, Address> _addresses;  // token -> where it sends from; under _mutex
	float _distance = 32.0f;                           // under _mutex
	std::atomic_bool _running{true};
	std::thread _thread;

	VoiceRelay() = default;
	void run();
	void handle(const uint8_t *data, size_t size, const net::Endpoint &from);
};
