// How much memory an operation took from the default pool, for a program that measures the
// coroutine frames of a library: empty the pool's free lists, run the operation, and empty
// them again. What was in them the second time are the blocks that the operation used, at most
// so many at once. For one thread, with nothing else in the program using the pool meanwhile.
#pragma once

#include <cstddef>
#include <vtr/allocators/pool.hpp>

namespace vtr::alloc::testing {

// Empties the free lists of the default pool, and returns the bytes that were in them. The
// blocks are not given back: each call costs that much memory.
inline std::size_t take_free_blocks() {
  std::size_t bytes = 0;
  for (std::size_t bucket = 0; bucket < buckets::count; ++bucket)
    for (;;) {
      const auto made = default_pool::stats().carved;
      if (default_pool::allocate(buckets::size(bucket)) == nullptr ||
          default_pool::stats().carved != made) // a new block: the list was empty
        break;
      bytes += buckets::size(bucket);
    }
  return bytes;
}

} // namespace vtr::alloc::testing
