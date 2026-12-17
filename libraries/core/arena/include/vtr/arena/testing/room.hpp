// A caller's room for an alloc::arena in a test, a benchmark or a fuzz target: storage
// aligned to arena::fast_align with room for the arena's block header and `Bytes` bytes
// after it, so `alloc::arena arena(room.bytes)` can hand out exactly `Bytes` bytes before it
// draws from its memory (none: a refusal).
#pragma once

#include <array>
#include <cstddef>
#include <vtr/arena/arena.hpp>

namespace vtr::alloc::testing {

// Room on the stack (or in an object) for an arena's header and `Bytes` bytes after it.
template <std::size_t Bytes>
struct room_for {
  alignas(arena::fast_align) std::array<std::byte, arena::header_bytes + Bytes> bytes{};
};

} // namespace vtr::alloc::testing
