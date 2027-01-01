#pragma once

#include <GL/glew.h>
#include <GLFW/glfw3.h>
#include <glm/glm.hpp>

#include <functional>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include "stb_truetype.hpp"
#include "TextEdit.hpp"

// Immediate-mode 2D UI drawn over the frame: flat rectangles, TrueType text,
// and widgets (buttons, a text field, a toast) that keep their animation state
// by id. Coordinates are framebuffer pixels, origin top-left; menus multiply
// their sizes by scale() so they look the same at any height (1080p base).
class UI {
public:
	enum Font { REGULAR, BOLD, MONO, FONT_COUNT };
	enum Align { LEFT, CENTER };

	bool init();
	void shutdownGL();

	// Input, fed by the engine's GLFW callbacks.
	void onMouseButton(int button, int action);
	void onChar(unsigned int codepoint);
	void onKey(int key, int scancode, int action, int mods);

	// The cursor is in framebuffer pixels.
	void beginFrame(int width, int height, double cursorX, double cursorY);
	void endFrame();
	float scale() const { return _height / 1080.0f; }
	int width() const { return _width; }
	int height() const { return _height; }
	// Multiplies every color's alpha, for fades.
	void setAlpha(float alpha) { _alpha = alpha; }
	// Widgets drawn while not interactive ignore the mouse and keyboard.
	void setInteractive(bool interactive) { _interactive = interactive; }

	void rect(float x, float y, float w, float h, glm::vec4 color);
	// Border of thickness t inside the rectangle.
	void frame(float x, float y, float w, float h, float t, glm::vec4 color);
	// y is the text's vertical center.
	void text(const std::string &str, float x, float y, Font font, float px, glm::vec4 color, Align align = LEFT);
	// Baseline-anchored text, for HUD line stacks.
	void textBaseline(const std::string &str, float x, float baseline, Font font, float px, glm::vec4 color);
	float textWidth(const std::string &str, Font font, float px);

	// Centered at (cx, cy). Returns true on click: pressed and released on it.
	bool button(const std::string &id, const std::string &label, float cx, float cy, float w, float h, bool enabled = true);
	// Single-line text field; accept filters typed characters. Returns true
	// when Enter is pressed while it has focus. onInput(input, edited) runs after
	// each queued input and returns true if it replaced the field contents.
	bool textField(const std::string &id, std::string &value, float cx, float cy, float w, float h,
		size_t maxLength, bool (*accept)(char), const std::function<bool(const textedit::Input &, bool)> &onInput = {});
	void focus(const std::string &id) { _focusId = id; }
	bool focused(const std::string &id) const { return _focusId == id; }
	// Horizontal slider: drag, or click to jump. value snaps to step in
	// [min, max]; label(value) is drawn on it. Returns true when value changed.
	bool slider(const std::string &id, float &value, float min, float max, float step,
		const std::function<std::string(float)> &label, float cx, float cy, float w, float h);
	// Shows label and the selected option; a click opens the option list below
	// it, drawn over later widgets. While open it takes all mouse input, and a
	// click outside closes it. Returns true when the selection changed.
	bool dropdown(const std::string &id, const std::string &label, int &selected,
		const std::vector<std::string> &options, float cx, float cy, float w, float h);
	// Closes an open dropdown; false if none was open (Escape goes to the screen).
	bool closePopup();

	// An RGBA image file as a texture for image() (nearest filtering, for pixel art);
	// prepare, if given, edits its pixels first. 0 when it cannot be read. Deleted by shutdownGL.
	GLuint loadImage(const std::string &path, void (*prepare)(unsigned char *rgba, int w, int h) = nullptr);
	void image(float x, float y, float w, float h, GLuint texture, glm::vec4 tint = glm::vec4(1.0f));
	// A texture the caller made and owns (a render target), drawn by image() as RGBA.
	void addImage(GLuint texture) { _ownedElsewhere.push_back(texture); }

	// Called on each click of a button, a slider or a dropdown entry (the click sound).
	std::function<void()> onClick;

	// Short message near the bottom of the screen, fading out after about 2 s.
	void toast(const std::string &message);

private:
	struct Vertex { float x, y, u, v, r, g, b, a; };
	struct BakedFont { GLuint texture = 0; int size = 0; std::vector<stbtt_packedchar> chars; };
	struct WidgetState { float hover = 0.0f; float press = 0.0f; float sliderPos = -1.0f; };

	GLuint _program = 0, _vao = 0, _vbo = 0;
	std::vector<unsigned char> _fontFiles[FONT_COUNT];
	std::map<std::pair<int, int>, BakedFont> _baked;
	std::vector<Vertex> _batch;
	GLuint _batchTexture = 0;
	std::vector<GLuint> _images; // loadImage's: sampled as RGBA, glyph atlases as coverage
	std::vector<GLuint> _ownedElsewhere; // addImage's: RGBA too, not deleted here

	int _width = 1, _height = 1;
	float _alpha = 1.0f;
	bool _interactive = true;
	double _time = 0.0, _dt = 0.0;

	float _sliderGrab = 0.0f; // cursor offset from the handle center
	double _mouseX = 0.0, _mouseY = 0.0;
	bool _mouseDown = false, _mousePressed = false, _mouseReleased = false;
	std::vector<textedit::Input> _input; // keys and typed text of this frame, in order
	bool _enter = false;

	std::unordered_map<std::string, WidgetState> _widgets;
	std::string _activeId; // button pressed, waiting for release
	std::string _focusId;  // text field receiving keys
	double _caretTime = 0.0;
	textedit::State _edit;          // caret and selection of the focused field
	std::string _editId, _editValue; // which field, and its value as left last frame
	std::string _openDropdown; // takes the mouse while open
	struct DropdownList { float x = 0, y = 0, w = 0, rowH = 0, alpha = 1; int selected = 0, hover = -1;
		std::vector<std::string> options; bool visible = false; } _dropList;
	std::string _toast;
	double _toastTime = -100.0;

	const BakedFont &baked(Font font, float px);
	void quad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, glm::vec4 color, GLuint texture);
	void flush();
	void drawToast();
	// The widget id may take the mouse: no dropdown open, or it is that dropdown.
	bool hovered(const std::string &id, float x, float y, float w, float h) const;
	void drawDropdownList();
	WidgetState &animate(const std::string &id, bool hover, bool press);
};
