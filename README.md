# Jotson

> 零依赖、GB/s 级查询、16 字节节点的 C++17 JSON 工具包

一个手写的 JSON 解析器，提供命令行工具 `jsonfmt` 和可复用库 `jotson`。
没有第三方依赖，没有运行时包袱，把速度、内存和可控性同时做到位。

## 为什么选 Jotson

- **快**：18.35 MB / 100 万行文档，进程内纯解析 **16–18 ms（约 1.0–1.1 GB/s）**
- **省内存**：`Node` 固定 **16 字节**，容器是 arena 内的连续数组；查询只物化命中子树，峰值 RSS **19 MiB**
- **零拷贝**：无转义字符串直接指向输入 buffer，不复制一个字节
- **零依赖**：只要 C++17 标准库；头文件 + 几个 `.cpp` 就能放进任何工程
- **查询不建整棵树**：`jsonfmt -q` 沿路径扫描，兄弟值只校验、不落节点
- **大文件单点查询**：SIMD 结构索引 + unchecked 快路径，154 MB 订单取 `.orders[75000]` 约 **31–37 ms（4.2–4.9 GB/s）**，首元素约 29–34 ms
- **单遍处理**：`parse_sax` 边读边回调，147 MB 订单聚合 **160 ms / 149 MiB RSS**
- **流式 NDJSON**：`parse_ndjson` 逐行读取，147 MB 日志 **182 ms / 1.9 MiB RSS**
- **并行 NDJSON**：8 线程 **30 ms**，单线程 149 ms，约 **5.0×**
- **稳**：SAX/DOM 差分、SIMD/标量差分、on-demand 快慢路径差分、边界用例、UBSan；错误带行列号，失败抛 `JsonError`
- **MIT**：随便用、随便改、随便商用

## 性能

`tests/sample-1m.json`：1,000,045 行、18.35 MB，Apple M1 Pro。
CLI 使用 Makefile 默认 `-O2`；进程内数字使用 `-O3 -DNDEBUG`。

| 场景 | 耗时 | 吞吐 / 内存 |
|---|---|---|
| 进程内纯解析（unique keys） | **16–18 ms** | 约 1.0–1.1 GB/s |
| 进程内解析 + compact | 31 ms | — |
| 进程内解析 + pretty | 36 ms | — |
| CLI compact（含读文件、输出） | 约 50 ms | — |
| CLI pretty（含读文件、输出） | 约 50 ms | — |
| CLI 查询（默认完整校验） | 约 20 ms | 19 MiB RSS |

147 MB / 150,000 条订单的补充数据：

| 场景 | 结果 |
|---|---|
| DOM 解析 + 聚合（unique keys） | 约 170 ms / 412–414 MiB |
| DOM 解析 + 聚合（严格模式） | 约 199 ms / 414 MiB |
| SAX + 聚合 | 160 ms / 149 MiB |
| 单点查询（unchecked） | 31–37 ms / 186 MiB |
| 单点查询（完整校验） | 约 134 ms / 149 MiB |

## 构建

### Make

```bash
make          # 生成 CLI：./jsonfmt
make test     # 运行全部测试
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
./jsonfmt sample.json                        # 格式化输出
./jsonfmt -c sample.json                     # 紧凑输出
cat sample.json | ./jsonfmt                  # 从 stdin 读
./jsonfmt -q '.users[0].name' sample.json    # on-demand 路径查询
./jsonfmt -q '.orders[75000]' -u orders.json # 大文件单点查询，关闭全量校验
./jsonfmt -h
```

| 选项 | 说明 |
|---|---|
| `-c`, `--compact` | 紧凑输出 |
| `-q PATH`, `--query PATH` | 只查询路径命中的子树 |
| `-u`, `--unchecked` | 配合 `-q` 使用，跳过未命中部分的校验 |
| `-h`, `--help` | 帮助 |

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

把 `include/jotson/`（含 `detail/`）与 `src/*.cpp`（不含 `main.cpp`）加入自己的工程即可。

