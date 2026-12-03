#include "jotson/value.hpp"

namespace jotson {

const Json* Json::find(std::string_view key) const {
  const auto* object = std::get_if<Object>(&value);
  if (object == nullptr) {
    return nullptr;
  }
  for (const auto& [k, v] : *object) {
    if (k == key) {
      return &v;
    }
  }
  return nullptr;
}

const Json* Json::at_index(std::size_t index) const {
  const auto* array = std::get_if<Array>(&value);
  if (array == nullptr || index >= array->size()) {
    return nullptr;
  }
  return &(*array)[index];
}

}  // namespace jotson
