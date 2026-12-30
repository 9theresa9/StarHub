#include "System/ecum.hpp"
#include <exception>
#include <iostream>

int main()
{
	try {
		std::cout << "Gateway started. \n" << std::flush;
		return cp::system::run();
	} catch (const std::exception &error) {
		std::cerr << "NCU startup or I/O failure: " << error.what() << '\n';
		return 1;
	}
}
