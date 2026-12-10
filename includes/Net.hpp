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

// An IPv4 address and port, as the socket sees them (network byte order).
struct Endpoint {
	uint32_t ip = 0;
	uint16_t port = 0;
	bool operator==(const Endpoint &o) const { return ip == o.ip && port == o.port; }
	bool operator!=(const Endpoint &o) const { return !(*this == o); }
};

// Datagrams (voice chat, Voice.hpp). Non-blocking; IPv4 like TcpListener.
class UdpSocket {
public:
	// Bound to `port` on every interface; 0: any free port (a client). Null on failure.
	static std::unique_ptr<UdpSocket> open(uint16_t port, std::string &error);
	// A numeric IPv4 address ("1.2.3.4") and port; false when it is not one.
	static bool endpoint(const std::string &ip, uint16_t port, Endpoint &out);
	~UdpSocket();
	void sendTo(const Endpoint &to, const uint8_t *data, size_t size);
	// One datagram (its size, cut to `capacity`), or -1 when none waits.
	int receive(uint8_t *data, size_t capacity, Endpoint &from);
	// Waits up to `ms` for a datagram; true when one is there.
	bool wait(int ms);
	uint16_t port() const { return _port; }
private:
	UdpSocket() = default;
	intptr_t _socket = -1;
	uint16_t _port = 0;
};

// Blocks until connected or failed (call it off the render thread). `address` is
// "host", "host:port" or "[v6]:port"; defaultPort when it has none.
std::unique_ptr<Connection> tcpConnect(const std::string &address, uint16_t defaultPort, std::string &error);

constexpr uint16_t DEFAULT_PORT = 25585;

}
