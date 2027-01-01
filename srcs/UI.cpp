#include "UI.hpp"
#include "ft_vox.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <iostream>
#include <iterator>

#include "Utf8.hpp"
#include "stb_image.h"

static const char *FONT_PATHS[UI::FONT_COUNT] = {
	"textures/TAHOMA.TTF",
	"textures/TAHOMABD.TTF",
	"textures/CASCADIAMONO.TTF",
};

static float smooth(float t) { return t * t * (3.0f - 2.0f * t); }

// Glyphs baked per font size: ASCII and Latin-1 (French accents, guillemets), then
// a few more that French text uses.
static const int EXTRA_GLYPHS[] = {0x152, 0x153, 0x178, 0x2018, 0x2019, 0x201C, 0x201D, 0x2026, 0x20AC};
static constexpr int LATIN_COUNT = 256 - 32, EXTRA_COUNT = int(sizeof(EXTRA_GLYPHS) / sizeof(EXTRA_GLYPHS[0]));

// Index of a code point's glyph in BakedFont::chars, -1 if not baked.
static int glyphIndex(int32_t cp)
{
	if (cp >= 32 && cp < 127)
		return cp - 32;
	if (cp >= 0xA0 && cp < 256)
		return cp - 32;
	for (int k = 0; k < EXTRA_COUNT; ++k)
		if (EXTRA_GLYPHS[k] == cp)
			return LATIN_COUNT + k;
	return -1;
}

bool UI::init()
{
	for (int i = 0; i < FONT_COUNT; ++i)
	{
		std::ifstream file(FONT_PATHS[i], std::ios::binary);
		_fontFiles[i].assign(std::istreambuf_iterator<char>(file), {});
		if (_fontFiles[i].empty())
			std::cerr << "Failed to load font: " << FONT_PATHS[i] << std::endl;
	}
	_program = createShaderProgram("shaders/ui/ui.vert", "shaders/ui/ui.frag");
	glGenVertexArrays(1, &_vao);
	glGenBuffers(1, &_vbo);
	glBindVertexArray(_vao);
	glBindBuffer(GL_ARRAY_BUFFER, _vbo);
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void *)0);
	glEnableVertexAttribArray(1);
	glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void *)(2 * sizeof(float)));
	glEnableVertexAttribArray(2);
	glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void *)(4 * sizeof(float)));
	glBindVertexArray(0);
	return _program != 0;
}

void UI::shutdownGL()
{
	for (auto &[key, font] : _baked)
		glDeleteTextures(1, &font.texture);
	_baked.clear();
	if (!_images.empty()) glDeleteTextures(GLsizei(_images.size()), _images.data());
	_images.clear();
	_ownedElsewhere.clear();
	if (_vbo) glDeleteBuffers(1, &_vbo);
	if (_vao) glDeleteVertexArrays(1, &_vao);
	if (_program) glDeleteProgram(_program);
	_vbo = _vao = _program = 0;
}

void UI::onMouseButton(int button, int action)
{
	if (button != GLFW_MOUSE_BUTTON_LEFT)
		return;
	if (action == GLFW_PRESS)
	{
		_mouseDown = true;
		_mousePressed = true;
	}
	else if (action == GLFW_RELEASE)
	{
		_mouseDown = false;
		_mouseReleased = true;
	}
}

void UI::onChar(unsigned int codepoint)
{
	if (glyphIndex(int32_t(codepoint)) < 0)
		return;
	textedit::Input in;
	utf8::append(in.text, codepoint);
	_input.push_back(in);
}

void UI::onKey(int key, int scancode, int action, int mods)
{
	if (action == GLFW_RELEASE)
		return;
	if ((key == GLFW_KEY_ENTER || key == GLFW_KEY_KP_ENTER) && action == GLFW_PRESS)
		_enter = true;
	// Shortcuts follow the layout's letters: Ctrl+A on AZERTY is where QWERTY has Q.
	if (mods & (GLFW_MOD_CONTROL | GLFW_MOD_SUPER))
		if (const char *name = glfwGetKeyName(key, scancode); name && name[0] && !name[1] && std::isalpha(static_cast<unsigned char>(name[0])))
			key = std::toupper(static_cast<unsigned char>(name[0])); // GLFW_KEY_A..Z are 'A'..'Z'
	_input.push_back({key, mods, {}});
}

