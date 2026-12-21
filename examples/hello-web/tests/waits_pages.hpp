// The page source hello_web_waits (waits_app.cpp) gives web::buffer_waits: the system pages
// behind a count of slabs, so a client can run each pool out and a twin can refuse and
// restore pages while no buffer is out. Each pool has a budget of its own.
#pragma once

#include <cstddef>
#include <vtr/allocators/pages.hpp>

namespace waits_app {

// What one pool may still take. The host's core alone reads and writes it.
struct budget {
  std::size_t slabs;        // left to take: a slab given back is counted here again
  std::size_t refusals = 0; // takes refused, none left
};

// Eight 16 KiB request buffers, each a slab (waits_client.py's REQUESTS: change both), and
// four response buffers of 4 KiB, one slab (its RESPONSES).
inline constexpr std::size_t request_slabs = 8;
inline constexpr std::size_t response_slabs = 1;
inline constexpr std::size_t response_buffers = 4;
inline constinit budget requests{request_slabs};
inline constinit budget responses{response_slabs};

// alloc::pages while `left` has slabs.
struct counted_pages {
  budget* left;
  void* allocate(std::size_t bytes, std::size_t align) noexcept {
    if (left->slabs == 0) {
      ++left->refusals;
      return nullptr;
    }
    void* run = vtr::alloc::pages{}.allocate(bytes, align);
    if (run != nullptr)
      --left->slabs;
    return run;
  }
  void deallocate(void* run, std::size_t bytes, std::size_t align) noexcept {
    vtr::alloc::pages{}.deallocate(run, bytes, align);
    ++left->slabs;
  }
};

} // namespace waits_app
