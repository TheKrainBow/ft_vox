#include "Net.hpp"
#include <algorithm>
#include <cstring>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using SocketLen = int;
using Sock = SOCKET;
static bool wouldBlock() { const int e = WSAGetLastError(); return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS; }
static void closeSocket(intptr_t s) { closesocket(Sock(s)); }
static void setNonBlocking(intptr_t s) { u_long on = 1; ioctlsocket(Sock(s), FIONBIO, &on); }
static const intptr_t BAD_SOCKET = intptr_t(INVALID_SOCKET);
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
using SocketLen = socklen_t;
using Sock = int;
static bool wouldBlock() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINPROGRESS || errno == EINTR; }
static void closeSocket(intptr_t s) { ::close(int(s)); }
static void setNonBlocking(intptr_t s) { fcntl(int(s), F_SETFL, fcntl(int(s), F_GETFL, 0) | O_NONBLOCK); }
static const intptr_t BAD_SOCKET = -1;
#endif
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0 // Windows has no SIGPIPE
#endif

namespace net {

namespace {

bool startup()
{
#ifdef _WIN32
	static const bool ok = [] { WSADATA data; return WSAStartup(MAKEWORD(2, 2), &data) == 0; }();
	return ok;
#else
	return true;
#endif
}

std::string lastError()
{
#ifdef _WIN32
	return "error " + std::to_string(WSAGetLastError());
#else
	return std::strerror(errno);
#endif
}

class TcpConnection : public Connection {
public:
	// A peer that does not read: past this much queued output it is dropped.
	static constexpr size_t MAX_PENDING = 64u << 20;

	TcpConnection(intptr_t s, std::string peer, std::string address) : _socket(s), _peer(std::move(peer)), _address(std::move(address))
	{
		setNonBlocking(s);
		int on = 1;
		setsockopt(Sock(s), IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&on), sizeof on);
	}
	~TcpConnection() override { close(); }

	void send(const std::vector<uint8_t> &bytes) override
	{
		std::lock_guard<std::mutex> lock(_mutex);
		if (_closed) return;
		if (_out.size() - _outStart + bytes.size() > MAX_PENDING) return closeLocked();
		_out.insert(_out.end(), bytes.begin(), bytes.end());
		flushLocked();
	}
	void receive(std::vector<uint8_t> &out) override
	{
		std::lock_guard<std::mutex> lock(_mutex);
		if (_closed) return;
		flushLocked();
		uint8_t buf[65536];
		while (!_closed) {
			const auto n = recv(Sock(_socket), reinterpret_cast<char *>(buf), int(sizeof buf), 0);
			if (n > 0) { out.insert(out.end(), buf, buf + n); continue; }
			if (n < 0 && wouldBlock()) break;
			closeLocked(); // 0: the peer closed; < 0: reset
		}
	}
	bool closed() override { std::lock_guard<std::mutex> lock(_mutex); return _closed; }
	std::string describe() const override { return _peer; }
	std::string peerAddress() const override { return _address; }
	void close() override { std::lock_guard<std::mutex> lock(_mutex); closeLocked(); }

private:
	std::mutex _mutex;
	intptr_t _socket;
	const std::string _peer, _address;
	std::vector<uint8_t> _out;
	size_t _outStart = 0;
	bool _closed = false;

