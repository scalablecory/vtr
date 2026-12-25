// Between live storage (capture.cpp, or hal/windows/throw-trace-windows) and the coroutine
// boundary's wrap (awaited.cpp): the one way the wrap writes a record, so a capture needs
// nothing of coro. Not for applications.
#pragma once

#include <cstddef>
#include <cstdint>

namespace vtr::throw_trace::detail {

// Writes into `out` the awaited frames from `frame` outward (at most max_frames), sets
// `out_more` when the chain went on, and returns how many it wrote.
using awaited_walk = std::uint8_t (*)(void* frame, std::uintptr_t* out, bool& out_more) noexcept;

// Gives the live record of `object` on this core (hosted: across all threads) the awaited
// frames `walk` finds from `frame`, unless it has some already. No record: nothing.
void attach_awaited(const void* object, void* frame, awaited_walk walk) noexcept;

// Memory from the system for one more block of a hosted program's records, `block_bytes`
// zeroed bytes aligned to a page, which nobody gives back; null when there is none
// (hal/linux/throw-trace-linux's).
inline constexpr std::size_t block_bytes = 16384;
[[nodiscard]] void* block_memory() noexcept;

} // namespace vtr::throw_trace::detail
