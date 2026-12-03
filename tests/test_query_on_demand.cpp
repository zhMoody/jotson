// on-demand 查询与完整 DOM 查询的对照测试。
// 完整解析路径（jotson::parse + jotson::query）作为独立 oracle：
// 同一文档、同一路径下，两者的成功结果、失败原因和错误位置必须一致。
#include <cstddef>
#include <iostream>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "jotson/detail/path.hpp"
#include "jotson/detail/query_fast.hpp"
#include "jotson/detail/structural_index.hpp"
#include "jotson/error.hpp"
#include "jotson/parser.hpp"
#include "jotson/printer.hpp"
#include "jotson/query.hpp"
#include "jotson/value.hpp"
#include "test_support.hpp"

using jotson::Document;
using jotson::Node;

namespace {

struct CaseWithPath {
  const char* input;
  const char* path;
};

struct QueryOutcome {
  bool threw = false;
  std::string message;
  std::size_t line = 0;
  std::size_t column = 0;
  bool found = false;
  std::string error;
  std::string compact;
};

QueryOutcome run_full(const Document& document, std::string_view path) {
  QueryOutcome outcome;
  const Node* node = jotson::query(document, path, outcome.error);
  if (node == nullptr) {
    return outcome;
  }
  outcome.found = true;
  outcome.compact = jotson::print_compact(*node);
  return outcome;
}

QueryOutcome run_full(std::string_view input, std::string_view path) {
  QueryOutcome outcome;
  try {
    const Document document = jotson::parse(input);
    return run_full(document, path);
  } catch (const jotson::JsonError& error) {
    outcome.threw = true;
    outcome.message = error.what();
    outcome.line = error.line;
    outcome.column = error.column;
    return outcome;
  }
}

QueryOutcome run_lazy(std::string_view input, std::string_view path) {
  QueryOutcome outcome;
  try {
    const Document selected =
        jotson::query_on_demand(input, path, outcome.error);
    if (!outcome.error.empty()) {
      return outcome;
    }
    outcome.found = true;
    outcome.compact = jotson::print_compact(selected.root());
  } catch (const jotson::JsonError& error) {
    outcome.threw = true;
    outcome.message = error.what();
    outcome.line = error.line;
    outcome.column = error.column;
  }
  return outcome;
}

bool same_outcome(const QueryOutcome& expected, const QueryOutcome& actual,
                  bool compare_error_text) {
  if (expected.threw != actual.threw) {
    return false;
  }
  if (expected.threw) {
    return expected.message == actual.message &&
           expected.line == actual.line &&
           expected.column == actual.column;
  }
  if (expected.found != actual.found) {
    return false;
  }
  if (!expected.found) {
    if (!compare_error_text) {
      return true;
    }
    return expected.error == actual.error;
  }
  return expected.compact == actual.compact;
}

void report_mismatch(std::string_view input, std::string_view path,
                     const QueryOutcome& expected,
                     const QueryOutcome& actual) {
  std::cerr << "on-demand 与完整查询结果不一致\n"
            << "  input:    " << input << "\n"
            << "  path:     " << path << "\n";
  auto dump = [](const char* label, const QueryOutcome& outcome) {
    std::cerr << "  " << label << ": threw=" << outcome.threw;
    if (outcome.threw) {
      std::cerr << " " << outcome.line << ":" << outcome.column << " "
                << outcome.message;
    } else {
      std::cerr << " found=" << outcome.found << " error=\"" << outcome.error
                << "\" value=" << outcome.compact;
    }
    std::cerr << "\n";
  };
  dump("full", expected);
  dump("lazy", actual);
}

void check_parity(std::string_view input, std::string_view path,
                  bool compare_error_text = true) {
  const QueryOutcome expected = run_full(input, path);
  const QueryOutcome actual = run_lazy(input, path);
  if (!same_outcome(expected, actual, compare_error_text)) {
    report_mismatch(input, path, expected, actual);
    ++g_failures;
  }
}

void check_parity(const Document& document, std::string_view input,
                  std::string_view path) {
  const QueryOutcome expected = run_full(document, path);
  const QueryOutcome actual = run_lazy(input, path);
  if (!same_outcome(expected, actual, true)) {
    report_mismatch(input, path, expected, actual);
    ++g_failures;
  }
}

void test_basic_paths() {
  const CaseWithPath cases[] = {
      {R"({"users":[{"name":"a"},{"name":"b"}]})", ".users"},
      {R"({"users":[{"name":"a"},{"name":"b"}]})", ".users[0]"},
      {R"({"users":[{"name":"a"},{"name":"b"}]})", ".users[1].name"},
      {R"({"users":[{"name":"a"},{"name":"b"}]})", ".users[2]"},
      {R"({"users":[{"name":"a"},{"name":"b"}]})", ".users[0].name.x"},
      {R"({"users":[{"name":"a"},{"name":"b"}]})", ".users[0][0]"},
      {R"({"users":[{"name":"a"},{"name":"b"}]})", ".missing"},
      {R"({"users":[{"name":"a"},{"name":"b"}]})", "[0]"},
      {R"({"users":[{"name":"a"},{"name":"b"}]})", "."},
      {R"({"users":[{"name":"a"},{"name":"b"}]})", ""},
      {R"({"users":[{"name":"a"},{"name":"b"}]})", "users"},
      {R"({"users":[{"name":"a"},{"name":"b"}]})", ".users[x]"},
      {R"({"users":[{"name":"a"},{"name":"b"}]})", ".users[]"},
      {R"({"users":[{"name":"a"},{"name":"b"}]})", ".users["},
      {R"({"users":[{"name":"a"},{"name":"b"}]})",
       ".users[999999999999999999999999]"},
      {R"({"users":[{"name":"a"},{"name":"b"}]})", ".users[0]x"},
      {R"({})", ".a"},
      {R"({})", "[0]"},
      {R"([])", "[0]"},
      {R"([])", ".a"},
      {R"(1)", ".a"},
      {R"(1)", "[0]"},
      {R"("text")", ".a"},
      {R"(true)", ".a"},
      {R"({"a":null})", ".a"},
      {R"({"a":false})", ".a"},
      {R"({"a":0})", ".a"},
      {R"({"a":-0.0})", ".a"},
      {R"({"a":1e400})", ".a"},
      {R"(  { "a" : [ 1 , { "b" : "x" } ] }  )", ".a[1].b"},
      {R"(  { "a" : [ 1 , { "b" : "x" } ] }  )", ".a[1].missing"},
      {R"({"a":"x\n你好😀"})", ".a"},
      {R"({"a":{"b":{"c":[0,{"d":"e"}]}}})", ".a.b.c[1].d"},
  };

  for (const CaseWithPath& item : cases) {
    check_parity(item.input, item.path);
  }
}

void test_duplicate_keys() {
  const CaseWithPath cases[] = {
      // 完整 DOM 中重复键保留首次位置、使用最后一次的值。
      {R"({"a":1,"a":2})", ".a"},
      {R"({"a":1,"a":{"b":2}})", ".a"},
      {R"({"a":1,"a":{"b":2}})", ".a.b"},
      {R"({"a":{"b":1},"a":2})", ".a"},
      {R"({"a":{"b":1},"a":2})", ".a.b"},
      {R"({"a":1,"b":2,"a":3,"b":4})", ".a"},
      {R"({"a":1,"b":2,"a":3,"b":4})", ".b"},
      {R"({"outer":{"x":1,"x":{"y":2}},"outer":{"z":3}})", ".outer.x.y"},
      {R"({"outer":{"x":1,"x":{"y":2}},"outer":{"z":3}})", ".outer.x"},
      {R"({"outer":{"x":1,"x":{"y":2}},"outer":{"x":{"y":9}}})", ".outer.x.y"},
  };
  for (const auto& item : cases) {
    check_parity(item.input, item.path);
  }
}

void test_escaped_keys() {
  // 键在完整 DOM 中会被解码；on-demand 扫描必须按解码后的键比较。
  const CaseWithPath cases[] = {
      {R"({"abc":1})", ".abc"},
      {R"({"abc":1})", ".abc"},
      {R"({"你好":2})", ".你好"},
      {R"({"a\tb":3})", ".a\tb"},
      {R"({"a\"b":4})", ".a\"b"},
      {R"({"a\\b":5})", ".a\\b"},
      {R"({"a":1,"a":2})", ".a"},
      {R"({"😀":6})", ".😀"},
      {R"({"\uD800":6})", ".x"},
      {R"({"abc":{"d":7}})", ".abc.d"},
  };
  for (const auto& item : cases) {
    check_parity(item.input, item.path);
  }
}

