#include <cstdint>
#include <iostream>
#include <string_view>

#include "jotson/parser.hpp"
#include "jotson/printer.hpp"

int main() {
  const std::string_view text = R"({
    "device": "esp32",
    "pins": [2, 4, 5],
    "wifi": {"ssid": "demo", "password": "12345678"}
  })";

  try {
    const jotson::Document document = jotson::parse(text);
    const jotson::Node& root = document.root();

    if (const jotson::Node* device = root.find("device")) {
      if (device->is_string()) {
        std::cout << "device: " << device->as_string() << "\n";
      }
    }

    if (const jotson::Node* pins = root.find("pins")) {
      for (std::uint32_t i = 0; i < pins->size(); ++i) {
        const jotson::Node* pin = pins->at(i);
        if (pin != nullptr && pin->is_number()) {
          std::cout << "pin: " << pin->as_number() << "\n";
        }
      }
    }

    std::cout << jotson::print_compact(document) << "\n";
  } catch (const jotson::JsonError& error) {
    std::cerr << error.line << ":" << error.column << ": " << error.what()
              << "\n";
    return 1;
  }
  return 0;
}
