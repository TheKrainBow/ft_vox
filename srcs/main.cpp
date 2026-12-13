#include "PerfLog.hpp"
#include "DebugCapture.hpp"
#include "ft_vox.hpp"
#include "StoneEngine.hpp"
#include "Seed.hpp"
#include <algorithm>
#include <cstdlib>
#include <cstdio>
#include <fstream>
#include <filesystem>
#include <vector>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mutex>

// Copies a stream to a log file next to the exe, so ft_voxDebug.exe output survives its console.
class TeeBuf : public std::streambuf
{
	std::streambuf *_console;
	std::ofstream _file;
	std::mutex _mutex; // worker threads log too
public:
	TeeBuf(std::streambuf *console, const std::filesystem::path &path)
		: _console(console), _file(path, std::ios::trunc) {}
protected:
	int overflow(int c) override
	{
		if (c == EOF)
			return 0;
		std::lock_guard<std::mutex> lock(_mutex);
		_file.put(char(c)).flush(); // flush every write: a crash must not lose the last lines
		return _console->sputc(char(c));
	}
	std::streamsize xsputn(const char *s, std::streamsize n) override
	{
		std::lock_guard<std::mutex> lock(_mutex);
		_file.write(s, n).flush();
		return _console->sputn(s, n);
	}
	int sync() override
	{
		return _console->pubsync();
	}
};

static void logToFilesIfConsole()
{
	if (!GetConsoleWindow()) // ft_vox.exe (no console) does not log
		return;
	wchar_t exePath[MAX_PATH];
	if (!GetModuleFileNameW(nullptr, exePath, MAX_PATH))
		return;
	const std::filesystem::path dir = std::filesystem::path(exePath).parent_path();
	// Never deleted: the streams are used until the process ends.
	std::cout.rdbuf(new TeeBuf(std::cout.rdbuf(), dir / "console.log"));
	std::cerr.rdbuf(new TeeBuf(std::cerr.rdbuf(), dir / "error.log"));
}

// A double-clicked console exe owns its console, which closes on exit: wait so errors stay readable.
static void waitIfOwnConsole()
{
	DWORD pid;
	if (GetConsoleProcessList(&pid, 1) == 1)
	{
		std::fputs("\nPress Enter to close...", stderr); // stdio: kept out of error.log
		std::getchar();
	}
}

static LONG WINAPI onCrash(EXCEPTION_POINTERS *info)
{
	const uintptr_t base = uintptr_t(GetModuleHandleW(nullptr));
	const EXCEPTION_RECORD &record = *info->ExceptionRecord;
	std::cerr << "\nft_vox crashed (exception 0x" << std::hex << record.ExceptionCode
		<< " at exe+0x" << uintptr_t(record.ExceptionAddress) - base;
	if (record.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record.NumberParameters >= 2)
		std::cerr << (record.ExceptionInformation[0] ? ", writing 0x" : ", reading 0x") << record.ExceptionInformation[1];
	std::cerr << ", thread " << std::dec << GetCurrentThreadId() << ")\nstack:" << std::hex;
	// The handler runs on the crashed thread's stack: the frames below it are the crash's.
	void *frames[48];
	for (USHORT i = 0, n = RtlCaptureStackBackTrace(0, 48, frames, nullptr); i < n; ++i)
		std::cerr << " " << uintptr_t(frames[i]) - base;
	std::cerr << std::dec << std::endl;
	waitIfOwnConsole();
	return EXCEPTION_EXECUTE_HANDLER;
}
#endif

