#include "jotson/parser.hpp"

#include <cstring>
#include <deque>
#include <string_view>
#include <utility>
#include <vector>

#include "jotson/detail/lexer.hpp"
#include "jotson/value.hpp"

namespace jotson {
namespace {

using detail::is_alpha;
using detail::is_digit;
using detail::kMaxDepth;
using detail::Lexer;
using detail::Literal;

// 小容器内联缓冲：典型 object/array 在 8 个元素以内，避免堆分配。
template <typename T, std::size_t N>
class Scratch {
 public:
  // 复位计数但保留 overflow 容量，供同一深度的兄弟容器复用。
  void clear() {
    inline_size_ = 0;
    overflow_.clear();
  }

  T& grow() {
    if (inline_size_ < N) {
      return inline_[inline_size_++];
    }
    if (overflow_.empty()) {
      overflow_.reserve(N * 2);
    }
    overflow_.emplace_back();
    return overflow_.back();
  }

  void pop_back() {
    if (!overflow_.empty()) {
      overflow_.pop_back();
    } else if (inline_size_ != 0) {
      --inline_size_;
    }
  }

  std::size_t size() const { return inline_size_ + overflow_.size(); }

  T& at(std::size_t index) {
    return index < inline_size_ ? inline_[index]
                                : overflow_[index - inline_size_];
  }

  const T& at(std::size_t index) const {
    return index < inline_size_ ? inline_[index]
                                : overflow_[index - inline_size_];
  }

  void copy_to(T* out) const {
    if (inline_size_ != 0) {
      std::memcpy(out, inline_, inline_size_ * sizeof(T));
    }
    if (!overflow_.empty()) {
      std::memcpy(out + inline_size_, overflow_.data(),
                  overflow_.size() * sizeof(T));
    }
  }

 private:
  T inline_[N];
  std::size_t inline_size_ = 0;
  std::vector<T> overflow_;
};

// 按嵌套深度复用 scratch：deque 在尾部扩容不会使已有元素引用失效，
// 因此外层容器解析期间内层扩容是安全的。
template <typename T, std::size_t N>
Scratch<T, N>& acquire_scratch(std::deque<Scratch<T, N>>& pool,
                               std::size_t depth) {
  if (pool.size() <= depth) {
    pool.resize(depth + 1);
  }
  Scratch<T, N>& scratch = pool[depth];
  scratch.clear();
  return scratch;
}

class ParserImpl : private Lexer {
 public:
  ParserImpl(std::string_view input, Arena& arena, ParseOptions options = {})
      : Lexer(input),
        arena_(arena),
        assume_unique_keys_(options.assume_unique_keys) {}

  Node parse() {
    skip_whitespace();
    Node root;
    parse_value(root, 0);
    skip_whitespace();
    if (pos_ < input_.size()) {
      fail(pos_, "extra content after JSON value");
    }
    return root;
  }

  // on-demand 查询使用：从指定偏移解析单个值，不检查尾部内容。
  Node parse_at(std::size_t offset) {
    pos_ = offset;
    skip_whitespace();
    Node root;
    parse_value(root, 0);
    return root;
  }

 private:
  Arena& arena_;
  bool assume_unique_keys_ = false;
  std::deque<Scratch<Member, 8>> member_scratch_;
  std::deque<Scratch<Node, 8>> element_scratch_;

  // 词法器把转义字符串解码到 scratch_；DOM 需要把它复制进 arena 才能长期持有。
  std::string_view parse_arena_string() {
    const std::string_view value = parse_string();
    if (value.data() != scratch_.data()) {
      return value;
    }
    if (value.empty()) {
      return {};
    }
    char* out = arena_.allocate_array<char>(value.size());
    std::memcpy(out, value.data(), value.size());
    return {out, value.size()};
  }

  void parse_literal_node(Node& out) {
    switch (parse_literal()) {
      case Literal::True:
        out.set_bool(true);
        return;
      case Literal::False:
        out.set_bool(false);
        return;
      case Literal::Null:
        out.set_null();
        return;
    }
  }

