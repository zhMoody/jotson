#pragma once

#include <cstddef>
#include <string_view>
#include <vector>

#include "jotson/detail/lexer.hpp"

namespace jotson {

namespace detail {

// SAX 扫描器与 DOM 解析器共用 Lexer，只负责 token 校验和事件派发。
// Handler 方法在扫描过程中同步调用，必须按值/立即消费传入的 view。
template <typename Handler>
class SaxParser : private Lexer {
 public:
  SaxParser(std::string_view input, Handler& handler)
      : Lexer(input), handler_(handler) {}

  void run() {
    skip_whitespace();
    parse_value(0);
    skip_whitespace();
    if (pos_ < input_.size()) {
      fail(pos_, "extra content after JSON value");
    }
  }

 private:
  Handler& handler_;

  void parse_literal_event() {
    switch (parse_literal()) {
      case Literal::True:
        handler_.on_bool(true);
        return;
      case Literal::False:
        handler_.on_bool(false);
        return;
      case Literal::Null:
        handler_.on_null();
        return;
    }
  }

  void parse_value(int depth) {
    skip_whitespace();
    if (pos_ >= input_.size()) {
      fail(pos_, "unexpected token");
    }

    const char c = input_[pos_];
    switch (c) {
      case '{':
        if (depth >= kMaxDepth) {
          fail(pos_, "nesting too deep");
        }
        parse_object(depth);
        return;
      case '[':
        if (depth >= kMaxDepth) {
          fail(pos_, "nesting too deep");
        }
        parse_array(depth);
        return;
      case '"':
        handler_.on_string(parse_string());
        return;
      case 't':
      case 'f':
      case 'n':
        parse_literal_event();
        return;
      case '}':
      case ']':
      case ':':
      case ',':
        fail(pos_, "unexpected token");
      default:
        break;
    }

    if (c == '-' || is_digit(c)) {
      handler_.on_number(parse_number());
      return;
    }
    if (is_alpha(c)) {
      parse_literal_event();
      return;
    }
    fail(pos_, "unexpected character");
  }

  void parse_object(int depth) {
    ++pos_;  // '{'
    handler_.on_object_begin();
    skip_whitespace();
    if (pos_ < input_.size() && input_[pos_] == '}') {
      ++pos_;
      handler_.on_object_end();
      return;
    }

    while (true) {
      skip_whitespace();
      if (pos_ >= input_.size() || input_[pos_] != '"') {
        fail(pos_, "expected object key");
      }
      handler_.on_object_key(parse_string());

      skip_whitespace();
      if (pos_ >= input_.size() || input_[pos_] != ':') {
        fail(pos_, "expected ':' after object key");
      }
      ++pos_;

      parse_value(depth + 1);

      skip_whitespace();
      if (pos_ >= input_.size()) {
        fail(pos_, "expected ',' or '}' in object");
      }
      const char separator = input_[pos_];
      if (separator == ',') {
        ++pos_;
        continue;
      }
      if (separator == '}') {
        ++pos_;
        handler_.on_object_end();
        return;
      }
      fail(pos_, "expected ',' or '}' in object");
    }
  }

  void parse_array(int depth) {
    ++pos_;  // '['
    handler_.on_array_begin();
    skip_whitespace();
    if (pos_ < input_.size() && input_[pos_] == ']') {
      ++pos_;
      handler_.on_array_end();
      return;
    }

    while (true) {
      parse_value(depth + 1);

      skip_whitespace();
      if (pos_ >= input_.size()) {
        fail(pos_, "expected ',' or ']' in array");
      }
      const char separator = input_[pos_];
      if (separator == ',') {
        ++pos_;
        continue;
      }
      if (separator == ']') {
        ++pos_;
        handler_.on_array_end();
        return;
      }
      fail(pos_, "expected ',' or ']' in array");
    }
  }
};

}  // namespace detail

// 单遍事件式解析：不构建 DOM，内存占用与输入同阶（不含调用方自己的状态）。
//
// Handler 需实现：
//   void on_null();
//   void on_bool(bool);
//   void on_number(double);
//   void on_string(std::string_view);
//   void on_object_begin();
//   void on_object_key(std::string_view);
//   void on_object_end();
//   void on_array_begin();
//   void on_array_end();
//
// on_string / on_object_key 的 view 只在下一次回调前有效：
// 无转义时指向 input，有转义时指向解析器内部 scratch。
// 重复键按输入原样逐个回调，不做合并。
// 语法错误抛 JsonError，行列号与 parse 一致。
template <typename Handler>
void parse_sax(std::string_view input, Handler& handler) {
  detail::SaxParser<Handler> parser(input, handler);
  parser.run();
}

// 不接管 buffer，调用期间由调用方持有。
template <typename Handler>
void parse_sax(const std::vector<char>& input, Handler& handler) {
  parse_sax(std::string_view(input.data(), input.size()), handler);
}

}  // namespace jotson
