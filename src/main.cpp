#include <cstdio>
#include <fstream>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#include "jotson/error.hpp"
#include "jotson/parser.hpp"
#include "jotson/printer.hpp"
#include "jotson/query.hpp"

namespace {

void print_usage(std::ostream& out) {
  out << "usage: jsonfmt [-c|--compact] [-q PATH [-u|--unchecked]] [-h|--help] [file]\n";
}

enum class ReadStatus { Ok, OpenFailed, ReadFailed };

// 普通文件按大小一次读完；非 seekable 输入退化为分块读取。
std::vector<char> read_file(const std::string& path, ReadStatus& status) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    status = ReadStatus::OpenFailed;
    return {};
  }

  file.seekg(0, std::ios::end);
  const std::streampos end = file.tellg();
  if (end < 0) {
    // 管道、FIFO 等无法 seek，从当前位置分块读取。
    file.clear();
    std::vector<char> content;
    char buffer[1 << 16];
    while (file) {
      file.read(buffer, sizeof(buffer));
      content.insert(content.end(), buffer, buffer + file.gcount());
    }
    status = file.bad() ? ReadStatus::ReadFailed : ReadStatus::Ok;
    return content;
  }

  std::vector<char> content(static_cast<std::size_t>(end));
  file.seekg(0, std::ios::beg);
  if (!content.empty() &&
      !file.read(content.data(), static_cast<std::streamsize>(content.size()))) {
    status = ReadStatus::ReadFailed;
    return {};
  }
  status = ReadStatus::Ok;
  return content;
}

// stdin 用 stdio 分块读取，避免逐字符开销。
std::vector<char> read_stdin() {
#ifdef _WIN32
  _setmode(_fileno(stdin), _O_BINARY);
#endif
  std::setvbuf(stdin, nullptr, _IOFBF, 1 << 20);

  std::vector<char> content;
  char buffer[1 << 16];
  std::size_t count = 0;
  while ((count = std::fread(buffer, 1, sizeof(buffer), stdin)) > 0) {
    content.insert(content.end(), buffer, buffer + count);
  }
  return content;
}

}  // namespace

int main(int argc, char** argv) {
  bool compact = false;
  bool has_query = false;
  bool unchecked = false;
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
    } else if (arg == "-u" || arg == "--unchecked") {
      unchecked = true;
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

  std::vector<char> content;
  std::string source = "<stdin>";
  if (has_file) {
    ReadStatus status = ReadStatus::Ok;
    content = read_file(path, status);
    if (status == ReadStatus::OpenFailed) {
      std::cerr << "jsonfmt: cannot open " << path << "\n";
      return 1;
    }
    if (status == ReadStatus::ReadFailed) {
      std::cerr << "jsonfmt: cannot read " << path << "\n";
      return 1;
    }
    source = path;
  } else {
    content = read_stdin();
  }

  try {
    if (has_query) {
      std::string query_error;
      jotson::QueryOptions options;
      options.validate = !unchecked;
      const jotson::Document selected = jotson::query_on_demand(
          std::move(content), query_path, query_error, options);
      if (!query_error.empty()) {
        std::cerr << "查询失败: " << query_error << "\n";
        return 1;
      }
      std::cout << jotson::print_compact(selected.root()) << '\n';
      return 0;
    }

    const jotson::Document document = jotson::parse(std::move(content));
    if (compact) {
      std::cout << jotson::print_compact(
                       document.root(), document.source().size() * 3 / 5)
                << '\n';
    } else {
      std::cout << jotson::print_pretty(document.root(), 2,
                                        document.source().size())
                << '\n';
    }
  } catch (const jotson::JsonError& error) {
    std::cerr << source << ":" << error.line << ":" << error.column << ": "
              << error.what() << "\n";
    return 1;
  }
  return 0;
}
