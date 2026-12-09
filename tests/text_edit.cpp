// Text field editing (TextEdit.hpp): caret moves, selection, delete, typing over a
// selection, clipboard copy/cut/paste with the field's filter and length limit.
#include "TextEdit.hpp"
#include <cassert>
#include <iostream>

using namespace textedit;

static bool any(char) { return true; }
static bool digits(char c) { return c >= '0' && c <= '9'; }

int main()
{
	std::string clip;
	const Clipboard clipboard{[&] { return clip; }, [&](const std::string &s) { clip = s; }};
	State st;
	std::string v = "hello";
	st.caret = st.anchor = v.size();
	auto key = [&](int k, int mods = 0, size_t max = 32, bool (*accept)(char) = any) { apply(st, v, {k, mods, {}}, max, accept, clipboard); };
	auto type = [&](const std::string &s, size_t max = 32, bool (*accept)(char) = any) { apply(st, v, {0, 0, s}, max, accept, clipboard); };

	key(GLFW_KEY_LEFT); key(GLFW_KEY_LEFT);
	type("X");
	assert(v == "helXlo" && st.caret == 4);
	key(GLFW_KEY_HOME); key(GLFW_KEY_DELETE);
	assert(v == "elXlo" && st.caret == 0);
	key(GLFW_KEY_END); key(GLFW_KEY_BACKSPACE);
	assert(v == "elXl" && st.caret == 4);

	// Shift selects; typing replaces the selection; Left collapses it.
	key(GLFW_KEY_LEFT, GLFW_MOD_SHIFT); key(GLFW_KEY_LEFT, GLFW_MOD_SHIFT);
	assert(st.lo() == 2 && st.hi() == 4);
	type("yy");
	assert(v == "elyy" && st.caret == 4 && st.anchor == 4);
	key(GLFW_KEY_HOME, GLFW_MOD_SHIFT);
	key(GLFW_KEY_LEFT);
	assert(st.caret == 0 && st.anchor == 0);

	// Ctrl+A, Ctrl+C, Ctrl+X, Ctrl+V.
	key(GLFW_KEY_A, GLFW_MOD_CONTROL);
	assert(st.lo() == 0 && st.hi() == 4);
	key(GLFW_KEY_C, GLFW_MOD_CONTROL);
	assert(clip == "elyy" && v == "elyy");
	key(GLFW_KEY_X, GLFW_MOD_CONTROL);
	assert(clip == "elyy" && v.empty() && st.caret == 0);
	key(GLFW_KEY_V, GLFW_MOD_CONTROL); key(GLFW_KEY_V, GLFW_MOD_CONTROL);
	assert(v == "elyyelyy" && st.caret == 8);
	key(GLFW_KEY_C); // without Ctrl: nothing
	assert(clip == "elyy");

	// Paste keeps what the field accepts: digits only, no newline, up to its length.
	v.clear(); st = State();
	clip = "12a3\n456789";
	key(GLFW_KEY_V, GLFW_MOD_CONTROL, 5, digits);
	assert(v == "12345" && st.caret == 5);
	// Over a selection, the limit counts what the selection frees.
	key(GLFW_KEY_A, GLFW_MOD_CONTROL, 5, digits);
	clip = "98";
	key(GLFW_KEY_V, GLFW_MOD_CONTROL, 5, digits);
	assert(v == "98");

	// UTF-8: the caret steps over whole code points.
	v = "a\xC3\xA9" "b"; // aéb
	st.caret = st.anchor = v.size();
	key(GLFW_KEY_LEFT); key(GLFW_KEY_BACKSPACE);
	assert(v == "ab" && st.caret == 1);
	key(GLFW_KEY_LEFT, GLFW_MOD_CONTROL);
	assert(st.caret == 0);
	std::cout << "Text field caret, selection, delete and clipboard checks passed" << std::endl;
}
