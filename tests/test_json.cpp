#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "jotson/parser.hpp"
#include "jotson/printer.hpp"
#include "jotson/query.hpp"
#include "jotson/value.hpp"
#include "test_support.hpp"

using jotson::Document;
using jotson::Node;

template <typename Fn>
void check_json_error(Fn&& fn, std::size_t line, std::size_t column) {
  try {
    fn();
  } catch (const jotson::JsonError& e) {
    if (e.line != line || e.column != column) {
      std::cerr << "expected error at " << line << ":" << column << ", got "
                << e.line << ":" << e.column << " (" << e.what() << ")\n";
    }
    CHECK(e.line == line);
    CHECK(e.column == column);
    return;
  } catch (const std::exception& e) {
    std::cerr << "unexpected exception: " << e.what() << "\n";
    ++g_failures;
    return;
  }
  std::cerr << "expected JsonError, none thrown\n";
  ++g_failures;
}

template <typename Fn>
void check_throws_json_error(Fn&& fn) {
  try {
    fn();
  } catch (const jotson::JsonError&) {
    return;
  } catch (const std::exception& e) {
    std::cerr << "unexpected exception: " << e.what() << "\n";
    ++g_failures;
    return;
  }
  std::cerr << "expected JsonError, none thrown\n";
  ++g_failures;
}

template <typename Fn>
void check_no_throw(Fn&& fn) {
  try {
    fn();
  } catch (const std::exception& e) {
    std::cerr << "unexpected exception: " << e.what() << "\n";
    ++g_failures;
  }
}

void test_scalars() {
  CHECK(jotson::parse("null").root().is_null());
  CHECK(jotson::parse("true").root().as_bool());
  CHECK(!jotson::parse("false").root().as_bool());
  CHECK(jotson::parse("42").root().as_number() == 42.0);
  CHECK(jotson::parse("\"hi\"").root().as_string() == "hi");
}

void test_containers() {
  const Document document =
      jotson::parse(R"({"a":1,"b":[true,null],"c":{}})");
  const Node& root = document.root();
  CHECK(root.is_object());
  CHECK(root.size() == 3);

  const Node* a = root.find("a");
  CHECK(a != nullptr);
  CHECK(a->is_number());
  CHECK(a->as_number() == 1.0);

  const Node* b = root.find("b");
  CHECK(b != nullptr);
  CHECK(b->is_array());
  CHECK(b->size() == 2);
  CHECK(b->at(0) != nullptr && b->at(0)->as_bool());
  CHECK(b->at(1) != nullptr && b->at(1)->is_null());
  CHECK(b->at(2) == nullptr);
  CHECK(b->find("x") == nullptr);

  const Node* c = root.find("c");
  CHECK(c != nullptr && c->is_object() && c->size() == 0);
  CHECK(root.find("missing") == nullptr);
  CHECK(jotson::parse("{}").root().size() == 0);
  CHECK(jotson::parse("[]").root().size() == 0);
}

void test_duplicate_keys() {
  const Document document = jotson::parse(R"({"a":1,"b":2,"a":3})");
  const Node& root = document.root();
  CHECK(root.size() == 2);
  const jotson::Member* members = root.members();
  CHECK(members[0].key == "a");
  CHECK(members[0].value.as_number() == 3.0);
  CHECK(members[1].key == "b");
  CHECK(members[1].value.as_number() == 2.0);
}

void test_parse_options_assume_unique_keys() {
  const char* input = R"({"a":1,"b":[true,null],"c":{"d":"x"}})";
  const Document strict = jotson::parse(input);

  jotson::ParseOptions options;
  options.assume_unique_keys = true;

  const Document fast_view = jotson::parse(input, options);
  CHECK(jotson::print_compact(fast_view) == jotson::print_compact(strict));

  std::vector<char> owned(input, input + std::strlen(input));
  const Document fast_owned = jotson::parse(std::move(owned), options);
  CHECK(jotson::print_compact(fast_owned) == jotson::print_compact(strict));

  // 调用方承诺键唯一后不再做重复键合并；违反承诺时重复键原样保留。
  const Document duplicated =
      jotson::parse(R"({"a":1,"b":2,"a":3})", options);
  CHECK(duplicated.root().size() == 3);
}