namespace
{
struct GraphicsDevice
{
	std::string vendor;
	std::string pciAddress;
	bool isBootVga = false;
};

void glfwErrorCallback(int error, const char *description)
{
	std::cerr << "GLFW error " << error << ": "
		<< (description ? description : "unknown error") << std::endl;
}

#if defined(__linux__)
std::vector<GraphicsDevice> detectGraphicsDevices()
{
	std::vector<GraphicsDevice> devices;
	std::error_code error;

	for (std::filesystem::directory_iterator entry("/sys/class/drm", error), end;
		 !error && entry != end; entry.increment(error))
	{
		const std::string name = entry->path().filename().string();
		if (name.rfind("card", 0) != 0 || name.find('-') != std::string::npos)
			continue;

		std::ifstream vendorFile(entry->path() / "device/vendor");
		std::string vendor;
		if (!(vendorFile >> vendor))
			continue;

		int bootVga = 0;
		std::ifstream(entry->path() / "device/boot_vga") >> bootVga;

		std::error_code pathError;
		const std::filesystem::path devicePath =
			std::filesystem::canonical(entry->path() / "device", pathError);
		devices.push_back({vendor,
			pathError ? std::string() : devicePath.filename().string(),
			bootVga == 1});
	}
	return devices;
}

std::string makeDriPrimePciSelector(std::string pciAddress)
{
	if (pciAddress.empty())
		return {};
	std::replace(pciAddress.begin(), pciAddress.end(), ':', '_');
	std::replace(pciAddress.begin(), pciAddress.end(), '.', '_');
	return "pci-" + pciAddress;
}

void configureDefaultGpuPreference()
{
	// An explicit user choice always wins, including DRI_PRIME=0.
	if (std::getenv("DRI_PRIME") || std::getenv("__NV_PRIME_RENDER_OFFLOAD")
		|| std::getenv("__GLX_VENDOR_LIBRARY_NAME"))
	{
		std::cout << "GPU preference: using environment override" << std::endl;
		return;
	}

	const std::vector<GraphicsDevice> devices = detectGraphicsDevices();
	if (devices.size() < 2)
		return;

	// NVIDIA's EGL path only needs PRIME_RENDER_OFFLOAD; GLX additionally
	// needs the GLVND vendor name.  Set both because GLFW may select either.
	const auto nvidia = std::find_if(devices.begin(), devices.end(),
		[](const GraphicsDevice &device) {
			return device.vendor == "0x10de" && !device.isBootVga;
		});
	if (nvidia != devices.end())
	{
		setenv("__NV_PRIME_RENDER_OFFLOAD", "1", 0);
		setenv("__GLX_VENDOR_LIBRARY_NAME", "nvidia", 0);
		std::cout << "GPU preference: NVIDIA " << nvidia->pciAddress << std::endl;
		return;
	}

	// Mesa accepts a stable PCI selector for AMD render-offload devices.
	const auto amd = std::find_if(devices.begin(), devices.end(),
		[](const GraphicsDevice &device) {
			return device.vendor == "0x1002" && !device.isBootVga;
		});
	if (amd != devices.end())
	{
		const std::string selector = makeDriPrimePciSelector(amd->pciAddress);
		if (!selector.empty())
		{
			setenv("DRI_PRIME", selector.c_str(), 0);
			std::cout << "GPU preference: AMD " << amd->pciAddress << std::endl;
		}
	}
}
#else
void configureDefaultGpuPreference() {}
#endif
}

bool isWSL() {
	return (std::getenv("WSL_DISTRO_NAME") != nullptr); // WSL_DISTRO_NAME is set in WSL
}

int main(int argc, char **argv)
{
	perf::secondsSinceStart(); // perf log times count from here
#ifdef _WIN32
	logToFilesIfConsole();
	if (GetConsoleWindow()) perf::flag() = true; // ft_voxDebug.exe logs performance
	std::atexit(waitIfOwnConsole);
	SetUnhandledExceptionFilter(onCrash);
#endif
	// Log mode: the console goes through debugcapture, for "Send debug logs to the server".
	struct Capture { Capture() { debugcapture::start(); } ~Capture() { debugcapture::stop(); } };
	std::optional<Capture> capture;
	if (perf::enabled()) capture.emplace();
	configureDefaultGpuPreference();
	glfwSetErrorCallback(glfwErrorCallback);

	// A seed on the command line skips the menu and plays that world.
	std::optional<int> seed;
	if (argc == 2)
	{
		seed = parseSeed(argv[1]);
		if (!seed)
		{
			std::cerr << "Invalid seed '" << argv[1] << "': expected an integer in the int range." << std::endl;
			return 1;
		}
	}
	// Under sanitizers, Mesa's driver threads can trigger benign data race
	// reports. Disabling Mesa's multi-threaded GL dispatch reduces noise.
	// This environment hint is harmless if unsupported.
#ifndef _WIN32 // Mesa-only hint; Windows has no setenv
	setenv("MESA_GLTHREAD", "0", 1);
#endif
	if (!std::ifstream("shaders/compute/frustum_cull.glsl"))
	{
		std::cerr << "Cannot find the shaders/ folder. Run ft_vox from its own folder, "
			"next to shaders/ and textures/ (extract the zip first)." << std::endl;
		return 1;
	}
	if (!glfwInit())
	{
		std::cerr << "Failed to initialize GLFW" << std::endl;
		return -1;
	}
	// Leave a quarter of the hardware threads (at least 2) to the render thread,
	// the display worker and the GL driver: with every core generating, Windows
	// stalled frames 50-190 ms in glfwPollEvents (16 threads: 12 workers fixed it
	// at no loading cost). FT_VOX_WORKERS=N overrides the count.
	const unsigned hardware = std::max(1u, std::thread::hardware_concurrency());
	const unsigned reserved = std::max(2u, hardware / 4);
	unsigned workers = hardware > reserved ? hardware - reserved : 1u;
	if (const char* env = std::getenv("FT_VOX_WORKERS"); env && std::atoi(env) > 0)
		workers = unsigned(std::atoi(env));
	ThreadPool pool(workers);
	// Heap, not stack: StoneEngine is ~6 MB and the Windows main thread stack is 1 MB.
	auto stone = std::make_unique<StoneEngine>(seed, pool);
	if (!stone->isInitialized())
	{
		pool.joinThreads();
		return EXIT_FAILURE;
	}
	stone->run();
	// Ensure all worker threads are stopped before tearing down world/GL
	quitStep("stopping the generation threads");
	pool.joinThreads();
	quitStep("engine next");
	return 0;
}
