# Jotson API 使用指南

本文说明如何在 C++ 工程中使用 `jotson`。CLI 用法见 [README](../README.md)。

## 引入

### CMake

```cmake
add_subdirectory(path/to/jotson)
target_link_libraries(your_app PRIVATE jotson::jotson)
```

或安装后：

```bash
cmake --install build --prefix /opt/jotson
```

```cmake
find_package(jotson 0.1 CONFIG REQUIRED)
target_link_libraries(your_app PRIVATE jotson::jotson)
```

### Makefile / 手动编译

```bash
make lib
c++ -std=c++17 -Iinclude your_app.cpp -L. -ljotson
```

### 直接拷贝源码

把 `include/jotson/` 和 `src/*.cpp`（不含 `main.cpp`）加入工程即可。只要 C++17，无第三方依赖。

## 快速开始

```cpp
#include <iostream>
#include <string>

#include "jotson/error.hpp"
#include "jotson/parser.hpp"
#include "jotson/printer.hpp"
#include "jotson/query.hpp"

int main() {
  const std::string text = R"({"name":"jotson","version":1,"tags":["json","cpp"]})";

  try {
    jotson::Document doc = jotson::parse(text);
    const jotson::Node& root = doc.root();

    const jotson::Node* name = root.find("name");
    if (name != nullptr && name->is_string()) {
      std::cout << name->as_string() << "\n";  // jotson
    }

    std::cout << jotson::print_pretty(doc) << "\n";
  } catch (const jotson::JsonError& e) {
    std::cerr << e.line << ":" << e.column << ": " << e.what() << "\n";
    return 1;
  }
}
```

## 输入与生命周期

`parse` 在每个输入形式下各有两个重载：

```cpp
jotson::Document parse(std::string_view input);   // 复制输入
jotson::Document parse(std::vector<char> input);  // 接管输入，零拷贝

jotson::Document parse(std::string_view input, jotson::ParseOptions options);
jotson::Document parse(std::vector<char> input, jotson::ParseOptions options);
```

- `Document` 持有输入 buffer 和 arena，**可移动、不可拷贝**
- 无转义字符串直接指向输入 buffer，转义字符串解码后放进 arena
- 所有 `Node` 和字符串 `string_view` 的生命周期都绑定到 `Document`
- `Document` 移动后，内部 buffer 和 arena 的地址不变，节点指针仍然有效

```cpp
std::vector<char> buffer = read_file("config.json");
jotson::Document doc = jotson::parse(std::move(buffer));  // 不再复制文件内容
std::string_view source = doc.source();                    // 整份输入
```

不要保存 `string_view` 超过 `Document` 的生命周期。

### 唯一键快速路径

已知输入的 object 不会有重复键时，可以跳过重复键检测：

```cpp
jotson::ParseOptions options;
options.assume_unique_keys = true;

jotson::Document doc = jotson::parse(std::move(buffer), options);
```

- 默认 `false`，严格模式会合并重复键：保留首次出现的位置，使用最后一次的值
- 开启后不扫描、不合并，object 的键按输入原样保留
- 调用方承诺键唯一；若输入违反承诺，重复键会同时存在，`find` 返回第一次出现的值
- 大对象收益明显：147 MB、150,000 条订单的实测解析从约 200 ms 降到约 164 ms

## 读取节点

```cpp
const jotson::Node& node = doc.root();

node.is_null();
node.is_bool();
node.is_number();
node.is_string();
node.is_array();
node.is_object();

node.as_bool();
node.as_number();   // 统一为 double
node.as_string();   // std::string_view
node.size();        // array / object 的元素数，其他类型为 0
```

`as_*()` 是前置条件访问，先判断类型。

## 数组

```cpp
if (const jotson::Node* tags = root.find("tags");
    tags != nullptr && tags->is_array()) {
  for (std::uint32_t i = 0; i < tags->size(); ++i) {
    const jotson::Node* item = tags->at(i);  // 越界或类型不符返回 nullptr
    if (item != nullptr && item->is_string()) {
      std::cout << item->as_string() << "\n";
    }
  }
}
```

也可以直接拿连续元素指针：

```cpp
const jotson::Node* elements = array.elements();
```

## 对象

```cpp
if (const jotson::Node* user = root.find("user");
    user != nullptr && user->is_object()) {
  const jotson::Member* members = user->members();
  for (std::uint32_t i = 0; i < user->size(); ++i) {
    std::string_view key = members[i].key;
    const jotson::Node& value = members[i].value;
  }
}
```

- 键顺序保持输入顺序
- 重复键（默认严格模式）：保留首次出现的位置，使用最后一次的值
- 开启 `assume_unique_keys` 后不合并重复键