// 大量兄弟对象共享同一深度的 scratch；验证复用后内容不串、不残留。
void test_many_sibling_containers() {
  constexpr int kObjects = 64;
  constexpr int kKeys = 20;

  std::string input = "{";
  for (int i = 0; i < kObjects; ++i) {
    if (i != 0) {
      input += ',';
    }
    input += "\"o" + std::to_string(i) + "\":{";
    for (int j = 0; j < kKeys; ++j) {
      if (j != 0) {
        input += ',';
      }
      input += "\"k" + std::to_string(j) + "\":" +
               std::to_string(i * kKeys + j);
    }
    input += '}';
  }
  input += '}';

  const Document document = jotson::parse(input);
  CHECK(document.root().size() == static_cast<std::size_t>(kObjects));
  for (int i = 0; i < kObjects; ++i) {
    const Node* object = document.root().find("o" + std::to_string(i));
    CHECK(object != nullptr);
    CHECK(object != nullptr && object->size() == static_cast<std::size_t>(kKeys));
    for (int j = 0; j < kKeys; ++j) {
      const Node* value =
          object == nullptr ? nullptr : object->find("k" + std::to_string(j));
      CHECK(value != nullptr);
      CHECK(value != nullptr &&
            value->as_number() == static_cast<double>(i * kKeys + j));
    }
  }
}

void test_escaped_object_keys() {
  // 转义键必须复制进 arena，后续字符串解析复用 scratch 不能覆盖它。
  const Document document =
      jotson::parse("{\"a\\tb\":1,\"next\":\"long value\"}");
  CHECK(document.root().find("a\tb") != nullptr);
  CHECK(document.root().find("a\tb")->as_number() == 1.0);
}

void test_strings() {
  const Document document = jotson::parse(
      "\"a\\nb\\\"c\\\\d\\u4F60\\u597D\\/\\uD83D\\uDE00\"");
  CHECK(document.root().as_string() == "a\nb\"c\\d你好/😀");
}

void test_string_boundaries() {
  // 长度 0..17：覆盖 8 字节 SWAR 窗口边界。
  for (std::size_t length = 0; length <= 17; ++length) {
    const std::string content(length, 'a');
    const std::string literal = "\"" + content + "\"";
    const Document document = jotson::parse(literal);
    CHECK(document.root().as_string() == content);
  }

  // 转义字符位于 8 字节窗口内不同位置。
  for (std::size_t position = 0; position <= 17; ++position) {
    const std::string prefix(position, 'a');
    const std::string literal = "\"" + prefix + "\\\"" + "bbbbb" + "\"";
    const Document document = jotson::parse(literal);
    CHECK(document.root().as_string() == prefix + "\"" + "bbbbb");
  }

  // 多字节 UTF-8 跨过 8 字节边界。
  const std::string utf8 =
      std::string(5, 'a') + "\xE4\xBD\xA0" + std::string(5, 'b') + "\xF0\x9F\x98\x80";
  const std::string utf8_literal = "\"" + utf8 + "\"";
  const Document utf8_document = jotson::parse(utf8_literal);
  CHECK(utf8_document.root().as_string() == utf8);

  // 超过 SSO 阈值的长字符串 + 中间转义。
  const std::string long_prefix(100, 'x');
  const std::string long_suffix(100, 'y');
  const std::string long_literal =
      "\"" + long_prefix + "\\\\" + long_suffix + "\"";
  const Document long_document = jotson::parse(long_literal);
  CHECK(long_document.root().as_string() ==
        long_prefix + "\\" + long_suffix);

  check_json_error(
      [] {
        const std::string input = "\"" + std::string(20, 'a') + "\n\"";
        jotson::parse(input);
      },
      1, 22);
  check_json_error(
      [] {
        const std::string input = "\"" + std::string(20, 'a');
        jotson::parse(input);
      },
      1, 1);
}

void test_numbers() {
  CHECK(jotson::parse("0").root().as_number() == 0.0);
  CHECK(jotson::parse("-1").root().as_number() == -1.0);
  CHECK(jotson::parse("1.5").root().as_number() == 1.5);
  CHECK(jotson::parse("1e3").root().as_number() == 1000.0);
  CHECK(jotson::parse("-2.5E-2").root().as_number() == -0.025);

  check_json_error([] { jotson::parse("01"); }, 1, 1);
  check_json_error([] { jotson::parse("1."); }, 1, 1);
  check_json_error([] { jotson::parse("1e"); }, 1, 1);
  check_json_error([] { jotson::parse("1e400"); }, 1, 1);
  check_json_error([] { jotson::parse("tru"); }, 1, 1);
  check_json_error([] { jotson::parse("\"abc"); }, 1, 1);
  check_json_error([] { jotson::parse("\"\\uD800\""); }, 1, 2);
  check_json_error([] { jotson::parse("\"\\uDC00\""); }, 1, 2);
  check_json_error([] { jotson::parse("\"a\nb\""); }, 1, 3);
  check_json_error([] { jotson::parse("\n\n  ?"); }, 3, 3);
  check_json_error([] { jotson::parse("\"\xE4\xBD\xA0\" ?"); }, 1, 7);
}

