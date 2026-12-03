#pragma once

#include <cstddef>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace jotson {
namespace detail {

struct PathSegment {
  bool is_index = false;
  std::string_view key;
  std::size_t index = 0;
};

inline bool is_digit_char(char c) { return c >= '0' && c <= '9'; }

// 解析 ".key" / "[N]" 串联的查询路径；错误消息与 query 保持一致。
inline bool parse_path(std::string_view path, std::vector<PathSegment>& segments,
                       std::string& error) {
  segments.clear();
  error.clear();
  if (path.empty()) {
    error = "路径为空";
    return false;
  }
  if (path.front() != '.' && path.front() != '[') {
    error = "路径必须以 '.' 或 '[' 开头";
    return false;
  }

  std::size_t pos = 0;
  while (pos < path.size()) {
    if (path[pos] == '.') {
      ++pos;
      const std::size_t start = pos;
      while (pos < path.size() && path[pos] != '.' && path[pos] != '[') {
        ++pos;
      }
      if (start == pos) {
        error = "路径中出现空键名";
        return false;
      }
      segments.push_back({false, path.substr(start, pos - start), 0});
    } else if (path[pos] == '[') {
      ++pos;
      const std::size_t start = pos;
      while (pos < path.size() && path[pos] != ']') {
        if (!is_digit_char(path[pos])) {
          error = "数组下标必须是数字";
          return false;
        }
        ++pos;
      }
      if (pos >= path.size() || pos == start) {
        error = "数组下标格式错误";
        return false;
      }

      std::size_t index = 0;
      for (std::size_t i = start; i < pos; ++i) {
        const std::size_t digit = static_cast<std::size_t>(path[i] - '0');
        if (index > (std::numeric_limits<std::size_t>::max() - digit) / 10) {
          error = "数组下标溢出";
          return false;
        }
        index = index * 10 + digit;
      }
      ++pos;  // ']'
      segments.push_back({true, {}, index});
    } else {
      error = "路径中出现非法字符";
      return false;
    }
  }
  return true;
}

}  // namespace detail
}  // namespace jotson
