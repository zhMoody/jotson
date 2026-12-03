#pragma once

#include <algorithm>
#include <cstddef>
#include <istream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "jotson/error.hpp"
#include "jotson/sax.hpp"

namespace jotson {

namespace detail {

inline bool is_blank_line(std::string_view line) {
  for (const char c : line) {
    if (c != ' ' && c != '\t' && c != '\r' && c != '\n') {
      return false;
    }
  }
  return true;
}

template <typename Handler>
void parse_ndjson_line(std::string_view line, std::size_t line_number,
                       Handler& handler) {
  if (is_blank_line(line)) {
    return;
  }
  try {
    parse_sax(line, handler);
  } catch (const JsonError& error) {
    // 单行解析时 error.line 恒为 1；换算成整个流的 1-based 行号。
    throw JsonError(error.what(), line_number + error.line - 1, error.column);
  }
}

}  // namespace detail

// 解析 NDJSON / JSON Lines：每行一个完整 JSON 值，空行和纯空白行跳过。
// 所有值的事件连续回调给同一个 handler，不提供文档边界。
template <typename Handler>
void parse_ndjson(std::string_view input, Handler& handler) {
  std::size_t line_number = 0;
  std::size_t pos = 0;
  while (pos <= input.size()) {
    const std::size_t newline = input.find('\n', pos);
    const std::size_t end =
        newline == std::string_view::npos ? input.size() : newline;
    ++line_number;

    std::string_view line = input.substr(pos, end - pos);
    if (!line.empty() && line.back() == '\r') {
      line.remove_suffix(1);
    }
    detail::parse_ndjson_line(line, line_number, handler);

    if (newline == std::string_view::npos) {
      break;
    }
    pos = newline + 1;
  }
}

template <typename Handler>
void parse_ndjson(const std::vector<char>& input, Handler& handler) {
  parse_ndjson(std::string_view(input.data(), input.size()), handler);
}

// 从流中逐行读取 NDJSON：每次只保留当前行，内存与最长行同阶。
// 支持 \n 和 \r\n；文件末尾没有换行的最后一行也会解析。
// 读取失败抛 std::runtime_error，JSON 语法错误抛 JsonError（行号为全局行号）。
template <typename Handler>
void parse_ndjson(std::istream& input, Handler& handler) {
  std::string line;
  char chunk[1 << 16];
  std::size_t line_number = 0;

  const auto emit = [&] {
    ++line_number;
    std::string_view text(line);
    if (!text.empty() && text.back() == '\r') {
      text.remove_suffix(1);
    }
    detail::parse_ndjson_line(text, line_number, handler);
    line.clear();
  };

  while (input.read(chunk, sizeof(chunk)) || input.gcount() > 0) {
    const char* begin = chunk;
    const char* end = chunk + static_cast<std::size_t>(input.gcount());
    while (begin < end) {
      const char* newline = std::find(begin, end, '\n');
      if (newline == end) {
        line.append(begin, end);
        break;
      }
      line.append(begin, newline);
      emit();
      begin = newline + 1;
    }
  }

  if (input.bad()) {
    throw std::runtime_error("读取 NDJSON 流失败");
  }
  if (!line.empty()) {
    emit();
  }
}

}  // namespace jotson
