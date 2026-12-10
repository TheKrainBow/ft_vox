#pragma once

// A byte stream to one peer: the in-memory pipe of single-player now, TCP in
// step 6 (docs/adr/0001-multiplayer.md). Thread-safe, never blocks.
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

class Connection {
public:
	virtual ~Connection() = default;
	virtual void send(const std::vector<uint8_t> &bytes) = 0;
	// Appends what has arrived, even after the peer closed.
	virtual void receive(std::vector<uint8_t> &out) = 0;
	virtual bool closed() = 0;
	virtual void close() = 0;
	// Who is on the other end, for logs: "address:port" over TCP.
	virtual std::string describe() const { return "local"; }
	// The peer's numeric IPv4 address, for the voice chat's UDP; the in-memory pipe's
	// peer is this machine.
	virtual std::string peerAddress() const { return "127.0.0.1"; }
};

// Two connected ends: what one sends, the other receives.
inline std::pair<std::unique_ptr<Connection>, std::unique_ptr<Connection>> memoryPipe()
{
	struct Shared {
		std::mutex mutex;
		std::vector<uint8_t> queue[2];
		bool closed = false;
	};
	struct End : Connection {
		std::shared_ptr<Shared> s;
		int side;
		End(std::shared_ptr<Shared> shared, int i) : s(std::move(shared)), side(i) {}
		~End() override { close(); }
		void send(const std::vector<uint8_t> &bytes) override {
			std::lock_guard<std::mutex> lock(s->mutex);
			if (!s->closed) s->queue[1 - side].insert(s->queue[1 - side].end(), bytes.begin(), bytes.end());
		}
		void receive(std::vector<uint8_t> &out) override {
			std::lock_guard<std::mutex> lock(s->mutex);
			out.insert(out.end(), s->queue[side].begin(), s->queue[side].end());
			s->queue[side].clear();
		}
		bool closed() override { std::lock_guard<std::mutex> lock(s->mutex); return s->closed; }
		void close() override { std::lock_guard<std::mutex> lock(s->mutex); s->closed = true; }
	};
	auto shared = std::make_shared<Shared>();
	return {std::make_unique<End>(shared, 0), std::make_unique<End>(shared, 1)};
}
