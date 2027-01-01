#include "BSW/Communication/com.hpp"
#include "BSW/Communication/database.hpp"
#include "BSW/Communication/routes.hpp"
#include <cassert>
#include <stdexcept>
#include <climits>
using namespace cp::bsw;

/** @brief 拒绝非法目录，失败时调用方原有目录保持不变。
 * @param[in] data 待拒绝的 DBC 文本
 */
static void reject_dbc(std::string_view data)
{
	FrameNames names{{"Original", {1, 2}}};
	try {
		static_cast<void>(Database::from_dbc(data, names));
		assert(false);
	} catch (const std::invalid_argument &) {
		assert(names.size() == 1 && names.contains("Original"));
	}
}

/** @brief 验证名称解析与数字白名单共用容量、源通道、环路和重复检查。 */
static void test_dbc()
{
	FrameCatalog catalog;
	const std::string header = "BO_ 801 Motion: 4 ECU\n";
	const std::string signal = " SG_ Speed : 0|16@1+ (1e-2,0) [0|300] \"km/h\" ECU\n";
	auto matrix = Database::from_dbc("\xEF\xBB\xBFVERSION \"test\"\r\n" + header + signal +
		" SG_ Temp : 23|16@0- (0.5,-10) [-100|120] \"C\" ECU\n", catalog['A']);
	Frame input{.id = 801, .length = 4, .data = {0x10, 0x0e, 0xff, 0xf6}};
	matrix.receive(input, 0);
	assert(matrix.query("Motion.Speed", 0).ends_with("value=36"));
	assert(matrix.query("Motion.Temp", 0).ends_with("value=-15"));
	assert(matrix.query("Motion.Speed", 5000).ends_with("quality=STALE value=-1"));
	const std::string buses = "BUS A a\nBUS B b\n";
	const std::string rule = "ROUTE A @Motion DRIVE B\n";
	const RouteTable table(buses + rule, catalog);
	assert(table.lookup('A', 801) && table.lookup('A', 801)->length == 4);
	assert(!table.lookup('A', 802) && !table.lookup('B', 801));
	for (const auto *bad : {"ROUTE B @Motion DRIVE A", "ROUTE A @Missing DRIVE B",
	     "ROUTE A @Motion DRIVE B IN=FD", "ROUTE A @Motion DRIVE B\nROUTE A 321 4 BODY B",
	     "ROUTE A @Motion DRIVE B TO=322\nROUTE B 322 4 BODY A TO=321"}) {
		try {
			static_cast<void>(RouteTable(buses + bad, catalog));
			assert(false);
		} catch (const std::invalid_argument &) {
			// 任何一条无效都必须拒绝整张表。
		}
	}
	for (const auto *bad : {"", "BO_ 2048 X: 1 N", "BO_ 1 X: 9 N", "SG_ X : 0|1@1+ (1,0) [0|1] \"\" N",
	     "BO_ 1 X: 1 N\nBO_ 2 X: 1 N", "BO_ 1 X: 1 N\nBO_ 1 Y: 1 N", "BO_ 1 X: 1 N junk"}) {
		reject_dbc(bad);
	}
	for (const auto *bad : {"0|33@1+ (1,0)", "31|2@1+ (1,0)", "0|1@2+ (1,0)", "0|1@1+ (nan,0)",
	     "0|1@1+ (0,0)", "0|1@1+ (1,0", "0|1@1+ (1,inf)"}) {
		reject_dbc(header + " SG_ X : " + bad + " [0|1] \"\" N");
	}
	reject_dbc(header + signal + " SG_ Other : 8|1@1+ (1,0) [0|1] \"\" N");
	reject_dbc(header + signal + "SIG_VALTYPE_ 801 Speed : 1;");
	reject_dbc(header + " SG_ Mux M : 0|1@1+ (1,0) [0|1] \"\" N");
	reject_dbc(header + '\0' + signal);
	reject_dbc(header + std::string(4097, ' '));
	reject_dbc(std::string(2 * 1024 * 1024 + 1, ' '));
	std::string full;
	for (unsigned i = 0; i < 2048; ++i) {
		const auto id = std::to_string(i);
		full += "BO_ " + id + " Msg" + id + ": 1 N\n"
			" SG_ A : 0|1@1+ (1,0) [0|1] \"\" N\n SG_ B : 1|1@1+ (1,0) [0|1] \"\" N\n";
	}
	FrameNames names;
	static_cast<void>(Database::from_dbc(full, names));
	assert(names.size() == 2048);
	reject_dbc(full + " SG_ C : 2|1@1+ (1,0) [0|1] \"\" N");
}

/** @brief 检查信号解码、动态目录和旧车型契约。
 * @return 所有断言通过时返回零
 */
int main()
{
	test_dbc();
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
