#include "jotson/query.hpp"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "jotson/error.hpp"

namespace jotson {
namespace {

constexpr int kMaxDepth = 512;
constexpr std::uint64_t kMaxExactMantissa = 9007199254740992ULL;  // 2^53

bool is_digit(char c) { return c >= '0' && c <= '9'; }

bool is_alpha(char c) {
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
constexpr WhitespaceTable kWhitespace{};

constexpr std::uint64_t kByteOnes = 0x0101010101010101ULL;
constexpr std::uint64_t kByteHigh = 0x8080808080808080ULL;

std::uint64_t has_zero_byte(std::uint64_t word) {
  return (word - kByteOnes) & ~word & kByteHigh;
}

// 与 parser.cpp 相同：可能误报但不会漏报。
bool has_string_special(std::uint64_t word) {
  const std::uint64_t quotes = has_zero_byte(word ^ 0x2222222222222222ULL);
  const std::uint64_t backslashes =
      has_zero_byte(word ^ 0x5C5C5C5C5C5C5C5CULL);
  const std::uint64_t controls =
      (word - 0x2020202020202020ULL) & ~word & kByteHigh;
  return (quotes | backslashes | controls) != 0;
}

void append_utf8(std::string& out, std::uint32_t cp) {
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

struct Segment {
  bool is_index = false;
  std::string_view key;
  std::size_t index = 0;
};

// 与 query.cpp 相同的路径语法；错误消息保持一致。
bool parse_path(std::string_view path, std::vector<Segment>& segments,
                std::string& error) {
  segments.clear();
  error.clear();
  if (path.empty()) {
    error = "路径为空";
    return false;
  }
  if (path.front() != '.' && path.front() != '[') {
    error = "路径必须以 '.' 或 '[' 开头";
    return false;
  }

  std::size_t pos = 0;
  while (pos < path.size()) {
    if (path[pos] == '.') {
      ++pos;
      const std::size_t start = pos;
      while (pos < path.size() && path[pos] != '.' && path[pos] != '[') {
        ++pos;
      }
      if (start == pos) {
        error = "路径中出现空键名";
        return false;
      }
      segments.push_back({false, path.substr(start, pos - start), 0});
    } else if (path[pos] == '[') {
      ++pos;
      const std::size_t start = pos;
      while (pos < path.size() && path[pos] != ']') {
        if (!is_digit(path[pos])) {
          error = "数组下标必须是数字";
          return false;
        }
        ++pos;
      }
      if (pos >= path.size() || pos == start) {
        error = "数组下标格式错误";
        return false;
      }

      std::size_t index = 0;
      for (std::size_t i = start; i < pos; ++i) {
        const std::size_t digit = static_cast<std::size_t>(path[i] - '0');
        if (index > (std::numeric_limits<std::size_t>::max() - digit) / 10) {
          error = "数组下标溢出";
          return false;
        }
        index = index * 10 + digit;
      }
      ++pos;  // ']'
      segments.push_back({true, {}, index});
    } else {
      error = "路径中出现非法字符";
      return false;
    }
  }
  return true;
}

// 扫描并校验整份输入，只记录路径命中值的字节区间；不构建完整 DOM。
class LazyQueryScanner {
 public:
  LazyQueryScanner(std::string_view input, const std::vector<Segment>& segments,
                   bool path_valid, std::string path_error)
      : input_(input),
        segments_(segments),
        path_valid_(path_valid),
        path_error_(std::move(path_error)) {}

  // 语法错误抛 JsonError；路径未命中时返回 false 并写入 error。
  bool run(std::size_t& begin, std::size_t& end, std::string& error) {
    Resolution result;
    if (path_valid_) {
      resolve_value(0, 0, result);
    } else {
      skip_value(0);
    }

    skip_whitespace();
    if (pos_ < input_.size()) {
      fail(pos_, "extra content after JSON value");
    }

    if (!path_valid_) {
      error = path_error_;
      return false;
    }
    if (!result.found) {
      error = result.error;
      return false;
    }
    begin = result.begin;
    end = result.end;
    error.clear();
    return true;
  }

 private:
  struct Resolution {
    bool found = false;
    std::size_t begin = 0;
    std::size_t end = 0;
    std::string error;
  };

  std::string_view input_;
  const std::vector<Segment>& segments_;
  bool path_valid_;
  std::string path_error_;
  std::size_t pos_ = 0;
  std::string scratch_;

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

  // 沿路径下降；seg_index 指向下一个待匹配的段。
  // 同一键出现多次时，后面的值覆盖前面的结果，与完整 DOM 的折叠规则一致。
  void resolve_value(int depth, std::size_t seg_index, Resolution& result) {
    skip_whitespace();
    if (pos_ >= input_.size()) {
      fail(pos_, "unexpected token");
    }

    if (seg_index == segments_.size()) {
      const std::size_t begin = pos_;
      skip_value(depth);
      result.found = true;
      result.error.clear();
      result.begin = begin;
      result.end = pos_;
      return;
    }

    const Segment& segment = segments_[seg_index];
    const char c = input_[pos_];
    if (segment.is_index) {
      if (c != '[') {
        result.found = false;
        result.error = "数组下标越界";
        skip_value(depth);
        return;
      }
      if (depth >= kMaxDepth) {
        fail(pos_, "nesting too deep");
      }
      resolve_array(depth, seg_index, result);
      return;
    }

    if (c != '{') {
      result.found = false;
      result.error = "找不到键: " + std::string(segment.key);
      skip_value(depth);
      return;
    }
    if (depth >= kMaxDepth) {
      fail(pos_, "nesting too deep");
    }
    resolve_object(depth, seg_index, result);
  }

  void resolve_object(int depth, std::size_t seg_index, Resolution& result) {
    const std::string_view key = segments_[seg_index].key;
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
        fail(pos_, "expected object key");
      }
      const bool matches = scan_string(true) == key;

      skip_whitespace();
      if (pos_ >= input_.size() || input_[pos_] != ':') {
        fail(pos_, "expected ':' after object key");
      }
      ++pos_;

      if (matches) {
        matched = true;
        resolve_value(depth + 1, seg_index + 1, result);
      } else {
        skip_value(depth + 1);
      }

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
        break;
      }
      fail(pos_, "expected ',' or '}' in object");
    }

    if (!matched) {
      result.found = false;
      result.error = "找不到键: " + std::string(key);
    }
  }