void test_path_error_precedence() {
  // 同时存在路径语法错误和找不到键时，两种实现的文案可能不同；
  // 这里只要求都失败，JSON 语法错误仍需完全一致（由错误语料测试覆盖）。
  const char* paths[] = {".missing[x]", ".users[0].name[", ".users[]"};
  const char* input = R"({"users":[{"name":"a"}]})";
  for (const char* path : paths) {
    const QueryOutcome expected = run_full(input, path);
    const QueryOutcome actual = run_lazy(input, path);
    CHECK(!expected.threw);
    CHECK(!actual.threw);
    CHECK(!expected.found);
    CHECK(!actual.found);
    CHECK(!expected.error.empty());
    CHECK(!actual.error.empty());
  }
}

void test_whole_document_validation() {
  // 命中路径之后/之前的语法错误都必须被发现，且位置与完整解析一致。
  const std::string inputs[] = {
      R"({"a":1,"b":})",
      R"({"a":1,"b":[2,]})",
      R"({"a":1} trailing)",
      R"({"a":1}{"b":2})",
      R"({"a":1,"b":"unterminated})",
      R"({"a":1,"b":01})",
      R"({"a":1,"b":1e400})",
      R"({"a":1,"b":tru})",
      R"({"a":1,"b":"\uD800"})",
      R"({"a":1,"b":"a
