#pragma once

#include <string>
#include <string_view>

#include "jotson/value.hpp"

namespace jotson {

// 按路径查找子值，语法为 ".key" 或 "[N]" 的串联。
// 失败时返回 nullptr 并把原因写入 error；入口先清空 error。
const Node* query(const Node& root, std::string_view path, std::string& error);

inline const Node* query(const Document& document, std::string_view path,
                         std::string& error) {
  return query(document.root(), path, error);
}

}  // namespace jotson
