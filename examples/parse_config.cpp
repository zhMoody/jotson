#include <iostream>
#include <string>
#include <string_view>
#include <variant>

#include "jotson/parser.hpp"
#include "jotson/printer.hpp"

int main() {
  const std::string_view text = R"({
    "device": "esp32",
    "pins": [2, 4, 5],
    "wifi": {"ssid": "demo", "password": "12345678"}
  })";

  try {
    const jotson::Json doc = jotson::Parser(text).parse();

    if (const jotson::Json* device = doc.find("device")) {
      if (const auto* name = std::get_if<std::string>(&device->value)) {
        std::cout << "device: " << *name << "\n";
      }
    }

    if (const jotson::Json* pins = doc.find("pins")) {
      if (const auto* array = std::get_if<jotson::Json::Array>(&pins->value)) {
        for (const jotson::Json& item : *array) {
          if (const auto* pin = std::get_if<double>(&item.value)) {
            std::cout << "pin: " << *pin << "\n";
          }
        }
      }
    }

    std::cout << jotson::print_compact(doc) << "\n";
  } catch (const jotson::JsonError& error) {
    std::cerr << error.line << ":" << error.column << ": " << error.what()
              << "\n";
    return 1;
  }
  return 0;
}
