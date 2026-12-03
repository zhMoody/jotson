#include "jotson/value.hpp"

#include <algorithm>
#include <new>

namespace jotson {
namespace {

std::size_t align_up(std::size_t value, std::size_t alignment) {
  return (value + alignment - 1) & ~(alignment - 1);
}

}  // namespace

void* Arena::allocate(std::size_t size, std::size_t alignment) {
  if (size == 0) {
    size = 1;
  }
  if (alignment == 0) {
    alignment = alignof(std::max_align_t);
  }

  if (!blocks_.empty()) {
    Block& block = blocks_.back();
    const std::size_t offset = align_up(block.used, alignment);
    if (offset + size <= block.capacity) {
      block.used = offset + size;
      return block.data.get() + offset;
    }
  }

  add_block(size + alignment);
  Block& block = blocks_.back();
  const std::size_t offset = align_up(block.used, alignment);
  block.used = offset + size;
  return block.data.get() + offset;
}

void Arena::add_block(std::size_t minimum) {
  // 小文档从 4 KiB 起步，随分配量倍增，避免嵌入式场景一次占用 1 MiB。
  std::size_t capacity = kInitialBlockSize;
  if (!blocks_.empty()) {
    capacity = blocks_.back().capacity * 2;
  }
  capacity = std::min(capacity, kMaxBlockSize);
  // 单次分配可能大于增长上限（例如超大数组），块必须至少容纳它。
  capacity = std::max(capacity, minimum);

  Block block;
  block.data.reset(new char[capacity]);
  block.capacity = capacity;
  blocks_.push_back(std::move(block));
}

}  // namespace jotson
