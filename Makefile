CXX      ?= c++
CXXFLAGS ?= -std=c++17 -O2 -g -Wall -Wextra -Iinclude

TARGET          := jsonfmt
TEST_BIN        := test_json
QUERY_TEST_BIN  := test_query_on_demand
LIB             := libjotson.a
PREFIX          ?= /usr/local

SRCS     := $(wildcard src/*.cpp)
LIB_SRCS := $(filter-out src/main.cpp,$(SRCS))
LIB_OBJS := $(LIB_SRCS:.cpp=.o)

all: $(TARGET)

$(TARGET): $(SRCS)
	$(CXX) $(CXXFLAGS) $(SRCS) -o $@

$(TEST_BIN): $(LIB_SRCS) tests/test_json.cpp
	$(CXX) $(CXXFLAGS) $(LIB_SRCS) tests/test_json.cpp -o $@

$(QUERY_TEST_BIN): $(LIB_SRCS) tests/test_query_on_demand.cpp
	$(CXX) $(CXXFLAGS) $(LIB_SRCS) tests/test_query_on_demand.cpp -o $@

test: $(TEST_BIN) $(QUERY_TEST_BIN)
	./$(TEST_BIN)
	./$(QUERY_TEST_BIN)

run: $(TARGET)
	./$(TARGET)

lib: $(LIB)

$(LIB): $(LIB_OBJS)
	$(AR) rcs $@ $^

%.o: %.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

install: $(LIB)
	install -d $(DESTDIR)$(PREFIX)/lib $(DESTDIR)$(PREFIX)/include/jotson
	install -m 644 $(LIB) $(DESTDIR)$(PREFIX)/lib/
	install -m 644 include/jotson/*.hpp $(DESTDIR)$(PREFIX)/include/jotson/

# 生成 clangd / IntelliSense 使用的编译数据库。
compile_commands.json: $(SRCS) tests/test_json.cpp tests/test_query_on_demand.cpp
	@{ \
	  printf '[\n'; \
	  first=1; \
	  for f in $(SRCS) tests/test_json.cpp tests/test_query_on_demand.cpp; do \
	    if [ $$first -eq 0 ]; then printf ',\n'; fi; \
	    first=0; \
	    printf '  {"directory": "%s", "command": "%s %s -c %s", "file": "%s"}' \
	      "$(CURDIR)" "$(CXX)" "$(CXXFLAGS)" "$$f" "$$f"; \
	  done; \
	  printf '\n]\n'; \
	} > $@

clean:
	rm -rf $(TARGET) $(TARGET).dSYM $(TEST_BIN) $(TEST_BIN).dSYM \
	       $(QUERY_TEST_BIN) $(QUERY_TEST_BIN).dSYM $(LIB) $(LIB_OBJS)

.PHONY: all test run lib install clean
