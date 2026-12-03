#include "jotson/detail/query_fast.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

#if defined(_MSC_VER)
#include <intrin.h>
#endif
#include <string_view>
#include <vector>

#include "jotson/detail/structural_index.hpp"

namespace jotson {
namespace detail {
namespace {

struct FastFail {};

// 返回最低置位下标；word 必须非零。
inline unsigned ctz64(std::uint64_t word) {
#if defined(_MSC_VER)
  unsigned long index = 0;
#if defined(_M_X64) || defined(_M_ARM64)
  _BitScanForward64(&index, word);
  return static_cast<unsigned>(index);
#else
  unsigned long low = 0;
  if (_BitScanForward(&low, static_cast<unsigned long>(word & 0xFFFFFFFFULL))) {
    return static_cast<unsigned>(low);
  }
  _BitScanForward(&low, static_cast<unsigned long>(word >> 32));
  return static_cast<unsigned>(low) + 32;
#endif
#else
  return static_cast<unsigned>(__builtin_ctzll(word));
#endif
}

class BitCursor {
 public:
  BitCursor(const std::vector<std::uint64_t>& bits, std::size_t size)
      : bits_(bits), size_(size) {}

  static constexpr std::size_t npos = static_cast<std::size_t>(-1);

  // 缓存当前 64 位块，连续调用只做移位和 ctz。
  // 不消费返回的事件，调用方仍可用同一位置重复查询。
  std::size_t next(std::size_t pos) {
    if (pos >= size_) {
      return npos;
    }
    if (!loaded_ || pos < base_ || pos - base_ >= 64) {
      block_ = pos >> 6;
      if (block_ >= bits_.size()) {
        return npos;
      }
      base_ = block_ * 64;
      word_ = bits_[block_];
      loaded_ = true;
    }
    std::uint64_t word = word_ & (~0ULL << (pos - base_));
    while (word == 0) {
      ++block_;
      if (block_ >= bits_.size()) {
        loaded_ = false;
        return npos;
      }
      base_ = block_ * 64;
      word_ = bits_[block_];
      word = word_;
    }
    return base_ + ctz64(word);
  }

 private:
  const std::vector<std::uint64_t>& bits_;
  std::size_t size_;
  std::size_t block_ = 0;
  std::size_t base_ = 0;
  std::uint64_t word_ = 0;
  bool loaded_ = false;
};

// 只沿路径遍历、不校验未命中部分的扫描器。
// 命中值最终交给 parse_region 解析，因此返回的 Document 本身是合法的。
class LazyFastScanner {
 public:
  LazyFastScanner(std::string_view input, const StructuralIndex& index)
      : input_(input),
        events_(index.events, input.size()),
        containers_(index.containers, input.size()) {}

  bool run(const std::vector<PathSegment>& segments, std::string_view path_error,
           FastQueryOutcome& outcome) {
    Resolution result;
    try {
      resolve_value(0, segments, result);
    } catch (const FastFail&) {
      return false;
    }
    outcome.handled = true;
    outcome.found = result.found;
    outcome.begin = result.begin;
    outcome.error = result.found ? std::string() : std::move(result.error);
    if (!result.found && outcome.error.empty()) {
      outcome.error = std::string(path_error);
    }
    return true;
  }

 private:
  struct Resolution {
    bool found = false;
    bool done = false;
    std::size_t begin = 0;
    std::string error;
  };

  std::string_view input_;
  BitCursor events_;
  BitCursor containers_;
  std::size_t pos_ = 0;

  [[noreturn]] static void fail() { throw FastFail{}; }

  void skip_whitespace() {
    while (pos_ < input_.size()) {
      const char c = input_[pos_];
      if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
        break;
      }
      ++pos_;
    }
  }

  void skip_string() {
    if (pos_ >= input_.size() || input_[pos_] != '"') {
      fail();
    }
    const std::size_t close = events_.next(pos_ + 1);
    if (close == BitCursor::npos || input_[close] != '"') {
      fail();
    }
    pos_ = close + 1;
  }

  // 跳过字符串或标量；容器按结构位图做括号配平，不进入字符串。
  void skip_value() {
    skip_whitespace();
    if (pos_ >= input_.size()) {
      fail();
    }
    const char c = input_[pos_];
    if (c == '"') {
      skip_string();
      return;
    }
    if (c == '{' || c == '[') {
      skip_container();
      return;
    }
    const std::size_t next = events_.next(pos_);
    pos_ = next == BitCursor::npos ? input_.size() : next;
  }

