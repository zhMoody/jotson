#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "jotson/error.hpp"

namespace jotson {

enum class TokenType {
  LBrace,
  RBrace,
  LBracket,
  RBracket,
  Colon,
  Comma,
  String,
  Number,
  True,
  False,
  Null,
  End,
};

// 一个词法单元。位置取 token 首字节，行列号从 1 开始。
struct Token {
  TokenType type;
  std::string text;
  double number = 0;
  std::size_t line = 1;
  std::size_t column = 1;
};

// 把 JSON 文本切成 token。列号按字节计。
class Lexer {
 public:
  explicit Lexer(std::string_view input) : input_(input) {}

  Token next();

 private:
  std::string_view input_;
  std::size_t pos_ = 0;
  std::size_t line_ = 1;
  std::size_t column_ = 1;

  bool at_end() const { return pos_ >= input_.size(); }
  char peek() const { return input_[pos_]; }

  // 消费一个字节并维护行列号；换行时行号加一、列号归零。
  void advance();

  Token make_token(TokenType type, std::size_t line, std::size_t column) const;

  Token lex_string();
  Token lex_number();
  Token lex_identifier();

  // 读取 \u 后的 4 位十六进制数；出错时用给定位置和消息抛错。
  std::uint32_t read_hex4(const std::string& message, std::size_t line,
                          std::size_t column);

  [[noreturn]] void fail(std::string message, std::size_t line,
                         std::size_t column) const;
};

}  // namespace jotson
