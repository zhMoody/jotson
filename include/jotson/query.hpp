#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "jotson/value.hpp"

namespace jotson {

// 按路径查找子值，语法为 ".key" 或 "[N]" 的串联。
// 失败时返回 nullptr 并把原因写入 error；入口先清空 error。
const Node* query(const Node& root, std::string_view path, std::string& error);

inline const Node* query(const Document& document, std::string_view path,
                         std::string& error) {
  return query(document.root(), path, error);
}

// On-demand 查询：不构建完整 DOM，只把 path 命中的子树解析成 Document。
// 扫描阶段仍完整校验整份输入，语法错误与 parse 一致抛 JsonError；
// 成功时返回的 Document 接管 input，root() 即命中值。
// 查询失败返回空 Document 并写入 error（入口先清空）。
Document query_on_demand(std::vector<char> input, std::string_view path,
                         std::string& error);

// 复制输入后查询，便于直接传字符串。
Document query_on_demand(std::string_view input, std::string_view path,
                         std::string& error);

}  // namespace jotson
