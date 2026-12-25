// Compiled only in the freestanding profiles, beside probe.cpp: instantiates what decision
// 0256 added to core, random, telemetry, allocators, gheap and buffer in headers alone, so
// that code is compiled for every freestanding target, the 32-bit ones (qemu-cortex-m,
// qemu-riscv32) included. Built, never run.
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include <vtr/allocators/first_of.hpp>
#include <vtr/allocators/heap.hpp>
#include <vtr/allocators/limited.hpp>
#include <vtr/allocators/provider.hpp>
#include <vtr/buffer/chain.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/buffer/line_reader.hpp>
#include <vtr/buffer/shared.hpp>
#include <vtr/core/endian.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/gheap/heap_over.hpp>
#include <vtr/gheap/pages_in.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/telemetry/counters.hpp>
#include <vtr/telemetry/histogram.hpp>

#if __STDC_HOSTED__
#error "memory_probe must be compiled freestanding"
#endif

namespace memory_freestanding {

struct seat : vtr::auto_unlink_hook {
  int number = 0;
};

struct slot {
  bool in_use = false;
  std::byte memory[256];
  void give_back() noexcept { in_use = false; }
};

extern vtr::alloc::free_list_heap fast_heap; // a board's, never defined: nothing links this
using fast_first = vtr::alloc::first_of<vtr::alloc::global<fast_heap>, vtr::alloc::default_pool>;
constinit vtr::alloc::limited<fast_first> uploads(64 * 1024);

// A board's random numbers, as far as a heap asks for them.
struct board_chance : vtr::random::seeded_source {
  board_chance() noexcept : seeded_source(1) {}
};
using heap = vtr::gheap::heap_over<vtr::alloc::pages_provider, board_chance>;
alignas(4096) std::byte own_memory[128 << 10];
using small_policy = vtr::gheap::heap_policy<vtr::gheap::build_sync, vtr::gheap::hardened,
                                             vtr::gheap::small_shape>; // segments of 64 KiB
using heap_in_array =
    vtr::gheap::heap_over<vtr::gheap::pages_in<own_memory, (64 << 10)>, board_chance, small_policy>;

} // namespace memory_freestanding

// A lease lent, filled at both ends and shared; its lines read, counted and drawn from; and
// a block from each kind of heap.
extern "C" std::uint32_t vtr_freestanding_memory_probe(memory_freestanding::slot& slot) {
  using namespace memory_freestanding;
  slot.in_use = true;
  vtr::lease packet = vtr::lease::lend(slot.memory, slot);
  packet.clear(16);
  packet.append("two\n");
  packet.prepend(std::string_view("one\n"));

  std::uint32_t seen = 0;
  vtr::static_storage<32> longest;
  vtr::line_reader lines(longest.borrow());
  auto rest = packet.bytes();
  while (const auto line = lines.next(rest))
    seen += static_cast<std::uint32_t>(line->size());
  seen += static_cast<std::uint32_t>(vtr::load_be64(packet.bytes(), 0));

  vtr::chain<vtr::shared_slice, 2> all;
  const auto slice = vtr::share<vtr::atomic_count>(std::move(packet));
  if (!all.push_back(slice) || !all.push_back(slice.sub(0, 1)))
    ++seen;

  vtr::intrusive_list<seat> row;
  seat first;
  row.push_back(first);
  for (const seat& taken : row)
    seen += static_cast<std::uint32_t>(taken.number);

  vtr::random::seeded_source chance(seen);
  vtr::random::generator luck(vtr::random::make_key(chance));
  seen += luck.between(1u, 6u) + static_cast<std::uint32_t>(luck.below(std::uint64_t{1} << 40));

  vtr::telemetry::histogram waits(1, 10, 100);
  waits.add(seen);
  waits.report(
      [&](std::string_view, std::span<const vtr::telemetry::metric> metrics) {
        seen += static_cast<std::uint32_t>(metrics.size());
      },
      "wait_ms");

  void* const block = uploads.allocate(100);
  const bool fast = fast_heap.owns(block);
  uploads.deallocate(block, 100);
  void* const kept = heap::allocate(100);
  heap::deallocate(kept);
  heap_in_array::deallocate(heap_in_array::allocate(100));
  return seen + static_cast<std::uint32_t>(heap::footprint()) + (fast ? 1u : 0u);
}
