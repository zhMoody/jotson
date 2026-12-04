#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <type_traits>
#include <vector>

namespace jotson {

enum class Type : std::uint8_t { Null, Bool, Number, String, Array, Object };

struct Node;
struct Member;

// 扁平 DOM 节点：16 字节（yyjson 同级）。
// 无转义的字符串指向输入 buffer，不拷贝。
struct Node {
  union {
    double number;
    std::uint64_t bits;
    const void* data;
  };
  std::uint32_t length;
  Type type;
  std::uint8_t reserved[3];

  Node() : bits(0), length(0), type(Type::Null), reserved{} {}

  void set_null() {
    bits = 0;
    length = 0;
    type = Type::Null;
  }
  void set_bool(bool value) {
    bits = value ? 1 : 0;
    length = 0;
    type = Type::Bool;
  }
  void set_number(double value) {
    number = value;
    length = 0;
    type = Type::Number;
  }
  void set_string(std::string_view value) {
    data = value.data();
    length = static_cast<std::uint32_t>(value.size());
    type = Type::String;
  }
  void set_array(Node* value, std::size_t size) {
    data = value;
    length = static_cast<std::uint32_t>(size);
    type = Type::Array;
  }
  void set_object(Member* value, std::size_t size) {
    data = value;
    length = static_cast<std::uint32_t>(size);
    type = Type::Object;
  }

  static Node make_null() { return Node(); }

  static Node make_bool(bool value) {
    Node node;
    node.set_bool(value);
    return node;
  }

  static Node make_number(double value) {
    Node node;
    node.set_number(value);
    return node;
  }

  static Node make_string(std::string_view value) {
    Node node;
    node.set_string(value);
    return node;
  }

  static Node make_array(Node* value, std::size_t size) {
    Node node;
    node.set_array(value, size);
    return node;
  }

  static Node make_object(Member* value, std::size_t size) {
    Node node;
    node.set_object(value, size);
    return node;
  }

  bool is_null() const { return type == Type::Null; }
  bool is_bool() const { return type == Type::Bool; }
  bool is_number() const { return type == Type::Number; }
  bool is_string() const { return type == Type::String; }
  bool is_array() const { return type == Type::Array; }
  bool is_object() const { return type == Type::Object; }

  bool as_bool() const { return bits != 0; }
  double as_number() const { return number; }
  std::string_view as_string() const {
    return {static_cast<const char*>(data), length};
  }

  const Node* elements() const {
    return type == Type::Array ? static_cast<const Node*>(data) : nullptr;
  }
  const Member* members() const {
    return type == Type::Object ? static_cast<const Member*>(data) : nullptr;
  }

  std::uint32_t size() const {
    return (type == Type::Array || type == Type::Object) ? length : 0;
  }

  // 仅当自身类型匹配且下标有效时返回元素，否则返回 nullptr。
  const Node* at(std::size_t index) const {
    if (type != Type::Array || index >= length) {
      return nullptr;
    }
    return elements() + index;
  }

  // 仅当自身是 object 时查找；找不到返回 nullptr。
  const Node* find(std::string_view key) const;
};

static_assert(sizeof(Node) == 16, "Node must stay 16 bytes");
static_assert(std::is_trivially_copyable_v<Node>,
              "Node must be trivially copyable for arena bulk copies");

struct Member {
  std::string_view key;
  Node value;
};
// 64 位平台 Member 为 32 字节，32 位平台 string_view 为 8 字节、Member 为 24 字节。
// 这里只约束 key + value 无额外 padding，不把具体数据模型写死。
static_assert(sizeof(Member) == sizeof(std::string_view) + sizeof(Node),
              "Member must hold a key and a value without padding");

inline const Node* Node::find(std::string_view key) const {
  if (type != Type::Object) {
    return nullptr;
  }
  const Member* data = members();
  for (std::uint32_t i = 0; i < length; ++i) {
    if (data[i].key == key) {
      return &data[i].value;
    }
  }
  return nullptr;
}

// 只增不减的 bump allocator；Document 析构时整块释放。
class Arena {
 public:
  Arena() = default;
  Arena(Arena&&) noexcept = default;
  Arena& operator=(Arena&&) noexcept = default;
  Arena(const Arena&) = delete;
  Arena& operator=(const Arena&) = delete;

  void* allocate(std::size_t size,
                 std::size_t alignment = alignof(std::max_align_t));

  template <typename T>
  T* allocate_array(std::size_t count) {
    if (count == 0) {
      return nullptr;
    }
    return static_cast<T*>(allocate(sizeof(T) * count, alignof(T)));
  }

 private:
  struct Block {
    std::unique_ptr<char[]> data;
    std::size_t capacity = 0;
    std::size_t used = 0;
  };

  static constexpr std::size_t kInitialBlockSize = 1 << 12;
  static constexpr std::size_t kMaxBlockSize = 1 << 22;

  void add_block(std::size_t minimum);

  std::vector<Block> blocks_;
};

class Document;

struct ParseOptions;

Document parse(std::vector<char> input);
Document parse(std::vector<char> input, ParseOptions options);

namespace detail {

// 库内部接口：解析 input 中 offset 处的单个 JSON 值，不检查尾部内容。
// 调用方负责保证该位置开始是一个合法且完整的值（例如 on-demand 查询）。
Document parse_region(std::vector<char> input, std::size_t offset);

}  // namespace detail

// 一份解析后的文档：持有输入 buffer 与 arena，字符串可能指向二者。
// 可移动；移动后节点指针仍有效。
class Document {
 public:
  Document() = default;
  Document(Document&&) noexcept = default;
  Document& operator=(Document&&) noexcept = default;
  Document(const Document&) = delete;
  Document& operator=(const Document&) = delete;

  const Node& root() const { return root_; }
  std::string_view source() const {
    return {input_.data(), input_.size()};
  }

 private:
  friend Document parse(std::vector<char> input);
  friend Document parse(std::vector<char> input, ParseOptions options);
  friend Document detail::parse_region(std::vector<char> input,
                                       std::size_t offset);

  std::vector<char> input_;
  Arena arena_;
  Node root_;
};

}  // namespace jotson
