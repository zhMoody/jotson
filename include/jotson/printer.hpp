#pragma once

#include <string>

#include "jotson/value.hpp"

namespace jotson {

// 带缩进的输出，indent 为每层空格数。
std::string print_pretty(const Json& value, int indent = 2);

// 不带任何多余空白的输出。
std::string print_compact(const Json& value);

}  // namespace jotson
