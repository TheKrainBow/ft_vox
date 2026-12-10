#pragma once

// The client side of the voice chat (Voice.hpp): records through Audio, sends 20 ms
// frames over UDP while the player talks, plays what the server relays. GL-free.
#include "Audio.hpp"
#include "Net.hpp"
#include "Protocol.hpp"
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

class VoiceChat {
public:
	enum Status { OFF, CONNECTING, READY, BLOCKED };
	// No ACK this long after the first HELLO: UDP does not get through.
	static constexpr double BLOCKED_AFTER = 5.0;
	// Open mic: keeps sending this long after the voice drops under the threshold.
	static constexpr double HANGOVER = 0.4;
	// A speaker's icon stays this long after its last frame.
	static constexpr double SPEAKING_HOLD = 0.3;

	struct Input {
		bool micEnabled = true;
		bool pushToTalk = true;
		bool talkKey = false;    // the push-to-talk key is held (in game, no text field)
		float threshold = 0.05f; // open mic: RMS level 0..1 that starts sending
	};

	// The server's VoiceSetup; `ip` is its numeric IPv4 address.
	void start(Audio &audio, const std::string &ip, const net::VoiceSetup &setup, const std::string &microphone, bool micEnabled, double now);
	void stop(Audio &audio);
	// The microphone or its on/off setting changed.
	void restartCapture(Audio &audio, const std::string &microphone, bool micEnabled);
	// Once a frame.
	void update(Audio &audio, const Input &input, double now);

	Status status() const { return _status; }
	bool transmitting() const { return _transmitting; }
	float level() const { return _level; } // the microphone's last RMS level, 0..1
	bool speaking(uint32_t id, double now) const;
	// How loud this player is speaking now, 0..1 (their mouth): 0 when not heard lately.
	float voiceLevel(uint32_t id, double now) const;
	std::vector<uint32_t> broadcasters(double now) const;

	// Pure rules, tested.
	static float rms(const int16_t *samples, size_t count);
	static bool shouldSend(const Input &input, float level, double now, double &lastLoud);

private:
	std::unique_ptr<net::UdpSocket> _socket;
	net::Endpoint _server;
	uint64_t _token = 0;
	Status _status = OFF;
	double _started = 0.0, _lastHello = -1.0, _lastLoud = -1.0;
	uint16_t _sequence = 0;
	bool _transmitting = false;
	float _level = 0.0f;
	std::vector<int16_t> _mic;
	struct Speaker { uint16_t sequence = 0; double last = -1.0; bool broadcast = false; float level = 0.0f; };
	std::unordered_map<uint32_t, Speaker> _speakers;

	void receive(Audio &audio, double now);
};
