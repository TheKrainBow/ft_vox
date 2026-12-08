#pragma once

// UTF-8 for typed text (chat): accents and the like. GL-free, used by the UI and
// the server, which cleans what players send.
#include <cstdint>
#include <string>

namespace utf8 {

// The code point starting at s[i], and i moves past it. -1 for a malformed or
// overlong sequence, a surrogate or a value past U+10FFFF (i moves one byte).
inline int32_t next(const std::string &s, size_t &i)
{
	const unsigned char c = static_cast<unsigned char>(s[i]);
	int len = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 0;
	if (len == 0 || i + len > s.size()) { ++i; return -1; }
	int32_t cp = len == 1 ? c : c & (0x7F >> len);
	for (int k = 1; k < len; ++k) {
		const unsigned char b = static_cast<unsigned char>(s[i + k]);
		if ((b >> 6) != 0x2) { ++i; return -1; }
		cp = (cp << 6) | (b & 0x3F);
	}
	static const int32_t MIN[5] = {0, 0, 0x80, 0x800, 0x10000};
	if (cp < MIN[len] || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) { ++i; return -1; }
	i += len;
	return cp;
}

inline void append(std::string &s, uint32_t cp)
{
	if (cp < 0x80) s += char(cp);
	else if (cp < 0x800) { s += char(0xC0 | (cp >> 6)); s += char(0x80 | (cp & 0x3F)); }
	else if (cp < 0x10000) { s += char(0xE0 | (cp >> 12)); s += char(0x80 | ((cp >> 6) & 0x3F)); s += char(0x80 | (cp & 0x3F)); }
	else { s += char(0xF0 | (cp >> 18)); s += char(0x80 | ((cp >> 12) & 0x3F)); s += char(0x80 | ((cp >> 6) & 0x3F)); s += char(0x80 | (cp & 0x3F)); }
}

// Removes the last code point (its continuation bytes and its lead byte).
inline void popBack(std::string &s)
{
	while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) s.pop_back();
	if (!s.empty()) s.pop_back();
}

// Valid code points that are not control characters, at most maxBytes long,
// cut between code points.
inline std::string clean(const std::string &in, size_t maxBytes)
{
	std::string out;
	for (size_t i = 0; i < in.size();) {
		const int32_t cp = next(in, i);
		if (cp < 0x20 || (cp >= 0x7F && cp < 0xA0)) continue;
		std::string one;
		append(one, uint32_t(cp));
		if (out.size() + one.size() > maxBytes) break;
		out += one;
	}
	return out;
}

}