b"})",
      R"({"a":1,"b":[[[)",
      R"({"a":1,"b":{}} )",
      R"()",
      R"(   )",
      R"(?)",
  };
  const char* paths[] = {".a", ".b", ".b[0]", ""};

  for (const std::string& input : inputs) {
    for (const char* path : paths) {
      check_parity(input, path);
    }
  }
}

void test_depth_limit() {
  std::string ok_depth;
  ok_depth.reserve(1100);
  ok_depth.append(512, '[');
  ok_depth += '0';
  ok_depth.append(512, ']');

  std::string too_deep = ok_depth;
  too_deep.insert(512, 1, '[');
  too_deep.insert(1025, 1, ']');

  std::string deep_path;
  for (int i = 0; i < 512; ++i) {
    deep_path += "[0]";
  }

  check_parity(ok_depth, deep_path);
  check_parity(ok_depth, deep_path + "[0]");
  check_parity(too_deep, "");
  check_parity(too_deep, deep_path);
  check_parity(too_deep, ".a");
}

std::string quoted(std::string_view raw) {
  return jotson::print_compact(Node::make_string(raw));
}

std::string random_scalar(std::mt19937& rng) {
  const std::string strings[] = {"",      "a",       "hello world",
                                 "a\nb",  "q\"q",    "back\\slash",
                                 "你好",  "tab\tx",  "ctrl\x01"};
  switch (rng() % 5) {
    case 0:
      return "null";
    case 1:
      return (rng() & 1U) != 0 ? "true" : "false";
    case 2:
      return std::to_string(static_cast<long long>(rng() % 2000001) - 1000000);
    case 3: {
      const double value =
          static_cast<double>(static_cast<long long>(rng() % 200001) - 100000) /
          1000.0;
      return jotson::print_compact(Node::make_number(value));
    }
    default:
      return quoted(strings[rng() % (sizeof(strings) / sizeof(strings[0]))]);
  }
}

void generate_value(std::mt19937& rng, int depth, std::string& out,
                    const std::string& path, std::vector<std::string>& paths) {
  if (depth >= 3 || (rng() % 4) == 0) {
    out += random_scalar(rng);
    return;
  }

  const int count = static_cast<int>(rng() % 4);
  if ((rng() & 1U) != 0) {
    out += '[';
    for (int i = 0; i < count; ++i) {
      if (i != 0) {
        out += ',';
      }
      const std::string child_path =
          path + "[" + std::to_string(static_cast<long long>(i)) + "]";
      paths.push_back(child_path);
      generate_value(rng, depth + 1, out, child_path, paths);
    }
    out += ']';
    return;
  }

  static const char* const keys[] = {"a", "b", "c", "key", "space key", "你好"};
  out += '{';
  for (int i = 0; i < count; ++i) {
    if (i != 0) {
      out += ',';
    }
    const std::string key = keys[i];
    out += quoted(key);
    out += ':';
    const std::string child_path = path + "." + key;
    paths.push_back(child_path);
    generate_value(rng, depth + 1, out, child_path, paths);
  }
  out += '}';
}

