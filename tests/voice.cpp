// Voice chat: mu-law, sequence wrap, when a client sends, and the relay over real
// UDP on localhost (range, broadcast, bad tokens and sizes, rate limit), then a
// VoiceChat client against it. Run from the repo root.
#include "Voice.hpp"
#include "VoiceChat.hpp"
#include "VoiceRelay.hpp"
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <thread>

namespace {

using namespace std::chrono_literals;

struct Client {
	std::unique_ptr<net::UdpSocket> socket;
	net::Endpoint relay;
	uint64_t token;
	void hello() {
		uint8_t b[voice::HELLO_SIZE] = {voice::MAGIC, voice::HELLO};
		voice::put(b + 2, token, 8);
		socket->sendTo(relay, b, sizeof b);
	}
	void frame(uint16_t seq, size_t size = voice::UP_SIZE) {
		uint8_t b[voice::UP_SIZE + 4] = {voice::MAGIC, voice::UP};
		voice::put(b + 2, token, 8);
		voice::put(b + 10, seq, 2);
		for (int i = 0; i < voice::FRAME; ++i) b[12 + i] = uint8_t(i);
		socket->sendTo(relay, b, size);
	}
	// Datagrams that arrive within `ms`.
	std::vector<std::vector<uint8_t>> drain(int ms = 150) {
		std::vector<std::vector<uint8_t>> got;
		uint8_t b[2048];
		net::Endpoint from;
		const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
		while (std::chrono::steady_clock::now() < end) {
			socket->wait(10);
			for (int n; (n = socket->receive(b, sizeof b, from)) >= 0;) got.emplace_back(b, b + n);
		}
		return got;
	}
};

}

int main()
{
	// mu-law keeps sign and size: within a few percent of the sample (or 1% of full scale).
	for (int s = -32768; s <= 32767; s += 7) {
		const int back = voice::decodeMuLaw(voice::encodeMuLaw(int16_t(s)));
		assert(std::abs(back - s) <= std::max(330, std::abs(s) / 16));
	}
	assert(voice::decodeMuLaw(voice::encodeMuLaw(0)) == 0);
	assert(voice::newer(1, 0) && voice::newer(0, 65535) && !voice::newer(0, 1) && !voice::newer(5, 5));

	// When to send.
	VoiceChat::Input in;
	double lastLoud = -1.0;
	assert(!VoiceChat::shouldSend(in, 1.0f, 0.0, lastLoud));          // push to talk, key up
	in.talkKey = true;
	assert(VoiceChat::shouldSend(in, 0.0f, 0.0, lastLoud));           // key down, even silent
	in.micEnabled = false;
	assert(!VoiceChat::shouldSend(in, 1.0f, 0.0, lastLoud));          // microphone off
	in = {};
	in.pushToTalk = false;
	assert(!VoiceChat::shouldSend(in, 0.01f, 1.0, lastLoud));         // open mic, quiet
	assert(VoiceChat::shouldSend(in, 0.2f, 2.0, lastLoud));           // loud
	assert(VoiceChat::shouldSend(in, 0.01f, 2.3, lastLoud));          // quiet, within the hangover
	assert(!VoiceChat::shouldSend(in, 0.01f, 2.5, lastLoud));         // past it
	const int16_t square[4] = {16384, -16384, 16384, -16384};
	assert(std::abs(VoiceChat::rms(square, 4) - 0.5f) < 1e-4f);

	// The relay: a and b 10 blocks apart, c 100 away.
	std::string error;
	auto relay = VoiceRelay::open(0, error);
	assert(relay);
	net::Endpoint at;
	assert(net::UdpSocket::endpoint("127.0.0.1", relay->port(), at));
	Client a{net::UdpSocket::open(0, error), at, 0xA1}, b{net::UdpSocket::open(0, error), at, 0xB2}, c{net::UdpSocket::open(0, error), at, 0xC3};
	std::vector<VoiceRelay::Peer> peers = {{1, 0xA1, {0, 70, 0}, true, false}, {2, 0xB2, {10, 70, 0}, true, false}, {3, 0xC3, {100, 70, 0}, true, false}};
	relay->setPeers(peers, 32.0f);
	for (Client *x : {&a, &b, &c}) {
		x->hello();
		const auto got = x->drain();
		assert(got.size() == 1 && got[0].size() == voice::ACK_SIZE && got[0][1] == voice::ACK);
	}
	a.frame(7);
	auto atB = b.drain();
	assert(atB.size() == 1 && atB[0].size() == voice::DOWN_SIZE && atB[0][1] == voice::DOWN);
	assert(voice::get(atB[0].data() + 2, 4) == 1 && voice::get(atB[0].data() + 6, 2) == 7 && atB[0][8] == 0);
	assert(atB[0][9 + 5] == 5); // the samples, as sent
	assert(c.drain().empty() && a.drain().empty()); // out of range; never back to the speaker

	// Broadcast: everyone, flagged.
	peers[0].broadcast = true;
	relay->setPeers(peers, 32.0f);
	a.frame(8);
	const auto atC = c.drain();
	assert(atC.size() == 1 && (atC[0][8] & voice::FLAG_BROADCAST));
	assert(b.drain().size() == 1);
	peers[0].broadcast = false;
	relay->setPeers(peers, 32.0f);

	// Strangers, wrong sizes and a removed player are ignored, without an answer.
	Client stranger{net::UdpSocket::open(0, error), at, 0xDEAD};
	stranger.hello();
	stranger.frame(1);
	assert(stranger.drain().empty() && b.drain().empty());
	a.frame(9, voice::UP_SIZE - 1);
	a.frame(10, voice::UP_SIZE + 1);
	assert(b.drain().empty());

	// Faster than real time: about the burst gets through.
	for (uint16_t i = 0; i < 40; ++i) a.frame(uint16_t(100 + i));
	const size_t burst = b.drain(300).size();
	assert(burst >= 8 && burst <= 16);

	// A VoiceChat client (no audio device) as player 2: connects, hears a.
	Audio audio;
	assert(audio.init(true));
	VoiceChat chat;
	net::VoiceSetup setup;
	setup.port = relay->port();
	setup.token = 0xB2;
	std::this_thread::sleep_for(1100ms); // let a's rate limit refill
	chat.start(audio, "127.0.0.1", setup, "", true, 0.0);
	assert(chat.status() == VoiceChat::CONNECTING);
	VoiceChat::Input input;
	double now = 0.0;
	for (int i = 0; i < 50 && chat.status() != VoiceChat::READY; ++i, now += 0.02) {
		chat.update(audio, input, now);
		std::this_thread::sleep_for(10ms);
	}
	assert(chat.status() == VoiceChat::READY);
	a.frame(500);
	for (int i = 0; i < 20 && !chat.speaking(1, now); ++i) {
		std::this_thread::sleep_for(10ms);
		chat.update(audio, input, now);
	}
	assert(chat.speaking(1, now) && !chat.speaking(3, now) && chat.broadcasters(now).empty());
	assert(!chat.speaking(1, now + 1.0));
	chat.stop(audio);
	assert(chat.status() == VoiceChat::OFF);

	// A server that never answers: blocked after a while.
	auto silent = net::UdpSocket::open(0, error);
	setup.port = silent->port();
	chat.start(audio, "127.0.0.1", setup, "", false, 0.0);
	chat.update(audio, input, 0.0);
	chat.update(audio, input, VoiceChat::BLOCKED_AFTER + 0.1);
	assert(chat.status() == VoiceChat::BLOCKED);
	std::cout << "Voice passed" << std::endl;
}