  void parse_value(Node& out, int depth) {
    skip_whitespace();
    if (pos_ >= input_.size()) {
      fail(pos_, "unexpected token");
    }

    const char c = input_[pos_];
    switch (c) {
      case '{':
        if (depth >= kMaxDepth) {
          fail(pos_, "nesting too deep");
        }
        parse_object(out, depth);
        return;
      case '[':
        if (depth >= kMaxDepth) {
          fail(pos_, "nesting too deep");
        }
        parse_array(out, depth);
        return;
      case '"':
        out.set_string(parse_arena_string());
        return;
      case 't':
      case 'f':
      case 'n':
        parse_literal_node(out);
        return;
      case '}':
      case ']':
      case ':':
      case ',':
        fail(pos_, "unexpected token");
      default:
        break;
    }

    if (c == '-' || is_digit(c)) {
      out.set_number(parse_number());
      return;
    }
    if (is_alpha(c)) {
      parse_literal_node(out);
      return;
    }
    fail(pos_, "unexpected character");
  }

  void parse_object(Node& out, int depth) {
    ++pos_;  // '{'

    Scratch<Member, 8>& members = acquire_scratch(member_scratch_, depth);
    skip_whitespace();
    if (pos_ < input_.size() && input_[pos_] == '}') {
      ++pos_;
      out.set_object(nullptr, 0);
      return;
    }

    while (true) {
      skip_whitespace();
      if (pos_ >= input_.size() || input_[pos_] != '"') {
        fail(pos_, "expected object key");
      }
      const std::string_view key = parse_arena_string();

      skip_whitespace();
      if (pos_ >= input_.size() || input_[pos_] != ':') {
        fail(pos_, "expected ':' after object key");
      }
      ++pos_;

      Member& member = members.grow();
      member.key = key;
      parse_value(member.value, depth + 1);

      if (!assume_unique_keys_) {
        // 重复键保留首次出现的位置，就地替换值。
        bool replaced = false;
        const std::size_t count = members.size();
        for (std::size_t i = 0; i + 1 < count; ++i) {
          if (members.at(i).key == key) {
            members.at(i).value = member.value;
            replaced = true;
            break;
          }
        }
        if (replaced) {
          members.pop_back();
        }
      }

      skip_whitespace();
      if (pos_ >= input_.size()) {
        fail(pos_, "expected ',' or '}' in object");
      }
      const char separator = input_[pos_];
      if (separator == ',') {
        ++pos_;
        continue;
      }
      if (separator == '}') {
        ++pos_;
        break;
      }
      fail(pos_, "expected ',' or '}' in object");
    }

    Member* data = arena_.allocate_array<Member>(members.size());
    members.copy_to(data);
    out.set_object(data, members.size());
  }

  void parse_array(Node& out, int depth) {
    ++pos_;  // '['

    Scratch<Node, 8>& elements = acquire_scratch(element_scratch_, depth);
    skip_whitespace();
    if (pos_ < input_.size() && input_[pos_] == ']') {
      ++pos_;
      out.set_array(nullptr, 0);
      return;
    }

    while (true) {
      parse_value(elements.grow(), depth + 1);

      skip_whitespace();
      if (pos_ >= input_.size()) {
        fail(pos_, "expected ',' or ']' in array");
      }
      const char separator = input_[pos_];
      if (separator == ',') {
        ++pos_;
        continue;
      }
      if (separator == ']') {
        ++pos_;
        break;
      }
      fail(pos_, "expected ',' or ']' in array");
    }

    Node* data = arena_.allocate_array<Node>(elements.size());
    elements.copy_to(data);
    out.set_array(data, elements.size());
  }
};

}  // namespace

Document parse(std::vector<char> input) {
  return parse(std::move(input), ParseOptions{});
}

Document parse(std::vector<char> input, ParseOptions options) {
  Document document;
  document.input_ = std::move(input);

  const std::string_view view =
      document.input_.empty()
          ? std::string_view{}
          : std::string_view(document.input_.data(), document.input_.size());
  ParserImpl parser(view, document.arena_, options);
  document.root_ = parser.parse();
  return document;
}

Document parse(std::string_view input) {
  return parse(input, ParseOptions{});
}

Document parse(std::string_view input, ParseOptions options) {
  std::vector<char> buffer(input.begin(), input.end());
  return parse(std::move(buffer), options);
}

namespace detail {

Document parse_region(std::vector<char> input, std::size_t offset) {
  Document document;
  document.input_ = std::move(input);

  const std::string_view view =
      document.input_.empty()
          ? std::string_view{}
          : std::string_view(document.input_.data(), document.input_.size());
  ParserImpl parser(view, document.arena_);
  document.root_ = parser.parse_at(offset);
  return document;
}

}  // namespace detail

}  // namespace jotson
