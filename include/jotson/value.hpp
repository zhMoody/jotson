#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace jotson {

// JSON 值模型。object 用 vector<pair> 保存以维持键顺序。
struct Json {
  using Array = std::vector<Json>;
  using Object = std::vector<std::pair<std::string, Json>>;

  std::variant<std::nullptr_t, bool, double, std::string, Array, Object> value;

  Json() : value(nullptr) {}
  Json(std::nullptr_t) : value(nullptr) {}
  Json(bool b) : value(b) {}
  Json(double d) : value(d) {}
  Json(std::string s) : value(std::move(s)) {}
  Json(const char* s) : value(std::string(s)) {}
  Json(Array a) : value(std::move(a)) {}
  Json(Object o) : value(std::move(o)) {}

  bool operator==(const Json&) const = default;

  // 仅当自身是 object 时查找；找不到或类型不匹配返回 nullptr。
  const Json* find(std::string_view key) const;

  // 仅当自身是 array 且下标有效时返回元素；否则返回 nullptr。
  const Json* at_index(std::size_t index) const;
};

}  // namespace jotson
