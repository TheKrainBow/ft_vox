#include "DebugCapture.hpp"
#include <algorithm>
#include <cstdio>
#include <deque>
#include <fstream>
#include <mutex>
#include <thread>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#else
#include <sys/utsname.h>
#include <unistd.h>
#endif

namespace debugcapture {
namespace {

#ifdef _WIN32
int sysRead(int fd, char *buf, int n) { return _read(fd, buf, unsigned(n)); }
int sysWrite(int fd, const char *buf, int n) { return _write(fd, buf, unsigned(n)); }
int sysPipe(int fds[2]) { return _pipe(fds, 1 << 16, _O_BINARY); }
int sysDup(int fd) { return _dup(fd); }
int sysDup2(int from, int to) { return _dup2(from, to); }
int sysClose(int fd) { return _close(fd); }
#else
int sysRead(int fd, char *buf, int n) { return int(read(fd, buf, size_t(n))); }
int sysWrite(int fd, const char *buf, int n) { return int(write(fd, buf, size_t(n))); }
int sysPipe(int fds[2]) { return pipe(fds); }
int sysDup(int fd) { return dup(fd); }
int sysDup2(int from, int to) { return dup2(from, to); }
int sysClose(int fd) { return close(fd); }
#endif

constexpr size_t MAX_KEPT = 20000; // lines not sent yet; the oldest go past this
std::mutex mutex;
bool collecting = false;
std::deque<std::string> kept;

struct Stream {
	int fd;
	FILE *file;
	int original = -1; // the real console, echoed to
	std::thread reader;
};
Stream streams[2] = {{1, stdout, -1, {}}, {2, stderr, -1, {}}};

void readLoop(int in, int out)
{
	std::string partial;
	char buf[4096];
	for (int n; (n = sysRead(in, buf, sizeof buf)) > 0;) {
		for (int done = 0, w; done < n && (w = sysWrite(out, buf + done, n - done)) > 0;) done += w;
		std::lock_guard<std::mutex> lock(mutex);
		if (!collecting) { partial.clear(); continue; }
		partial.append(buf, size_t(n));
		for (size_t nl; (nl = partial.find('\n')) != std::string::npos; partial.erase(0, nl + 1)) {
			kept.push_back(partial.substr(0, nl > 0 && partial[nl - 1] == '\r' ? nl - 1 : nl));
			if (kept.size() > MAX_KEPT) kept.pop_front();
		}
	}
	sysClose(in);
}

}

void start()
{
	// A pipe makes stdout fully buffered: keep lines flowing (Windows has no line buffering).
#ifdef _WIN32
	std::setvbuf(stdout, nullptr, _IONBF, 0);
#else
	std::setvbuf(stdout, nullptr, _IOLBF, 1 << 14);
#endif
	for (Stream &s : streams) {
		std::fflush(s.file);
		int fds[2];
		s.original = sysDup(s.fd);
		if (s.original < 0) continue; // no console (ft_vox.exe): nothing to capture
		if (sysPipe(fds) != 0) {
			sysClose(s.original);
			s.original = -1;
			continue;
		}
		sysDup2(fds[1], s.fd);
		sysClose(fds[1]);
		s.reader = std::thread(readLoop, fds[0], s.original);
	}
}

void stop()
{
	for (Stream &s : streams) {
		if (s.original < 0) continue;
		std::fflush(s.file);
		sysDup2(s.original, s.fd); // closes the pipe's last write end: the reader sees its end
		s.reader.join();
		sysClose(s.original);
		s.original = -1;
	}
}

void setCollecting(bool on)
{
	std::lock_guard<std::mutex> lock(mutex);
	if (!on) kept.clear();
	collecting = on;
}

std::vector<std::string> take(size_t max)
{
	std::lock_guard<std::mutex> lock(mutex);
	const size_t n = std::min(max, kept.size());
	std::vector<std::string> lines(kept.begin(), kept.begin() + long(n));
	kept.erase(kept.begin(), kept.begin() + long(n));
	return lines;
}

std::vector<std::string> systemInfo()
{
	std::vector<std::string> lines;
	std::string cpu = "unknown";
	unsigned long long ramMb = 0;
#ifdef _WIN32
	lines.push_back("OS: Windows");
	char name[256];
	DWORD size = sizeof name;
	if (RegGetValueA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
			"ProcessorNameString", RRF_RT_REG_SZ, nullptr, name, &size) == ERROR_SUCCESS)
		cpu = name;
	MEMORYSTATUSEX memory{};
	memory.dwLength = sizeof memory;
	if (GlobalMemoryStatusEx(&memory)) ramMb = memory.ullTotalPhys >> 20;
#else
	utsname os{};
	if (uname(&os) == 0) lines.push_back(std::string("OS: ") + os.sysname + " " + os.release + " " + os.machine);
	std::ifstream cpuinfo("/proc/cpuinfo");
	for (std::string line; std::getline(cpuinfo, line);)
		if (line.rfind("model name", 0) == 0 && line.find(':') != std::string::npos) {
			cpu = line.substr(line.find(':') + 2);
			break;
		}
	const long pages = sysconf(_SC_PHYS_PAGES), pageSize = sysconf(_SC_PAGE_SIZE);
	if (pages > 0 && pageSize > 0) ramMb = (unsigned long long)pages * (unsigned long long)pageSize >> 20;
#endif
	lines.push_back("CPU: " + cpu);
	lines.push_back("Hardware threads: " + std::to_string(std::thread::hardware_concurrency()));
	lines.push_back("RAM: " + std::to_string(ramMb) + " MB");
	return lines;
}

}
