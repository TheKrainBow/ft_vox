// Menu buttons click only when pressed and released on them, on a headless
// EGL context so the real UI (shader, fonts, batching) runs.
#include "UI.hpp"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <cstdlib>
#include <iostream>

bool isWSL() { return false; }

static void require(bool ok, const char *message)
{
	if (!ok)
	{
		std::cerr << "FAIL: " << message << std::endl;
		std::exit(1);
	}
}

struct Input { bool press = false, release = false; };

// One frame: GLFW callbacks run before the frame, as in pollEvents.
static bool frame(UI &ui, double x, double y, Input in, bool enabled = true, bool interactive = true)
{
	if (in.press)
		ui.onMouseButton(GLFW_MOUSE_BUTTON_LEFT, GLFW_PRESS);
	if (in.release)
		ui.onMouseButton(GLFW_MOUSE_BUTTON_LEFT, GLFW_RELEASE);
	ui.beginFrame(1920, 1080, x, y);
	ui.setInteractive(interactive);
	// 400x80 button centered at (960, 540): x in [760, 1160), y in [500, 580).
	const bool clicked = ui.button("play", "Singleplayer", 960, 540, 400, 80, enabled);
	ui.endFrame();
	return clicked;
}

int main()
{
	// The UI shaders are GLSL 460; Mesa's software renderer needs the override.
	setenv("MESA_GL_VERSION_OVERRIDE", "4.6", 1);
	setenv("MESA_GLSL_VERSION_OVERRIDE", "460", 1);
	auto getDisplay = reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(
		eglGetProcAddress("eglGetPlatformDisplayEXT"));
	require(getDisplay != nullptr, "Surfaceless EGL unavailable");
	EGLDisplay display = getDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
	require(eglInitialize(display, nullptr, nullptr), "EGL initialization failed");
	require(eglBindAPI(EGL_OPENGL_API), "OpenGL EGL binding failed");
	const EGLint configAttrs[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
		EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_NONE};
	EGLConfig config;
	EGLint count;
	require(eglChooseConfig(display, configAttrs, &config, 1, &count) && count > 0,
		"EGL configuration unavailable");
	const EGLint contextAttrs[] = {EGL_CONTEXT_MAJOR_VERSION, 4,
		EGL_CONTEXT_MINOR_VERSION, 6, EGL_CONTEXT_OPENGL_PROFILE_MASK,
		EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
	EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, contextAttrs);
	require(context != EGL_NO_CONTEXT, "OpenGL 4.6 context unavailable");
	require(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context),
		"EGL context activation failed");
	glewExperimental = GL_TRUE;
	// GLEW loads the GL functions, then fails on GLX: there is no X display.
	const GLenum glew = glewInit();
	require(glew == GLEW_OK || glew == GLEW_ERROR_NO_GLX_DISPLAY, "GLEW initialization failed");

	{
		UI ui;
		require(ui.init(), "UI initialization failed");
		const double inX = 960, inY = 540, outX = 100, outY = 100;

		require(!frame(ui, inX, inY, {true, false}), "press alone clicks");
		require(frame(ui, inX, inY, {false, true}), "press and release inside does not click");
		require(!frame(ui, inX, inY, {}), "click repeats on the next frame");

		// A fast click at low FPS lands in one frame.
		require(frame(ui, inX, inY, {true, true}), "press and release in one frame does not click");
		require(!frame(ui, inX, inY, {}), "click repeats after a same-frame press and release");

		frame(ui, outX, outY, {true, false});
		require(!frame(ui, inX, inY, {false, true}), "press outside then release inside clicks");

		frame(ui, inX, inY, {true, false});
		require(!frame(ui, outX, outY, {false, true}), "release outside clicks");

		frame(ui, inX, inY, {true, false}, false);
		require(!frame(ui, inX, inY, {false, true}, false), "disabled button clicks");

		frame(ui, inX, inY, {true, false}, true, false);
		require(!frame(ui, inX, inY, {false, true}, true, false), "non-interactive button clicks");

		// Edges: x in [760, 1160).
		frame(ui, 760, 500, {true, false});
		require(frame(ui, 760, 500, {false, true}), "top-left edge does not click");
		frame(ui, 1160, 540, {true, false});
		require(!frame(ui, 1160, 540, {false, true}), "right edge clicks");

		ui.shutdownGL();
	}
	eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
	eglDestroyContext(display, context);
	eglTerminate(display);
	std::cout << "UI button click tests passed" << std::endl;
}
