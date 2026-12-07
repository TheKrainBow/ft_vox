#include "ft_vox.hpp"
#include "StoneEngine.hpp"
#include <cstdlib>
#include <cstdio>
#include <fstream>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

// A double-clicked console exe owns its console, which closes on exit: wait so errors stay readable.
static void waitIfOwnConsole()
{
	DWORD pid;
	if (GetConsoleProcessList(&pid, 1) == 1)
	{
		std::cerr << "\nPress Enter to close..." << std::flush;
		std::getchar();
	}
}

static LONG WINAPI onCrash(EXCEPTION_POINTERS *info)
{
	std::cerr << "\nft_vox crashed (exception 0x" << std::hex
		<< info->ExceptionRecord->ExceptionCode << ")" << std::endl;
	waitIfOwnConsole();
	return EXCEPTION_EXECUTE_HANDLER;
}
#endif

bool isWSL() {
	return (std::getenv("WSL_DISTRO_NAME") != nullptr); // WSL_DISTRO_NAME is set in WSL
}

int main(int argc, char **argv)
{
#ifdef _WIN32
	std::atexit(waitIfOwnConsole);
	SetUnhandledExceptionFilter(onCrash);
#endif
	int seed = 42;
	if (argc == 2)
	{
		seed = atoi(argv[1]);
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
	ThreadPool pool(std::thread::hardware_concurrency());
	StoneEngine stone(seed, pool);
	stone.run();
	// Ensure all worker threads are stopped before tearing down world/GL
	pool.joinThreads();
	return 0;
}
