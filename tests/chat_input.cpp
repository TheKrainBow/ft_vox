#include "ChatInput.hpp"
#include <cassert>

int main()
{
	ChatInput chat;
	auto send = [&](const std::string &line) {
		chat.text = line;
		chat.remember();
		chat.text.clear();
	};
	assert(!chat.browse(true));
	send("hello /tp");
	assert(!chat.browse(true));
	for (int i = 0; i < 26; ++i) send("/say " + std::to_string(i));
	send("just chatting");
	for (int i = 25; i >= 1; --i)
		assert(chat.browse(true) && chat.text == "/say " + std::to_string(i));
	assert(!chat.browse(true) && chat.text == "/say 1");
	for (int i = 2; i <= 25; ++i)
		assert(chat.browse(false) && chat.text == "/say " + std::to_string(i));
	assert(chat.browse(false) && chat.text.empty());
	assert(!chat.browse(false));

	send("/gamemode creative");
	send("/time get");
	send("/gamemode survival");
	chat.text = "mode";
	assert(chat.browse(true) && chat.text == "/gamemode survival");
	assert(chat.browse(true) && chat.text == "/gamemode creative");
	assert(!chat.browse(true) && chat.text == "/gamemode creative");
	assert(chat.browse(false) && chat.text == "/gamemode survival");
	assert(chat.browse(false) && chat.text == "mode");
	chat.text = "missing";
	assert(!chat.browse(true) && !chat.browse(false) && chat.text == "missing");

	net::PlayerList players;
	players.players = {{1, "Bob"}, {2, "Ben"}};
	chat.text = "/gam";
	assert(chat.complete(players) && chat.text == "/gamemode");
	assert(chat.showingCommands() && chat.matches().size() == 1);
	assert(chat.browse(true) && chat.showingCommands() && chat.text == "/gamemode");
	chat.reset();
	assert(chat.browse(true) && chat.text == "/gamemode survival");
	assert(chat.browse(false) && chat.text == "/gamemode");
	chat.text = "/";
	assert(chat.complete(players) && chat.showingCommands());
	assert(chat.matches().size() == std::size(commands::usage));
	const std::string first = chat.text;
	const std::string last = chat.matches().back();
	assert(chat.browse(true) && chat.text == last && chat.showingCommands());
	assert(chat.browse(false) && chat.text == first);
	assert(chat.complete(players, true) && chat.text == last);
	assert(chat.complete(players) && chat.text == first);
	for (size_t i = 1; i < chat.matches().size(); ++i)
		assert(chat.complete(players) && chat.selected() == i && chat.text == chat.matches()[i]);
	assert(chat.complete(players) && chat.text == first);
	chat.reset();
	chat.text = "/t";
	assert(chat.complete(players) && chat.text == "/time");
	assert(chat.browse(false) && chat.text == "/tp");
	assert(chat.complete(players, true) && chat.text == "/time");
	assert(chat.browse(true) && chat.text == "/tp");
	chat.text += " b";
	chat.reset();
	assert(!chat.showingCommands());
	assert(chat.complete(players) && chat.text == "/tp Ben" && !chat.showingCommands());
	assert(chat.complete(players) && chat.text == "/tp Bob");
	chat.reset();
	chat.text = "/unknown";
	assert(!chat.complete(players) && chat.text == "/unknown" && !chat.showingCommands());
}
