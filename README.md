# Jotson

> a small, dependency-free JSON toolkit

手写 JSON 解析器（C++20），同时提供命令行工具 `jsonfmt` 和可复用的静态库 `jotson`。
无第三方依赖，适合作为嵌入式/桌面项目里的小型 JSON 解析组件。

> 定位是练手项目，不是 nlohmann/json 的生产级替代。

## 特性

- 手写递归下降解析，覆盖 RFC 8259 的常见 JSON 语法
- object 保持键顺序，重复键保留首次出现位置、值以后者为准
- pretty（2 空格缩进）/ compact 输出
- 路径查询：`.users[0].name`
- 错误携带从 1 开始的行号和按字节计的列号
- 解析失败抛 `jotson::JsonError`，不会崩溃

## 限制

- 全量读入 + DOM 树，没有流式解析，不适合超大文件
- 数字统一存 `double`，不保留任意精度
- 不支持注释、JSON5、BOM
- 容器嵌套上限 512 层（嵌入式场景建议调低，见下文）
- 性能不是优化目标

## 构建

### Make

```bash
make          # 生成 CLI：./jsonfmt
make test     # 运行单元测试
make lib      # 生成静态库：libjotson.a
make install  # 安装到 /usr/local（可用 PREFIX=... 指定前缀）
make clean
```

### CMake

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build
cmake --install build --prefix /path/to/prefix
```

## CLI 用法

```bash
./jsonfmt sample.json                      # 格式化输出
./jsonfmt -c sample.json                   # 紧凑输出
cat sample.json | ./jsonfmt                # 从 stdin 读
./jsonfmt -q '.users[0].name' sample.json  # 路径查询
./jsonfmt -h
```

退出码：`0` 成功，`1` 解析/文件/查询失败，`2` 参数错误。

## 作为库使用

### CMake：add_subdirectory

```cmake
add_subdirectory(path/to/jotson)
target_link_libraries(your_app PRIVATE jotson::jotson)
```

### CMake：安装后 find_package

```bash
cmake --install build --prefix /opt/jotson
```

```cmake
find_package(jotson 0.1 CONFIG REQUIRED)
target_link_libraries(your_app PRIVATE jotson::jotson)
```

### Makefile / 手动链接

```bash
make lib
c++ -std=c++20 -Iinclude your_app.cpp -L. -ljotson
```

### 直接拷贝源码

把 `include/json/` 与 `src/*.cpp`（不含 `main.cpp`）加入自己的工程即可。

## API 示例

```cpp
#include <string>
#include <string_view>
#include <variant>

#include "jotson/parser.hpp"
#include "jotson/printer.hpp"
#include "jotson/query.hpp"

void handle(std::string_view text) {
  try {
    jotson::Json doc = jotson::Parser(text).parse();  // text 必须在 parse() 期间有效

    if (const jotson::Json* host = doc.find("host")) {
      if (const auto* s = std::get_if<std::string>(&host->value)) {
        // *s
      }
    }

    if (const jotson::Json* pins = doc.find("pins")) {
      if (const auto* arr = std::get_if<jotson::Json::Array>(&pins->value)) {
        for (const jotson::Json& item : *arr) {
          if (const auto* n = std::get_if<double>(&item.value)) {
            // *n
          }
        }
      }
    }

    std::string err;
    if (const jotson::Json* v = jotson::query(doc, ".wifi.ssid", err)) {
      // 用 *v
    }

    std::string out = jotson::print_compact(doc);
  } catch (const jotson::JsonError& e) {
    // e.line / e.column / e.what()
  }
}
```

- `find(key)` 只对 object 生效，`at_index(i)` 只对 array 生效，类型不符返回 `nullptr`
- 取具体类型用 `std::get_if<T>(&node->value)`，避免 `std::get` 抛 `bad_variant_access`
- `query(root, path, error)` 失败返回 `nullptr`，原因写入 `error`
- 打印大文档时可传 `reserve_hint` 减少输出扩容：`print_compact(value, input.size() * 3 / 5)`

完整示例见 `examples/parse_config.cpp`，`make` 后可运行 `./build/jotson_example`（CMake）或自行编译。

## ESP32 / 嵌入式

把 `include/json/` 和 `src/*.cpp`（不含 `main.cpp`）做成 ESP-IDF component：

```cmake
# components/jotson/CMakeLists.txt
idf_component_register(
    SRCS "src/value.cpp" "src/lexer.cpp" "src/parser.cpp"
         "src/printer.cpp" "src/query.cpp"
    INCLUDE_DIRS "include")
```

主组件加 `REQUIRES jotson`。Arduino-ESP32 放到 `lib/jotson/src/` 即可。

四个注意事项：

1. **异常**：实现依赖 `throw JsonError`，`-fno-exceptions` 无法编译。ESP-IDF 默认关闭异常，需要在 `sdkconfig` 打开 `CONFIG_COMPILER_CXX_EXCEPTIONS=y`。
2. **C++ 标准**：代码使用 C++20 的 `operator== = default`；只支持 C++17 的工具链需改成手写比较。浮点 `std::from_chars/to_chars` 需要 GCC 11+（ESP-IDF 5.x ✅，Arduino-ESP32 2.x ❌）。
3. **栈深度**：`kMaxDepth = 512`，而 MCU 任务栈通常只有几 KB。建议把 `include/json/parser.hpp` 中的 `kMaxDepth` 调到 32–64。
4. **内存**：`sizeof(jotson::Json) = 32` 字节/节点 + 字符串/vector 堆分配，输入还需整块驻留内存。适合几 KB 的配置/消息，不适合大 JSON。

## 性能

`tests/sample-1m.json`（1,000,045 行，18.35 MB，`-O2`，Apple M1 Pro）：

| 操作 | 优化前 | 现在 |
|---|---|---|
| 进程内只解析 | 61 ms | ~50 ms |
| 解析 + compact | 97 ms | ~68 ms |
| 解析 + pretty | 108 ms | ~75 ms |
| CLI compact | 170 ms | ~81 ms |
| CLI pretty | 180 ms | ~86 ms |
| CLI query | 130 ms | ~64 ms |

10k 行：CLI compact 约 3.5 ms，stdin 约 3.7 ms。解析吞吐约 350–370 MB/s；峰值内存约 84–91 MiB。

主要优化：按大小一次读取文件、stdio 分块读 stdin、容器预留、Printer 顺序写入缓冲、字符串批量转义、字符串 SWAR 扫描、整数快路径。详细记录见
`discuss/2026-12-03-performance-optimization.md`。

## 目录结构

```
include/json/   公开头文件（value / error / lexer / parser / printer / query）
src/            实现与 CLI（main.cpp）
tests/          单元测试与测试数据
examples/       库调用示例
cmake/          CMake package 配置模板
```

## License

[MIT](LICENSE) © 2026 zhMoody
