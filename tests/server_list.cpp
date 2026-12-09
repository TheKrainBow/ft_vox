// servers.cfg (ServerList.hpp): saved servers survive a save and load; bad lines are skipped.
#include "ServerList.hpp"
#include <cassert>
#include <iostream>

int main()
{
	std::istringstream in("vox.maagosti.fr My server\r\n192.168.1.57:25585\nbad/address x\n\n[::1]:25585 Local six\n");
	const std::vector<servers::Entry> list = servers::load(in);
	assert(list.size() == 3);
	assert(list[0].address == "vox.maagosti.fr" && list[0].name == "My server");
	assert(list[1].name == "192.168.1.57:25585"); // no name: the address
	assert(list[2].address == "[::1]:25585" && list[2].name == "Local six");
	std::ostringstream out;
	servers::save(out, list);
	std::istringstream again(out.str());
	const std::vector<servers::Entry> back = servers::load(again);
	assert(back.size() == 3 && back[0].name == "My server" && back[2].address == "[::1]:25585");
	assert(!servers::validAddress("") && !servers::validAddress("a b") && !servers::validAddress(std::string(65, 'a')));
	std::cout << "Server list load, save and address checks passed" << std::endl;
}