void test_number_fast_paths() {
  const char* integers[] = {"0",           "-0",          "1",
                            "-1",          "99999",       "100000",
                            "9007199254740992", "9007199254740993",
                            "123456789012345678", "999999999999999999"};
  for (const char* text : integers) {
    double expected = 0;
    const auto result =
        std::from_chars(text, text + std::strlen(text), expected);
    CHECK(result.ec == std::errc());
    const double actual = jotson::parse(text).root().as_number();
    CHECK(actual == expected);
    CHECK(std::signbit(actual) == std::signbit(expected));
  }

  const double values[] = {0.0,       -0.0,      1.0,       -1.0,
                           99999.0,   -99999.0,  100000.0,  -100000.0,
                           1e5,       1e20,      1e-7,      123456.0,
                           -123456.0, 99999.5};
  for (double value : values) {
    char buffer[64];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    CHECK(jotson::print_compact(Node::make_number(value)) ==
          std::string(buffer, result.ptr));
  }
}

void test_number_fast_paths_randomized() {
  std::mt19937 rng(20261203);
  for (int i = 0; i < 2000; ++i) {
    std::uint64_t magnitude = 0;
    const int digits = 1 + static_cast<int>(rng() % 18);
    for (int d = 0; d < digits; ++d) {
      magnitude = magnitude * 10 + (rng() % 10);
    }
    const bool negative = (rng() & 1U) != 0;
    const std::string text =
        (negative ? "-" : "") + std::to_string(magnitude);

    double expected = 0;
    const auto result =
        std::from_chars(text.data(), text.data() + text.size(), expected);
    CHECK(result.ec == std::errc());

    const double actual = jotson::parse(text).root().as_number();
    CHECK(actual == expected);
    CHECK(std::signbit(actual) == std::signbit(expected));
  }

  for (int value = -2000; value <= 2000; ++value) {
    const double number = static_cast<double>(value) * 50.0;
    char buffer[64];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), number);
    CHECK(jotson::print_compact(Node::make_number(number)) ==
          std::string(buffer, result.ptr));
  }
}

void test_decimal_fast_path_randomized() {
  std::mt19937_64 rng(20261203);
  for (int i = 0; i < 2000; ++i) {
    const std::uint64_t mantissa = rng() % 9007199254740992ULL;
    const int scale = 1 + static_cast<int>(rng() % 18);
    std::string text = std::to_string(mantissa);
    if (text.size() <= static_cast<std::size_t>(scale)) {
      text = "0." + std::string(static_cast<std::size_t>(scale) - text.size(), '0') + text;
    } else {
      text.insert(text.size() - static_cast<std::size_t>(scale), ".");
    }
    if ((rng() & 1U) != 0) {
      text = "-" + text;
    }

    double expected = 0;
    const auto result =
        std::from_chars(text.data(), text.data() + text.size(), expected);
    CHECK(result.ec == std::errc());
    const double actual = jotson::parse(text).root().as_number();
    CHECK(actual == expected);
    CHECK(std::signbit(actual) == std::signbit(expected));
  }
}

void test_print_scalars() {
  CHECK(jotson::print_compact(Node::make_null()) == "null");
  CHECK(jotson::print_compact(Node::make_bool(true)) == "true");
  CHECK(jotson::print_compact(Node::make_bool(false)) == "false");
  CHECK(jotson::print_compact(Node::make_number(1.0)) == "1");
  CHECK(jotson::print_compact(Node::make_number(1e-7)) == "1e-07");
  CHECK(jotson::print_compact(Node::make_number(1e20)) == "1e+20");
  CHECK(jotson::print_compact(Node::make_string("hi")) == "\"hi\"");
}

void test_print_escaping() {
  CHECK(jotson::print_compact(Node::make_string("a\nb\"c\\d")) ==
        R"("a\nb\"c\\d")");
  CHECK(jotson::print_compact(Node::make_string(std::string(1, '\x01'))) ==
        R"("\u0001")");
  CHECK(jotson::print_compact(Node::make_string("你好")) == "\"你好\"");
}

