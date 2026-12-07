#pragma once

#include <climits>
#include <optional>
#include <string>

inline bool isSeedChar(char c) { return (c >= '0' && c <= '9') || c == '-'; }

// A seed is an int: an optional leading '-' then digits, within the int range.
inline std::optional<int> parseSeed(const std::string &text)
{
	const size_t start = !text.empty() && text[0] == '-' ? 1 : 0;
	if (start == text.size() || text.size() - start > 10)
		return std::nullopt;
	long long value = 0;
	for (size_t i = start; i < text.size(); ++i)
	{
		if (text[i] < '0' || text[i] > '9')
			return std::nullopt;
		value = value * 10 + (text[i] - '0');
	}
	if (start)
		value = -value;
	if (value < INT_MIN || value > INT_MAX)
		return std::nullopt;
	return int(value);
}
