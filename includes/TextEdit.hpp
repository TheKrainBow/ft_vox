#pragma once

// Editing a single-line text field (UI::textField): caret, selection, clipboard.
// GL-free (only GLFW's key constants), so tests/text_edit.cpp runs it headless.
// Offsets are bytes of UTF-8, always on a code point boundary.
#include <GLFW/glfw3.h>
#include <algorithm>
#include <functional>
#include <string>

namespace textedit {

// A key pressed (or repeated), or typed text (key 0).
struct Input {
	int key = 0;
	int mods = 0;
	std::string text;
};

struct State {
	size_t caret = 0, anchor = 0; // the selection runs between them
	size_t lo() const { return std::min(caret, anchor); }
	size_t hi() const { return std::max(caret, anchor); }
};

inline size_t prev(const std::string &s, size_t i)
{
	if (i == 0) return 0;
	do --i; while (i > 0 && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80);
	return i;
}

inline size_t next(const std::string &s, size_t i)
{
	if (i >= s.size()) return s.size();
	do ++i; while (i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80);
	return i;
}

struct Clipboard {
	std::function<std::string()> get;
	std::function<void(const std::string &)> set;
};

// Replaces the selection with what of `text` the field takes: whole code points
// that `accept` allows (it sees the first byte), no control characters, up to maxLength.
inline void insert(State &st, std::string &value, const std::string &text, size_t maxLength, bool (*accept)(char))
{
	const size_t lo = st.lo(), hi = st.hi();
	std::string kept;
	for (size_t i = 0; i < text.size();) {
		const size_t start = i;
		i = next(text, i);
		const std::string one = text.substr(start, i - start);
		if (static_cast<unsigned char>(one[0]) >= 0x20 && one[0] != 0x7F && accept(one[0])
			&& value.size() - (hi - lo) + kept.size() + one.size() <= maxLength)
			kept += one;
	}
	value.replace(lo, hi - lo, kept);
	st.caret = st.anchor = lo + kept.size();
}

inline void apply(State &st, std::string &value, const Input &in, size_t maxLength, bool (*accept)(char), const Clipboard &clipboard)
{
	st.caret = std::min(st.caret, value.size());
	st.anchor = std::min(st.anchor, value.size());
	if (in.key == 0) return insert(st, value, in.text, maxLength, accept);
	const bool shift = in.mods & GLFW_MOD_SHIFT, ctrl = in.mods & (GLFW_MOD_CONTROL | GLFW_MOD_SUPER);
	const size_t lo = st.lo(), hi = st.hi();
	auto move = [&](size_t to) {
		st.caret = to;
		if (!shift) st.anchor = to;
	};
	switch (in.key) {
	case GLFW_KEY_BACKSPACE:
	case GLFW_KEY_DELETE:
		if (lo == hi) { // nothing selected: the code point before (or after) the caret
			const size_t from = in.key == GLFW_KEY_BACKSPACE ? prev(value, lo) : lo;
			const size_t to = in.key == GLFW_KEY_BACKSPACE ? lo : next(value, lo);
			value.erase(from, to - from);
			st.caret = st.anchor = from;
		} else
			insert(st, value, "", maxLength, accept);
		break;
	case GLFW_KEY_LEFT:
		if (!shift && lo != hi) move(lo);
		else move(ctrl ? 0 : prev(value, st.caret));
		break;
	case GLFW_KEY_RIGHT:
		if (!shift && lo != hi) move(hi);
		else move(ctrl ? value.size() : next(value, st.caret));
		break;
	case GLFW_KEY_HOME: move(0); break;
	case GLFW_KEY_END: move(value.size()); break;
	case GLFW_KEY_A:
		if (ctrl) { st.anchor = 0; st.caret = value.size(); }
		break;
	case GLFW_KEY_C:
	case GLFW_KEY_X:
		if (ctrl && lo != hi && clipboard.set) {
			clipboard.set(value.substr(lo, hi - lo));
			if (in.key == GLFW_KEY_X) insert(st, value, "", maxLength, accept);
		}
		break;
	case GLFW_KEY_V:
		if (ctrl && clipboard.get) insert(st, value, clipboard.get(), maxLength, accept);
		break;
	default:
		break;
	}
}

}