	void flushLocked()
	{
		while (!_closed && _outStart < _out.size()) {
			const auto n = ::send(Sock(_socket), reinterpret_cast<const char *>(_out.data() + _outStart),
				int(std::min<size_t>(_out.size() - _outStart, 1 << 20)), MSG_NOSIGNAL);
			if (n > 0) _outStart += size_t(n);
			else if (n < 0 && wouldBlock()) break;
			else closeLocked();
		}
		if (_outStart == _out.size()) { _out.clear(); _outStart = 0; }
		else if (_outStart > (1u << 20)) { _out.erase(_out.begin(), _out.begin() + _outStart); _outStart = 0; }
	}
	void closeLocked()
	{
		if (_closed) return;
		_closed = true; // first: a failing flush calls this again
		// A Refuse queued just before closing should still go out: one try, the peer may be gone.
		if (_outStart < _out.size())
			::send(Sock(_socket), reinterpret_cast<const char *>(_out.data() + _outStart),
				int(std::min<size_t>(_out.size() - _outStart, 1 << 20)), MSG_NOSIGNAL);
#ifdef _WIN32
		shutdown(Sock(_socket), SD_SEND);
#else
		shutdown(Sock(_socket), SHUT_WR);
#endif
		closeSocket(_socket);
	}
};

// "host", "host:port", "[v6]:port" or a bare IPv6 address.
bool splitAddress(const std::string &address, uint16_t defaultPort, std::string &host, uint16_t &port)
{
	std::string portText;
	if (!address.empty() && address[0] == '[') {
		const size_t end = address.find(']');
		if (end == std::string::npos) return false;
		host = address.substr(1, end - 1);
		if (end + 1 < address.size()) {
			if (address[end + 1] != ':') return false;
			portText = address.substr(end + 2);
		}
	} else if (std::count(address.begin(), address.end(), ':') == 1) {
		host = address.substr(0, address.find(':'));
		portText = address.substr(address.find(':') + 1);
	} else
		host = address;
	port = defaultPort;
	if (!portText.empty()) {
		if (portText.size() > 5 || portText.find_first_not_of("0123456789") != std::string::npos) return false;
		const int p = std::stoi(portText);
		if (p < 1 || p > 65535) return false;
		port = uint16_t(p);
	}
	return !host.empty();
}

}

std::unique_ptr<TcpListener> TcpListener::open(uint16_t port, std::string &error)
{
	if (!startup()) { error = "Cannot start networking"; return nullptr; }
	const intptr_t s = intptr_t(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
	if (s == BAD_SOCKET) { error = "socket: " + lastError(); return nullptr; }
#ifndef _WIN32 // on Windows SO_REUSEADDR lets another program take the port
	int on = 1;
	setsockopt(Sock(s), SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
#endif
	sockaddr_in addr{};
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_ANY);
	addr.sin_port = htons(port);
	if (bind(Sock(s), reinterpret_cast<sockaddr *>(&addr), sizeof addr) != 0
		|| listen(Sock(s), 16) != 0) {
		error = "Port " + std::to_string(port) + ": " + lastError();
		closeSocket(s);
		return nullptr;
	}
	setNonBlocking(s);
	auto listener = std::unique_ptr<TcpListener>(new TcpListener());
	listener->_socket = s;
	listener->_port = port;
	return listener;
}

TcpListener::~TcpListener() { if (_socket != BAD_SOCKET) closeSocket(_socket); }

std::unique_ptr<Connection> TcpListener::accept()
{
	sockaddr_storage from{};
	SocketLen fromLen = sizeof from;
	const intptr_t s = intptr_t(::accept(Sock(_socket), reinterpret_cast<sockaddr *>(&from), &fromLen));
	if (s == BAD_SOCKET) return nullptr;
	char host[NI_MAXHOST] = "?", port[NI_MAXSERV] = "?";
	getnameinfo(reinterpret_cast<sockaddr *>(&from), fromLen, host, sizeof host, port, sizeof port, NI_NUMERICHOST | NI_NUMERICSERV);
	return std::make_unique<TcpConnection>(s, std::string(host) + ":" + port, host);
}

std::unique_ptr<Connection> tcpConnect(const std::string &address, uint16_t defaultPort, std::string &error)
{
	if (!startup()) { error = "Cannot start networking"; return nullptr; }
	std::string host;
	uint16_t port;
	if (!splitAddress(address, defaultPort, host, port)) { error = "Invalid address: " + address; return nullptr; }
	addrinfo hints{}, *found = nullptr;
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &found) != 0 || !found) {
		error = "Unknown host: " + host;
		return nullptr;
	}
	error = "Cannot connect to " + address;
	std::unique_ptr<Connection> result;
	for (addrinfo *a = found; a && !result; a = a->ai_next) {
		const intptr_t s = intptr_t(socket(a->ai_family, a->ai_socktype, a->ai_protocol));
		if (s == BAD_SOCKET) continue;
		// Non-blocking connect, so an unreachable host fails after 5 s, not minutes.
		setNonBlocking(s);
		bool ok = connect(Sock(s), a->ai_addr, SocketLen(a->ai_addrlen)) == 0;
		if (!ok && wouldBlock()) {
			fd_set writable, failed;
			FD_ZERO(&writable); FD_SET(Sock(s), &writable);
			FD_ZERO(&failed); FD_SET(Sock(s), &failed);
			timeval timeout{5, 0};
			int err = 0;
			SocketLen len = sizeof err;
			ok = select(int(s + 1), nullptr, &writable, &failed, &timeout) > 0
				&& getsockopt(Sock(s), SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&err), &len) == 0 && err == 0;
		}
		if (ok) {
			char numeric[NI_MAXHOST] = "";
			getnameinfo(a->ai_addr, SocketLen(a->ai_addrlen), numeric, sizeof numeric, nullptr, 0, NI_NUMERICHOST);
			result = std::make_unique<TcpConnection>(s, host + ":" + std::to_string(port), numeric);
		}
		else closeSocket(s);
	}
	freeaddrinfo(found);
	if (result) error.clear();
	return result;
}

