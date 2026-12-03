#pragma once

#include <cstddef>
#include <string>

#include "jotson/value.hpp"

namespace jotson {

// 带缩进的输出，indent 为每层空格数。
std::string print_pretty(const Json& value, int indent = 2);

// 额外预留输出容量，避免大文档反复扩容。hint 不参与输出内容。
std::string print_pretty(const Json& value, int indent,
                         std::size_t reserve_hint);

// 不带任何多余空白的输出。
std::string print_compact(const Json& value);

// 额外预留输出容量，避免大文档反复扩容。hint 不参与输出内容。
std::string print_compact(const Json& value, std::size_t reserve_hint);

}  // namespace jotson
