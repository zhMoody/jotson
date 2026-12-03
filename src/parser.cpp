#include "jotson/parser.hpp"

#include <algorithm>
#include <string>
#include <utility>

#include "jotson/error.hpp"

namespace jotson {
namespace {

// 典型配置/记录对象的键数远少于默认扩容后的容量，预留可减少 vector 搬迁。
// 依据 1M 行基准（object 4 / array 4）选择，改为其它语料时应重新测量。
constexpr std::size_t kObjectReserve = 4;
constexpr std::size_t kArrayReserve = 4;

}  // namespace

Parser::Parser(std::string_view input)
    : lexer_(input), current_(lexer_.next()) {}

void Parser::advance() { current_ = lexer_.next(); }

Json Parser::parse() {
  Json value = parse_value(0);
  if (current_.type != TokenType::End) {
    throw JsonError("extra content after JSON value", current_.line,
                    current_.column);
  }
  return value;
}

Json Parser::parse_value(int depth) {
  switch (current_.type) {
    case TokenType::Null:
      advance();
      return Json();
    case TokenType::True:
      advance();
      return Json(true);
    case TokenType::False:
      advance();
      return Json(false);
    case TokenType::Number: {
      const double number = current_.number;
      advance();
      return Json(number);
    }
    case TokenType::String: {
      std::string text = std::move(current_.text);
      advance();
      return Json(std::move(text));
    }
    // 深度按容器层数计：标量不计层，因此检查放在容器分支。
    case TokenType::LBrace:
      if (depth >= kMaxDepth) {
        throw JsonError("nesting too deep", current_.line, current_.column);
      }
      return parse_object(depth);
    case TokenType::LBracket:
      if (depth >= kMaxDepth) {
        throw JsonError("nesting too deep", current_.line, current_.column);
      }
      return parse_array(depth);
    default:
      throw JsonError("unexpected token", current_.line, current_.column);
  }
}

Json Parser::parse_object(int depth) {
  advance();  // 消费 '{'

  Json::Object object;
  if (current_.type == TokenType::RBrace) {
    advance();
    return Json(std::move(object));
  }
  object.reserve(kObjectReserve);

  while (true) {
    if (current_.type != TokenType::String) {
      throw JsonError("expected object key", current_.line, current_.column);
    }
    std::string key = std::move(current_.text);
    advance();

    if (current_.type != TokenType::Colon) {
      throw JsonError("expected ':' after object key", current_.line,
                      current_.column);
    }
    advance();

    Json value = parse_value(depth + 1);

    // 重复键保留首次出现的位置，就地替换值。
    const auto existing =
        std::find_if(object.begin(), object.end(),
                     [&key](const auto& entry) { return entry.first == key; });
    if (existing != object.end()) {
      existing->second = std::move(value);
    } else {
      object.emplace_back(std::move(key), std::move(value));
    }

    if (current_.type == TokenType::Comma) {
      advance();
      continue;
    }
    if (current_.type == TokenType::RBrace) {
      advance();
      break;
    }
    throw JsonError("expected ',' or '}' in object", current_.line,
                    current_.column);
  }

  return Json(std::move(object));
}

Json Parser::parse_array(int depth) {
  advance();  // 消费 '['

  Json::Array array;
  if (current_.type == TokenType::RBracket) {
    advance();
    return Json(std::move(array));
  }
  array.reserve(kArrayReserve);

  while (true) {
    array.push_back(parse_value(depth + 1));

    if (current_.type == TokenType::Comma) {
      advance();
      continue;
    }
    if (current_.type == TokenType::RBracket) {
      advance();
      break;
    }
    throw JsonError("expected ',' or ']' in array", current_.line,
                    current_.column);
  }

  return Json(std::move(array));
}

}  // namespace jotson
