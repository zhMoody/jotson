#include <cstddef>
#include <iostream>
#include <string>
#include <variant>
#include <vector>

#include "jotson/lexer.hpp"
#include "jotson/parser.hpp"
#include "jotson/printer.hpp"
#include "jotson/query.hpp"
#include "jotson/value.hpp"

using jotson::Json;

static int g_failures = 0;

#define CHECK(cond)                                                        \
  do {                                                                     \
    if (!(cond)) {                                                         \
      std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond \
                << "\n";                                                   \
      ++g_failures;                                                        \
    }                                                                      \
  } while (0)

template <typename Fn>
void check_json_error(Fn&& fn, std::size_t line, std::size_t column) {
  try {
    fn();
  } catch (const jotson::JsonError& e) {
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

void test_value() {
  Json null;
  CHECK(std::holds_alternative<std::nullptr_t>(null.value));

  Json number(1.5);
  CHECK(std::get<double>(number.value) == 1.5);

  Json object = Json::Object{{"a", Json(1.0)}, {"b", Json(true)}};
  CHECK(object.find("a") != nullptr);
  CHECK(*object.find("a") == Json(1.0));
  CHECK(object.find("missing") == nullptr);
  CHECK(object.at_index(0) == nullptr);

  Json array = Json::Array{Json(1.0), Json(2.0)};
  CHECK(array.at_index(1) != nullptr);
  CHECK(*array.at_index(1) == Json(2.0));
  CHECK(array.at_index(2) == nullptr);
  CHECK(array.find("x") == nullptr);
}

void test_lexer_punctuation() {
  jotson::Lexer lex(R"({"a": 1, "b": [true, false, null]})");
  using T = jotson::TokenType;
  CHECK(lex.next().type == T::LBrace);
  CHECK(lex.next().type == T::String);
  CHECK(lex.next().type == T::Colon);
  CHECK(lex.next().type == T::Number);
  CHECK(lex.next().type == T::Comma);
  CHECK(lex.next().type == T::String);
  CHECK(lex.next().type == T::Colon);
  CHECK(lex.next().type == T::LBracket);
  CHECK(lex.next().type == T::True);
  CHECK(lex.next().type == T::Comma);
  CHECK(lex.next().type == T::False);
  CHECK(lex.next().type == T::Comma);
  CHECK(lex.next().type == T::Null);
  CHECK(lex.next().type == T::RBracket);
  CHECK(lex.next().type == T::RBrace);
  CHECK(lex.next().type == T::End);
}

void test_lexer_strings() {
  jotson::Lexer lex("\"a\\nb\\\"c\\\\d\\u4F60\\u597D\\/\\uD83D\\uDE00\"");
  auto t = lex.next();
  CHECK(t.type == jotson::TokenType::String);
  CHECK(t.text == "a\nb\"c\\d你好/😀");
}

void test_lexer_numbers() {
  jotson::Lexer lex("0 -1 1.5 1e3 -2.5E-2");
  CHECK(lex.next().number == 0.0);
  CHECK(lex.next().number == -1.0);
  CHECK(lex.next().number == 1.5);
  CHECK(lex.next().number == 1000.0);
  CHECK(lex.next().number == -0.025);
  CHECK(lex.next().type == jotson::TokenType::End);
}

void test_lexer_errors() {
  check_json_error([] { jotson::Lexer l("01"); l.next(); }, 1, 1);
  check_json_error([] { jotson::Lexer l("1."); l.next(); }, 1, 1);
  check_json_error([] { jotson::Lexer l("tru"); l.next(); }, 1, 1);
  check_json_error([] { jotson::Lexer l("\"\\uD800\""); l.next(); }, 1, 2);
  check_json_error([] { jotson::Lexer l("\"a\nb\""); l.next(); }, 1, 3);
  check_json_error([] { jotson::Lexer l("\"abc"); l.next(); }, 1, 1);
  check_json_error([] { jotson::Lexer l("1e400"); l.next(); }, 1, 1);
  check_json_error([] { jotson::Lexer l("\n\n  ?"); l.next(); }, 3, 3);
  check_json_error(
      [] {
        jotson::Lexer l("\"\xE4\xBD\xA0\" ?");
        l.next();
        l.next();
      },
      1, 7);
}

void test_parse_scalars() {
  CHECK(jotson::Parser("null").parse() == Json());
  CHECK(jotson::Parser("true").parse() == Json(true));
  CHECK(jotson::Parser("42").parse() == Json(42.0));
  CHECK(jotson::Parser("\"hi\"").parse() == Json("hi"));
}

void test_parse_containers() {
  auto j = jotson::Parser(R"({"a":1,"b":[true,null]})").parse();
  CHECK(j.find("a") != nullptr);
  CHECK(*j.find("a") == Json(1.0));
  CHECK(j.find("b")->at_index(0) != nullptr);
  CHECK(*j.find("b")->at_index(0) == Json(true));
  CHECK(*j.find("b")->at_index(1) == Json());
  CHECK(std::get<Json::Object>(jotson::Parser("{}").parse().value).empty());
  CHECK(std::get<Json::Array>(jotson::Parser("[]").parse().value).empty());
}

void test_parse_duplicate_keys() {
  auto j = jotson::Parser(R"({"a":1,"b":2,"a":3})").parse();
  const auto& obj = std::get<Json::Object>(j.value);
  CHECK(obj.size() == 2);
  CHECK(obj[0].first == "a");
  CHECK(obj[0].second == Json(3.0));
  CHECK(obj[1].first == "b");
  CHECK(obj[1].second == Json(2.0));
}

void test_parse_errors() {
  check_json_error([] { jotson::Parser("").parse(); }, 1, 1);
  check_json_error([] { jotson::Parser("   ").parse(); }, 1, 4);
  check_json_error([] { jotson::Parser("[1,]").parse(); }, 1, 4);
  check_json_error([] { jotson::Parser(R"({"a":})").parse(); }, 1, 6);
  check_json_error([] { jotson::Parser("1 2").parse(); }, 1, 3);
  check_json_error([] { jotson::Parser("[1").parse(); }, 1, 3);
  // 第 513 个容器所在位置报错。
  check_json_error(
      [] {
        std::string deep(513, '[');
        deep += std::string(513, ']');
        jotson::Parser(deep).parse();
      },
      1, 513);
  check_no_throw([] {
    std::string ok(512, '[');
    ok += std::string(512, ']');
    jotson::Parser(ok).parse();
  });
  // 深度按容器层数计：512 层容器内的标量仍属 512 层，应通过。
  check_no_throw([] {
    std::string ok(512, '[');
    ok += "0";
    ok += std::string(512, ']');
    jotson::Parser(ok).parse();
  });
  // 513 层容器内的标量超过上限，应报错。
  check_throws_json_error([] {
    std::string deep(513, '[');
    deep += "0";
    deep += std::string(513, ']');
    jotson::Parser(deep).parse();
  });
}

void test_print_scalars() {
  CHECK(jotson::print_compact(Json()) == "null");
  CHECK(jotson::print_compact(Json(true)) == "true");
  CHECK(jotson::print_compact(Json(1.0)) == "1");
  CHECK(jotson::print_compact(Json(1e-7)) == "1e-07");
  CHECK(jotson::print_compact(Json(1e20)) == "1e+20");
  CHECK(jotson::print_compact(Json("hi")) == "\"hi\"");
}

void test_print_escaping() {
  CHECK(jotson::print_compact(Json("a\nb\"c\\d")) == R"("a\nb\"c\\d")");
  CHECK(jotson::print_compact(Json(std::string(1, '\x01'))) == R"("\u0001")");
  CHECK(jotson::print_compact(Json("你好")) == "\"你好\"");
}

void test_print_containers() {
  auto j = jotson::Parser(R"({"a":1,"b":[true,null]})").parse();
  CHECK(jotson::print_compact(j) == R"({"a":1,"b":[true,null]})");
  CHECK(jotson::print_pretty(j) ==
        "{\n"
        "  \"a\": 1,\n"
        "  \"b\": [\n"
        "    true,\n"
        "    null\n"
        "  ]\n"
        "}");
  CHECK(jotson::print_compact(Json::Object{}) == "{}");
  CHECK(jotson::print_compact(Json::Array{}) == "[]");
  CHECK(jotson::print_pretty(Json::Object{}) == "{}");
  CHECK(jotson::print_pretty(Json::Array{}) == "[]");
}

void test_print_roundtrip() {
  auto j = jotson::Parser(R"({"n":1.5,"s":"a\nb","a":[1,2,{"x":null}]})").parse();
  CHECK(jotson::Parser(jotson::print_compact(j)).parse() == j);
  CHECK(jotson::Parser(jotson::print_pretty(j)).parse() == j);
}

void test_query() {
  auto root = jotson::Parser(R"({"users":[{"name":"a"},{"name":"b"}]})").parse();
  std::string err;
  const Json* r = jotson::query(root, ".users[1].name", err);
  CHECK(r != nullptr);
  CHECK(*r == Json("b"));
  CHECK(err.empty());

  CHECK(jotson::query(root, ".users[5]", err) == nullptr);
  CHECK(!err.empty());
  CHECK(jotson::query(root, ".missing", err) == nullptr);
  CHECK(jotson::query(root, ".users[0].name.x", err) == nullptr);
  CHECK(jotson::query(root, "", err) == nullptr);
  CHECK(jotson::query(root, ".", err) == nullptr);
}

int main() {
  test_value();
  test_lexer_punctuation();
  test_lexer_strings();
  test_lexer_numbers();
  test_lexer_errors();
  test_parse_scalars();
  test_parse_containers();
  test_parse_duplicate_keys();
  test_parse_errors();
  test_print_scalars();
  test_print_escaping();
  test_print_containers();
  test_print_roundtrip();
  test_query();
  if (g_failures != 0) {
    std::cerr << g_failures << " check(s) failed\n";
    return 1;
  }
  std::cout << "ALL TESTS PASSED\n";
  return 0;
}
