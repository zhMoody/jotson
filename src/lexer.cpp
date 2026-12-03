#include "jotson/lexer.hpp"

#include <charconv>
#include <cstdint>
#include <cstring>
#include <string>
#include <system_error>

namespace jotson {
namespace {

bool is_digit(char c) { return c >= '0' && c <= '9'; }

bool is_alpha(char c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

constexpr std::uint64_t kByteOnes = 0x0101010101010101ULL;
constexpr std::uint64_t kByteHigh = 0x8080808080808080ULL;

// 检测 8 字节字中是否存在零字节。可能误报，但不会漏报；误报只会退回标量扫描。
std::uint64_t has_zero_byte(std::uint64_t word) {
  return (word - kByteOnes) & ~word & kByteHigh;
}

// 判断 8 字节字中是否含有需要特殊处理的字节："、"\" 或 < 0x20 的控制字符。
bool has_string_special(std::uint64_t word) {
  const std::uint64_t quotes =
      has_zero_byte(word ^ 0x2222222222222222ULL);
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

}  // namespace

void Lexer::advance() {
  if (input_[pos_] == '\n') {
    ++line_;
    column_ = 1;
  } else {
    ++column_;
  }
  ++pos_;
}

Token Lexer::make_token(TokenType type, std::size_t line,
                        std::size_t column) const {
  Token token{type, "", 0, line, column};
  return token;
}

[[noreturn]] void Lexer::fail(std::string message, std::size_t line,
                              std::size_t column) const {
  throw JsonError(std::move(message), line, column);
}

std::uint32_t Lexer::read_hex4(const std::string& message, std::size_t line,
                               std::size_t column) {
  std::uint32_t value = 0;
  for (int i = 0; i < 4; ++i) {
    if (at_end()) {
      fail(message, line, column);
    }
    const char hex = peek();
    std::uint32_t digit = 0;
    if (hex >= '0' && hex <= '9') {
      digit = static_cast<std::uint32_t>(hex - '0');
    } else if (hex >= 'a' && hex <= 'f') {
      digit = static_cast<std::uint32_t>(hex - 'a' + 10);
    } else if (hex >= 'A' && hex <= 'F') {
      digit = static_cast<std::uint32_t>(hex - 'A' + 10);
    } else {
      fail(message, line, column);
    }
    value = value * 16 + digit;
    advance();
  }
  return value;
}

Token Lexer::next() {
  while (!at_end()) {
    const char c = peek();
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
      advance();
      continue;
    }
    break;
  }

  const std::size_t line = line_;
  const std::size_t column = column_;
  if (at_end()) {
    return make_token(TokenType::End, line, column);
  }

  switch (peek()) {
    case '{':
      advance();
      return make_token(TokenType::LBrace, line, column);
    case '}':
      advance();
      return make_token(TokenType::RBrace, line, column);
    case '[':
      advance();
      return make_token(TokenType::LBracket, line, column);
    case ']':
      advance();
      return make_token(TokenType::RBracket, line, column);
    case ':':
      advance();
      return make_token(TokenType::Colon, line, column);
    case ',':
      advance();
      return make_token(TokenType::Comma, line, column);
    case '"':
      return lex_string();
    default:
      break;
  }

  if (peek() == '-' || is_digit(peek())) {
    return lex_number();
  }
  if (is_alpha(peek())) {
    return lex_identifier();
  }
  fail("unexpected character", line, column);
}

Token Lexer::lex_string() {
  const std::size_t start_line = line_;
  const std::size_t start_column = column_;
  advance();  // 消费开引号

  std::string out;
  while (!at_end()) {
    // 先整段拷贝不含特殊字符的普通字节：8 字节一组检查，
    // 命中的块再按字节确认，避免逐字符 push_back。
    const std::size_t run_start = pos_;
    std::size_t i = pos_;
    const std::size_t size = input_.size();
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
    if (i > run_start) {
      out.append(input_.data() + run_start, i - run_start);
      column_ += i - run_start;
      pos_ = i;
      continue;
    }

    const std::size_t char_line = line_;
    const std::size_t char_column = column_;
    const char c = peek();

    if (c == '"') {
      advance();
      Token token{TokenType::String, std::move(out), 0, start_line,
                  start_column};
      return token;
    }

    if (c == '\\') {
      const std::size_t escape_line = line_;
      const std::size_t escape_column = column_;
      advance();  // 消费反斜杠
      if (at_end()) {
        fail("unterminated string", start_line, start_column);
      }

      switch (peek()) {
        case '"':
          out.push_back('"');
          advance();
          break;
        case '\\':
          out.push_back('\\');
          advance();
          break;
        case '/':
          out.push_back('/');
          advance();
          break;
        case 'b':
          out.push_back('\b');
          advance();
          break;
        case 'f':
          out.push_back('\f');
          advance();
          break;
        case 'n':
          out.push_back('\n');
          advance();
          break;
        case 'r':
          out.push_back('\r');
          advance();
          break;
        case 't':
          out.push_back('\t');
          advance();
          break;
        case 'u': {
          advance();  // 消费 'u'
          std::uint32_t cp =
              read_hex4("invalid unicode escape", escape_line, escape_column);

          // 高代理项必须紧跟一个低代理项，组成代理对。
          if (cp >= 0xD800 && cp <= 0xDBFF) {
            if (at_end() || peek() != '\\') {
              fail("lone surrogate", escape_line, escape_column);
            }
            advance();
            if (at_end() || peek() != 'u') {
              fail("lone surrogate", escape_line, escape_column);
            }
            advance();
            const std::uint32_t low =
                read_hex4("lone surrogate", escape_line, escape_column);
            if (low < 0xDC00 || low > 0xDFFF) {
              fail("lone surrogate", escape_line, escape_column);
            }
            cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
          } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
            fail("lone surrogate", escape_line, escape_column);
          }

          append_utf8(out, cp);
          break;
        }
        default:
          fail("invalid escape", escape_line, escape_column);
      }
      continue;
    }

    // 字符串中不允许出现裸控制字符。
    fail("control character in string", char_line, char_column);
  }