void test_print_containers() {
  const Document document =
      jotson::parse(R"({"a":1,"b":[true,null]})");
  CHECK(jotson::print_compact(document) == R"({"a":1,"b":[true,null]})");
  CHECK(jotson::print_pretty(document) ==
        "{\n"
        "  \"a\": 1,\n"
        "  \"b\": [\n"
        "    true,\n"
        "    null\n"
        "  ]\n"
        "}");
  CHECK(jotson::print_compact(Node::make_object(nullptr, 0)) == "{}");
  CHECK(jotson::print_compact(Node::make_array(nullptr, 0)) == "[]");
  CHECK(jotson::print_pretty(Node::make_object(nullptr, 0)) == "{}");
  CHECK(jotson::print_pretty(Node::make_array(nullptr, 0)) == "[]");
}

void test_print_roundtrip() {
  const Document document =
      jotson::parse(R"({"n":1.5,"s":"a\nb","a":[1,2,{"x":null}]})");
  const std::string compact = jotson::print_compact(document);
  const std::string pretty = jotson::print_pretty(document);
  CHECK(jotson::print_compact(jotson::parse(compact)) == compact);
  CHECK(jotson::print_compact(jotson::parse(pretty)) == compact);
}

void test_query() {
  const Document document =
      jotson::parse(R"({"users":[{"name":"a"},{"name":"b"}]})");
  std::string error;
  const Node* result = jotson::query(document, ".users[1].name", error);
  CHECK(result != nullptr);
  CHECK(result->as_string() == "b");
  CHECK(error.empty());

  CHECK(jotson::query(document, ".users[5]", error) == nullptr);
  CHECK(!error.empty());
  CHECK(jotson::query(document, ".missing", error) == nullptr);
  CHECK(jotson::query(document, ".users[0].name.x", error) == nullptr);
  CHECK(jotson::query(document, "", error) == nullptr);
  CHECK(jotson::query(document, ".", error) == nullptr);
}

void test_zero_copy_and_lifetime() {
  Document document = jotson::parse(R"({"a":"hello","b":"a\nb"})");
  const std::string_view plain = document.root().find("a")->as_string();
  const std::string_view escaped = document.root().find("b")->as_string();
  CHECK(plain == "hello");
  CHECK(escaped == "a\nb");
  CHECK(in_source(document.source(), plain));
  CHECK(!in_source(document.source(), escaped));

  std::string_view before = plain;
  Document moved = std::move(document);
  CHECK(moved.root().find("a")->as_string() == before);
  CHECK(moved.root().find("a")->as_string().data() == before.data());
}

void test_parse_errors() {
  check_json_error([] { jotson::parse(""); }, 1, 1);
  check_json_error([] { jotson::parse("   "); }, 1, 4);
  check_json_error([] { jotson::parse("[1,]"); }, 1, 4);
  check_json_error([] { jotson::parse(R"({"a":})"); }, 1, 6);
  check_json_error([] { jotson::parse("1 2"); }, 1, 3);
  check_json_error([] { jotson::parse("[1"); }, 1, 3);
  check_json_error(
      [] {
        std::string deep(513, '[');
        deep += std::string(513, ']');
        jotson::parse(deep);
      },
      1, 513);
  check_no_throw([] {
    std::string ok(512, '[');
    ok += std::string(512, ']');
    jotson::parse(ok);
  });
  check_no_throw([] {
    std::string ok(512, '[');
    ok += "0";
    ok += std::string(512, ']');
    jotson::parse(ok);
  });
  check_throws_json_error([] {
    std::string deep(513, '[');
    deep += "0";
    deep += std::string(513, ']');
    jotson::parse(deep);
  });
}

int main() {
  test_scalars();
  test_containers();
  test_duplicate_keys();
  test_parse_options_assume_unique_keys();
  test_many_sibling_containers();
  test_escaped_object_keys();
  test_strings();
  test_string_boundaries();
  test_numbers();
  test_number_fast_paths();
  test_number_fast_paths_randomized();
  test_decimal_fast_path_randomized();
  test_print_scalars();
  test_print_escaping();
  test_print_containers();
  test_print_roundtrip();
  test_query();
  test_zero_copy_and_lifetime();
  test_parse_errors();
  return finish_tests();
}
