#pragma once

#include <string_view>
#include <vector>

#include "jotson/error.hpp"
#include "jotson/value.hpp"

namespace jotson {

// 解析并接管输入 buffer；无转义字符串直接指向它。
Document parse(std::vector<char> input);

// 复制输入后解析，便于直接从字符串字面量或 std::string 调用。
Document parse(std::string_view input);

}  // namespace jotson