void test_randomized_differential() {
  std::mt19937 rng(20261203);
  for (int round = 0; round < 100; ++round) {
    std::string input;
    std::vector<std::string> paths;
    generate_value(rng, 0, input, "", paths);

    const Document document = jotson::parse(input);
    for (const std::string& path : paths) {
      check_parity(document, input, path);
    }

    // 每条路径再派生一个必然失败的查询，覆盖中途类型不匹配。
    for (std::size_t i = 0; i < paths.size() && i < 8; ++i) {
      check_parity(document, input, paths[i] + ".missing");
      check_parity(document, input, paths[i] + "[7]");
    }
  }
}

void test_mutated_inputs_error_parity() {
  const std::string bases[] = {
      R"({"a":[1,2,{"b":"x\n y"}],"c":true})",
      R"([{"name":"a"},{"name":"b"},null,1.5e3])",
      R"({"items":[{"id":1,"tags":["x","y"]},{"id":2,"tags":[]}]})",
  };
  const char replacements[] = {'x', ',', ':', '"', '\\', '}', ']', '[',
                               '{', ' ', '0', 'e', '\n'};
  const char* paths[] = {".a", ".items[1].id", "", "[1].name"};

  for (const std::string& base : bases) {
    for (std::size_t i = 0; i < base.size(); ++i) {
      for (char replacement : replacements) {
        if (base[i] == replacement) {
          continue;
        }
        std::string mutated = base;
        mutated[i] = replacement;
        for (const char* path : paths) {
          check_parity(mutated, path);
        }
      }
    }

    // 删除与插入各覆盖一部分位置，改变 token 边界。
    for (std::size_t i = 0; i < base.size(); ++i) {
      std::string erased = base;
      erased.erase(i, 1);
      check_parity(erased, ".a");
      check_parity(erased, "[0]");

      std::string inserted = base;
      inserted.insert(i, 1, '"');
      check_parity(inserted, ".a");
      check_parity(inserted, "[0]");
    }
  }
}

void test_vector_overload_and_lifetime() {
  std::vector<char> input;
  const std::string text = R"({"a":"hello","b":"x\ny"})";
  input.assign(text.begin(), text.end());

  std::string error;
  Document selected = jotson::query_on_demand(std::move(input), ".a", error);
  CHECK(error.empty());
  CHECK(selected.root().is_string());
  CHECK(selected.root().as_string() == "hello");
  CHECK(in_source(selected.source(), selected.root().as_string()));

  std::vector<char> escaped_input(text.begin(), text.end());
  Document escaped =
      jotson::query_on_demand(std::move(escaped_input), ".b", error);
  CHECK(error.empty());
  CHECK(escaped.root().as_string() == "x\ny");
  CHECK(!in_source(escaped.source(), escaped.root().as_string()));
}

void test_selected_subtree_values() {
  const std::string input =
      R"({"n":1.5,"s":"a\nb","arr":[1,2,{"x":null}],"obj":{"k":[true,false]}})";
  const std::string result = [&] {
    std::string error;
    const Document selected = jotson::query_on_demand(input, ".obj", error);
    CHECK(error.empty());
    return jotson::print_compact(selected.root());
  }();
  CHECK(result == R"({"k":[true,false]})");

  const std::string array = [&] {
    std::string error;
    const Document selected = jotson::query_on_demand(input, ".arr", error);
    CHECK(error.empty());
    return jotson::print_compact(selected.root());
  }();
  CHECK(array == R"([1,2,{"x":null}])");

  std::string error;
  const Document null_value = jotson::query_on_demand(input, ".arr[2].x", error);
  CHECK(error.empty());
  CHECK(null_value.root().is_null());
}