## 路径查询

```cpp
std::string error;
const jotson::Node* value = jotson::query(doc, ".user.tags[0]", error);
if (value == nullptr) {
  std::cerr << error << "\n";  // 找不到键 / 下标越界 / 路径语法错误
}
```

- 路径由 `.key` 和 `[N]` 串联
- `query` 只在已经解析好的 DOM 上查找，不重新扫描输入
- 失败时返回 `nullptr`，原因写入 `error`（入口会先清空）

## On-demand 查询

不想为整份文档构建 DOM 时使用：

```cpp
std::vector<char> buffer = read_file("config.json");  // 用户自己的读取函数
std::string error;
jotson::Document selected =
    jotson::query_on_demand(std::move(buffer), ".user.tags[0]", error);

if (!error.empty()) {
  std::cerr << "查询失败: " << error << "\n";
} else {
  std::cout << jotson::print_compact(selected.root()) << "\n";
}
```

- 只把命中子树解析成 `Node`，兄弟值扫描后直接跳过
- 命中值仍在原输入 buffer 上解析，普通字符串保持零拷贝
- 默认完整校验 JSON：语法错误抛 `JsonError`，错误行列号与 `parse` 一致
- 查询失败返回空 `Document`（`root()` 为 null）并写入 `error`
- `vector<char>` 重载接管输入；`string_view` 重载复制输入

### 大文件单点查询

大输入只想取一个路径时，可以关闭全量校验，使用 SIMD 结构索引：

```cpp
jotson::QueryOptions options;
options.validate = false;

jotson::Document selected =
    jotson::query_on_demand(std::move(buffer), ".orders[75000]", error, options);
```

- `validate = true`（默认）：完整校验整份输入，语义与 `parse` 一致
- `validate = false`：只遍历查询路径，跳过兄弟值；命中子树仍由 `parse` 完整校验
- 未命中部分的语法错误不会被发现，适合可信输入
- 重复键按首次命中处理；转义键、重复键探测失败等边界会回退到标量完整校验
- `validate = false` 且输入足够大时启用 64 字节 SIMD 结构索引；NEON / AVX2 / SSE2 自动选择，没有 SIMD 或输入过小时退回标量路径
- 154 MB 订单实测（Apple M1 Pro）：标量全量校验约 145–175 ms；快路径 `.orders[75000]` 约 35–37 ms（4.2–4.4 GB/s），`.orders[0]` 约 29–34 ms，最后一个元素约 41–47 ms（3.3–3.8 GB/s）

## SAX 单遍解析

不需要 DOM、只想边读边算时使用 `parse_sax`：

```cpp
#include "jotson/sax.hpp"

struct Counter {
  std::uint64_t numbers = 0;
  double sum = 0.0;

  void on_null() {}
  void on_bool(bool) {}
  void on_number(double value) { ++numbers; sum += value; }
  void on_string(std::string_view) {}
  void on_object_begin() {}
  void on_object_key(std::string_view) {}
  void on_object_end() {}
  void on_array_begin() {}
  void on_array_end() {}
};

Counter counter;
jotson::parse_sax(document_text, counter);
```

Handler 需要实现上面九个方法，按 JSON 出现顺序同步回调：

- `on_string` / `on_object_key` 的 `string_view` 只在下一次回调前有效：无转义时指向输入，有转义时指向解析器内部 scratch。需要保留就当场拷贝。
- 重复键按输入原样逐个回调，不做合并
- 语法错误抛 `JsonError`，行列号与 `parse` 一致
- 嵌套深度上限同样为 512
- 不持有输入，调用方自己保证 `document_text` 的生命周期
- 147 MB、150,000 条订单的实测：DOM + 聚合约 172–199 ms / 414 MiB RSS，SAX + 聚合约 160 ms / 149 MiB RSS

## NDJSON / JSON Lines

每行一个 JSON 值时，用 `parse_ndjson` 流式处理：

```cpp
#include <fstream>

#include "jotson/ndjson.hpp"

std::ifstream input("orders.ndjson", std::ios::binary);
Counter counter;                 // 与 parse_sax 相同的 handler
jotson::parse_ndjson(input, counter);
```

也可以直接传内存中的 `std::string_view` 或 `std::vector<char>`：

```cpp
jotson::parse_ndjson(text, counter);
jotson::parse_ndjson(buffer, counter);
```

- 每行必须是一个完整 JSON 值；空行和纯空白行跳过
- 支持 `\n` 和 `\r\n`；文件末尾没有换行的最后一行也会解析
- 所有行的事件连续回调给同一个 handler，不提供文档边界
- 语法错误的行号是整个流的 1-based 行号
- 流式重载每次只保留当前行，内存与最长行同阶
- 147 MB、150,000 行实测：流式 182 ms / 1.9 MiB RSS；整块读入 148 ms / 149 MiB RSS

