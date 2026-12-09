#pragma once

// The Multiplayer screen's saved servers (servers.cfg in the player's data folder)
// and the status each one answers (Status / StatusReply in Protocol.hpp). GL-free.
#include "Net.hpp"
#include "Protocol.hpp"
#include <chrono>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace servers {

struct Entry {
	std::string name, address;
};

constexpr size_t MAX_NAME = 32, MAX_ADDRESS = 64;

inline bool validAddress(const std::string &a)
{
	if (a.empty() || a.size() > MAX_ADDRESS) return false;
	for (char c : a)
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
			|| c == '.' || c == ':' || c == '-' || c == '_' || c == '[' || c == ']'))
			return false;
	return true;
}

// One "<address> <name>" per line; a bad line is skipped.
inline std::vector<Entry> load(std::istream &in)
{
	std::vector<Entry> list;
	for (std::string line; std::getline(in, line);) {
		if (!line.empty() && line.back() == '\r') line.pop_back();
		const size_t space = line.find(' ');
		Entry e{space == std::string::npos ? line : line.substr(space + 1), line.substr(0, space)};
		if (validAddress(e.address)) {
			if (e.name.empty()) e.name = e.address;
			e.name.resize(std::min(e.name.size(), MAX_NAME));
			list.push_back(e);
		}
	}
	return list;
}

inline void save(std::ostream &out, const std::vector<Entry> &list)
{
	for (const Entry &e : list) out << e.address << " " << e.name << "\n";
}

struct Status {
	bool ok = false;
	std::string error; // when not ok
	net::StatusReply reply;
	int pingMs = 0; // connect to reply
};

// Blocks up to about `timeout` (call it off the render thread).
inline Status query(const std::string &address, std::chrono::milliseconds timeout)
{
	Status s;
	const auto start = std::chrono::steady_clock::now();
	auto conn = net::tcpConnect(address, net::DEFAULT_PORT, s.error);
	if (!conn) return s;
	conn->send(net::encode(net::Status{}));
	net::Framer framer;
	std::vector<uint8_t> bytes, payload;
	net::Msg type;
	for (;;) {
		bytes.clear();
		conn->receive(bytes);
		framer.push(bytes.data(), bytes.size());
		const auto r = framer.next(type, payload);
		if (r == net::Framer::MESSAGE && type == net::Msg::StatusReply && net::decode(payload, s.reply)) {
			s.ok = true;
			s.pingMs = int(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
			break;
		}
		if (r != net::Framer::NONE) { s.error = "Not an ft_vox server"; break; }
		if (conn->closed()) { s.error = "No status (server older than 1.4.1)"; break; }
		if (std::chrono::steady_clock::now() - start > timeout) { s.error = "No answer"; break; }
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	conn->close();
	return s;
}

}
