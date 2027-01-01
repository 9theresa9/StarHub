#include "BSW/Communication/database.hpp"
#include <charconv>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace cp::bsw {
namespace {
/** @brief 只在当前行内消费词法单元，禁止残缺字段跨行借用下一条声明。 */
struct DbcLine {
	std::string_view text;
	std::size_t number;

	/** @brief 报错仅携带行号，不回显车型文件内容。
	 * @param[in] valid 当前语法或范围检查结果
	 */
	void check(bool valid) const
	{
		if (!valid) {
			throw std::invalid_argument("invalid or unsupported DBC at line " + std::to_string(number));
		}
	}

	/** @brief 跳过水平空白并检查行尾。
	 * @return 行内已无有效字符时为真
	 */
	bool empty()
	{
		while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
			text.remove_prefix(1);
		}
		return text.empty();
	}

	/** @brief 检查相邻字段间的水平空白，由下一个读取操作消费。 */
	void separator() const
	{
		check(!text.empty() && (text.front() == ' ' || text.front() == '\t'));
	}

	/** @brief 消费一个可选分隔符。
	 * @param[in] ch 目标字符
	 * @return 匹配且已消费时为真
	 */
	bool take(char ch)
	{
		if (empty() || text.front() != ch) {
			return false;
		}
		text.remove_prefix(1);
		return true;
	}

	/** @brief 解析有界 ASCII 标识符，拒绝以数字开头的名称。
	 * @return 当前名称的独立副本
	 */
	std::string name()
	{
		constexpr std::string_view letters = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_";
		check(!empty() && letters.find(text.front()) != letters.npos);
		const auto end = text.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789");
		const auto value = text.substr(0, end);
		check(value.size() <= 96);
		text.remove_prefix(value.size());
		return std::string(value);
	}

	/** @brief 按十进制读取整数或物理量，由调用方校验后续分隔符。
	 * @return 转换成功的有限数值
	 */
	template<class T>
	T numeric()
	{
		check(!empty());
		const auto start = text.data();
		T value{};
		const auto result = std::from_chars(start, start + text.size(), value);
		check(result.ec == std::errc{} && std::isfinite(value));
		text.remove_prefix(static_cast<std::size_t>(result.ptr - start));
		return value;
	}

	/** @brief 解读起始位、宽度和端序，位跨度由矩阵统一检查。
	 * @return 供 Com 提取整数的字段描述
	 */
	Field layout()
	{
		Field value;
		value.start = numeric<unsigned>();
		check(take('|'));
		value.width = numeric<unsigned>();
		check(take('@'));
		const bool intel = take('1');
		check(intel || take('0'));
		value.order = intel ? Order::intel : Order::motorola;
		value.signed_value = take('-');
		check(value.signed_value || take('+'));
		return value;
	}

	/** @brief 跳过单行引号文本，反斜杠只转义紧随其后的字符。 */
	void quoted()
	{
		check(take('"'));
		while (!text.empty()) {
			const char ch = text.front();
			text.remove_prefix(1);
			if (ch == '"') {
				return;
			}
			if (ch == '\\') {
				check(!text.empty());
				text.remove_prefix(1);
			}
		}
		check(false);
	}
};

/** @brief 识别 NS_ 头中列举的符号名，不将声明列表当成属性赋值。
 * @param[in] token 当前行唯一名称
 * @return 属于标准符号列表时为真
 */
static bool namespace_symbol(std::string_view token)
{
	constexpr std::string_view symbols =
		" NS_DESC_ CM_ BA_DEF_ BA_ VAL_ CAT_DEF_ CAT_ FILTER BA_DEF_DEF_ EV_DATA_ ENVVAR_DATA_ "
		"SGTYPE_ SGTYPE_VAL_ BA_DEF_SGTYPE_ BA_SGTYPE_ SIG_TYPE_REF_ VAL_TABLE_ SIG_GROUP_ "
		"SIG_VALTYPE_ SIGTYPE_VALTYPE_ BO_TX_BU_ BA_DEF_REL_ BA_REL_ BA_DEF_DEF_REL_ "
		"BU_SG_REL_ BU_EV_REL_ BU_BO_REL_ SG_MUL_VAL_ ";
	return symbols.find(" " + std::string(token) + " ") != symbols.npos;
}
}

/** @brief 启动时解析标准帧 DBC 的整数信号子集，完整校验后一次交付目录。
 * @param[in] data 最多 2 MiB 的 DBC 文本，可含 UTF-8 BOM 和 CRLF
 * @param[out] frames 成功时替换为本文件的报文目录，失败时保持原值
 * @return 不带业务角色和转发许可的采集矩阵
 * @throws std::invalid_argument 语法错误、超限、位段冲突或不支持的声明
 */