std::unique_ptr<UdpSocket> UdpSocket::open(uint16_t port, std::string &error)
{
	if (!startup()) { error = "Cannot start networking"; return nullptr; }
	const intptr_t s = intptr_t(socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP));
	if (s == BAD_SOCKET) { error = "socket: " + lastError(); return nullptr; }
	sockaddr_in addr{};
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_ANY);
	addr.sin_port = htons(port);
	SocketLen len = sizeof addr;
	if (bind(Sock(s), reinterpret_cast<sockaddr *>(&addr), sizeof addr) != 0
		|| getsockname(Sock(s), reinterpret_cast<sockaddr *>(&addr), &len) != 0) {
		error = "UDP port " + std::to_string(port) + ": " + lastError();
		closeSocket(s);
		return nullptr;
	}
	setNonBlocking(s);
	auto socket = std::unique_ptr<UdpSocket>(new UdpSocket());
	socket->_socket = s;
	socket->_port = ntohs(addr.sin_port);
	return socket;
}

bool UdpSocket::endpoint(const std::string &ip, uint16_t port, Endpoint &out)
{
	in_addr addr{};
	if (inet_pton(AF_INET, ip.c_str(), &addr) != 1) return false;
	out.ip = addr.s_addr;
	out.port = htons(port);
	return true;
}

UdpSocket::~UdpSocket() { if (_socket != BAD_SOCKET) closeSocket(_socket); }

void UdpSocket::sendTo(const Endpoint &to, const uint8_t *data, size_t size)
{
	sockaddr_in addr{};
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = to.ip;
	addr.sin_port = to.port;
	// Lost or refused datagrams are the voice chat's normal life: no error.
	sendto(Sock(_socket), reinterpret_cast<const char *>(data), int(size), MSG_NOSIGNAL, reinterpret_cast<sockaddr *>(&addr), sizeof addr);
}

int UdpSocket::receive(uint8_t *data, size_t capacity, Endpoint &from)
{
	for (;;) {
		sockaddr_in addr{};
		SocketLen len = sizeof addr;
		const auto n = recvfrom(Sock(_socket), reinterpret_cast<char *>(data), int(capacity), 0, reinterpret_cast<sockaddr *>(&addr), &len);
		if (n >= 0) {
			from.ip = addr.sin_addr.s_addr;
			from.port = addr.sin_port;
			return int(n);
		}
#ifdef _WIN32
		// ICMP "port unreachable" from an earlier send, and datagrams cut to capacity: skip them.
		const int e = WSAGetLastError();
		if (e == WSAECONNRESET || e == WSAEMSGSIZE) continue;
#endif
		return -1;
	}
}

bool UdpSocket::wait(int ms)
{
	fd_set readable;
	FD_ZERO(&readable);
	FD_SET(Sock(_socket), &readable);
	timeval timeout{ms / 1000, (ms % 1000) * 1000};
	return select(int(_socket + 1), &readable, nullptr, nullptr, &timeout) > 0;
}

}
