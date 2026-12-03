#include "jotson/query.hpp"

#include <cstddef>
#include <limits>
#include <string>

namespace jotson {
namespace {

bool is_digit(char c) { return c >= '0' && c <= '9'; }

}  // namespace

const Json* query(const Json& root, std::string_view path, std::string& error) {
  error.clear();
  if (path.empty()) {
    error = "路径为空";
    return nullptr;
  }
  if (path.front() != '.' && path.front() != '[') {
    error = "路径必须以 '.' 或 '[' 开头";
    return nullptr;
  }

  const Json* current = &root;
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
        return nullptr;
      }
      const std::string key(path.substr(start, pos - start));
      current = current->find(key);
      if (current == nullptr) {
        error = "找不到键: " + key;
        return nullptr;
      }
    } else if (path[pos] == '[') {
      ++pos;
      const std::size_t start = pos;
      while (pos < path.size() && path[pos] != ']') {
        if (!is_digit(path[pos])) {
          error = "数组下标必须是数字";
          return nullptr;
        }
        ++pos;
      }
      if (pos >= path.size() || pos == start) {
        error = "数组下标格式错误";
        return nullptr;
      }

      std::size_t index = 0;
      for (std::size_t i = start; i < pos; ++i) {
        const std::size_t digit = static_cast<std::size_t>(path[i] - '0');
        if (index > (std::numeric_limits<std::size_t>::max() - digit) / 10) {
          error = "数组下标溢出";
          return nullptr;
        }
        index = index * 10 + digit;
      }
      ++pos;  // 跳过 ']'

      current = current->at_index(index);
      if (current == nullptr) {
        error = "数组下标越界";
        return nullptr;
      }
    } else {
      error = "路径中出现非法字符";
      return nullptr;
    }
  }

  return current;
}

}  // namespace jotson