## 并行 NDJSON

行与行之间独立，可以多线程解析：

```cpp
#include "jotson/ndjson_parallel.hpp"

std::vector<Counter> parts =
    jotson::parse_ndjson_parallel(text, 8, [] { return Counter{}; });

Counter total = merge(parts);  // 调用方合并各线程结果
```

- `make_handler` 在工作线程启动前调用 `threads` 次，每个线程拿到独立 handler
- `threads == 0` 时按 `hardware_concurrency` 自动取值，并按约 256 KiB/线程封顶
- 每个线程只写自己的 handler，输入只读；handler 之间不要共享可变状态
- 切分点只在换行之后，行不会被拆开
- 错误按输入顺序返回最早的一个，行号是整个流的全局行号
- 147 MB、150,000 行、8 线程实测：**30 ms**，单线程 149 ms，约 **5.0×**
- 输出是每个线程的 handler 向量，聚合、统计等合并逻辑由调用方决定
- 小输入建议 `threads = 1`，避免线程创建开销
- 手动编译时链接 `-pthread`；CMake 目标已自动带上 `Threads::Threads`

## 输出

```cpp
std::string compact = jotson::print_compact(doc);
std::string pretty = jotson::print_pretty(doc);
std::string four_spaces = jotson::print_pretty(doc, 4);

// 也可以直接打印单个节点
std::string value = jotson::print_compact(*node);
```

大文档可传预留大小，减少输出 buffer 扩容：

```cpp
std::string out = jotson::print_compact(doc, doc.source().size() * 3 / 5);
```

数字使用最短往返表示，整数值不带 `.0`，保留 `-0`。

## 错误处理

所有解析和扫描错误都抛 `jotson::JsonError`：

```cpp
struct JsonError : std::runtime_error {
  std::size_t line;    // 从 1 开始
  std::size_t column;  // 从 1 开始，按字节计
  const char* what() const noexcept;
};
```

- 查询失败不抛异常，通过 `error` 字符串返回
- 路径查询返回 `nullptr`；on-demand 返回空 `Document`
- 实现依赖异常，编译时不要加 `-fno-exceptions`

## 手动构造节点

`Node::make_*` 可以构造独立节点；数组和对象需要 `Arena` 提供连续存储：

```cpp
jotson::Arena arena;
jotson::Node* items = arena.allocate_array<jotson::Node>(2);
items[0] = jotson::Node::make_number(1.0);
items[1] = jotson::Node::make_string("two");

jotson::Node array = jotson::Node::make_array(items, 2);
std::string out = jotson::print_compact(array);  // [1,"two"]
```

字符串的生命周期由调用方保证，零拷贝节点不会接管 `string_view`。

## API 速查

| 接口 | 说明 |
|---|---|
| `parse(string_view)` | 复制输入并解析 |
| `parse(vector<char>)` | 接管输入并解析，零拷贝 |
| `parse(input, ParseOptions)` | 带选项解析，可跳过重复键检测 |
| `Document::root()` | 根节点 |
| `Document::source()` | 原始输入 |
| `Node::is_*()` / `as_*()` | 类型判断与访问 |
| `Node::find(key)` | object 按键查找，找不到返回 `nullptr` |
| `Node::at(index)` | array 按下标访问，越界返回 `nullptr` |
| `Node::size()` | array / object 元素数 |
| `Node::elements()` / `members()` | 连续元素 / 成员指针 |
| `query(node, path, error)` | 在 DOM 上按路径查询 |
| `query_on_demand(input, path, error)` | 只物化命中子树，默认完整校验 |
| `query_on_demand(input, path, error, QueryOptions)` | `validate=false` 启用 SIMD 单点快路径 |
| `parse_sax(input, handler)` | 单遍事件式解析，不建 DOM |
| `parse_ndjson(input, handler)` | NDJSON 逐行解析，流式内存有界 |
| `parse_ndjson_parallel(input, threads, factory)` | 多线程 NDJSON，返回每线程 handler |
| `print_compact(value, hint)` | 紧凑输出 |
| `print_pretty(value, indent, hint)` | 缩进输出 |
| `JsonError::line` / `column` | 错误位置 |

## 线程与并发

`Document` 和 `Node` 本身不包含共享可变状态，只读访问可以并发；各自独立的解析任务可以并行执行，不需要全局锁。

## 嵌套深度

默认上限 512 层，定义在 `src/parser.cpp` 和 `src/query_on_demand.cpp` 的 `kMaxDepth`。
嵌入式场景可以一起调小。
