// Internal to the UEFI platforms: the default coroutine frame pools (runtime.cpp, the boot
// core's) and the per-core ones a multicore image adds (core_frames.cpp, decision 0037).
#pragma once

#include <cstddef>
#include <vtr/coro/frame.hpp>

namespace vtr::platform::detail {

using default_frame_pools = frame_pool_set<fixed_frame_pool<256, 128>, fixed_frame_pool<1024, 64>,
                                           fixed_frame_pool<4096, 32>, fixed_frame_pool<16384, 8>>;
// The boot core's pools, with the platform heap behind them (runtime.cpp).
default_frame_pools& frame_pools() noexcept;

// Each started core's own pools, with a heap of this many bytes behind them; frames are
// freed on the core that allocated them (an executor runs on one core).
inline constexpr std::size_t core_heap_bytes = 1u << 20;
// Sets up core `core`'s pools from memory(), on the boot core before that core starts.
// False if memory() cannot supply them.
bool setup_core_frames(unsigned core) noexcept;

} // namespace vtr::platform::detail
