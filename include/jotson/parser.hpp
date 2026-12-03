#pragma once

#include <string_view>

#include "jotson/lexer.hpp"
#include "jotson/value.hpp"

namespace jotson {

// 递归下降解析器：一次解析一个完整的 JSON 值。
class Parser {
 public:
  explicit Parser(std::string_view input);

  // 解析输入并返回根值；输入非法时抛 JsonError。
  Json parse();

 private:
  static constexpr int kMaxDepth = 512;

  Lexer lexer_;
  Token current_;

  void advance();

  // depth 为当前值的容器嵌套层数；容器超过上限时报错，标量不计层。
  Json parse_value(int depth);
  Json parse_object(int depth);
  Json parse_array(int depth);
};

}  // namespace jotson
