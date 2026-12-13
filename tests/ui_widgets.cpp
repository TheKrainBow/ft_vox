// Menu widgets (button, slider, dropdown) on a headless EGL context, so the
// real UI (shader, fonts, batching) runs.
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

static void feed(UI &ui, double x, double y, Input in)
{
	if (in.press)
		ui.onMouseButton(GLFW_MOUSE_BUTTON_LEFT, GLFW_PRESS);
	if (in.release)
		ui.onMouseButton(GLFW_MOUSE_BUTTON_LEFT, GLFW_RELEASE);
	ui.beginFrame(1920, 1080, x, y);
}

// Slider 400x80 centered at (960, 300): x in [760, 1160), values 0..100 by 10.
static float slide(UI &ui, float value, double x, double y, Input in)
{
	feed(ui, x, y, in);
	ui.slider("s", value, 0.0f, 100.0f, 10.0f, [](float v) { return std::to_string(int(v)); }, 960, 300, 400, 80);
	ui.endFrame();
	return value;
}

// A dropdown at (960, 300) whose list opens below it over a button at (960, 380):
// rows of 80 px from y 340, so option 0 covers the button (y 340-420) and option 1
// is at y 460. Returns whether the button clicked.
static bool menu(UI &ui, int &selected, double x, double y, Input in)
{
	feed(ui, x, y, in);
	ui.dropdown("d", "MSAA", selected, {"Off", "2x", "4x"}, 960, 300, 400, 80);
	const bool clicked = ui.button("under", "Under", 960, 380, 400, 80);
	ui.endFrame();
	return clicked;
}

static void sliders(UI &ui)
{
	float v = 50.0f;
	v = slide(ui, v, 760, 300, {true, false});
	require(v == 0.0f, "click on the slider's left end does not jump to the minimum");
	v = slide(ui, v, 1159, 300, {});
	require(v == 100.0f, "dragging to the right end does not reach the maximum");
	v = slide(ui, v, 2000, 300, {});
	require(v == 100.0f, "dragging past the end leaves the range");
	v = slide(ui, v, 870, 300, {false, true});
	require(v == 30.0f, "release does not set the snapped value"); // (870-760)/400*100 = 27.5 -> 30
	v = slide(ui, v, 1100, 300, {});
	require(v == 30.0f, "slider moves after release");
	v = slide(ui, v, 1100, 100, {true, true});
	require(v == 30.0f, "a click outside moves the slider");
}

static void dropdowns(UI &ui)
{
	int selected = 2;
	require(!menu(ui, selected, 960, 300, {true, true}) && selected == 2, "opening changes the selection");
	// While open, the list covers the button below: a click there picks option 0.
	require(!menu(ui, selected, 960, 380, {true, true}), "click on the list reaches the widget below");
	require(selected == 0, "click on an option does not select it");
	menu(ui, selected, 960, 300, {true, true});
	require(!menu(ui, selected, 960, 460, {true, true}) && selected == 1, "click on option 1 does not select it");
	// Closed again: the button below works.
	require(menu(ui, selected, 960, 380, {true, true}), "button under a closed dropdown does not click");
	// Open, then click outside: closes without selecting or clicking anything.
	menu(ui, selected, 960, 300, {true, true});
	require(!menu(ui, selected, 960, 1000, {true, true}) && selected == 1, "a click outside changes something");
	require(!menu(ui, selected, 960, 460, {true, true}) && selected == 1, "the list stays open after a click outside");
	// Escape (closePopup) closes it; with nothing open it reports false.
	menu(ui, selected, 960, 300, {true, true});
	require(ui.closePopup() && !ui.closePopup(), "closePopup does not close the open dropdown once");
	require(menu(ui, selected, 960, 380, {true, true}), "button blocked after closePopup");
}

// Typed text is UTF-8: French accents reach a field that takes them, Backspace
// removes a whole character, ASCII-only fields drop them, and the glyphs exist.
static void accents(UI &ui)
{
	auto type = [&](const std::string &id, std::string &value, bool (*accept)(char), std::vector<unsigned> chars, int backspaces = 0) {
		ui.focus(id);
		for (unsigned c : chars)
			ui.onChar(c);
		for (int i = 0; i < backspaces; ++i)
			ui.onKey(GLFW_KEY_BACKSPACE, 0, GLFW_PRESS, 0);
		ui.beginFrame(1920, 1080, 0, 0);
		ui.textField(id, value, 960, 540, 600, 60, 200, accept);
		ui.endFrame();
	};
	auto any = [](char c) { return c >= ' ' || static_cast<unsigned char>(c) >= 0x80; };
	auto ascii = [](char c) { return c >= 'a' && c <= 'z'; };
	std::string chat;
	// "ça été œuvre €", then a CJK character the fonts do not hold.
	type("chat", chat, any, {0xE7, 'a', ' ', 0xE9, 't', 0xE9, ' ', 0x153, 'u', 'v', 'r', 'e', ' ', 0x20AC, 0x4E2D});
	require(chat == "\xC3\xA7" "a \xC3\xA9t\xC3\xA9 \xC5\x93uvre \xE2\x82\xAC", "accented text was not typed as UTF-8");
	type("chat", chat, any, {}, 2);
	require(chat == "\xC3\xA7" "a \xC3\xA9t\xC3\xA9 \xC5\x93uvre", "Backspace did not remove a whole character");
	std::string name;
	type("name", name, ascii, {'a', 0xE9, 'b'});
	require(name == "ab", "an ASCII-only field took an accent");
	for (const char *glyph : {"\xC3\xA9", "\xC3\xA7", "\xC3\xA0", "\xC5\x93", "\xE2\x82\xAC", "\xC2\xAB"})
		require(ui.textWidth(glyph, UI::REGULAR, 30.0f) > 5.0f, "an accented glyph has no width");
	require(ui.textWidth("\xE4\xB8\xAD", UI::REGULAR, 30.0f) == 0.0f, "an unbaked character takes room");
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

		sliders(ui);
		dropdowns(ui);
		accents(ui);
		ui.shutdownGL();
	}
	eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
	eglDestroyContext(display, context);
	eglTerminate(display);
	std::cout << "UI button, slider, dropdown and accented text tests passed" << std::endl;
}
