// The general heap with no operating system: the system heap over the system pages, its keys
// from the machine's entropy, one heap for the CPU. Allocations of all sizes come and go for
// a while, each block's bytes checked at its free; then the page tables the processor walks
// must still map every block, and every chunk of memory the platform has, by an entry of the
// largest size it promises (platform::mapped_page_sizes): the heap never splits one.
#include "page_tables.hpp"

#include <cstdint>
#include <cstring>
#include <new>
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/paging.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/gheap/system_heap.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/random/entropy.hpp>

using namespace vtr;

namespace {

constexpr alloc::page_size_set sizes = platform::mapped_page_sizes;

struct demo_system {
  using provider = alloc::mapped_provider<alloc::pages_provider, sizes>;
  using policy = gheap::heap_policy<>;
  static provider& memory() noexcept {
    static constinit alloc::pages_provider pages;
    static constinit provider mapped(pages);
    return mapped;
  }
  static policy::hardening::seed keys() noexcept {
    platform::entropy machine;
    policy::hardening::seed drawn(0, 0);
    if (!random::make_key(machine, drawn))
      vtr::panic("gheap demo: no entropy");
    return drawn;
  }
};
using heap = gheap::system_heap<demo_system>;

struct live_block {
  std::byte* at = nullptr;
  std::size_t bytes = 0;
  std::byte fill{};
};

// SplitMix64: the churn is the same at every boot.
std::uint64_t next_random() noexcept {
  static constinit std::uint64_t state = 1;
  std::uint64_t mixed = state += 0x9e3779b97f4a7c15u;
  mixed = (mixed ^ (mixed >> 30)) * 0xbf58476d1ce4e5b9u;
  mixed = (mixed ^ (mixed >> 27)) * 0x94d049bb133111ebu;
  return mixed ^ (mixed >> 31);
}

bool holds(const live_block& block) noexcept {
  for (std::size_t i = 0; i < block.bytes; ++i)
    if (block.at[i] != block.fill)
      return false;
  return true;
}

} // namespace

int vtr::platform::app_main() noexcept {
  static live_block blocks[256];
  constexpr int steps = 50000;
  std::size_t refused = 0, damaged = 0, small_pages = 0, allocated = 0;
  for (int step = 0; step < steps; ++step) {
    live_block& one = blocks[next_random() % 256];
    if (one.at != nullptr) {
      damaged += holds(one) ? 0 : 1;
      if (step % 2 == 0)
        heap::deallocate(one.at);
      else
        heap::deallocate(one.at, one.bytes, 0);
      one.at = nullptr;
    }
    // Up to 64 KiB, one in 256 up to 4 MiB: segments and large blocks come and go.
    const auto bits = next_random() % 256 == 0 ? 22 : next_random() % 17;
    one.bytes = next_random() & ((std::uint64_t{1} << bits) - 1);
    one.fill = static_cast<std::byte>(step);
    one.at = static_cast<std::byte*>(heap::allocate(one.bytes));
    if (one.at == nullptr) {
      ++refused;
      continue;
    }
    ++allocated;
    std::memset(one.at, static_cast<int>(one.fill), one.bytes);
    if (step % 64 == 0)
      heap::collect();
  }
  std::size_t out = 0;
  for (const live_block& one : blocks)
    if (one.at != nullptr) {
      ++out;
      small_pages += demo::mapping_size(one.at) < sizes.largest() ? 1 : 0;
    }
  const std::size_t held = heap::stats().store.held;
  for (live_block& one : blocks)
    heap::deallocate(one.at);
  for (int i = 0; i < 100; ++i) // far more than its segments need
    heap::collect();
  const gheap::store_stats after = heap::stats().store;
  print("gheap demo: %zu blocks allocated, %zu refused, %zu damaged\n", allocated, refused,
        damaged);
  print("gheap demo: %zu out over %zu KiB, %zu in smaller pages; %zu KiB held after\n", out,
        held >> 10, small_pages, after.held >> 10);
  bool ok = refused == 0 && damaged == 0 && small_pages == 0 && out > 0 && after.held == 0;
  ok = demo::every_chunk_is_huge("gheap demo", platform::memory()) && ok;
  print(ok ? "gheap demo ok\n" : "gheap demo FAILED\n");
  return ok ? 0 : 1;
}