void UI::beginFrame(int width, int height, double cursorX, double cursorY)
{
	_width = std::max(1, width);
	_height = std::max(1, height);
	_alpha = 1.0f;
	const double now = glfwGetTime();
	_dt = std::clamp(now - _time, 0.0, 0.1);
	_time = now;
	_mouseX = cursorX;
	_mouseY = cursorY;
}

void UI::endFrame()
{
	drawDropdownList();
	drawToast();
	flush();
	if (_mouseReleased || !_mouseDown)
		_activeId.clear();
	_mousePressed = _mouseReleased = false;
	_input.clear();
	_enter = false;
}

const UI::BakedFont &UI::baked(Font font, float px)
{
	const int size = std::max(6, int(std::lround(px)));
	const auto key = std::make_pair(int(font), size);
	auto it = _baked.find(key);
	if (it != _baked.end())
		return it->second;
	// shortcut: sizes only change on resize; drop the cache if it grows past
	// what a few resizes produce instead of tracking use.
	if (_baked.size() > 32)
	{
		flush();
		for (auto &[k, f] : _baked)
			glDeleteTextures(1, &f.texture);
		_baked.clear();
	}
	BakedFont &out = _baked[key];
	out.chars.resize(LATIN_COUNT + EXTRA_COUNT);
	if (_fontFiles[font].empty())
		return out;
	std::vector<unsigned char> bitmap;
	int dim = 256;
	for (; dim <= 4096; dim *= 2)
	{
		bitmap.assign(size_t(dim) * dim, 0);
		stbtt_pack_context pack;
		if (!stbtt_PackBegin(&pack, bitmap.data(), dim, dim, 0, 1, nullptr))
			continue;
		stbtt_pack_range ranges[2] = {};
		ranges[0].font_size = float(size);
		ranges[0].first_unicode_codepoint_in_range = 32;
		ranges[0].num_chars = LATIN_COUNT;
		ranges[0].chardata_for_range = out.chars.data();
		ranges[1].font_size = float(size);
		ranges[1].array_of_unicode_codepoints = EXTRA_GLYPHS;
		ranges[1].num_chars = EXTRA_COUNT;
		ranges[1].chardata_for_range = out.chars.data() + LATIN_COUNT;
		const bool packed = stbtt_PackFontRanges(&pack, _fontFiles[font].data(), 0, ranges, 2) != 0;
		stbtt_PackEnd(&pack);
		if (packed)
			break;
	}
	if (dim > 4096)
		return out;
	out.size = dim;
	glGenTextures(1, &out.texture);
	glBindTexture(GL_TEXTURE_2D, out.texture);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, dim, dim, 0, GL_RED, GL_UNSIGNED_BYTE, bitmap.data());
	glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glBindTexture(GL_TEXTURE_2D, 0);
	return out;
}

void UI::quad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, glm::vec4 c, GLuint texture)
{
	if (texture != _batchTexture)
	{
		flush();
		_batchTexture = texture;
	}
	c.a *= _alpha;
	const Vertex a{x0, y0, u0, v0, c.r, c.g, c.b, c.a}, b{x1, y0, u1, v0, c.r, c.g, c.b, c.a};
	const Vertex d{x0, y1, u0, v1, c.r, c.g, c.b, c.a}, e{x1, y1, u1, v1, c.r, c.g, c.b, c.a};
	_batch.insert(_batch.end(), {a, b, e, a, e, d});
}

