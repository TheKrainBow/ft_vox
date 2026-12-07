#include "Seed.hpp"
#include <cassert>
#include <iostream>

int main()
{
	assert(parseSeed("42") == 42);
	assert(parseSeed("-7") == -7);
	assert(parseSeed("0") == 0);
	assert(parseSeed("2147483647") == INT_MAX);
	assert(parseSeed("-2147483648") == INT_MIN);
	assert(!parseSeed(""));
	assert(!parseSeed("-"));
	assert(!parseSeed("2147483648"));
	assert(!parseSeed("-2147483649"));
	assert(!parseSeed("99999999999"));
	assert(!parseSeed("4-2"));
	assert(!parseSeed("--1"));
	assert(!parseSeed("12a"));
	assert(isSeedChar('-') && isSeedChar('9') && !isSeedChar('a') && !isSeedChar(' '));
	std::cout << "Seed parsing passed" << std::endl;
}
