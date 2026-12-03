#include <cstddef>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "jotson/error.hpp"
#include "jotson/ndjson.hpp"
#include "test_support.hpp"

namespace {

struct Event {
  enum class Kind { Null, Bool, Number, String, ObjectBegin, Key, ObjectEnd, ArrayBegin, ArrayEnd };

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

void test_buffer_events() {
  const std::string input =
      "{\"a\":1}\n"
      "[2,true]\r\n"
      "\n"
      "   \n"
      "\"tail\"";
  Recorder recorder;
  jotson::parse_ndjson(input, recorder);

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
  expect(Event::Kind::ObjectEnd);

  expect(Event::Kind::ArrayBegin);
  expect(Event::Kind::Number);
  CHECK(events[5].number == 2.0);
  expect(Event::Kind::Bool);
  CHECK(events[6].boolean);
  expect(Event::Kind::ArrayEnd);

  expect(Event::Kind::String);
  CHECK(events[8].text == "tail");
  CHECK(i == events.size());
}

void test_buffer_error_line() {
  const std::string input = "{\"a\":1}\n[2]\n{\"a\":}";
  Recorder recorder;
  const CapturedError error =
      capture_error([&] { jotson::parse_ndjson(input, recorder); });
  CHECK(error.thrown);
  CHECK(error.line == 3);
  CHECK(error.column == 6);
}

void test_stream_crosses_chunk_boundary() {
  // 第一行超过 64 KiB 读取块，确保跨块的行能正确拼接。
  const std::string long_text(70000, 'x');
  std::ostringstream builder;
  builder << "\"" << long_text << "\"\n";
  builder << "[1,2,3]\n";
  builder << "\"end\"";

  std::istringstream stream(builder.str());
  Recorder recorder;
  jotson::parse_ndjson(stream, recorder);

  CHECK(recorder.events.size() == 1 + 5 + 1);
  CHECK(recorder.events[0].kind == Event::Kind::String);
  CHECK(recorder.events[0].text.size() == long_text.size());
  CHECK(recorder.events[0].text == long_text);
  CHECK(recorder.events[2].kind == Event::Kind::Number);
  CHECK(recorder.events[2].number == 1.0);
  CHECK(recorder.events[6].kind == Event::Kind::String);
  CHECK(recorder.events[6].text == "end");
}

void test_stream_error_line() {
  std::istringstream stream("{\"a\":1}\n\n[1,]\n");
  Recorder recorder;
  const CapturedError error =
      capture_error([&] { jotson::parse_ndjson(stream, recorder); });
  CHECK(error.thrown);
  CHECK(error.line == 3);
  CHECK(error.column == 4);
}

void test_vector_overload() {
  const std::vector<char> input = {'1', '\n', '2'};
  Recorder recorder;
  jotson::parse_ndjson(input, recorder);
  CHECK(recorder.events.size() == 2);
  CHECK(recorder.events[0].number == 1.0);
  CHECK(recorder.events[1].number == 2.0);
}

void test_empty_stream() {
  std::istringstream stream("\n\r\n   \n");
  Recorder recorder;
  jotson::parse_ndjson(stream, recorder);
  CHECK(recorder.events.empty());
}

}  // namespace

int main() {
  test_buffer_events();
  test_buffer_error_line();
  test_stream_crosses_chunk_boundary();
  test_stream_error_line();
  test_vector_overload();
  test_empty_stream();
  return finish_tests();
}