  void resolve_array(int depth, std::size_t seg_index, Resolution& result) {
    const std::size_t target = segments_[seg_index].index;
    ++pos_;  // '['
    skip_whitespace();
    if (pos_ < input_.size() && input_[pos_] == ']') {
      ++pos_;
      result.found = false;
      result.error = "数组下标越界";
      return;
    }

    std::size_t index = 0;
    bool matched = false;
    while (true) {
      if (index == target) {
        matched = true;
        resolve_value(depth + 1, seg_index + 1, result);
      } else {
        skip_value(depth + 1);
      }
      ++index;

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
        break;
      }
      fail(pos_, "expected ',' or ']' in array");
    }

    if (!matched) {
      result.found = false;
      result.error = "数组下标越界";
    }
  }

  // 扫描字符串 token（pos_ 指向开引号）。capture=false 时只校验不拷贝；
  // capture=true 时返回内容：无转义指向输入，有转义指向 scratch_。
  std::string_view scan_string(bool capture) {
    const std::size_t start = pos_;
    ++pos_;
    const std::size_t content_start = pos_;
    const std::size_t size = input_.size();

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
      if (c == '"' || c == '\\' || static_cast<unsigned char>(c) < 0x20) {
        break;
      }
      ++i;
    }
    if (i < size && input_[i] == '"') {
      pos_ = i + 1;
      return capture ? input_.substr(content_start, i - content_start)
                     : std::string_view{};
    }

    scratch_.clear();
    pos_ = content_start;
    while (pos_ < size) {
      const std::size_t run_start = pos_;
      std::size_t j = pos_;
      while (j < size) {
        const char c = input_[j];
        if (c == '"' || c == '\\' || static_cast<unsigned char>(c) < 0x20) {
          break;
        }
        ++j;
      }
      if (j > run_start) {
        if (capture) {
          scratch_.append(input_.data() + run_start, j - run_start);
        }
        pos_ = j;
      }
      if (pos_ >= size) {
        fail(start, "unterminated string");
      }

      const char c = input_[pos_];
      if (c == '"') {
        ++pos_;
        return capture ? std::string_view(scratch_) : std::string_view{};
      }
      if (c == '\\') {
        scan_escape(start, capture ? &scratch_ : nullptr);
        continue;
      }
      fail(pos_, "control character in string");
    }

