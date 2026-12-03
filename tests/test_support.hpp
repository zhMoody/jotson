#pragma once

#include <cstdint>
#include <iostream>
#include <string_view>

// 所有测试共用的失败计数与断言宏。
inline int g_failures = 0;

// 判断 part 是否指向 source 内部，用于验证零拷贝字符串。
inline bool in_source(std::string_view source, std::string_view part) {
  if (part.empty()) {
    return true;
  }
  const auto source_begin =
      reinterpret_cast<std::uintptr_t>(source.data());
  const auto part_begin = reinterpret_cast<std::uintptr_t>(part.data());
  return part_begin >= source_begin &&
         part_begin + part.size() <= source_begin + source.size();
}

#define CHECK(cond)                                                        \
  do {                                                                     \
    if (!(cond)) {                                                         \
      std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond \
                << "\n";                                                   \
      ++g_failures;                                                        \
    }                                                                      \
  } while (0)

inline int finish_tests() {
  if (g_failures != 0) {
    std::cerr << g_failures << " check(s) failed\n";
    return 1;
  }
  std::cout << "ALL TESTS PASSED\n";
  return 0;
}
