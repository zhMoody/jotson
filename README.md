# Jotson

> a small, fast, dependency-free JSON toolkit

C++17 手写 JSON 解析器，提供命令行工具 `jsonfmt` 和可复用库 `jotson`。
核心是 **flat arena DOM + 零拷贝字符串 + SWAR 扫描**，无第三方依赖。

## 特性

- **扁平 DOM**：`Node` 固定 24 字节，容器是 arena 内的连续数组，没有每节点 `std::variant` / `vector`
- **零拷贝字符串**：无转义的字符串直接指向输入 buffer；只有含转义/`\u` 的字符串解码到 arena
- **arena 分配**：解析期间只做 bump 分配，析构整块释放
- object 保持键顺序，重复键保留首次出现位置、值以后者为准
- pretty（2 空格缩进）/ compact 输出
- 路径查询：`.users[0].name`
- 错误携带从 1 开始的行号和按字节计的列号
- 解析失败抛 `jotson::JsonError`，不会崩溃

## 限制

- 全量读入 + DOM，没有流式解析；内存约为输入的 3–4 倍
- 数字统一存 `double`，不保留任意精度
- 不支持注释、JSON5、BOM
- 容器嵌套上限 512 层（嵌入式场景建议调低，见下文）
- 新代码，生产使用前请做充分测试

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
c++ -std=c++17 -Iinclude your_app.cpp -L. -ljotson
```

### 直接拷贝源码

把 `include/jotson/` 与 `src/*.cpp`（不含 `main.cpp`）加入自己的工程即可。

## API 示例

```cpp
#include <cstdint>
#include <string>
#include <string_view>

#include "jotson/parser.hpp"
#include "jotson/printer.hpp"
#include "jotson/query.hpp"

void handle(std::string_view text) {
  try {
    // 拷贝输入；若已有 std::vector<char>，用 parse(std::move(buffer)) 零拷贝接管
    jotson::Document doc = jotson::parse(text);
    const jotson::Node& root = doc.root();

    if (const jotson::Node* host = root.find("host");
        host != nullptr && host->is_string()) {
      std::string_view name = host->as_string();
    }

    if (const jotson::Node* pins = root.find("pins");
        pins != nullptr && pins->is_array()) {
      for (std::uint32_t i = 0; i < pins->size(); ++i) {
        const jotson::Node* item = pins->at(i);
        if (item != nullptr && item->is_number()) {
          double value = item->as_number();
        }
      }
    }

    std::string error;
    if (const jotson::Node* v = jotson::query(doc, ".wifi.ssid", error)) {
      // 用 *v
    }

    std::string out = jotson::print_compact(doc);
  } catch (const jotson::JsonError& e) {
    // e.line / e.column / e.what()
  }
}
```

- `Document` 持有输入 buffer 与 arena；可移动，不可拷贝
- `parse(std::string_view)` 会复制输入；`parse(std::vector<char>)` 接管 buffer，避免拷贝
- `Node::find` 只对 object 生效，`Node::at` 只对 array 生效，类型不符返回 `nullptr`
- `as_bool()` / `as_number()` / `as_string()` 是前置条件访问，先用 `is_*()` 判断
- 无转义字符串的生命周期与 `Document` 绑定，不要保存 `string_view` 超过 `Document`
- 打印大文档时可传 `reserve_hint`：`print_compact(doc, input.size() * 3 / 5)`

完整示例见 `examples/parse_config.cpp`，CMake 构建后运行 `./build/jotson_example`。

## 架构

```
输入 buffer（Document 持有）
      │
      ├─ 无转义字符串 ──────────────► Node.string 指向输入
      ├─ 转义字符串 ──► 解码到 arena ► Node.string 指向 arena
      │
arena（4 KiB 起步，倍增到 4 MiB）
      ├─ Node[]   连续数组元素
      └─ Member[] 连续 object 成员（key + Node）
```

- `Node`：24 字节，`Type` + union（bool / double / string_view / 数组/对象指针）
- `Member`：40 字节，`string_view key` + `Node value`
- 解析器用 SWAR（8 字节）扫描字符串，常见整数和简单小数走快路径
- 错误位置只在抛错时按字节 offset 反算行号/列号，正常路径不维护行列

## ESP32 / 嵌入式

把 `include/jotson/` 和 `src/*.cpp`（不含 `main.cpp`）做成 ESP-IDF component：

```cmake
# components/jotson/CMakeLists.txt
idf_component_register(
    SRCS "src/value.cpp" "src/parser.cpp"
         "src/printer.cpp" "src/query.cpp"
    INCLUDE_DIRS "include")
```

主组件加 `REQUIRES jotson`。Arduino-ESP32 放到 `lib/jotson/src/` 即可。

注意事项：

1. **异常**：实现依赖 `throw JsonError`，`-fno-exceptions` 无法编译。ESP-IDF 默认关闭异常，需要在 `sdkconfig` 打开 `CONFIG_COMPILER_CXX_EXCEPTIONS=y`。
2. **C++ 标准**：C++17 即可；浮点 `std::from_chars/to_chars` 需要 GCC 11+（ESP-IDF 5.x ✅，Arduino-ESP32 2.x ❌）。
3. **栈深度**：`kMaxDepth = 512` 在 `src/parser.cpp`，MCU 任务栈通常只有几 KB，建议调到 32–64。
4. **内存**：`Node` 24 字节 + `Member` 40 字节；arena 从 4 KiB 块起步、倍增到 4 MiB。输入需要整块驻留。适合几 KB 到几 MB 的配置/消息，不适合大文件。
5. **零拷贝**：字符串可能指向输入 buffer，`Document` 必须比所有 `Node` / `string_view` 活得久。

## 性能

`tests/sample-1m.json`（1,000,045 行，18.35 MB，Apple M1 Pro，`-O2`）：

| 操作 | 旧 DOM 核心 | flat core |
|---|---|---|
| 进程内只解析 | 50 ms / ~0.37 GB/s | **~18 ms / ~1.0 GB/s** |
| 解析 + compact | 68 ms | ~34 ms |
| 解析 + pretty | 75 ms | ~41 ms |
| CLI compact | 81 ms | **47 ms** |
| CLI pretty | 86 ms | **53 ms** |
| CLI query | 64 ms | **30 ms** |

10k 行：CLI compact 约 3.8 ms。峰值内存从 84–91 MiB 降到约 60–67 MiB。

优化记录见 `discuss/2026-12-03-flat-core-rewrite.md`；上一代核心的优化记录见
`discuss/2026-12-03-performance-optimization.md`。

## 目录结构

```
include/jotson/  公开头文件（value / error / parser / printer / query）
src/             实现与 CLI（main.cpp）
tests/           单元测试与测试数据
examples/        库调用示例
cmake/           CMake package 配置模板
```

## License

[MIT](LICENSE) © 2026 zhMoody