Database Database::from_dbc(std::string_view data, FrameNames &frames)
{
	if (data.size() > 2 * 1024 * 1024 || data.find('\0') != data.npos) {
		throw std::invalid_argument("invalid DBC size or NUL");
	}
	if (data.starts_with("\xEF\xBB\xBF")) {
		data.remove_prefix(3);
	}
	Database result;
	FrameNames names;
	Message *current = nullptr;
	std::string message;
	std::size_t line = 0, signals = 0;
	bool symbols = false;
	unsigned header = 0;
	while (!data.empty()) {
		const auto end = data.find('\n');
		DbcLine row{data.substr(0, end), ++line};
		data.remove_prefix(end == data.npos ? data.size() : end + 1);
		if (row.text.ends_with('\r')) {
			row.text.remove_suffix(1);
		}
		row.check(row.text.size() <= 4096 && row.text.find('\r') == row.text.npos);
		if (row.empty()) {
			continue;
		}
		const auto keyword = row.name();
		if (symbols && row.text.find_first_not_of(" \t") == row.text.npos && namespace_symbol(keyword)) {
			continue;
		}
		symbols = false;
		if (keyword == "VERSION") {
			row.check(header == 0);
			row.quoted();
			header = 1;
		} else if (keyword == "NS_") {
			row.check(header < 2 && row.take(':'));
			header = 2;
			symbols = true;
		} else if (keyword == "BS_") {
			row.check(header < 3 && row.take(':'));
			header = 3;
		} else if (keyword == "BU_") {
			row.check(header < 4 && row.take(':'));
			header = 4;
			while (!row.empty()) {
				row.name();
			}
		} else if (keyword == "BO_") {
			header = 5;
			const auto id = row.numeric<unsigned>();
			row.check(id <= 0x7ff && !result.messages.contains(id));
			row.separator();
			message = row.name();
			row.check(row.take(':'));
			const auto length = row.numeric<unsigned>();
			row.check(length <= 8 && names.emplace(message, FrameSpec{id, length}).second);
			row.separator();
			row.name();
			current = &result.messages[id];
			current->length = length;
		} else if (keyword == "SG_") {
			if (!current || ++signals > 4096) {
				throw std::invalid_argument("orphan or excess DBC signal at line " + std::to_string(line));
			}
			Entry entry{};
			entry.name = message + "." + row.name();
			row.check(entry.name.size() <= 96 && row.take(':'));
			entry.field = row.layout();
			row.check(row.take('('));
			entry.factor = row.numeric<double>();
			row.check(row.take(','));
			entry.offset = row.numeric<double>();
			row.check(row.take(')') && row.take('['));
			entry.low = row.numeric<double>();
			row.check(row.take('|'));
			entry.high = row.numeric<double>();
			row.check(row.take(']'));
			// DBC 的 [0|0] 表示未给定物理范围，沿用离线导入工具的有限哨兵值。
			if (entry.low == 0 && entry.high == 0) {
				entry.low = -1e100;
				entry.high = 1e100;
			}
			row.quoted();
			do {
				row.name();
			} while (row.take(','));
			entry.role = "raw";
			entry.timeout = 5000;
			entry.fallback = -1;
			current->fields.push_back(std::move(entry));
		} else if (keyword == "CM_") {
			current = nullptr;
			row.separator();
			if (!row.empty() && row.text.front() != '"') {
				const auto kind = row.name();
				row.separator();
				if (kind == "BU_") {
					row.name();
					row.separator();
				} else {
					row.check(kind == "BO_" || kind == "SG_");
					row.check(result.messages.contains(row.numeric<unsigned>()));
					row.separator();
					if (kind == "SG_") {
						row.name();
						row.separator();
					}
				}
			}
			row.quoted();
			row.check(row.take(';'));
		} else if (keyword == "VAL_") {
			current = nullptr;
			row.separator();
			row.check(result.messages.contains(row.numeric<unsigned>()));
			row.separator();
			row.name();
			row.separator();
			do {
				row.numeric<std::int64_t>();
				row.separator();
				row.quoted();
				// 末项可紧接分号，下一组枚举值必须以空白分隔。
				if (!row.text.starts_with(';')) {
					row.separator();
				}
			} while (!row.take(';'));
		} else {
			row.check(false);
		}
		row.check(row.empty());
	}
	if (names.empty()) {
		throw std::invalid_argument("empty DBC catalog");
	}
	// 解析期间保留空报文用于查重和注释引用，发布时仅在路由目录中保留。
	std::erase_if(result.messages, [](const auto &item) { return item.second.fields.empty(); });
	result.validate();
	frames.swap(names);
	return result;
}
}
