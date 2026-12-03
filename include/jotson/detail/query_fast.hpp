#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "jotson/detail/path.hpp"

namespace jotson {
namespace detail {

struct FastQueryOutcome {
  // true 表示快路径已经给出确定结果；false 表示调用方必须退回标量扫描。
  bool handled = false;
  bool found = false;
  std::size_t begin = 0;
  std::string error;
};

// 在结构索引上执行 on-demand 查询；完整校验整份输入。
// 遇到任何无法快速处理的输入特征时返回 handled=false。
FastQueryOutcome try_query_on_demand_fast(
    std::string_view input, const std::vector<PathSegment>& segments,
    bool path_valid, std::string_view path_error);

}  // namespace detail
}  // namespace jotson
