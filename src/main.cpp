#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

#include "jotson/error.hpp"
#include "jotson/parser.hpp"
#include "jotson/printer.hpp"
#include "jotson/query.hpp"

namespace {

void print_usage(std::ostream& out) {
  out << "usage: jsonfmt [-c|--compact] [-q PATH] [-h|--help] [file]\n";
}

std::string read_all(std::istream& in) {
  return std::string(std::istreambuf_iterator<char>(in),
                     std::istreambuf_iterator<char>());
}

}  // namespace

int main(int argc, char** argv) {
  bool compact = false;
  bool has_query = false;
  bool has_file = false;
  std::string query_path;
  std::string path;

  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "-c" || arg == "--compact") {
      compact = true;
    } else if (arg == "-q" || arg == "--query") {
      if (i + 1 >= argc) {
        print_usage(std::cerr);
        return 2;
      }
      query_path = argv[++i];
      has_query = true;
    } else if (arg == "-h" || arg == "--help") {
      print_usage(std::cout);
      return 0;
    } else if (!arg.empty() && arg.front() == '-') {
      print_usage(std::cerr);
      return 2;
    } else if (!has_file) {
      path = arg;
      has_file = true;
    } else {
      print_usage(std::cerr);
      return 2;
    }
  }

  std::string content;
  std::string source = "<stdin>";
  if (has_file) {
    std::ifstream file(path);
    if (!file) {
      std::cerr << "jsonfmt: cannot open " << path << "\n";
      return 1;
    }
    content = read_all(file);
    source = path;
  } else {
    content = read_all(std::cin);
  }

  try {
    const jotson::Json value = jotson::Parser(content).parse();
    if (has_query) {
      std::string query_error;
      const jotson::Json* selected =
          jotson::query(value, query_path, query_error);
      if (selected == nullptr) {
        std::cerr << "查询失败: " << query_error << "\n";
        return 1;
      }
      std::cout << jotson::print_compact(*selected) << '\n';
      return 0;
    }
    if (compact) {
      std::cout << jotson::print_compact(value) << '\n';
    } else {
      std::cout << jotson::print_pretty(value) << '\n';
    }
  } catch (const jotson::JsonError& error) {
    std::cerr << source << ":" << error.line << ":" << error.column << ": "
              << error.what() << "\n";
    return 1;
  }
  return 0;
}
