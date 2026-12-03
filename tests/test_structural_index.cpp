// SIMD stage-1 结构索引与逐字节 oracle 的差分测试。
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <random>
#include <string>
#include <vector>

#include "jotson/detail/structural_index.hpp"
#include "test_support.hpp"

namespace {

struct Masks {
  std::vector<std::uint64_t> events;
  std::vector<std::uint64_t> containers;
};

Masks scalar_oracle(const std::string& input) {
  Masks masks;
  const std::size_t blocks = (input.size() + 63) / 64;
  masks.events.assign(blocks, 0);
  masks.containers.assign(blocks, 0);

  bool inside_string = false;
  bool next_escaped = false;
  for (std::size_t block = 0; block < blocks; ++block) {
    std::uint64_t quote = 0;
    std::uint64_t structural = 0;
    std::uint64_t containers = 0;
    std::uint64_t escaped = 0;
    const std::size_t begin = block * 64;
    const std::size_t end = begin + 64 < input.size() ? begin + 64 : input.size();
    for (std::size_t i = begin; i < end; ++i) {
      const std::uint64_t bit = 1ULL << (i - begin);
      const char c = input[i];
      if (next_escaped) {
        escaped |= bit;
      }
      if (c == '\\') {
        next_escaped = !next_escaped;
      } else {
        next_escaped = false;
      }
      if (c == '"') quote |= bit;
      if (c == '{' || c == '}' || c == '[' || c == ']' || c == ',' ||
          c == ':') {
        structural |= bit;
      }
      if (c == '{' || c == '}' || c == '[' || c == ']') {
        containers |= bit;
      }
    }

    const std::uint64_t real_quotes = quote & ~escaped;
    std::uint64_t in_string = 0;
    for (std::size_t i = begin; i < end; ++i) {
      const std::uint64_t bit = 1ULL << (i - begin);
      if ((real_quotes & bit) != 0) {
        inside_string = !inside_string;
        in_string |= bit;
      } else if (inside_string) {
        in_string |= bit;
      }
    }

    masks.events[block] =
        (structural & ~in_string) | real_quotes;
    masks.containers[block] = containers & ~in_string;
  }
  return masks;
}

bool same_masks(const Masks& expected, const jotson::detail::StructuralIndex& actual) {
  return expected.events == actual.events &&
         expected.containers == actual.containers;
}

void check_case(const std::string& input) {
  jotson::detail::StructuralIndex index;
  const bool built = jotson::detail::build_structural_index(input, index);
  CHECK(built);
  const Masks expected = scalar_oracle(input);
  if (!same_masks(expected, index)) {
    std::cerr << "mask mismatch for input of " << input.size() << " bytes\n";
    ++g_failures;
  }
}

std::string random_input(std::mt19937& rng, std::size_t length) {
  static const char alphabet[] =
      "\"\\{}[]:, \t\n\rabcxyz0123456789\x01\x1f\x7f\x80\xff";
  std::string out(length, '\0');
  for (char& c : out) {
    c = alphabet[rng() % (sizeof(alphabet) - 1)];
  }
  return out;
}

}  // namespace

int main() {
  if (!jotson::detail::structural_index_simd_available()) {
    return finish_tests();
  }

  // 覆盖 0..129 字节、块边界以及随机长度。
  for (std::size_t length = 0; length <= 129; ++length) {
    check_case(std::string(length, '"'));
    check_case(std::string(length, '\\'));
    check_case(std::string(length, 'a'));
  }

  std::mt19937 rng(20261203);
  for (int round = 0; round < 2000; ++round) {
    const std::size_t length = rng() % 300;
    check_case(random_input(rng, length));
  }

  // 转义引号跨 64 字节块。
  std::string crossing(70, 'a');
  crossing += "\\\"";
  crossing += std::string(70, 'b');
  check_case(crossing);

  // 连续反斜杠的奇偶性。
  for (int count = 0; count < 10; ++count) {
    check_case("\"" + std::string(static_cast<std::size_t>(count), '\\') +
               "\"x\"");
  }

  return finish_tests();
}
