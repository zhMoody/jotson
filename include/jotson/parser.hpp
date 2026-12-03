#pragma once

#include <string_view>
#include <vector>

#include "jotson/error.hpp"
#include "jotson/value.hpp"

namespace jotson {

struct ParseOptions {
  // 调用方承诺每个 object 的键唯一。开启后跳过重复键检测与合并，
  // 大对象解析更快；违反承诺时重复键会原样保留，查找结果与严格模式不同。
  bool assume_unique_keys = false;
};

// 解析并接管输入 buffer；无转义字符串直接指向它。
Document parse(std::vector<char> input);
Document parse(std::vector<char> input, ParseOptions options);

// 复制输入后解析，便于直接从字符串字面量或 std::string 调用。
Document parse(std::string_view input);
Document parse(std::string_view input, ParseOptions options);

}  // namespace jotson
