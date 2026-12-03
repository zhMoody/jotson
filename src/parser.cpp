#include "jotson/parser.hpp"

#include <charconv>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "jotson/error.hpp"
#include "jotson/value.hpp"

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

// 检测 8 字节字中是否存在零字节。可能误报但不会漏报，误报只退回标量扫描。
std::uint64_t has_zero_byte(std::uint64_t word) {
  return (word - kByteOnes) & ~word & kByteHigh;
}

// 判断 8 字节字中是否含有需要特殊处理的字符串字节。
bool has_string_special(std::uint64_t word) {
  const std::uint64_t quotes = has_zero_byte(word ^ 0x2222222222222222ULL);
  const std::uint64_t backslashes =
      has_zero_byte(word ^ 0x5C5C5C5C5C5C5C5CULL);
  // 高位字节（UTF-8 续字节）不会命中 < 0x20 的判断。
  const std::uint64_t controls =
      (word - 0x2020202020202020ULL) & ~word & kByteHigh;
  return (quotes | backslashes | controls) != 0;
}

// 把 Unicode 码点按 UTF-8 追加到字符串。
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

// 小容器内联缓冲：典型 object/array 在 8 个元素以内，避免堆分配。
template <typename T, std::size_t N>
class Scratch {
 public:
  T& grow() {
    if (inline_size_ < N) {
      return inline_[inline_size_++];
    }
    overflow_.emplace_back();
    return overflow_.back();
  }

  void pop_back() {
    if (!overflow_.empty()) {
      overflow_.pop_back();
    } else if (inline_size_ != 0) {
      --inline_size_;
    }
  }

  std::size_t size() const { return inline_size_ + overflow_.size(); }

  T& at(std::size_t index) {
    return index < inline_size_ ? inline_[index]
                                : overflow_[index - inline_size_];
  }

  const T& at(std::size_t index) const {
    return index < inline_size_ ? inline_[index]
                                : overflow_[index - inline_size_];
  }

  void copy_to(T* out) const {
    if (inline_size_ != 0) {
      std::memcpy(out, inline_, inline_size_ * sizeof(T));
    }
    if (!overflow_.empty()) {
      std::memcpy(out + inline_size_, overflow_.data(),
                  overflow_.size() * sizeof(T));
    }
  }

 private:
  T inline_[N];
  std::size_t inline_size_ = 0;
  std::vector<T> overflow_;
};

class ParserImpl {
 public:
  ParserImpl(std::string_view input, Arena& arena)
      : input_(input), arena_(arena) {}

  Node parse() {
    skip_whitespace();
    Node root;
    parse_value(root, 0);
    skip_whitespace();
    if (pos_ < input_.size()) {
      fail(pos_, "extra content after JSON value");
    }
    return root;
  }

  // on-demand 查询使用：从指定偏移解析单个值，不检查尾部内容。
  Node parse_at(std::size_t offset) {
    pos_ = offset;
    skip_whitespace();
    Node root;
    parse_value(root, 0);
    return root;
  }

 private:
  std::string_view input_;
  Arena& arena_;
  std::size_t pos_ = 0;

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

