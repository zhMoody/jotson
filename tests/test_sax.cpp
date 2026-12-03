#include <cstddef>
#include <cstring>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "jotson/error.hpp"
#include "jotson/parser.hpp"
#include "jotson/printer.hpp"
#include "jotson/sax.hpp"
#include "jotson/value.hpp"
#include "test_support.hpp"

using jotson::Document;
using jotson::Node;

namespace {

struct Event {
  enum class Kind {
    Null,
    Bool,
    Number,
    String,
    ObjectBegin,
    Key,
    ObjectEnd,
    ArrayBegin,
    ArrayEnd
  };

  Kind kind = Kind::Null;
  bool boolean = false;
  double number = 0.0;
  std::string text;
};

class Recorder {
 public:
  std::vector<Event> events;

  void push(Event::Kind kind) {
    Event event;
    event.kind = kind;
    events.push_back(std::move(event));
  }

  void on_null() { push(Event::Kind::Null); }
  void on_bool(bool value) {
    Event event;
    event.kind = Event::Kind::Bool;
    event.boolean = value;
    events.push_back(std::move(event));
  }
  void on_number(double value) {
    Event event;
    event.kind = Event::Kind::Number;
    event.number = value;
    events.push_back(std::move(event));
  }
  void on_string(std::string_view value) {
    Event event;
    event.kind = Event::Kind::String;
    event.text = std::string(value);
    events.push_back(std::move(event));
  }
  void on_object_begin() { push(Event::Kind::ObjectBegin); }
  void on_object_key(std::string_view value) {
    Event event;
    event.kind = Event::Kind::Key;
    event.text = std::string(value);
    events.push_back(std::move(event));
  }
  void on_object_end() { push(Event::Kind::ObjectEnd); }
  void on_array_begin() { push(Event::Kind::ArrayBegin); }
  void on_array_end() { push(Event::Kind::ArrayEnd); }
};

class IgnoreHandler {
 public:
  void on_null() {}
  void on_bool(bool) {}
  void on_number(double) {}
  void on_string(std::string_view) {}
  void on_object_begin() {}
  void on_object_key(std::string_view) {}
  void on_object_end() {}
  void on_array_begin() {}
  void on_array_end() {}
};

// 用 SAX 事件重建一棵独立 DOM，作为与 parse 对比的 oracle。
class DomBuilder {
 public:
  explicit DomBuilder(jotson::Arena& arena) : arena_(arena) {}

  void on_null() { add(Node::make_null()); }
  void on_bool(bool value) { add(Node::make_bool(value)); }
  void on_number(double value) { add(Node::make_number(value)); }
  void on_string(std::string_view value) {
    add(Node::make_string(copy(value)));
  }

  void on_object_begin() {
    Frame frame;
    frame.is_object = true;
    frames_.push_back(std::move(frame));
  }
  void on_object_key(std::string_view key) {
    frames_.back().key = copy(key);
  }
  void on_object_end() {
    Frame frame = std::move(frames_.back());
    frames_.pop_back();
    jotson::Member* members =
        arena_.allocate_array<jotson::Member>(frame.members.size());
    for (std::size_t i = 0; i < frame.members.size(); ++i) {
      members[i] = frame.members[i];
    }
    add(Node::make_object(members, frame.members.size()));
  }
  void on_array_begin() {
    Frame frame;
    frame.is_object = false;
    frames_.push_back(std::move(frame));
  }
  void on_array_end() {
    Frame frame = std::move(frames_.back());
    frames_.pop_back();
    Node* elements = arena_.allocate_array<Node>(frame.elements.size());
    for (std::size_t i = 0; i < frame.elements.size(); ++i) {
      elements[i] = frame.elements[i];
    }
    add(Node::make_array(elements, frame.elements.size()));
  }

  Node root() const { return root_; }

 private:
  struct Frame {
    bool is_object = false;
    std::string_view key;
    std::vector<Node> elements;
    std::vector<jotson::Member> members;
  };

