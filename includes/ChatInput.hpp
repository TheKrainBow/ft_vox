#pragma once

#include "Commands.hpp"
#include "Protocol.hpp"
#include <algorithm>
#include <cctype>
#include <deque>
#include <string>
#include <vector>

class ChatInput {
public:
	std::string text;

	void reset()
	{
		_cursor = _history.size();
		_matches.clear();
		_commands = false;
	}

	void remember()
	{
		const size_t start = text.find_first_not_of(' ');
		if (start != std::string::npos && text[start] == '/') {
			_history.push_back(text);
			if (_history.size() > 25) _history.pop_front();
		}
		reset();
	}

	// The position past the newest command holds the original search text.
	bool browse(bool older)
	{
		if (showingCommands()) return cycle(older);
		if (_cursor == _history.size()) _draft = text;
		size_t i = _cursor;
		while (older ? i > 0 : i < _history.size()) {
			if (older) --i;
			else ++i;
			if (i != _history.size() && _history[i].find(_draft) == std::string::npos) continue;
			text = i == _history.size() ? _draft : _history[i];
			_cursor = i;
			_matches.clear();
			_commands = false;
			return true;
		}
		return false;
	}

	bool complete(const net::PlayerList &players, bool backwards = false)
	{
		if (!_matches.empty()) return cycle(backwards);
		const size_t start = text.find_last_of(' ') + 1;
		const std::string prefix = lower(text.substr(start));
		_commands = start == 0 && !prefix.empty() && prefix[0] == '/';
		if (_commands) {
			for (std::string entry : commands::usage) {
				const std::string name = "/" + entry.substr(0, entry.find(' '));
				if (name.compare(0, prefix.size(), prefix) == 0) _matches.push_back(name);
			}
		} else {
			for (const auto &p : players.players)
				if (start + p.name.size() <= net::Chat::MAX_TEXT && lower(p.name).compare(0, prefix.size(), prefix) == 0)
					_matches.push_back(p.name);
			std::sort(_matches.begin(), _matches.end());
		}
		if (_matches.empty()) return false;
		_selected = backwards ? _matches.size() - 1 : 0;
		_cursor = _history.size();
		text.replace(start, std::string::npos, _matches[_selected]);
		return true;
	}

	const std::vector<std::string> &matches() const { return _matches; }
	bool showingCommands() const { return _commands && !_matches.empty(); }
	size_t selected() const { return _selected; }

private:
	bool cycle(bool backwards)
	{
		const size_t count = _matches.size();
		_selected = (_selected + (backwards ? count - 1 : 1)) % count;
		text.replace(text.find_last_of(' ') + 1, std::string::npos, _matches[_selected]);
		return true;
	}

	static std::string lower(std::string s)
	{
		for (char &c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
		return s;
	}

	std::deque<std::string> _history;
	size_t _cursor = 0;
	std::string _draft;
	std::vector<std::string> _matches;
	bool _commands = false;
	size_t _selected = 0;
};
