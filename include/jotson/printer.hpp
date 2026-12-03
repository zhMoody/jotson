#pragma once

#include <cstddef>
#include <string>

#include "jotson/value.hpp"

namespace jotson {

// 带缩进的输出，indent 为每层空格数。
std::string print_pretty(const Node& value, int indent = 2,
                         std::size_t reserve_hint = 0);

// 不带任何多余空白的输出。
std::string print_compact(const Node& value, std::size_t reserve_hint = 0);

inline std::string print_pretty(const Document& document, int indent = 2,
                                std::size_t reserve_hint = 0) {
  return print_pretty(document.root(), indent, reserve_hint);
}

inline std::string print_compact(const Document& document,
                                 std::size_t reserve_hint = 0) {
  return print_compact(document.root(), reserve_hint);
}

}  // namespace jotson