void UI::flush()
{
	if (_batch.empty())
		return;
	glUseProgram(_program);
	glUniform2f(glGetUniformLocation(_program, "screenSize"), float(_width), float(_height));
	const bool image = std::find(_images.begin(), _images.end(), _batchTexture) != _images.end()
		|| std::find(_ownedElsewhere.begin(), _ownedElsewhere.end(), _batchTexture) != _ownedElsewhere.end();
	glUniform1i(glGetUniformLocation(_program, "textured"), image ? 2 : _batchTexture != 0);
	glUniform1i(glGetUniformLocation(_program, "atlas"), 0);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, _batchTexture);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_CULL_FACE);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
	glBindVertexArray(_vao);
	glBindBuffer(GL_ARRAY_BUFFER, _vbo);
	glBufferData(GL_ARRAY_BUFFER, _batch.size() * sizeof(Vertex), _batch.data(), GL_STREAM_DRAW);
	glDrawArrays(GL_TRIANGLES, 0, GLsizei(_batch.size()));
	glBindVertexArray(0);
	glBindTexture(GL_TEXTURE_2D, 0);
	glUseProgram(0);
	_batch.clear();
}

void UI::rect(float x, float y, float w, float h, glm::vec4 color)
{
	quad(x, y, x + w, y + h, 0, 0, 0, 0, color, 0);
}

GLuint UI::loadImage(const std::string &path, void (*prepare)(unsigned char *rgba, int w, int h))
{
	int w = 0, h = 0, channels = 0;
	unsigned char *pixels = stbi_load(path.c_str(), &w, &h, &channels, 4);
	if (!pixels)
	{
		std::cerr << "UI: cannot read " << path << std::endl;
		return 0;
	}
	if (prepare)
		prepare(pixels, w, h);
	GLuint texture = 0;
	glGenTextures(1, &texture);
	glBindTexture(GL_TEXTURE_2D, texture);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glBindTexture(GL_TEXTURE_2D, 0);
	stbi_image_free(pixels);
	_images.push_back(texture);
	return texture;
}

void UI::image(float x, float y, float w, float h, GLuint texture, glm::vec4 tint)
{
	if (texture)
		quad(x, y, x + w, y + h, 0, 0, 1, 1, tint, texture);
}

void UI::frame(float x, float y, float w, float h, float t, glm::vec4 color)
{
	rect(x, y, w, t, color);
	rect(x, y + h - t, w, t, color);
	rect(x, y + t, t, h - 2 * t, color);
	rect(x + w - t, y + t, t, h - 2 * t, color);
}

void UI::textBaseline(const std::string &str, float x, float baseline, Font font, float px, glm::vec4 color)
{
	const BakedFont &f = baked(font, px);
	if (!f.texture)
		return;
	float penX = std::round(x), penY = std::round(baseline);
	for (size_t i = 0; i < str.size();)
	{
		const int index = glyphIndex(utf8::next(str, i));
		if (index < 0)
			continue;
		stbtt_aligned_quad q;
		stbtt_GetPackedQuad(f.chars.data(), f.size, f.size, index, &penX, &penY, &q, 1);
		quad(q.x0, q.y0, q.x1, q.y1, q.s0, q.t0, q.s1, q.t1, color, f.texture);
	}
}

void UI::text(const std::string &str, float x, float y, Font font, float px, glm::vec4 color, Align align)
{
	if (align == CENTER)
		x -= textWidth(str, font, px) * 0.5f;
	// Centers capital letters on y (cap height is about 0.7 of the pixel height).
	textBaseline(str, x, y + px * 0.35f, font, px, color);
}

float UI::textWidth(const std::string &str, Font font, float px)
{
	const BakedFont &f = baked(font, px);
	float width = 0.0f;
	for (size_t i = 0; i < str.size();)
	{
		const int index = glyphIndex(utf8::next(str, i));
		if (index >= 0)
			width += f.chars[size_t(index)].xadvance;
	}
	return width;
}

bool UI::hovered(const std::string &id, float x, float y, float w, float h) const
{
	return _interactive && (_openDropdown.empty() || _openDropdown == id) && _mouseX >= x && _mouseX < x + w && _mouseY >= y && _mouseY < y + h;
}

