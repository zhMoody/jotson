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

`parse` 有两个重载：

```cpp
jotson::Document parse(std::string_view input);   // 复制输入
jotson::Document parse(std::vector<char> input);  // 接管输入，零拷贝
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
- 重复键：保留首次出现的位置，使用最后一次的值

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
- 扫描阶段仍完整校验 JSON：语法错误抛 `JsonError`，错误行列号与 `parse` 一致
- 查询失败返回空 `Document`（`root()` 为 null）并写入 `error`
- `vector<char>` 重载接管输入；`string_view` 重载复制输入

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
| `Document::root()` | 根节点 |
| `Document::source()` | 原始输入 |
| `Node::is_*()` / `as_*()` | 类型判断与访问 |
| `Node::find(key)` | object 按键查找，找不到返回 `nullptr` |
| `Node::at(index)` | array 按下标访问，越界返回 `nullptr` |
| `Node::size()` | array / object 元素数 |
| `Node::elements()` / `members()` | 连续元素 / 成员指针 |
| `query(node, path, error)` | 在 DOM 上按路径查询 |
| `query_on_demand(input, path, error)` | 只物化命中子树 |
| `print_compact(value, hint)` | 紧凑输出 |
| `print_pretty(value, indent, hint)` | 缩进输出 |
| `JsonError::line` / `column` | 错误位置 |

## 线程与并发

`Document` 和 `Node` 本身不包含共享可变状态，只读访问可以并发；各自独立的解析任务可以并行执行，不需要全局锁。

## 嵌套深度

默认上限 512 层，定义在 `src/parser.cpp` 和 `src/query_on_demand.cpp` 的 `kMaxDepth`。
嵌入式场景可以一起调小。
