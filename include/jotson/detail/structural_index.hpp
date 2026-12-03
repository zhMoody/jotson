#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace jotson {
namespace detail {

// SIMD stage-1 的结构索引：每 64 字节输入对应一个 uint64 位图。
// events 包含字符串外的 {}[]:, 和未被转义的引号；
// containers 只包含字符串外的 {}[]。两个位图都不含字符串内部的字节。
struct StructuralIndex {
  std::vector<std::uint64_t> events;
  std::vector<std::uint64_t> containers;
};

// SIMD stage-1 是否在当前编译目标上可用。
bool structural_index_simd_available();

// 构建结构索引。SIMD 不可用或输入过大时返回 false，调用方应退回标量路径。
bool build_structural_index(std::string_view input, StructuralIndex& index);

}  // namespace detail
}  // namespace jotson