UI::WidgetState &UI::animate(const std::string &id, bool hover, bool press)
{
	WidgetState &s = _widgets[id];
	const float hoverStep = float(_dt / 0.12), pressStep = float(_dt / 0.06);
	s.hover = std::clamp(s.hover + (hover ? hoverStep : -hoverStep), 0.0f, 1.0f);
	s.press = std::clamp(s.press + (press ? pressStep : -pressStep), 0.0f, 1.0f);
	return s;
}

bool UI::button(const std::string &id, const std::string &label, float cx, float cy, float w, float h, bool enabled)
{
	const float x = cx - w * 0.5f, y = cy - h * 0.5f;
	const bool over = enabled && hovered(id, x, y, w, h);
	if (over && _mousePressed)
		_activeId = id;
	const bool clicked = over && _mouseReleased && _activeId == id;
	if (clicked && onClick) onClick();
	WidgetState &s = animate(id, over, over && _mouseDown && _activeId == id);

	const float hover = smooth(s.hover);
	const float grow = 1.0f + 0.05f * hover - 0.03f * smooth(s.press);
	const float bw = w * grow, bh = h * grow;
	const float t = std::max(1.0f, std::round(2.0f * scale()));
	glm::vec4 background(0.0f, 0.0f, 0.0f, 0.35f), border(1.0f, 1.0f, 1.0f, 0.10f), label_color(0.55f, 0.55f, 0.55f, 1.0f);
	if (enabled)
	{
		background = glm::mix(glm::vec4(0.0f, 0.0f, 0.0f, 0.55f), glm::vec4(0.32f, 0.32f, 0.32f, 0.70f), hover);
		border = glm::mix(glm::vec4(1.0f, 1.0f, 1.0f, 0.25f), glm::vec4(1.0f, 1.0f, 1.0f, 0.90f), hover);
		label_color = glm::vec4(1.0f);
	}
	rect(cx - bw * 0.5f, cy - bh * 0.5f, bw, bh, background);
	frame(cx - bw * 0.5f, cy - bh * 0.5f, bw, bh, t, border);
	text(label, cx, cy, REGULAR, bh * 0.42f, label_color, CENTER);
	return clicked;
}

