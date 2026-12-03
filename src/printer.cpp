#include "jotson/printer.hpp"

#include <charconv>
#include <cstddef>
#include <string>

namespace jotson {
namespace {

constexpr char kHexDigits[] = "0123456789abcdef";

// 按 JSON 规则转义字符串：只处理引号、反斜杠和小于 0x20 的控制字符，
// 非 ASCII 字节原样输出。
void append_escaped_string(std::string& out, const std::string& text) {
  out.push_back('"');
  for (const char c : text) {
    switch (c) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\b':
        out += "\\b";
        break;
      case '\f':
        out += "\\f";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) {
          const auto byte = static_cast<unsigned char>(c);
          out += "\\u00";
          out.push_back(kHexDigits[(byte >> 4) & 0xF]);
          out.push_back(kHexDigits[byte & 0xF]);
        } else {
          out.push_back(c);
        }
        break;
    }
  }
  out.push_back('"');
}

// 用最短往返表示输出 double，整数值不带 ".0"。
void append_number(std::string& out, double number) {
  char buffer[64];
  const auto result = std::to_chars(buffer, buffer + sizeof(buffer), number);
  out.append(buffer, result.ptr);
}

void append_newline_and_indent(std::string& out, int level, int indent) {
  out.push_back('\n');
  out.append(static_cast<std::size_t>(level * indent), ' ');
}

void print_value(const Json& value, std::string& out, bool pretty, int indent,
                 int level);

void print_object(const Json::Object& object, std::string& out, bool pretty,
                  int indent, int level) {
  if (object.empty()) {
    out += "{}";
    return;
  }

  out.push_back('{');
  bool first = true;
  for (const auto& [key, item] : object) {
    if (!first) {
      out.push_back(',');
    }
    first = false;
    if (pretty) {
      append_newline_and_indent(out, level + 1, indent);
    }
    append_escaped_string(out, key);
    out.push_back(':');
    if (pretty) {
      out.push_back(' ');
    }
    print_value(item, out, pretty, indent, level + 1);
  }
  if (pretty) {
    append_newline_and_indent(out, level, indent);
  }
  out.push_back('}');
}

void print_array(const Json::Array& array, std::string& out, bool pretty,
                 int indent, int level) {
  if (array.empty()) {
    out += "[]";
    return;
  }

  out.push_back('[');
  bool first = true;
  for (const auto& item : array) {
    if (!first) {
      out.push_back(',');
    }
    first = false;
    if (pretty) {
      append_newline_and_indent(out, level + 1, indent);
    }
    print_value(item, out, pretty, indent, level + 1);
  }
  if (pretty) {
    append_newline_and_indent(out, level, indent);
  }
  out.push_back(']');
}

void print_value(const Json& value, std::string& out, bool pretty, int indent,
                 int level) {
  if (std::holds_alternative<std::nullptr_t>(value.value)) {
    out += "null";
  } else if (const auto* boolean = std::get_if<bool>(&value.value)) {
    out += *boolean ? "true" : "false";
  } else if (const auto* number = std::get_if<double>(&value.value)) {
    append_number(out, *number);
  } else if (const auto* text = std::get_if<std::string>(&value.value)) {
    append_escaped_string(out, *text);
  } else if (const auto* object = std::get_if<Json::Object>(&value.value)) {
    print_object(*object, out, pretty, indent, level);
  } else if (const auto* array = std::get_if<Json::Array>(&value.value)) {
    print_array(*array, out, pretty, indent, level);
  }
}

}  // namespace

std::string print_pretty(const Json& value, int indent) {
  std::string out;
  print_value(value, out, true, indent, 0);
  return out;
}

std::string print_compact(const Json& value) {
  std::string out;
  print_value(value, out, false, 0, 0);
  return out;
}

}  // namespace jotson
