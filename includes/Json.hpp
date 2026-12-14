#pragma once

#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

// Minimal JSON reader (the subject allows no JSON library): a parsed tree with
// lookups that never throw. Input is untrusted (model files from anyone): depth is
// capped and every error says the byte offset. Numbers are doubles; \u escapes
// outside ASCII become '?' (names and paths only need ASCII).
namespace json {

struct Value {
	enum Type { NUL, BOOL, NUMBER, STRING, ARRAY, OBJECT } type = NUL;
	bool boolean = false;
	double number = 0.0;
	std::string string;
	std::vector<Value> items;                          // ARRAY
	std::vector<std::pair<std::string, Value>> fields; // OBJECT, in file order

	// Missing keys, indices out of range and wrong types all give a null value.
	const Value &operator[](const std::string &key) const {
		if (type == OBJECT)
			for (const auto &[k, v] : fields)
				if (k == key) return v;
		return null();
	}
	const Value &operator[](size_t i) const { return type == ARRAY && i < items.size() ? items[i] : null(); }
	size_t size() const { return type == ARRAY ? items.size() : type == OBJECT ? fields.size() : 0; }
	bool isNull() const { return type == NUL; }
	double num(double fallback = 0.0) const { return type == NUMBER ? number : fallback; }
	const std::string &str() const { static const std::string empty; return type == STRING ? string : empty; }
	static const Value &null() { static const Value v; return v; }
};

class Parser {
public:
	explicit Parser(const std::string &text) : _s(text) {}
	bool parse(Value &out, std::string &error) {
		_error.clear();
		skip();
		if (value(out, 0)) {
			skip();
			if (_i == _s.size()) return true;
			fail("trailing data");
		}
		error = _error;
		return false;
	}
private:
	static constexpr int MAX_DEPTH = 64;
	const std::string &_s;
	size_t _i = 0;
	std::string _error;

	bool fail(const char *what) {
		if (_error.empty()) _error = std::string(what) + " at byte " + std::to_string(_i);
		return false;
	}
	void skip() { while (_i < _s.size() && (_s[_i] == ' ' || _s[_i] == '\t' || _s[_i] == '\n' || _s[_i] == '\r')) ++_i; }
	bool literal(const char *word) {
		size_t n = 0;
		while (word[n]) ++n;
		if (_s.compare(_i, n, word) != 0) return fail("bad literal");
		_i += n;
		return true;
	}
	bool value(Value &v, int depth) {
		if (depth > MAX_DEPTH) return fail("nested too deep");
		if (_i >= _s.size()) return fail("unexpected end");
		const char c = _s[_i];
		if (c == '{') return object(v, depth);
		if (c == '[') return array(v, depth);
		if (c == '"') { v.type = Value::STRING; return string(v.string); }
		if (c == 't') { v.type = Value::BOOL; v.boolean = true; return literal("true"); }
		if (c == 'f') { v.type = Value::BOOL; return literal("false"); }
		if (c == 'n') { v.type = Value::NUL; return literal("null"); }
		if (c == '-' || (c >= '0' && c <= '9')) return number(v);
		return fail("unexpected character");
	}
	bool number(Value &v) {
		const char *start = _s.c_str() + _i;
		char *end = nullptr;
		v.type = Value::NUMBER;
		v.number = std::strtod(start, &end);
		if (end == start) return fail("bad number");
		_i += size_t(end - start);
		return true;
	}
	bool string(std::string &out) {
		++_i; // the opening quote
		while (_i < _s.size()) {
			const char c = _s[_i++];
			if (c == '"') return true;
			if (static_cast<unsigned char>(c) < 0x20) return fail("control character in string");
			if (c != '\\') { out += c; continue; }
			if (_i >= _s.size()) break;
			const char e = _s[_i++];
			switch (e) {
			case '"': case '\\': case '/': out += e; break;
			case 'b': out += '\b'; break;
			case 'f': out += '\f'; break;
			case 'n': out += '\n'; break;
			case 'r': out += '\r'; break;
			case 't': out += '\t'; break;
			case 'u': {
				if (_i + 4 > _s.size()) return fail("bad \\u escape");
				unsigned code = 0;
				for (int k = 0; k < 4; ++k) {
					const char h = _s[_i++];
					code = code * 16 + unsigned(h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10
						: h >= 'A' && h <= 'F' ? h - 'A' + 10 : 99);
					if (code > 0xffff) return fail("bad \\u escape");
				}
				out += code < 0x80 ? char(code) : '?';
				break;
			}
			default: return fail("bad escape");
			}
		}
		return fail("unterminated string");
	}
	bool array(Value &v, int depth) {
		v.type = Value::ARRAY;
		++_i;
		skip();
		if (_i < _s.size() && _s[_i] == ']') { ++_i; return true; }
		for (;;) {
			v.items.emplace_back();
			skip();
			if (!value(v.items.back(), depth + 1)) return false;
			skip();
			if (_i < _s.size() && _s[_i] == ',') { ++_i; continue; }
			if (_i < _s.size() && _s[_i] == ']') { ++_i; return true; }
			return fail("expected , or ]");
		}
	}
	bool object(Value &v, int depth) {
		v.type = Value::OBJECT;
		++_i;
		skip();
		if (_i < _s.size() && _s[_i] == '}') { ++_i; return true; }
		for (;;) {
			skip();
			if (_i >= _s.size() || _s[_i] != '"') return fail("expected a key");
			v.fields.emplace_back();
			if (!string(v.fields.back().first)) return false;
			skip();
			if (_i >= _s.size() || _s[_i] != ':') return fail("expected :");
			++_i;
			skip();
			if (!value(v.fields.back().second, depth + 1)) return false;
			skip();
			if (_i < _s.size() && _s[_i] == ',') { ++_i; continue; }
			if (_i < _s.size() && _s[_i] == '}') { ++_i; return true; }
			return fail("expected , or }");
		}
	}
};

inline bool parse(const std::string &text, Value &out, std::string &error)
{
	out = Value{};
	return Parser(text).parse(out, error);
}

} // namespace json