完整 API 使用说明见 **[doc/api.md](doc/api.md)**。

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

    // on-demand：不构建完整 DOM，只解析 .wifi.ssid 子树
    std::string query_error;
    jotson::Document selected =
        jotson::query_on_demand(text, ".wifi.ssid", query_error);
    if (query_error.empty()) {
      std::string out = jotson::print_compact(selected.root());
    }

    std::string out = jotson::print_compact(doc);
  } catch (const jotson::JsonError& e) {
    // e.line / e.column / e.what()
  }
}
```

- `Document` 持有输入 buffer 与 arena；可移动，不可拷贝，移动后节点指针仍有效
- `parse(std::string_view)` 复制输入；`parse(std::vector<char>)` 接管 buffer，零拷贝
- `query_on_demand` 同样提供 `string_view`（复制）和 `vector<char>`（接管）两个重载
- `query_on_demand` 查询失败返回空 `Document` 并写入 `error`；JSON 语法错误仍抛 `JsonError`
- `Node::find` 只对 object 生效，线性扫描并返回第一个匹配键；`Node::at` 只对 array 生效，越界或类型不符返回 `nullptr`
- `Node::elements()` / `Node::members()` 返回连续数组首指针；`size()` 返回元素/成员数
- `as_bool()` / `as_number()` / `as_string()` 是前置条件访问，先用 `is_*()` 判断
- 无转义字符串的生命周期与 `Document` 绑定：`Document` 活着，`string_view` 就有效
- `print_compact` / `print_pretty` 可传 `reserve_hint`：`print_compact(doc, input.size() * 3 / 5)`

完整示例见 `examples/parse_config.cpp`，CMake 构建后运行 `./build/jotson_example`。

### 解析选项

```cpp
jotson::ParseOptions options;
options.assume_unique_keys = true;   // 调用方保证每个 object 的键唯一

jotson::Document doc = jotson::parse(std::move(buffer), options);
```

- 默认 `false`，严格模式会检测并折叠重复键：保留首次出现的位置，最后一次的值生效
- `true` 时跳过重复键检测与合并，大对象更快；重复键会原样保留，`find` 结果与严格模式不同
- 只在数据可信、确实没有重复键时开启

## on-demand 查询

`query_on_demand` 是 Jotson 为“大文档、只取几个字段”准备的查询模式。
路径语法是 `.key` 与 `[N]` 的串联，例如 `.orders[0].pricing.total`。

```cpp
std::vector<char> buffer = read_file("config.json");
std::string error;
jotson::Document selected =
    jotson::query_on_demand(std::move(buffer), ".server.tls.cert", error);
if (error.empty()) {
  std::cout << jotson::print_compact(selected.root());
}
```

- 不构建完整 DOM，只把命中子树物化成 `Node`
- 兄弟值扫描后直接跳过，不分配、不拷贝
- 命中值仍在原输入 buffer 上解析，普通字符串保持零拷贝
- 默认完整校验 JSON，错误位置、重复键、转义键行为与完整解析一致
- 18.35 MB 文档查询进程内约 **15 ms**；CLI 含读文件与输出约 **20 ms**，峰值 RSS **19 MiB**

大文件只查一个位置时，可以关闭全量校验，启用 SIMD 快路径：

```cpp
jotson::QueryOptions options;
options.validate = false;  // 只遍历查询路径，不校验未命中部分

jotson::Document selected = jotson::query_on_demand(
    std::move(buffer), ".orders[75000]", error, options);
```

- `validate = false` 时使用 64 字节 SIMD 结构索引，跳过兄弟值不做语法校验
- 命中子树仍由 `parse` 完整校验，返回的 `Document` 本身合法
- 适合可信数据、大文件单点查询；未命中部分的错误不会被发现
- 重复键、转义键等边界会回退到标量完整校验路径
- 154 MB 订单实测：全量校验约 **134 ms**；快路径 `.orders[75000]` 约 **31–37 ms（4.2–4.9 GB/s）**，`.orders[0]` 约 29–34 ms，最后一个元素约 41–47 ms（3.3–3.8 GB/s）

## SAX 单遍聚合

不需要保留整棵树时，`parse_sax` 把 token 直接回调给业务代码：

```cpp
struct Revenue {
  double total = 0.0;
  void on_null() {}
  void on_bool(bool) {}
  void on_number(double value) { total += value; }
  void on_string(std::string_view) {}
  void on_object_begin() {}
  void on_object_key(std::string_view) {}
  void on_object_end() {}
  void on_array_begin() {}
  void on_array_end() {}
};

