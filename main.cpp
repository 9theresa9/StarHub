#include "System/ecum.hpp"
#include <exception>
#include <iostream>

int main()
{
	std::ios::sync_with_stdio(false);
	std::cin.tie(nullptr);
	try {
		std::cout << "Gateway started. \n" << std::flush;
		return cp::system::run();
	} catch (const std::exception &error) {
		std::cerr << "NCU startup or I/O failure: " << error.what() << '\n';
		return 1;
	}
}
