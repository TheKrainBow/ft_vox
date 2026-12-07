#pragma once
// Opt-in performance log for measuring on a real GPU: run with FT_VOX_PERF=1
// (any build), or start ft_voxDebug.exe on Windows (main.cpp turns it on).
// Prints one line per second (frames, GPU uploads) and one per loading pass.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>

namespace perf {
using Clock = std::chrono::steady_clock;

inline std::atomic_bool& flag() {
	static std::atomic_bool on{[] {
		const char* value = std::getenv("FT_VOX_PERF");
		return value && *value && *value != '0';
	}()};
	return on;
}
inline bool enabled() { return flag().load(std::memory_order_relaxed); }
inline double secondsSinceStart() {
	static const Clock::time_point start = Clock::now();
	return std::chrono::duration<double>(Clock::now() - start).count();
}

struct Counters {
	std::atomic<long long> uploads{0}, uploadBytes{0}, uploadUs{0}, uploadMaxUs{0};
	long long frameTicksUs = 0, frameUploadUs = 0; // render thread only: current frame
};
inline Counters& counters() { static Counters c; return c; }

// Render thread: one GPU upload of the world buffer (time includes the wait
// for the GPU to release the previous buffers).
inline void upload(long long bytes, Clock::time_point start) {
	if (!enabled()) return;
	long long us = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count();
	auto& c = counters();
	++c.uploads; c.uploadBytes += bytes; c.uploadUs += us; c.frameUploadUs += us;
	for (long long max = c.uploadMaxUs; us > max && !c.uploadMaxUs.compare_exchange_weak(max, us);) {}
}

// Render thread: the game ticks (water simulation) run in this frame.
inline void ticks(Clock::time_point start) {
	if (!enabled()) return;
	counters().frameTicksUs += std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count();
}

// Render thread, once per presented frame: prints a summary every second,
// with the slowest frame split into game ticks, GPU uploads and the rest
// (rendering and buffer swap).
inline void frame() {
	if (!enabled()) return;
	static Clock::time_point last = Clock::now(), windowStart = last;
	static long long frames = 0, totalUs = 0, maxUs = 0, maxTicksUs = 0, maxUploadUs = 0;
	auto now = Clock::now();
	long long us = std::chrono::duration_cast<std::chrono::microseconds>(now - last).count();
	last = now;
	auto& c = counters();
	++frames; totalUs += us;
	if (us > maxUs) { maxUs = us; maxTicksUs = c.frameTicksUs; maxUploadUs = c.frameUploadUs; }
	c.frameTicksUs = c.frameUploadUs = 0;
	if (now - windowStart < std::chrono::seconds(1)) return;
	long long uploads = c.uploads.exchange(0), bytes = c.uploadBytes.exchange(0);
	long long uploadUs = c.uploadUs.exchange(0), uploadMaxUs = c.uploadMaxUs.exchange(0);
	double seconds = std::chrono::duration<double>(now - windowStart).count();
	std::printf("[perf] %6.1fs fps %5.1f | frame avg %5.1f max %6.1f ms (ticks %.1f, uploads %.1f, rest %.1f) | GPU uploads %lld, %.1f MB, avg %.2f max %.2f ms\n",
		secondsSinceStart(), frames / seconds, totalUs / 1000.0 / frames, maxUs / 1000.0,
		maxTicksUs / 1000.0, maxUploadUs / 1000.0, (maxUs - maxTicksUs - maxUploadUs) / 1000.0,
		uploads, bytes / 1e6, uploads ? uploadUs / 1000.0 / uploads : 0.0, uploadMaxUs / 1000.0);
	std::fflush(stdout);
	windowStart = now; frames = 0; totalUs = 0; maxUs = 0;
}
}