Revenue revenue;
jotson::parse_sax(text, revenue);
```

- 不建 DOM，内存与输入同阶
- 147 MB、150,000 条订单：DOM + 聚合约 170–199 ms / 412–414 MiB，SAX + 聚合 160 ms / 149 MiB
- 回调与 `parse` 共用同一套词法扫描，错误行列号一致
- `on_string` / `on_object_key` 的 `string_view` 只在下一次回调前有效；无转义时指向输入，有转义时指向解析器 scratch
- 重复键按输入原样逐个回调，不做合并

## 流式 NDJSON

日志、导出文件常是一行一个 JSON。`parse_ndjson` 从流里逐行读取，内存只与最长行有关：

```cpp
std::ifstream input("orders.ndjson", std::ios::binary);
jotson::parse_ndjson(input, revenue);
```

- 147 MB、150,000 行：**182 ms / 1.9 MiB RSS**
- 同样数据整块读入：148 ms / 149 MiB RSS
- 空行和纯空白行跳过，支持 `\n` / `\r\n`，错误行号是全局行号
- 每行完整校验，事件连续回调，不建 DOM；不提供文档边界
- 读取失败抛 `std::runtime_error`，JSON 语法错误抛 `JsonError`

## 并行 NDJSON

行与行独立，直接按行边界切给多线程：

```cpp
std::vector<Counter> parts =
    jotson::parse_ndjson_parallel(text, 8, [] { return Counter{}; });
Counter total = merge(parts);
```

- 147 MB、150,000 行：单线程 149 ms，8 线程 **30 ms**，约 **5.0×**
- `make_handler` 在工作线程启动前调用，每个线程使用独立 handler；调用方负责合并
- 输入只读，行不会被拆开；错误按输入顺序返回最早的一个，行号是全局行号
- `threads = 0` 自动取硬件并发数，并按输入大小约 256 KiB/线程封顶
- 手动编译时需要 `-pthread`；CMake 目标已自动链接线程库

## 架构

```text
输入 buffer（Document 持有）
      │
      ├─ 无转义字符串 ──────────────► Node.data 指向输入
      ├─ 转义字符串 ──► 解码到 arena ► Node.data 指向 arena
      │
arena（4 KiB 起步，按需倍增，单块上限 4 MiB）
      ├─ Node[]   连续数组元素
      └─ Member[] 连续 object 成员（key + Node）
```

- `Node`：16 字节，`Type` + union（double / uint64 bits / 数据指针）+ `uint32` 长度；bool 存 bits
- `Member`：64 位下 32 字节、32 位下 24 字节，`string_view key` + `Node value`
- 每个容器先在栈上小内联缓冲里收集，结束后一次性拷入 arena
- 字符串扫描使用 SWAR 8 字节；常见整数和简单小数走快路径，复杂数字回退到 `std::from_chars`
- 大文件 unchecked 查询使用 SIMD stage-1 结构索引，运行时选择 NEON / AVX2 / SSE2，其他平台回退标量
- 错误位置只在抛错时按字节 offset 反算行号/列号，正常路径不维护行列

## ESP32 / 嵌入式

把 `include/jotson/`（含 `detail/`）和 `src/*.cpp`（不含 `main.cpp`）做成 ESP-IDF component：

```cmake
# components/jotson/CMakeLists.txt
idf_component_register(
    SRCS "src/value.cpp" "src/parser.cpp"
         "src/printer.cpp" "src/query.cpp"
         "src/query_on_demand.cpp" "src/query_on_demand_fast.cpp"
         "src/structural_index.cpp"
    INCLUDE_DIRS "include")
```

主组件加 `REQUIRES jotson`。Arduino-ESP32 放到 `lib/jotson/src/` 即可。

集成要点：

1. **异常**：实现使用 `throw JsonError`，在 `sdkconfig` 打开 `CONFIG_COMPILER_CXX_EXCEPTIONS=y`
2. **C++ 标准**：C++17 即可；浮点 `std::from_chars/to_chars` 需要 GCC 11+（ESP-IDF 5.x 原生支持）
3. **栈深度**：`kMaxDepth = 512` 在 `include/jotson/detail/lexer.hpp`，可按任务栈大小调小
4. **内存**：`Node` 16 字节；`Member` 64 位 32 字节、32 位 24 字节；arena 从 4 KiB 块起步，单块上限 4 MiB
5. **零拷贝**：字符串指向输入 buffer，`Document` 同时持有输入与 arena，生命周期天然一致
6. **线程**：`parse_ndjson_parallel` 需要 `<thread>` 和线程库；不使用并行接口时无需开启

## 目录结构

```text
include/jotson/        公开头文件（value / error / parser / printer / query / sax / ndjson / ndjson_parallel）
include/jotson/detail/ 词法、路径、SIMD 结构索引等内部头文件
src/                   实现与 CLI（main.cpp）
tests/                 单元测试与测试数据
examples/              库调用示例
cmake/                 CMake package 配置模板
```

## License

[MIT](LICENSE) © 2026 zhMoody
