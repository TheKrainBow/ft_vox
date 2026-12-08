#pragma once

// TCP over raw sockets (docs/adr/0001-multiplayer.md): POSIX or Winsock behind one
// small API. Connections are non-blocking `Connection`s, polled by their owner.
// GL-free.
#include "Connection.hpp"
#include <cstdint>
#include <memory>
#include <string>

namespace net {

class TcpListener {
public:
	// Null on failure (port in use, no permission), with `error` set.
	static std::unique_ptr<TcpListener> open(uint16_t port, std::string &error);
	~TcpListener();
	// A new peer, or null when none is waiting. Never blocks.
	std::unique_ptr<Connection> accept();
	uint16_t port() const { return _port; }
private:
	TcpListener() = default;
	intptr_t _socket = -1;
	uint16_t _port = 0;
};

// Blocks until connected or failed (call it off the render thread). `address` is
// "host", "host:port" or "[v6]:port"; defaultPort when it has none.
std::unique_ptr<Connection> tcpConnect(const std::string &address, uint16_t defaultPort, std::string &error);

constexpr uint16_t DEFAULT_PORT = 25585;

}
