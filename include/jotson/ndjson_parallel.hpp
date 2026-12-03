#pragma once

#include <cstddef>
#include <exception>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include "jotson/error.hpp"
#include "jotson/ndjson.hpp"

namespace jotson {

// 多线程解析 NDJSON：按行边界把输入切成连续区间，每个线程使用独立 handler。
//
// - make_handler 在工作线程启动前调用 threads 次，返回 vector<Handler>
// - 每个线程只写自己的 handler，调用方负责合并结果
// - threads == 0 时按 hardware_concurrency 自动取值，并按约 256 KiB/线程封顶
// - 行不会被拆开；错误按输入顺序取最早的一个，行号为整个流的全局行号
// - input 只读，调用期间由调用方持有；handler 之间不得共享可变状态
template <typename HandlerFactory>
auto parse_ndjson_parallel(std::string_view input, std::size_t threads,
                           HandlerFactory make_handler)
    -> std::vector<std::decay_t<decltype(make_handler())>> {
  using Handler = std::decay_t<decltype(make_handler())>;

  if (threads == 0) {
    const unsigned hardware = std::thread::hardware_concurrency();
    threads = hardware == 0 ? 1 : hardware;

    constexpr std::size_t kBytesPerThread = 256 * 1024;
    const std::size_t by_size =
        input.empty() ? 1
                      : (input.size() + kBytesPerThread - 1) / kBytesPerThread;
    if (threads > by_size) {
      threads = by_size;
    }
  }
  if (threads == 0) {
    threads = 1;
  }

  // 切分点落在换行之后，保证每个区间只包含完整行。
  // 全局行号只在报错时用 find 反算，热路径不逐字节扫描。
  std::vector<std::size_t> begins(threads);
  std::vector<std::size_t> ends(threads);
  std::size_t pos = 0;
  for (std::size_t i = 0; i < threads; ++i) {
    begins[i] = pos;
    if (i + 1 == threads) {
      ends[i] = input.size();
      continue;
    }

    std::size_t target =
        input.empty() ? 0 : input.size() * (i + 1) / threads;
    if (target < pos) {
      target = pos;
    }
    const std::size_t newline = input.find('\n', target);
    const std::size_t end =
        newline == std::string_view::npos ? input.size() : newline + 1;
    ends[i] = end;
    pos = end;
  }

  // 每个线程的 handler 独占 cache line，避免相邻计数器的 false sharing。
  struct alignas(128) HandlerSlot {
    Handler value;
  };
  std::vector<HandlerSlot> slots;
  slots.reserve(threads);
  for (std::size_t i = 0; i < threads; ++i) {
    slots.push_back(HandlerSlot{make_handler()});
  }

  std::vector<std::exception_ptr> errors(threads);
  std::vector<std::thread> workers;
  workers.reserve(threads);
  try {
    for (std::size_t i = 0; i < threads; ++i) {
      workers.emplace_back([&input, &slots, &errors, &begins, &ends, i] {
        try {
          const std::string_view chunk =
              input.empty() ? std::string_view{}
                            : std::string_view(input.data() + begins[i],
                                               ends[i] - begins[i]);
          parse_ndjson(chunk, slots[i].value);
        } catch (...) {
          errors[i] = std::current_exception();
        }
      });
    }
  } catch (...) {
    for (std::thread& worker : workers) {
      worker.join();
    }
    throw;
  }

  for (std::thread& worker : workers) {
    worker.join();
  }

  std::vector<Handler> handlers;
  handlers.reserve(threads);
  for (HandlerSlot& slot : slots) {
    handlers.push_back(std::move(slot.value));
  }

  // 区间按输入顺序排列，第一个错误就是最早的错误。
  for (std::size_t i = 0; i < threads; ++i) {
    if (errors[i] == nullptr) {
      continue;
    }
    try {
      std::rethrow_exception(errors[i]);
    } catch (const JsonError& error) {
      std::size_t global_line = 1;
      std::size_t scan = 0;
      while (scan < begins[i]) {
        const std::size_t newline = input.find('\n', scan);
        if (newline == std::string_view::npos || newline >= begins[i]) {
          break;
        }
        ++global_line;
        scan = newline + 1;
      }
      throw JsonError(error.what(), global_line + error.line - 1,
                      error.column);
    } catch (...) {
      throw;
    }
  }

  return handlers;
}

template <typename HandlerFactory>
auto parse_ndjson_parallel(const std::vector<char>& input,
                           std::size_t threads, HandlerFactory make_handler)
    -> std::vector<std::decay_t<decltype(make_handler())>> {
  const std::string_view view =
      input.empty() ? std::string_view{}
                    : std::string_view(input.data(), input.size());
  return parse_ndjson_parallel(view, threads, std::move(make_handler));
}

}  // namespace jotson