bool UI::textField(const std::string &id, std::string &value, float cx, float cy, float w, float h,
	size_t maxLength, bool (*accept)(char), const std::function<bool(const textedit::Input &, bool)> &onInput)
{
	const float x = cx - w * 0.5f, y = cy - h * 0.5f;
	const float px = h * 0.45f, pad = h * 0.3f;
	const float t = std::max(1.0f, std::round(2.0f * scale()));
	auto offsetX = [&](size_t i) { return x + pad + textWidth(value.substr(0, i), REGULAR, px); };
	// The code point boundary nearest the mouse.
	auto underMouse = [&] {
		size_t best = 0;
		float bestDistance = 1e30f;
		for (size_t i = 0;; i = textedit::next(value, i)) {
			const float d = std::abs(offsetX(i) - float(_mouseX));
			if (d < bestDistance) { bestDistance = d; best = i; }
			if (i >= value.size()) return best;
		}
	};
	// Another field, or the value changed outside (cleared, completed): caret at the end.
	auto adopt = [&] {
		if (_editId != id || _editValue != value) {
			_editId = id;
			_editValue = value;
			_edit.caret = _edit.anchor = value.size();
		}
	};
	if (_mousePressed && _interactive)
	{
		if (hovered(id, x, y, w, h))
		{
			_focusId = id;
			adopt();
			_edit.caret = underMouse();
			if (!(glfwGetCurrentContext() && (glfwGetKey(glfwGetCurrentContext(), GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS
				|| glfwGetKey(glfwGetCurrentContext(), GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS)))
				_edit.anchor = _edit.caret; // shift+click extends the selection
			_activeId = id;
			_caretTime = _time;
		}
		else if (_focusId == id)
			_focusId.clear();
	}
	const bool focused = _focusId == id;
	bool submitted = false;
	if (focused && _interactive)
	{
		adopt();
		if (_activeId == id && _mouseDown && !_mousePressed)
			_edit.caret = underMouse(); // dragging selects
		const textedit::Clipboard clipboard{
			[] { const char *text = glfwGetClipboardString(nullptr); return std::string(text ? text : ""); },
			[](const std::string &text) { glfwSetClipboardString(nullptr, text.c_str()); }};
		for (const textedit::Input &in : _input)
		{
			textedit::apply(_edit, value, in, maxLength, accept, clipboard);
			if (onInput && onInput(in, value != _editValue))
				_edit.caret = _edit.anchor = value.size();
			_editValue = value;
		}
		if (!_input.empty())
			_caretTime = _time;
		submitted = _enter;
	}
	WidgetState &s = animate(id, focused, false);
	rect(x, y, w, h, glm::vec4(0.0f, 0.0f, 0.0f, 0.60f));
	frame(x, y, w, h, t, glm::mix(glm::vec4(1.0f, 1.0f, 1.0f, 0.30f), glm::vec4(1.0f, 1.0f, 1.0f, 0.95f), smooth(s.hover)));
	if (focused && _edit.lo() != _edit.hi() && _edit.hi() <= value.size())
	{
		const float from = offsetX(_edit.lo()), to = offsetX(_edit.hi());
		rect(from, cy - h * 0.3f, to - from, h * 0.6f, glm::vec4(0.25f, 0.45f, 0.95f, 0.65f));
	}
	text(value, x + pad, cy, REGULAR, px, glm::vec4(1.0f));
	if (focused && std::fmod(_time - _caretTime, 1.0) < 0.5)
	{
		const float caretX = std::round(offsetX(std::min(_edit.caret, value.size())) + (_edit.caret >= value.size() ? t : 0.0f));
		rect(caretX, cy - h * 0.25f, t, h * 0.5f, glm::vec4(1.0f));
	}
	return submitted;
}

bool UI::slider(const std::string &id, float &value, float min, float max, float step,
	const std::function<std::string(float)> &label, float cx, float cy, float w, float h)
{
	const float x = cx - w * 0.5f, y = cy - h * 0.5f;
	const float handleW = std::round(16.0f * scale()), travel = std::max(1.0f, w - handleW);
	const float cursor = float(_mouseX - x) - handleW * 0.5f;
	const bool over = hovered(id, x, y, w, h);
	const float before = value;
	value = std::clamp(value, min, max);
	auto fraction = [&] { return max > min ? (value - min) / (max - min) : 0.0f; };
	WidgetState &s = animate(id, over || (_interactive && _activeId == id), false);
	if (s.sliderPos < 0.0f) s.sliderPos = fraction();
	if (over && _mousePressed)
	{
		_activeId = id;
		const float offset = cursor - s.sliderPos * travel;
		_sliderGrab = std::abs(offset) <= handleW * 0.5f ? offset : 0.0f;
		if (onClick) onClick();
	}
	if (_activeId == id && _interactive && (_mouseDown || _mouseReleased))
	{
		// Track the pointer continuously, even when the setting only accepts whole steps.
		s.sliderPos = std::clamp((cursor - _sliderGrab) / travel, 0.0f, 1.0f);
		value = std::clamp(min + std::round(s.sliderPos * (max - min) / step) * step, min, max);
	}
	else
	{
		// Settle onto the selected step after release, independent of frame rate.
		s.sliderPos += (fraction() - s.sliderPos) * float(1.0 - std::exp(-35.0 * _dt));
	}
	const float hover = smooth(s.hover), t = std::max(1.0f, std::round(2.0f * scale()));
	rect(x, y, w, h, glm::mix(glm::vec4(0.0f, 0.0f, 0.0f, 0.55f), glm::vec4(0.12f, 0.12f, 0.12f, 0.65f), hover));
	frame(x, y, w, h, t, glm::mix(glm::vec4(1.0f, 1.0f, 1.0f, 0.25f), glm::vec4(1.0f, 1.0f, 1.0f, 0.90f), hover));
	const float hx = x + s.sliderPos * travel;
	rect(hx, y, handleW, h, glm::mix(glm::vec4(0.55f, 0.55f, 0.55f, 0.95f), glm::vec4(0.85f, 0.85f, 0.85f, 1.0f), hover));
	text(label(value), cx, cy, REGULAR, h * 0.42f, glm::vec4(1.0f), CENTER);
	return value != before;
}

bool UI::dropdown(const std::string &id, const std::string &label, int &selected,
	const std::vector<std::string> &options, float cx, float cy, float w, float h)
{
	const int count = int(options.size());
	selected = std::clamp(selected, 0, std::max(0, count - 1));
	const float x = cx - w * 0.5f, y = cy - h * 0.5f, listY = y + h;
	const bool open = _openDropdown == id;
	const int before = selected;
	int hover = -1;
	if (open && _interactive)
	{
		if (_mouseX >= x && _mouseX < x + w && _mouseY >= listY && _mouseY < listY + h * count)
			hover = std::clamp(int((_mouseY - listY) / h), 0, count - 1);
		const bool overHeader = _mouseX >= x && _mouseX < x + w && _mouseY >= y && _mouseY < y + h;
		if (_mouseReleased && hover >= 0)
		{
			selected = hover;
			_openDropdown.clear();
			if (onClick) onClick();
			_mousePressed = _mouseReleased = false; // the click was for the list only
		}
		else if (_mousePressed && hover < 0 && !overHeader)
		{
			_openDropdown.clear();
			_mousePressed = false; // a click outside only closes: later widgets never see it
		}
	}
	if (button(id, label + ": " + (count ? options[selected] : std::string()), cx, cy, w, h))
		_openDropdown = open ? std::string() : id;
	if (_openDropdown == id)
		_dropList = {x, listY, w, h, _alpha, selected, hover, options, true};
	return selected != before;
}

bool UI::closePopup()
{
	if (_openDropdown.empty())
		return false;
	_openDropdown.clear();
	return true;
}

void UI::drawDropdownList()
{
	if (!_dropList.visible)
		return;
	_dropList.visible = false;
	const float previous = _alpha;
	_alpha = _dropList.alpha;
	const DropdownList &l = _dropList;
	const float t = std::max(1.0f, std::round(2.0f * scale()));
	for (int i = 0; i < int(l.options.size()); ++i)
	{
		const float ry = l.y + l.rowH * i;
		glm::vec4 background(0.05f, 0.05f, 0.05f, 1.0f);
		if (i == l.hover) background = glm::vec4(0.32f, 0.32f, 0.32f, 1.0f);
		rect(l.x, ry, l.w, l.rowH, background);
		text(l.options[i], l.x + l.w * 0.5f, ry + l.rowH * 0.5f, i == l.selected ? BOLD : REGULAR,
			l.rowH * 0.42f, glm::vec4(1.0f), CENTER);
	}
	frame(l.x, l.y, l.w, l.rowH * l.options.size(), t, glm::vec4(1.0f, 1.0f, 1.0f, 0.90f));
	_alpha = previous;
}

void UI::toast(const std::string &message)
{
	_toast = message;
	_toastTime = _time;
}

void UI::drawToast()
{
	const double age = _time - _toastTime;
	if (_toast.empty() || age > 2.0)
		return;
	// Fully visible for 1.5 s, then fades out over 0.5 s.
	const float alpha = float(std::clamp((2.0 - age) / 0.5, 0.0, 1.0));
	const float previous = _alpha;
	_alpha = alpha;
	const float s = scale(), px = 28.0f * s;
	const float w = textWidth(_toast, REGULAR, px) + 48.0f * s, h = 52.0f * s;
	const float cx = _width * 0.5f, cy = _height - 170.0f * s; // above the toolbar and its item name
	rect(cx - w * 0.5f, cy - h * 0.5f, w, h, glm::vec4(0.0f, 0.0f, 0.0f, 0.65f));
	text(_toast, cx, cy, REGULAR, px, glm::vec4(1.0f), CENTER);
	_alpha = previous;
}