  std::string_view copy(std::string_view value) {
    char* data = arena_.allocate_array<char>(value.size());
    if (!value.empty()) {
      std::memcpy(data, value.data(), value.size());
    }
    return {data, value.size()};
  }

  void add(Node node) {
    if (frames_.empty()) {
      root_ = node;
      return;
    }
    Frame& frame = frames_.back();
    if (frame.is_object) {
      frame.members.push_back({frame.key, node});
      frame.key = {};
    } else {
      frame.elements.push_back(node);
    }
  }

  jotson::Arena& arena_;
  std::vector<Frame> frames_;
  Node root_;
};

std::string render_with_sax(std::string_view input) {
  jotson::Arena arena;
  DomBuilder builder(arena);
  jotson::parse_sax(input, builder);
  return jotson::print_compact(builder.root());
}

void check_matches_parse(std::string_view input) {
  const Document parsed = jotson::parse(input);
  CHECK(render_with_sax(input) == jotson::print_compact(parsed));
}

struct CapturedError {
  bool thrown = false;
  std::size_t line = 0;
  std::size_t column = 0;
  std::string message;
};

template <typename Fn>
CapturedError capture_error(Fn&& fn) {
  CapturedError captured;
  try {
    fn();
  } catch (const jotson::JsonError& error) {
    captured.thrown = true;
    captured.line = error.line;
    captured.column = error.column;
    captured.message = error.what();
  }
  return captured;
}

void check_error_matches_parse(std::string_view input) {
  IgnoreHandler ignore;
  const CapturedError sax =
      capture_error([&] { jotson::parse_sax(input, ignore); });
  const CapturedError dom =
      capture_error([&] { jotson::parse(input); });
  CHECK(sax.thrown);
  CHECK(dom.thrown);
  CHECK(sax.line == dom.line);
  CHECK(sax.column == dom.column);
  CHECK(sax.message == dom.message);
}

void test_event_order() {
  const std::string input = R"({"a":1,"b":[true,null,"x\ny"],"c":{}})";
  Recorder recorder;
  jotson::parse_sax(input, recorder);

  const std::vector<Event>& events = recorder.events;
  std::size_t i = 0;
  const auto expect = [&](Event::Kind kind) {
    CHECK(i < events.size());
    if (i < events.size()) {
      CHECK(events[i].kind == kind);
    }
    ++i;
  };

  expect(Event::Kind::ObjectBegin);
  expect(Event::Kind::Key);
  CHECK(events[1].text == "a");
  expect(Event::Kind::Number);
  CHECK(events[2].number == 1.0);
  expect(Event::Kind::Key);
  CHECK(events[3].text == "b");
  expect(Event::Kind::ArrayBegin);
  expect(Event::Kind::Bool);
  CHECK(events[5].boolean);
  expect(Event::Kind::Null);
  expect(Event::Kind::String);
  CHECK(events[7].text == "x\ny");
  expect(Event::Kind::ArrayEnd);
  expect(Event::Kind::Key);
  CHECK(events[9].text == "c");
  expect(Event::Kind::ObjectBegin);
  expect(Event::Kind::ObjectEnd);
  expect(Event::Kind::ObjectEnd);
  CHECK(i == events.size());
}

void test_escaped_key_and_string() {
  const std::string input = "{\"a\\nb\":\"\\u4F60\\u597D\\\"x\"}";
  Recorder recorder;
  jotson::parse_sax(input, recorder);

  CHECK(recorder.events.size() == 4);
  CHECK(recorder.events[1].kind == Event::Kind::Key);
  CHECK(recorder.events[1].text == "a\nb");
  CHECK(recorder.events[2].kind == Event::Kind::String);
  CHECK(recorder.events[2].text == "你好\"x");
}

void test_vector_overload() {
  const std::vector<char> input = {'[', '1', ',', 't', 'r', 'u', 'e', ']'};
  Recorder recorder;
  jotson::parse_sax(input, recorder);
  CHECK(recorder.events.size() == 4);
}

void test_dom_differential_literals() {
  const char* inputs[] = {
      "null",
      "true",
      "false",
      "0",
      "-0",
      "1.5",
      "1e3",
      "-2.5E-2",
      "\"\"",
      "\"a\\nb\"",
      "[]",
      "{}",
      R"({"a":1,"b":[true,null],"c":{"d":"x"}})",
      R"([[[[{"a":[1,2,3]}]]]])",
      R"({"unicode":"\u4F60\u597D","emoji":"\uD83D\uDE00"})",
  };
  for (const char* input : inputs) {
    check_matches_parse(input);
  }
}

std::string generate_string(std::mt19937& rng) {
  static const char* pieces[] = {
      "",      "a",      "hello",       "你好",
      "a\\\"b", "line\\nbreak", "\\u4F60\\u597D",
      "tab\\tend", "back\\\\slash",
  };
  return pieces[rng() % (sizeof(pieces) / sizeof(pieces[0]))];
}

std::string generate_number(std::mt19937& rng) {
  static const char* values[] = {
      "0", "-0", "1", "-1", "42", "1.5", "-0.25", "1e3", "-2.5E-2",
      "9007199254740993", "123456789012345678", "0.000001",
  };
  return values[rng() % (sizeof(values) / sizeof(values[0]))];
}

std::string generate_value(std::mt19937& rng, int depth);

std::string generate_object(std::mt19937& rng, int depth) {
  const int count = depth >= 4 ? 0 : static_cast<int>(rng() % 5);
  std::string out = "{";
  for (int i = 0; i < count; ++i) {
    if (i != 0) {
      out += ',';
    }
    out += "\"k" + std::to_string(i) + "\":";
    out += generate_value(rng, depth + 1);
  }
  out += '}';
  return out;
}

std::string generate_array(std::mt19937& rng, int depth) {
  const int count = depth >= 4 ? 0 : static_cast<int>(rng() % 5);
  std::string out = "[";
  for (int i = 0; i < count; ++i) {
    if (i != 0) {
      out += ',';
    }
    out += generate_value(rng, depth + 1);
  }
  out += ']';
  return out;
}

std::string generate_value(std::mt19937& rng, int depth) {
  if (depth >= 4) {
    return generate_number(rng);
  }
  switch (rng() % 6) {
    case 0:
      return "null";
    case 1:
      return (rng() & 1U) != 0 ? "true" : "false";
    case 2:
      return generate_number(rng);
    case 3:
      return "\"" + generate_string(rng) + "\"";
    case 4:
      return generate_array(rng, depth);
    default:
      return generate_object(rng, depth);
  }
}

void test_dom_differential_randomized() {
  std::mt19937 rng(20261203);
  for (int i = 0; i < 500; ++i) {
    check_matches_parse(generate_value(rng, 0));
  }
}

void test_error_positions_match_parse() {
  const char* inputs[] = {
      "",
      "   ",
      "[1,]",
      R"({"a":})",
      "1 2",
      "[1",
      "\"abc",
      "\"a\nb\"",
      "\"\\uD800\"",
      "\"\\uDC00\"",
      "\"\xE4\xBD\xA0\" ?",
      "tru",
      "01",
      "1.",
      "1e",
      "1e400",
      R"({"a" 1})",
      R"({"a":1 "b":2})",
      "[1 2]",
  };
  for (const char* input : inputs) {
    check_error_matches_parse(input);
  }

  std::string deep_ok(512, '[');
  deep_ok += "0";
  deep_ok += std::string(512, ']');
  check_matches_parse(deep_ok);

  std::string too_deep(513, '[');
  too_deep += "0";
  too_deep += std::string(513, ']');
  check_error_matches_parse(too_deep);
}

}  // namespace

int main() {
  test_event_order();
  test_escaped_key_and_string();
  test_vector_overload();
  test_dom_differential_literals();
  test_dom_differential_randomized();
  test_error_positions_match_parse();
  return finish_tests();
}
