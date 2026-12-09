#pragma once

// Log mode only (perf::enabled()): stdout and stderr go through pipes read by a
// thread that echoes them to the real console and, while collecting, keeps the
// complete lines for the server ("Send debug logs to the server" in Settings).
// stdout catches printf ([perf], [gl]) as well as std::cout.
#include <string>
#include <vector>

namespace debugcapture {

void start();
// Puts the original stdout/stderr back and echoes what is left in the pipes.
void stop();
// Off: drops what was kept and keeps nothing more (no backlog when turned on).
void setCollecting(bool on);
// The kept lines, at most `max`, oldest first.
std::vector<std::string> take(size_t max);
// OS, CPU, threads, RAM: the machine's half of the debug info.
std::vector<std::string> systemInfo();

}