  void skip_container() {
    int depth = 1;
    ++pos_;
    while (true) {
      // 只遍历容器字符，逗号和冒号不参与配平。
      const std::size_t event = containers_.next(pos_);
      if (event == BitCursor::npos) {
        fail();
      }
      const char c = input_[event];
      if (c == '{' || c == '[') {
        ++depth;
      } else if (c == '}' || c == ']') {
        if (--depth == 0) {
          pos_ = event + 1;
          return;
        }
      }
      pos_ = event + 1;
    }
  }

  void resolve_value(std::size_t seg_index,
                     const std::vector<PathSegment>& segments,
                     Resolution& result) {
    skip_whitespace();
    if (pos_ >= input_.size()) {
      fail();
    }

    if (seg_index == segments.size()) {
      result.begin = pos_;
      result.found = true;
      result.done = true;
      result.error.clear();
      return;
    }

    const PathSegment& segment = segments[seg_index];
    const char c = input_[pos_];
    if (segment.is_index) {
      if (c != '[') {
        result.found = false;
        result.error = "数组下标越界";
        return;
      }
      resolve_array(seg_index, segments, result);
      return;
    }

    if (c != '{') {
      result.found = false;
      result.error = "找不到键: " + std::string(segment.key);
      return;
    }
    resolve_object(seg_index, segments, result);
  }

  void resolve_object(std::size_t seg_index,
                      const std::vector<PathSegment>& segments,
                      Resolution& result) {
    const std::string_view key = segments[seg_index].key;
    ++pos_;  // '{'
    skip_whitespace();
    if (pos_ < input_.size() && input_[pos_] == '}') {
      ++pos_;
      result.found = false;
      result.error = "找不到键: " + std::string(key);
      return;
    }

    bool matched = false;
    while (true) {
      skip_whitespace();
      if (pos_ >= input_.size() || input_[pos_] != '"') {
        fail();
      }
      const std::size_t key_begin = pos_ + 1;
      skip_string();
      const std::size_t key_end = pos_ - 1;
      if (std::memchr(input_.data() + key_begin, '\\',
                      key_end - key_begin) != nullptr) {
        // 转义键需要解码后比较，交给标量路径。
        fail();
      }
      const std::string_view actual(input_.data() + key_begin,
                                    key_end - key_begin);

      skip_whitespace();
      if (events_.next(pos_) != pos_ || pos_ >= input_.size() ||
          input_[pos_] != ':') {
        fail();
      }
      ++pos_;

      if (actual == key) {
        if (matched) {
          // 重复键的覆盖语义交给标量路径。
          fail();
        }
        matched = true;
        resolve_value(seg_index + 1, segments, result);
        if (result.done) {
          return;
        }
      } else {
        skip_value();
      }

      skip_whitespace();
      if (events_.next(pos_) != pos_ || pos_ >= input_.size()) {
        fail();
      }
      const char separator = input_[pos_];
      if (separator == ',') {
        ++pos_;
        continue;
      }
      if (separator == '}') {
        ++pos_;
        break;
      }
      fail();
    }

    if (!matched) {
      result.found = false;
      result.error = "找不到键: " + std::string(key);
    }
  }

  void resolve_array(std::size_t seg_index,
                     const std::vector<PathSegment>& segments,
                     Resolution& result) {
    const std::size_t target = segments[seg_index].index;
    ++pos_;  // '['
    skip_whitespace();
    if (pos_ < input_.size() && input_[pos_] == ']') {
      ++pos_;
      result.found = false;
      result.error = "数组下标越界";
      return;
    }

    std::size_t index = 0;
    while (true) {
      if (index == target) {
        // 命中后立即返回，不扫描数组剩余元素。
        resolve_value(seg_index + 1, segments, result);
        result.done = true;
        return;
      }
      skip_value();
      ++index;

      skip_whitespace();
      if (events_.next(pos_) != pos_ || pos_ >= input_.size()) {
        fail();
      }
      const char separator = input_[pos_];
      if (separator == ',') {
        ++pos_;
        continue;
      }
      if (separator == ']') {
        // 目标下标越界，数组已扫完。
        ++pos_;
        result.found = false;
        result.error = "数组下标越界";
        return;
      }
      fail();
    }
  }
};

}  // namespace

FastQueryOutcome try_query_on_demand_fast(
    std::string_view input, const std::vector<PathSegment>& segments,
    bool path_valid, std::string_view path_error) {
  FastQueryOutcome outcome;
  if (!path_valid) {
    // 路径本身非法时不需要读输入，直接返回路径错误。
    outcome.handled = true;
    outcome.found = false;
    outcome.error = std::string(path_error);
    return outcome;
  }

  StructuralIndex index;
  if (!build_structural_index(input, index)) {
    return outcome;
  }

  LazyFastScanner scanner(input, index);
  if (!scanner.run(segments, path_error, outcome)) {
    return FastQueryOutcome{};
  }
  return outcome;
}

}  // namespace detail
}  // namespace jotson
