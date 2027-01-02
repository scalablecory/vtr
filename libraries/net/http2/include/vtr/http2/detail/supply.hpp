// A block from a connection's memory: its page_supply, or the default heap without one. A supply
// that has none ends the program (decision 0295), so the caller always gets its block.
#pragma once

#include <cstddef>
#include <vtr/arena/arena.hpp>
#include <vtr/core/out_of_memory.hpp>

namespace vtr::http2::detail {

[[nodiscard]] inline void* take_block(alloc::page_supply* memory, std::size_t bytes,
                                      std::size_t align) noexcept {
  void* const block = memory != nullptr ? memory->take(memory->ctx, bytes, align)
                                        : alloc::default_take(nullptr, bytes, align);
  if (block == nullptr)
    vtr::out_of_memory("http2", bytes);
  return block;
}

// `bytes` and `align` as it was taken.
inline void give_block(alloc::page_supply* memory, void* block, std::size_t bytes,
                       std::size_t align) noexcept {
  if (memory != nullptr)
    memory->give(memory->ctx, block, bytes, align);
  else
    alloc::default_give(nullptr, block, bytes, align);
}

} // namespace vtr::http2::detail