  fail("unterminated string", start_line, start_column);
}

Token Lexer::lex_number() {
  const std::size_t start_line = line_;
  const std::size_t start_column = column_;
  const std::size_t begin = pos_;

  if (peek() == '-') {
    advance();
  }
  if (at_end()) {
    fail("invalid number", start_line, start_column);
  }

  if (peek() == '0') {
    advance();
    // 前导零后不能再跟数字，如 01。
    if (!at_end() && is_digit(peek())) {
      fail("invalid number", start_line, start_column);
    }
  } else if (peek() >= '1' && peek() <= '9') {
    while (!at_end() && is_digit(peek())) {
      advance();
    }
  } else {
    fail("invalid number", start_line, start_column);
  }

  if (!at_end() && peek() == '.') {
    advance();
    if (at_end() || !is_digit(peek())) {
      fail("invalid number", start_line, start_column);
    }
    while (!at_end() && is_digit(peek())) {
      advance();
    }
  }

  if (!at_end() && (peek() == 'e' || peek() == 'E')) {
    advance();
    if (!at_end() && (peek() == '+' || peek() == '-')) {
      advance();
    }
    if (at_end() || !is_digit(peek())) {
      fail("invalid number", start_line, start_column);
    }
    while (!at_end() && is_digit(peek())) {
      advance();
    }
  }

  const std::string_view raw = input_.substr(begin, pos_ - begin);

  // 纯整数且不超过 18 位时，uint64 累加后转 double，避免 from_chars 的通用路径。
  // 18 位保证不溢出 uint64；整数转 double 与十进制转 double 同为就近舍入。
  const bool negative = raw.front() == '-';
  const std::size_t digits = raw.size() - (negative ? 1 : 0);
  if (digits <= 18 && raw.find_first_of(".eE") == std::string_view::npos) {
    std::uint64_t magnitude = 0;
    for (std::size_t i = negative ? 1 : 0; i < raw.size(); ++i) {
      magnitude = magnitude * 10 + static_cast<std::uint64_t>(raw[i] - '0');
    }
    double value = static_cast<double>(magnitude);
    if (negative) {
      value = -value;
    }
    Token token{TokenType::Number, std::string(raw), value, start_line,
                start_column};
    return token;
  }

  double value = 0;
  const auto result =
      std::from_chars(raw.data(), raw.data() + raw.size(), value);
  if (result.ec == std::errc::result_out_of_range) {
    fail("number out of range", start_line, start_column);
  }
  if (result.ec != std::errc() ||
      result.ptr != raw.data() + raw.size()) {
    fail("invalid number", start_line, start_column);
  }

  Token token{TokenType::Number, std::string(raw), value, start_line,
              start_column};
  return token;
}

Token Lexer::lex_identifier() {
  const std::size_t start_line = line_;
  const std::size_t start_column = column_;
  const std::size_t begin = pos_;

  while (!at_end() && is_alpha(peek())) {
    advance();
  }
  const std::string_view word = input_.substr(begin, pos_ - begin);

  TokenType type;
  if (word == "true") {
    type = TokenType::True;
  } else if (word == "false") {
    type = TokenType::False;
  } else if (word == "null") {
    type = TokenType::Null;
  } else {
    fail("invalid literal", start_line, start_column);
  }

  Token token{type, std::string(word), 0, start_line, start_column};
  return token;
}

}  // namespace jotson
