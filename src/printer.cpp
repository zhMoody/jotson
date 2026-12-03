#include "jotson/printer.hpp"

#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <string>
#include <string_view>

namespace jotson {
namespace {

constexpr char kHexDigits[] = "0123456789abcdef";

// 预分配缓冲的顺序写入器：take() 只收缩 size，不复制数据。
class Sink {
 public:
  explicit Sink(std::size_t reserve_hint) {
    if (reserve_hint > 0) {
      buffer_.resize(reserve_hint);
      data_ = buffer_.data();
      capacity_ = reserve_hint;
    }
  }

  void put(char c) {
    if (size_ == capacity_) {
      grow(size_ + 1);
    }
    data_[size_++] = c;
  }

  void append(const char* data, std::size_t size) {
    if (size == 0) {
      return;
    }
    if (size_ + size > capacity_) {
      grow(size_ + size);
    }
    std::memcpy(data_ + size_, data, size);
    size_ += size;
  }

  void append(char c, std::size_t count) {
    if (count == 0) {
      return;
    }
    if (size_ + count > capacity_) {
      grow(size_ + count);
    }
    std::memset(data_ + size_, c, count);
    size_ += count;
  }

  std::string take() {
    buffer_.resize(size_);
    return std::move(buffer_);
  }

 private:
  void grow(std::size_t needed) {
    std::size_t capacity = capacity_ == 0 ? 1024 : capacity_;
    while (capacity < needed) {
      capacity *= 2;
    }
    buffer_.resize(capacity);
    data_ = buffer_.data();
    capacity_ = capacity;
  }

  std::string buffer_;
  char* data_ = nullptr;
  std::size_t size_ = 0;
  std::size_t capacity_ = 0;
};

// 按 JSON 规则转义字符串：只处理引号、反斜杠和小于 0x20 的控制字符，
// 非 ASCII 字节原样输出。连续的安全片段整段追加。
void append_escaped_string(Sink& out, std::string_view text) {
  out.put('"');
  const std::size_t size = text.size();
  std::size_t i = 0;
  while (i < size) {
    const std::size_t start = i;
    while (i < size) {
      const unsigned char byte = static_cast<unsigned char>(text[i]);
      if (text[i] == '"' || text[i] == '\\' || byte < 0x20) {
        break;
      }
      ++i;
    }
    if (i > start) {
      out.append(text.data() + start, i - start);
    }
    if (i == size) {
      break;
    }

    switch (text[i]) {
      case '"':
        out.append("\\\"", 2);
        break;
      case '\\':
        out.append("\\\\", 2);
        break;
      case '\b':
        out.append("\\b", 2);
        break;
      case '\f':
        out.append("\\f", 2);
        break;
      case '\n':
        out.append("\\n", 2);
        break;
      case '\r':
        out.append("\\r", 2);
        break;
      case '\t':
        out.append("\\t", 2);
        break;
      default: {
        const auto byte = static_cast<unsigned char>(text[i]);
        const char escape[6] = {'\\', 'u', '0', '0',
                                kHexDigits[(byte >> 4) & 0xF],
                                kHexDigits[byte & 0xF]};
        out.append(escape, 6);
        break;
      }
    }
    ++i;
  }
  out.put('"');
}

// 用最短往返表示输出 double，整数值不带 ".0"。
void append_number(Sink& out, double number) {
  // 小整数值用整数 to_chars 更快；100000 起与 double 的最短表示可能不同。
  if (std::isfinite(number) && std::abs(number) < 100000.0 &&
      number == std::trunc(number)) {
    if (number == 0.0) {
      if (std::signbit(number)) {
        out.append("-0", 2);
      } else {
        out.put('0');
      }
      return;
    }
    char buffer[32];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer),
                                      static_cast<long long>(number));
    out.append(buffer, static_cast<std::size_t>(result.ptr - buffer));
    return;
  }

  char buffer[64];
  const auto result = std::to_chars(buffer, buffer + sizeof(buffer), number);
  out.append(buffer, static_cast<std::size_t>(result.ptr - buffer));
}

void append_newline_and_indent(Sink& out, int level, int indent) {
  out.put('\n');
  out.append(' ', static_cast<std::size_t>(level * indent));
}

void print_value(const Node& value, Sink& out, bool pretty, int indent,
                 int level);

void print_object(const Member* members, std::uint32_t size, Sink& out,
                  bool pretty, int indent, int level) {
  if (size == 0) {
    out.append("{}", 2);
    return;
  }

  out.put('{');
  for (std::uint32_t i = 0; i < size; ++i) {
    if (i != 0) {
      out.put(',');
    }
    if (pretty) {
      append_newline_and_indent(out, level + 1, indent);
    }
    append_escaped_string(out, members[i].key);
    out.put(':');
    if (pretty) {
      out.put(' ');
    }
    print_value(members[i].value, out, pretty, indent, level + 1);
  }
  if (pretty) {
    append_newline_and_indent(out, level, indent);
  }
  out.put('}');
}

void print_array(const Node* elements, std::uint32_t size, Sink& out,
                 bool pretty, int indent, int level) {
  if (size == 0) {
    out.append("[]", 2);
    return;
  }

  out.put('[');
  for (std::uint32_t i = 0; i < size; ++i) {
    if (i != 0) {
      out.put(',');
    }
    if (pretty) {
      append_newline_and_indent(out, level + 1, indent);
    }
    print_value(elements[i], out, pretty, indent, level + 1);
  }
  if (pretty) {
    append_newline_and_indent(out, level, indent);
  }
  out.put(']');
}

void print_value(const Node& value, Sink& out, bool pretty, int indent,
                 int level) {
  switch (value.type) {
    case Type::Null:
      out.append("null", 4);
      break;
    case Type::Bool:
      if (value.boolean) {
        out.append("true", 4);
      } else {
        out.append("false", 5);
      }
      break;
    case Type::Number:
      append_number(out, value.number);
      break;
    case Type::String:
      append_escaped_string(out, value.as_string());
      break;
    case Type::Array:
      print_array(value.array.data, value.array.size, out, pretty, indent,
                  level);
      break;
    case Type::Object:
      print_object(value.object.data, value.object.size, out, pretty, indent,
                   level);
      break;
  }
}

}  // namespace

std::string print_pretty(const Node& value, int indent,
                         std::size_t reserve_hint) {
  Sink out(reserve_hint);
  print_value(value, out, true, indent, 0);
  return out.take();
}

std::string print_compact(const Node& value, std::size_t reserve_hint) {
  Sink out(reserve_hint);
  print_value(value, out, false, 0, 0);
  return out.take();
}

}  // namespace jotson
