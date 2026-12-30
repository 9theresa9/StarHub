#include "BSW/Communication/com.hpp"
#include <cassert>
#include <climits>
using namespace cp::bsw;

int main()
{
	const std::uint8_t bytes[]{0x12, 0x34};
	assert(decode({4,12}, bytes) == 0x341);
	assert(decode({3,12,Order::motorola}, bytes) == 0x234);
	Field f{7,16,Order::motorola,false,2,5,-10};
	assert(decode(f, bytes) == 1854);
	assert(!decode(f, std::span(bytes).first(1)));
	f.divisor = 0;
	assert(!decode(f, bytes));
	const std::uint8_t neg[]{255,255,255,255};
	assert(decode({0,32,Order::intel,true}, neg) == -1);
	assert(!decode({0,32,Order::intel,false,INT_MIN,1,INT_MIN}, neg));
	assert(!decode({0,33}, neg));
	Route duplicate[]{profile()[0],profile()[0]};
	assert(!valid(duplicate));
	duplicate[0].group = Group::count;
	assert(!valid(std::span(duplicate).first(1)));
	duplicate[0] = profile()[0];
	duplicate[0].length = 1;
	assert(!valid(std::span(duplicate).first(1)));
	assert(valid(profile()));
	return 0;
}
