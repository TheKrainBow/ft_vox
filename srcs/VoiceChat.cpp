#include "VoiceChat.hpp"
#include "Voice.hpp"
#include <cmath>
#include <iostream>

void VoiceChat::start(Audio &audio, const std::string &ip, const net::VoiceSetup &setup, const std::string &microphone, bool micEnabled, double now)
{
	stop(audio);
	std::string error;
	if (!net::UdpSocket::endpoint(ip, setup.port, _server) || !(_socket = net::UdpSocket::open(0, error))) {
		std::cerr << "[voice] cannot reach " << ip << ":" << setup.port << " over UDP " << error << std::endl;
		_status = BLOCKED;
		return;
	}
	_token = setup.token;
	_status = CONNECTING;
	_started = now;
	_lastHello = -1.0;
	audio.setVoiceDistance(setup.distance);
	restartCapture(audio, microphone, micEnabled);
}

void VoiceChat::stop(Audio &audio)
{
	_socket.reset();
	_status = OFF;
	_transmitting = false;
	_speakers.clear();
	_mic.clear();
	audio.stopCapture();
	audio.clearVoices();
}

void VoiceChat::restartCapture(Audio &audio, const std::string &microphone, bool micEnabled)
{
	audio.stopCapture();
	_mic.clear();
	if (_status != OFF && micEnabled) audio.startCapture(microphone);
}

void VoiceChat::update(Audio &audio, const Input &input, double now)
{
	_transmitting = false;
	if (!_socket) return;
	// HELLO once a second until the server answers, then every 5 s: it keeps a NAT open.
	const double helloEvery = _status == READY ? 5.0 : 1.0;
	if (_lastHello < 0.0 || now - _lastHello >= helloEvery) {
		uint8_t hello[voice::HELLO_SIZE] = {voice::MAGIC, voice::HELLO};
		voice::put(hello + 2, _token, 8);
		_socket->sendTo(_server, hello, sizeof hello);
		_lastHello = now;
	}
	if (_status == CONNECTING && now - _started > BLOCKED_AFTER) _status = BLOCKED;
	for (auto it = _speakers.begin(); it != _speakers.end();)
		it = now - it->second.last > 10.0 ? _speakers.erase(it) : std::next(it);
	receive(audio, now);

	audio.takeMic(_mic);
	size_t used = 0;
	for (; _mic.size() - used >= size_t(voice::FRAME); used += voice::FRAME) {
		const int16_t *frame = _mic.data() + used;
		_level = rms(frame, voice::FRAME);
		if (!shouldSend(input, _level, now, _lastLoud) || _status != READY) continue;
		_transmitting = true;
		uint8_t up[voice::UP_SIZE] = {voice::MAGIC, voice::UP};
		voice::put(up + 2, _token, 8);
		voice::put(up + 10, ++_sequence, 2);
		for (int i = 0; i < voice::FRAME; ++i) up[12 + i] = voice::encodeMuLaw(frame[i]);
		_socket->sendTo(_server, up, sizeof up);
	}
	_mic.erase(_mic.begin(), _mic.begin() + long(used));
	if (!audio.capturing()) _level = 0.0f;
	// Held key with nothing recorded this frame (frames come every 20 ms): still talking.
	if (input.micEnabled && input.pushToTalk && input.talkKey && _status == READY && audio.capturing()) _transmitting = true;
}

void VoiceChat::receive(Audio &audio, double now)
{
	uint8_t buf[2048];
	net::Endpoint from;
	int16_t samples[voice::FRAME];
	for (int n; (n = _socket->receive(buf, sizeof buf, from)) >= 0;) {
		if (from != _server || n < 2 || buf[0] != voice::MAGIC) continue; // only the server speaks to us
		if (buf[1] == voice::ACK && size_t(n) == voice::ACK_SIZE) {
			_status = READY;
			continue;
		}
		if (buf[1] != voice::DOWN || size_t(n) != voice::DOWN_SIZE) continue;
		const uint32_t id = uint32_t(voice::get(buf + 2, 4));
		const uint16_t sequence = uint16_t(voice::get(buf + 6, 2));
		if (!_speakers.count(id) && _speakers.size() >= 256) continue;
		Speaker &speaker = _speakers[id];
		// Late or repeated: its moment has passed (a speaker back after a pause starts over).
		if (speaker.last >= 0.0 && now - speaker.last < 1.0 && !voice::newer(sequence, speaker.sequence)) continue;
		speaker.sequence = sequence;
		speaker.last = now;
		speaker.broadcast = buf[8] & voice::FLAG_BROADCAST;
		for (int i = 0; i < voice::FRAME; ++i) samples[i] = voice::decodeMuLaw(buf[9 + i]);
		speaker.level = std::max(rms(samples, voice::FRAME), speaker.level * 0.6f); // opens at once, closes over ~60 ms
		audio.voiceFrame(id, samples, voice::FRAME, speaker.broadcast);
	}
}

bool VoiceChat::speaking(uint32_t id, double now) const
{
	const auto it = _speakers.find(id);
	return it != _speakers.end() && now - it->second.last < SPEAKING_HOLD;
}

float VoiceChat::voiceLevel(uint32_t id, double now) const
{
	const auto it = _speakers.find(id);
	return it != _speakers.end() && now - it->second.last < 0.1 ? it->second.level : 0.0f;
}

std::vector<uint32_t> VoiceChat::broadcasters(double now) const
{
	std::vector<uint32_t> ids;
	for (const auto &[id, s] : _speakers)
		if (s.broadcast && now - s.last < SPEAKING_HOLD) ids.push_back(id);
	return ids;
}

float VoiceChat::rms(const int16_t *samples, size_t count)
{
	double sum = 0.0;
	for (size_t i = 0; i < count; ++i) sum += double(samples[i]) * samples[i];
	return count ? float(std::sqrt(sum / double(count)) / 32768.0) : 0.0f;
}

bool VoiceChat::shouldSend(const Input &input, float level, double now, double &lastLoud)
{
	if (!input.micEnabled) return false;
	if (input.pushToTalk) return input.talkKey;
	if (level >= input.threshold) lastLoud = now;
	return lastLoud >= 0.0 && now - lastLoud <= HANGOVER;
}
