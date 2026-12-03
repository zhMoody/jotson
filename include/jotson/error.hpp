#pragma once

#include <cstddef>
#include <stdexcept>
#include <string>
#include <utility>

namespace jotson {

// 解析错误，携带从 1 开始计的行号和按字节计的列号。
struct JsonError : std::runtime_error {
  std::size_t line;
  std::size_t column;

  JsonError(std::string message, std::size_t line, std::size_t column)
      : std::runtime_error(std::move(message)), line(line), column(column) {}
};

}  // namespace jotson
