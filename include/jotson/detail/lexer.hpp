#pragma once

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <system_error>

#include "jotson/error.hpp"

namespace jotson {
namespace detail {

constexpr int kMaxDepth = 512;
constexpr std::uint64_t kMaxExactMantissa = 9007199254740992ULL;  // 2^53

inline bool is_digit(char c) { return c >= '0' && c <= '9'; }

inline bool is_alpha(char c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

struct WhitespaceTable {
  bool values[256] = {};
  constexpr WhitespaceTable() {
    values[static_cast<unsigned char>(' ')] = true;
    values[static_cast<unsigned char>('\t')] = true;
    values[static_cast<unsigned char>('\n')] = true;
    values[static_cast<unsigned char>('\r')] = true;
  }
};
inline constexpr WhitespaceTable kWhitespace{};

constexpr std::uint64_t kByteOnes = 0x0101010101010101ULL;
constexpr std::uint64_t kByteHigh = 0x8080808080808080ULL;

// 检测 8 字节字中是否存在零字节。可能误报但不会漏报，误报只退回标量扫描。
inline std::uint64_t has_zero_byte(std::uint64_t word) {
  return (word - kByteOnes) & ~word & kByteHigh;
}

// 判断 8 字节字中是否含有需要特殊处理的字符串字节。
inline bool has_string_special(std::uint64_t word) {
  const std::uint64_t quotes = has_zero_byte(word ^ 0x2222222222222222ULL);
  const std::uint64_t backslashes =
      has_zero_byte(word ^ 0x5C5C5C5C5C5C5C5CULL);
  // 高位字节（UTF-8 续字节）不会命中 < 0x20 的判断。
  const std::uint64_t controls =
      (word - 0x2020202020202020ULL) & ~word & kByteHigh;
  return (quotes | backslashes | controls) != 0;
}

// 把 Unicode 码点按 UTF-8 追加到字符串。
inline void append_utf8(std::string& out, std::uint32_t cp) {
  if (cp <= 0x7F) {
    out.push_back(static_cast<char>(cp));
  } else if (cp <= 0x7FF) {
    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp <= 0xFFFF) {
    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

enum class Literal { True, False, Null };

// JSON 词法扫描器：只负责 token 边界、校验和解码，不构建 DOM。
// 派生类通过 pos_/input_ 控制容器遍历。
class Lexer {
 public:
  explicit Lexer(std::string_view input) : input_(input) {}

  [[noreturn]] void fail(std::size_t offset, const char* message) const {
    const std::size_t stop = offset < input_.size() ? offset : input_.size();
    std::size_t line = 1;
    std::size_t column = 1;
    for (std::size_t i = 0; i < stop; ++i) {
      if (input_[i] == '\n') {
        ++line;
        column = 1;
      } else {
        ++column;
      }
    }
    throw JsonError(message, line, column);
  }

  void skip_whitespace() {
    const unsigned char* data =
        reinterpret_cast<const unsigned char*>(input_.data());
    const std::size_t size = input_.size();
    while (pos_ < size && kWhitespace.values[data[pos_]]) {
      ++pos_;
    }
  }

 protected:
  // 扫描字符串 token（pos_ 指向开引号）。
  // 无转义时返回指向输入的切片；有转义时解码到 scratch_ 并返回其切片。
  // 返回的 view 在下一次 token 扫描前有效。
  std::string_view parse_string() {
    const std::size_t start = pos_;
    ++pos_;
    const std::size_t content_start = pos_;
    const std::size_t size = input_.size();

    // 快路径：无转义/控制字符时直接返回输入切片，不拷贝。
    std::size_t i = pos_;
    while (i + 8 <= size) {
      std::uint64_t word = 0;
      std::memcpy(&word, input_.data() + i, sizeof(word));
      if (has_string_special(word)) {
        break;
      }
      i += 8;
    }
    while (i < size) {
      const char c = input_[i];
      if (c == '"' || c == '\\' ||
          static_cast<unsigned char>(c) < 0x20) {
        break;
      }
      ++i;
    }
    if (i < size && input_[i] == '"') {
      pos_ = i + 1;
      return input_.substr(content_start, i - content_start);
    }

    // 慢路径：存在转义、控制字符或未闭合。
    scratch_.clear();
    pos_ = content_start;
    while (pos_ < size) {
      const std::size_t run_start = pos_;
      std::size_t j = pos_;
      while (j < size) {
        const char c = input_[j];
        if (c == '"' || c == '\\' ||
            static_cast<unsigned char>(c) < 0x20) {
          break;
        }
        ++j;
      }
      if (j > run_start) {
        scratch_.append(input_.data() + run_start, j - run_start);
        pos_ = j;
      }
      if (pos_ >= size) {
        fail(start, "unterminated string");
      }

      const char c = input_[pos_];
      if (c == '"') {
        ++pos_;
        return std::string_view(scratch_);
      }
      if (c == '\\') {
        parse_escape(start);
        continue;
      }
      fail(pos_, "control character in string");
    }

    fail(start, "unterminated string");
  }

  double parse_number() {
    const std::size_t start = pos_;

    if (input_[pos_] == '-') {
      ++pos_;
    }
    if (pos_ >= input_.size()) {
      fail(start, "invalid number");
    }

    if (input_[pos_] == '0') {
      ++pos_;
      if (pos_ < input_.size() && is_digit(input_[pos_])) {
        fail(start, "invalid number");
      }
    } else if (input_[pos_] >= '1' && input_[pos_] <= '9') {
      while (pos_ < input_.size() && is_digit(input_[pos_])) {
        ++pos_;
      }
    } else {
      fail(start, "invalid number");
    }

    const std::size_t fraction_start = pos_;
    bool has_fraction = false;
    if (pos_ < input_.size() && input_[pos_] == '.') {
      has_fraction = true;
      ++pos_;
      if (pos_ >= input_.size() || !is_digit(input_[pos_])) {
        fail(start, "invalid number");
      }
      while (pos_ < input_.size() && is_digit(input_[pos_])) {
        ++pos_;
      }
    }

    bool has_exponent = false;
    if (pos_ < input_.size() &&
        (input_[pos_] == 'e' || input_[pos_] == 'E')) {
      has_exponent = true;
      ++pos_;
      if (pos_ < input_.size() &&
          (input_[pos_] == '+' || input_[pos_] == '-')) {
        ++pos_;
      }
      if (pos_ >= input_.size() || !is_digit(input_[pos_])) {
        fail(start, "invalid number");
      }
      while (pos_ < input_.size() && is_digit(input_[pos_])) {
        ++pos_;
      }
    }

    const bool negative = input_[start] == '-';
    const std::size_t length = pos_ - start;
    if (!has_fraction && !has_exponent) {
      const std::size_t digits = length - (negative ? 1 : 0);
      // 纯整数 ≤18 位：uint64 累加后转 double。
      if (digits <= 18) {
        std::uint64_t magnitude = 0;
        for (std::size_t i = negative ? 1 : 0; i < length; ++i) {
          magnitude =
              magnitude * 10 +
              static_cast<std::uint64_t>(input_[start + i] - '0');
        }
        double value = static_cast<double>(magnitude);
        return negative ? -value : value;
      }
    }

    // 无指数、尾数可精确表示、小数位 ≤22 时：mantissa / 10^scale 正确舍入。
    if (!has_exponent) {
      const std::size_t fraction_digits =
          pos_ - fraction_start - (has_fraction ? 1 : 0);
      if (fraction_digits <= 22) {
        std::uint64_t mantissa = 0;
        bool exact = true;
        for (std::size_t i = negative ? 1 : 0; i < length; ++i) {
          const char digit = input_[start + i];
          if (digit == '.') {
            continue;
          }
          if (mantissa > kMaxExactMantissa / 10) {
            exact = false;
            break;
          }
          mantissa = mantissa * 10 + static_cast<std::uint64_t>(digit - '0');
          if (mantissa > kMaxExactMantissa) {
            exact = false;
            break;
          }
        }
        if (exact) {
          static constexpr double kPow10[] = {
              1e0,  1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,
              1e8,  1e9,  1e10, 1e11, 1e12, 1e13, 1e14, 1e15,
              1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};
          double value =
              static_cast<double>(mantissa) / kPow10[fraction_digits];
          return negative ? -value : value;
        }
      }
    }

    double value = 0;
    const auto result =
        std::from_chars(input_.data() + start, input_.data() + pos_, value);
    if (result.ec == std::errc::result_out_of_range) {
      fail(start, "number out of range");
    }
    if (result.ec != std::errc() || result.ptr != input_.data() + pos_) {
      fail(start, "invalid number");
    }
    return value;
  }

  Literal parse_literal() {
    const std::size_t start = pos_;
    const std::size_t size = input_.size();

    auto matches = [&](const char* word, std::size_t length) {
      return pos_ + length <= size &&
             std::memcmp(input_.data() + pos_, word, length) == 0 &&
             (pos_ + length == size || !is_alpha(input_[pos_ + length]));
    };

    const char c = input_[pos_];
    if (c == 't' && matches("true", 4)) {
      pos_ += 4;
      return Literal::True;
    }
    if (c == 'f' && matches("false", 5)) {
      pos_ += 5;
      return Literal::False;
    }
    if (c == 'n' && matches("null", 4)) {
      pos_ += 4;
      return Literal::Null;
    }
    fail(start, "invalid literal");
  }

  std::string_view input_;
  std::size_t pos_ = 0;
  std::string scratch_;

 private:
  void parse_escape(std::size_t string_start) {
    const std::size_t escape_offset = pos_;
    ++pos_;
    if (pos_ >= input_.size()) {
      fail(string_start, "unterminated string");
    }

    switch (input_[pos_]) {
      case '"':
        scratch_.push_back('"');
        ++pos_;
        return;
      case '\\':
        scratch_.push_back('\\');
        ++pos_;
        return;
      case '/':
        scratch_.push_back('/');
        ++pos_;
        return;
      case 'b':
        scratch_.push_back('\b');
        ++pos_;
        return;
      case 'f':
        scratch_.push_back('\f');
        ++pos_;
        return;
      case 'n':
        scratch_.push_back('\n');
        ++pos_;
        return;
      case 'r':
        scratch_.push_back('\r');
        ++pos_;
        return;
      case 't':
        scratch_.push_back('\t');
        ++pos_;
        return;
      case 'u': {
        ++pos_;
        std::uint32_t cp =
            read_hex4(escape_offset, "invalid unicode escape");

        // 高代理项必须紧跟一个低代理项，组成代理对。
        if (cp >= 0xD800 && cp <= 0xDBFF) {
          if (pos_ >= input_.size() || input_[pos_] != '\\') {
            fail(escape_offset, "lone surrogate");
          }
          ++pos_;
          if (pos_ >= input_.size() || input_[pos_] != 'u') {
            fail(escape_offset, "lone surrogate");
          }
          ++pos_;
          const std::uint32_t low = read_hex4(escape_offset, "lone surrogate");
          if (low < 0xDC00 || low > 0xDFFF) {
            fail(escape_offset, "lone surrogate");
          }
          cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
        } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
          fail(escape_offset, "lone surrogate");
        }

        append_utf8(scratch_, cp);
        return;
      }
      default:
        fail(escape_offset, "invalid escape");
    }
  }

  std::uint32_t read_hex4(std::size_t escape_offset, const char* message) {
    std::uint32_t value = 0;
    for (int i = 0; i < 4; ++i) {
      if (pos_ >= input_.size()) {
        fail(escape_offset, message);
      }
      const char c = input_[pos_];
      std::uint32_t digit = 0;
      if (c >= '0' && c <= '9') {
        digit = static_cast<std::uint32_t>(c - '0');
      } else if (c >= 'a' && c <= 'f') {
        digit = static_cast<std::uint32_t>(c - 'a' + 10);
      } else if (c >= 'A' && c <= 'F') {
        digit = static_cast<std::uint32_t>(c - 'A' + 10);
      } else {
        fail(escape_offset, message);
      }
      value = value * 16 + digit;
      ++pos_;
    }
    return value;
  }
};

}  // namespace detail
}  // namespace jotson
