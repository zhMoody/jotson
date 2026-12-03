#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "jotson/error.hpp"
#include "jotson/ndjson.hpp"
#include "jotson/ndjson_parallel.hpp"
#include "test_support.hpp"

namespace {

struct SumHandler {
  std::uint64_t numbers = 0;
  std::uint64_t strings = 0;
  std::uint64_t objects = 0;
  std::uint64_t keys = 0;
  std::uint64_t string_bytes = 0;
  std::uint64_t key_bytes = 0;
  double sum = 0.0;

  void on_null() {}
  void on_bool(bool) {}
  void on_number(double value) {
    ++numbers;
    sum += value;
  }
  void on_string(std::string_view value) {
    ++strings;
    string_bytes += value.size();
  }
  void on_object_begin() { ++objects; }
  void on_object_key(std::string_view key) {
    ++keys;
    key_bytes += key.size();
  }
  void on_object_end() {}
  void on_array_begin() {}
  void on_array_end() {}
};

SumHandler merge(const std::vector<SumHandler>& parts) {
  SumHandler total;
  for (const SumHandler& part : parts) {
    total.numbers += part.numbers;
    total.strings += part.strings;
    total.objects += part.objects;
    total.keys += part.keys;
    total.string_bytes += part.string_bytes;
    total.key_bytes += part.key_bytes;
    total.sum += part.sum;
  }
  return total;
}

bool same(const SumHandler& left, const SumHandler& right) {
  return left.numbers == right.numbers && left.strings == right.strings &&
         left.objects == right.objects && left.keys == right.keys &&
         left.string_bytes == right.string_bytes &&
         left.key_bytes == right.key_bytes && left.sum == right.sum;
}

std::string make_lines(std::size_t count) {
  std::string input;
  for (std::size_t i = 0; i < count; ++i) {
    input += "{\"i\":";
    input += std::to_string(i);
    input += ",\"s\":\"value-";
    input += std::to_string(i % 17);
    input += "\",\"a\":[";
    input += std::to_string(i);
    input += ',';
    input += std::to_string(i + 1);
    input += "]}\n";
  }
  return input;
}

struct CapturedError {
  bool thrown = false;
  std::size_t line = 0;
  std::size_t column = 0;
  std::string message;
};

template <typename Fn>
CapturedError capture_error(Fn&& fn) {
  CapturedError captured;
  try {
    fn();
  } catch (const jotson::JsonError& error) {
    captured.thrown = true;
    captured.line = error.line;
    captured.column = error.column;
    captured.message = error.what();
  }
  return captured;
}

void test_matches_single_thread() {
  const std::string input = make_lines(20000);

  SumHandler sequential;
  jotson::parse_ndjson(input, sequential);

  for (const std::size_t threads : {1U, 2U, 3U, 4U, 8U}) {
    std::vector<SumHandler> parts = jotson::parse_ndjson_parallel(
        input, threads, [] { return SumHandler{}; });
    CHECK(parts.size() == threads);
    CHECK(same(merge(parts), sequential));
  }
}

void test_boundaries_do_not_split_lines() {
  std::string input;
  for (int i = 0; i < 100; ++i) {
    input += "1\n";
  }
  input += "\"";
  input += std::string(100000, 'x');
  input += "\"\n";
  for (int i = 0; i < 100; ++i) {
    input += "2\n";
  }

  SumHandler sequential;
  jotson::parse_ndjson(input, sequential);

  std::vector<SumHandler> parts = jotson::parse_ndjson_parallel(
      input, 4, [] { return SumHandler{}; });
  CHECK(same(merge(parts), sequential));
  CHECK(sequential.numbers == 200);
  CHECK(sequential.strings == 1);
  CHECK(sequential.string_bytes == 100000);
}

void test_small_input_with_more_threads_than_lines() {
  const std::string input = "1\n2\n";
  SumHandler sequential;
  jotson::parse_ndjson(input, sequential);

  std::vector<SumHandler> parts = jotson::parse_ndjson_parallel(
      input, 8, [] { return SumHandler{}; });
  CHECK(parts.size() == 8);
  CHECK(same(merge(parts), sequential));
}

void test_blank_lines_and_crlf() {
  const std::string input = "1\r\n\r\n  \r\n2\r\n";
  SumHandler sequential;
  jotson::parse_ndjson(input, sequential);

  std::vector<SumHandler> parts = jotson::parse_ndjson_parallel(
      input, 3, [] { return SumHandler{}; });
  CHECK(same(merge(parts), sequential));
}

void test_earliest_error_wins() {
  std::string input;
  for (int i = 0; i < 10000; ++i) {
    if (i == 1 || i == 8999) {
      input += "]\n";
    } else {
      input += "1\n";
    }
  }

  const CapturedError error = capture_error([&] {
    jotson::parse_ndjson_parallel(input, 4, [] { return SumHandler{}; });
  });
  CHECK(error.thrown);
  CHECK(error.line == 2);
  CHECK(error.column == 1);
  CHECK(error.message == "unexpected token");
}

void test_vector_overload() {
  const std::string text = make_lines(100);
  const std::vector<char> input(text.begin(), text.end());

  SumHandler sequential;
  jotson::parse_ndjson(input, sequential);

  std::vector<SumHandler> parts = jotson::parse_ndjson_parallel(
      input, 3, [] { return SumHandler{}; });
  CHECK(same(merge(parts), sequential));
}

void test_factory_called_once_per_thread() {
  const std::string input = make_lines(100);
  int calls = 0;
  const std::vector<SumHandler> parts = jotson::parse_ndjson_parallel(
      input, 5, [&calls] {
        ++calls;
        return SumHandler{};
      });
  CHECK(parts.size() == 5);
  CHECK(calls == 5);
}

}  // namespace

int main() {
  test_matches_single_thread();
  test_boundaries_do_not_split_lines();
  test_small_input_with_more_threads_than_lines();
  test_blank_lines_and_crlf();
  test_earliest_error_wins();
  test_vector_overload();
  test_factory_called_once_per_thread();
  return finish_tests();
}