  void parse_value(Node& out, int depth) {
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
        parse_object(out, depth);
        return;
      case '[':
        if (depth >= kMaxDepth) {
          fail(pos_, "nesting too deep");
        }
        parse_array(out, depth);
        return;
      case '"':
        out.set_string(parse_string());
        return;
      case 't':
      case 'f':
      case 'n':
        parse_literal(out);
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
      parse_number(out);
      return;
    }
    if (is_alpha(c)) {
      parse_literal(out);
      return;
    }
    fail(pos_, "unexpected character");
  }

  void parse_object(Node& out, int depth) {
    ++pos_;  // '{'

    Scratch<Member, 8> members;
    skip_whitespace();
    if (pos_ < input_.size() && input_[pos_] == '}') {
      ++pos_;
      out.set_object(nullptr, 0);
      return;
    }

    while (true) {
      skip_whitespace();
      if (pos_ >= input_.size() || input_[pos_] != '"') {
        fail(pos_, "expected object key");
      }
      const std::string_view key = parse_string();

      skip_whitespace();
      if (pos_ >= input_.size() || input_[pos_] != ':') {
        fail(pos_, "expected ':' after object key");
      }
      ++pos_;

      Member& member = members.grow();
      member.key = key;
      parse_value(member.value, depth + 1);

      // 重复键保留首次出现的位置，就地替换值。
      bool replaced = false;
      const std::size_t count = members.size();
      for (std::size_t i = 0; i + 1 < count; ++i) {
        if (members.at(i).key == key) {
          members.at(i).value = member.value;
          replaced = true;
          break;
        }
      }
      if (replaced) {
        members.pop_back();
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

    Member* data = arena_.allocate_array<Member>(members.size());
    members.copy_to(data);
    out.set_object(data, members.size());
  }

  void parse_array(Node& out, int depth) {
    ++pos_;  // '['

    Scratch<Node, 8> elements;
    skip_whitespace();
    if (pos_ < input_.size() && input_[pos_] == ']') {
      ++pos_;
      out.set_array(nullptr, 0);
      return;
    }

    while (true) {
      parse_value(elements.grow(), depth + 1);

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

    Node* data = arena_.allocate_array<Node>(elements.size());
    elements.copy_to(data);
    out.set_array(data, elements.size());
  }

  std::string_view parse_string() {
    const std::size_t start = pos_;  // 开引号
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
    std::string decoded;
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
        decoded.append(input_.data() + run_start, j - run_start);
        pos_ = j;
      }
      if (pos_ >= size) {
        fail(start, "unterminated string");
      }

      const char c = input_[pos_];
      if (c == '"') {
        ++pos_;
        if (decoded.empty()) {
          return {};
        }
        char* out = arena_.allocate_array<char>(decoded.size());
        std::memcpy(out, decoded.data(), decoded.size());
        return {out, decoded.size()};
      }

      if (c == '\\') {
        const std::size_t escape_offset = pos_;
        ++pos_;
        if (pos_ >= size) {
          fail(start, "unterminated string");
        }

        switch (input_[pos_]) {
          case '"':
            decoded.push_back('"');
            ++pos_;
            break;
          case '\\':
            decoded.push_back('\\');
            ++pos_;
            break;
          case '/':
            decoded.push_back('/');
            ++pos_;
            break;
          case 'b':
            decoded.push_back('\b');
            ++pos_;
            break;
          case 'f':
            decoded.push_back('\f');
            ++pos_;
            break;
          case 'n':
            decoded.push_back('\n');
            ++pos_;
            break;
          case 'r':
            decoded.push_back('\r');
            ++pos_;
            break;
          case 't':
            decoded.push_back('\t');
            ++pos_;
            break;
          case 'u': {
            ++pos_;
            std::uint32_t cp =
                read_hex4(escape_offset, "invalid unicode escape");

            // 高代理项必须紧跟一个低代理项，组成代理对。
            if (cp >= 0xD800 && cp <= 0xDBFF) {
              if (pos_ >= size || input_[pos_] != '\\') {
                fail(escape_offset, "lone surrogate");
              }
              ++pos_;
              if (pos_ >= size || input_[pos_] != 'u') {
                fail(escape_offset, "lone surrogate");
              }
              ++pos_;
              const std::uint32_t low =
                  read_hex4(escape_offset, "lone surrogate");
              if (low < 0xDC00 || low > 0xDFFF) {
                fail(escape_offset, "lone surrogate");
              }
              cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
            } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
              fail(escape_offset, "lone surrogate");
            }

            append_utf8(decoded, cp);
            break;
          }
          default:
            fail(escape_offset, "invalid escape");
        }
        continue;
      }

      fail(pos_, "control character in string");
    }

    fail(start, "unterminated string");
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

  void parse_number(Node& out) {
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
        if (negative) {
          value = -value;
        }
        out.set_number(value);
        return;
      }
    }

    // 无指数、尾数可精确表示、小数位 ≤22 时：mantissa / 10^scale 正确舍入。
    if (!has_exponent) {
      const std::size_t fraction_digits = pos_ - fraction_start - (has_fraction ? 1 : 0);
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
          double value = static_cast<double>(mantissa) / kPow10[fraction_digits];
          if (negative) {
            value = -value;
          }
          out.set_number(value);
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
    out.set_number(value);
  }

  void parse_literal(Node& out) {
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
      out.set_bool(true);
      return;
    }
    if (c == 'f' && matches("false", 5)) {
      pos_ += 5;
      out.set_bool(false);
      return;
    }
    if (c == 'n' && matches("null", 4)) {
      pos_ += 4;
      out.set_null();
      return;
    }
    fail(start, "invalid literal");
  }
};

}  // namespace

Document parse(std::vector<char> input) {
  Document document;
  document.input_ = std::move(input);

  const std::string_view view =
      document.input_.empty()
          ? std::string_view{}
          : std::string_view(document.input_.data(), document.input_.size());
  ParserImpl parser(view, document.arena_);
  document.root_ = parser.parse();
  return document;
}

Document parse(std::string_view input) {
  std::vector<char> buffer(input.begin(), input.end());
  return parse(std::move(buffer));
}

namespace detail {

Document parse_region(std::vector<char> input, std::size_t offset) {
  Document document;
  document.input_ = std::move(input);

  const std::string_view view =
      document.input_.empty()
          ? std::string_view{}
          : std::string_view(document.input_.data(), document.input_.size());
  ParserImpl parser(view, document.arena_);
  document.root_ = parser.parse_at(offset);
  return document;
}

}  // namespace detail

}  // namespace jotson