std::string make_large_document() {
  std::string out = R"({"meta":{"rows":200},"orders":[)";
  for (int i = 0; i < 200; ++i) {
    if (i != 0) {
      out += ',';
    }
    out += R"({"orderNo":"SO)" + std::to_string(i) +
           R"(","status":")" + (i % 3 == 0 ? "refunded" : "paid") +
           R"(","buyer":{"name":"用户)" + std::to_string(i) +
           R"(","city":"城市)" + std::to_string(i % 7) +
           R"("},"items":[{"sku":"SKU-)" + std::to_string(i) +
           R"(","qty":)" + std::to_string(i % 5 + 1) +
           R"(}],"pricing":{"total":)" + std::to_string(i) + ".75" +
           R"(},"note":"line\nbreak你好","tags":["a","b","c"]})";
  }
  out += R"(],"a\tb":{"x":[1,2,{"y":"z"}]}})";
  return out;
}

QueryOutcome run_lazy_unchecked(std::string_view input, std::string_view path) {
  QueryOutcome outcome;
  try {
    jotson::QueryOptions options;
    options.validate = false;
    const Document selected =
        jotson::query_on_demand(input, path, outcome.error, options);
    if (!outcome.error.empty()) {
      return outcome;
    }
    outcome.found = true;
    outcome.compact = jotson::print_compact(selected.root());
  } catch (const jotson::JsonError& error) {
    outcome.threw = true;
    outcome.message = error.what();
    outcome.line = error.line;
    outcome.column = error.column;
  }
  return outcome;
}

void test_randomized_large_unchecked() {
  std::mt19937 rng(20261204);
  for (int round = 0; round < 12; ++round) {
    std::string input = "[";
    std::vector<std::string> paths;
    for (int i = 0; i < 80; ++i) {
      if (i != 0) {
        input += ',';
      }
      const std::string element_path = "[" + std::to_string(i) + "]";
      std::vector<std::string> children;
      generate_value(rng, 0, input, element_path, children);
      paths.insert(paths.end(), children.begin(), children.end());
    }
    input += ']';
    if (input.size() < 4096) {
      continue;
    }

    const Document document = jotson::parse(input);
    for (const std::string& path : paths) {
      const QueryOutcome expected = run_full(document, path);
      const QueryOutcome actual = run_lazy_unchecked(input, path);
      if (!same_outcome(expected, actual, true)) {
        report_mismatch(input, path, expected, actual);
        ++g_failures;
        return;
      }
    }
  }
}

void test_large_unchecked_differential() {
  const std::string input = make_large_document();
  CHECK(input.size() > 4096);
  const Document document = jotson::parse(input);

  const char* paths[] = {
      ".orders",
      ".orders[0]",
      ".orders[99]",
      ".orders[199]",
      ".orders[200]",
      ".orders[0].buyer",
      ".orders[0].buyer.city",
      ".orders[0].buyer.name",
      ".orders[0].buyer.name.x",
      ".orders[0].items[0]",
      ".orders[0].items[0].sku",
      ".orders[0].items[9]",
      ".orders[0].pricing.total",
      ".orders[0].tags[2]",
      ".orders[0].note",
      ".missing",
      ".orders[0].missing",
      ".orders[0].items[0].missing",
      ".orders[999999]",
      ".a	b.x[2].y",
  };
  for (const char* path : paths) {
    const QueryOutcome expected = run_full(document, path);
    const QueryOutcome actual = run_lazy_unchecked(input, path);
    if (!same_outcome(expected, actual, true)) {
      report_mismatch(input, path, expected, actual);
      ++g_failures;
    }
  }

  // 确认快路径确实被调用，而不是静默退回标量。
  if (jotson::detail::structural_index_simd_available()) {
    std::vector<jotson::detail::PathSegment> segments;
    std::string path_error;
    const bool valid =
        jotson::detail::parse_path(".orders[150]", segments, path_error);
    CHECK(valid);
    const jotson::detail::FastQueryOutcome fast =
        jotson::detail::try_query_on_demand_fast(input, segments, valid,
                                                 path_error);
    CHECK(fast.handled);
    CHECK(fast.found);
  }
}

}  // namespace

int main() {
  test_basic_paths();
  test_duplicate_keys();
  test_escaped_keys();
  test_path_error_precedence();
  test_whole_document_validation();
  test_depth_limit();
  test_randomized_differential();
  test_mutated_inputs_error_parity();
  test_vector_overload_and_lifetime();
  test_selected_subtree_values();
  test_randomized_large_unchecked();
  test_large_unchecked_differential();
  return finish_tests();
}