    fail(start, "unterminated string");
  }

  // 校验一个转义序列；decoded 非空时同时写入解码结果。
  void scan_escape(std::size_t string_start, std::string* decoded) {
    const std::size_t escape_offset = pos_;
    ++pos_;
    if (pos_ >= input_.size()) {
      fail(string_start, "unterminated string");
    }

    switch (input_[pos_]) {
      case '"':
        if (decoded != nullptr) decoded->push_back('"');
        ++pos_;
        return;
      case '\\':
        if (decoded != nullptr) decoded->push_back('\\');
        ++pos_;
        return;
      case '/':
        if (decoded != nullptr) decoded->push_back('/');
        ++pos_;
        return;
      case 'b':
        if (decoded != nullptr) decoded->push_back('\b');
        ++pos_;
        return;
      case 'f':
        if (decoded != nullptr) decoded->push_back('\f');
        ++pos_;
        return;
      case 'n':
        if (decoded != nullptr) decoded->push_back('\n');
        ++pos_;
        return;
      case 'r':
        if (decoded != nullptr) decoded->push_back('\r');
        ++pos_;
        return;
      case 't':
        if (decoded != nullptr) decoded->push_back('\t');
        ++pos_;
        return;
      case 'u': {
        ++pos_;
        std::uint32_t cp = read_hex4(escape_offset, "invalid unicode escape");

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

        if (decoded != nullptr) {
          append_utf8(*decoded, cp);
        }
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

  void skip_literal() {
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
      return;
    }
    if (c == 'f' && matches("false", 5)) {
      pos_ += 5;
      return;
    }
    if (c == 'n' && matches("null", 4)) {
      pos_ += 4;
      return;
    }
    fail(start, "invalid literal");
  }

  // 校验数字语法和可表示范围，不产出 double 值。
  void skip_number() {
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

    // 与解析器相同的快路径判定：这些形式一定可表示，不需要转换。
    if (!has_fraction && !has_exponent) {
      const std::size_t digits = length - (negative ? 1 : 0);
      if (digits <= 18) {
        return;
      }
    }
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
          return;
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
  }

  void skip_value(int depth) {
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
        skip_object(depth);
        return;
      case '[':
        if (depth >= kMaxDepth) {
          fail(pos_, "nesting too deep");
        }
        skip_array(depth);
        return;
      case '"':
        scan_string(false);
        return;
      case 't':
      case 'f':
      case 'n':
        skip_literal();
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
      skip_number();
      return;
    }
    if (is_alpha(c)) {
      skip_literal();
      return;
    }
    fail(pos_, "unexpected character");
  }

  void skip_object(int depth) {
    ++pos_;  // '{'
    skip_whitespace();
    if (pos_ < input_.size() && input_[pos_] == '}') {
      ++pos_;
      return;
    }

    while (true) {
      skip_whitespace();
      if (pos_ >= input_.size() || input_[pos_] != '"') {
        fail(pos_, "expected object key");
      }
      scan_string(false);

      skip_whitespace();
      if (pos_ >= input_.size() || input_[pos_] != ':') {
        fail(pos_, "expected ':' after object key");
      }
      ++pos_;

      skip_value(depth + 1);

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
        break;
      }
      fail(pos_, "expected ',' or '}' in object");
    }
  }

  void skip_array(int depth) {
    ++pos_;  // '['
    skip_whitespace();
    if (pos_ < input_.size() && input_[pos_] == ']') {
      ++pos_;
      return;
    }

    while (true) {
      skip_value(depth + 1);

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
        break;
      }
      fail(pos_, "expected ',' or ']' in array");
    }
  }
};

}  // namespace

Document query_on_demand(std::vector<char> input, std::string_view path,
                         std::string& error) {
  error.clear();

  std::vector<Segment> segments;
  std::string path_error;
  const bool path_valid = parse_path(path, segments, path_error);

  std::size_t begin = 0;
  std::size_t end = 0;
  std::string query_error;
  bool found = false;
  {
    const std::string_view view =
        input.empty() ? std::string_view{}
                      : std::string_view(input.data(), input.size());
    LazyQueryScanner scanner(view, segments, path_valid, std::move(path_error));
    found = scanner.run(begin, end, query_error);
  }

  if (!found) {
    error = std::move(query_error);
    return Document();
  }
  return detail::parse_region(std::move(input), begin);
}

Document query_on_demand(std::string_view input, std::string_view path,
                         std::string& error) {
  std::vector<char> buffer(input.begin(), input.end());
  return query_on_demand(std::move(buffer), path, error);
}

}  // namespace jotson
