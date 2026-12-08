// Verifies the memory setup: platform::memory() holds every conventional region above
// 1 MiB (not only the largest), the composition's heap_bytes is honoured, and the firmware
// memory map came through a pool buffer sized from the firmware's own answer.
#include <vtr/platform/platform.hpp>

// This composition's heap: 1 MiB instead of the platform's 16 MiB default.
const std::size_t vtr::platform::heap_bytes = 1u << 20;

int vtr::platform::app_main() noexcept {
  auto& m = platform::memory();
  const auto& b = platform::info();
  // Take the memory in 64 KiB pieces until none is left: the total must exceed what the
  // largest region alone holds, and come within a piece per region of the conventional
  // memory above 1 MiB, less the heap.
  std::size_t total = 0, largest_first_region = 0;
  const std::byte* first_region_end = nullptr;
  for (;;) {
    auto s = m.allocate(64 * 1024, 4096);
    if (!s)
      break;
    if (!first_region_end || s->data() == first_region_end) {
      largest_first_region += s->size();
      first_region_end = s->data() + s->size();
    }
    total += s->size();
  }
  const std::size_t heap = m.used() - total;
  print("memory demo: %zu regions, took %zu MiB, first region %zu MiB, heap %zu KiB, "
        "conventional %llu MiB, map buffers %u\n",
        m.regions(), total >> 20, largest_first_region >> 20, heap >> 10,
        static_cast<unsigned long long>(b.conventional_bytes >> 20), b.memory_map_allocations);
  bool ok = m.regions() > 1 && total > largest_first_region && heap == heap_bytes &&
            b.memory_map_allocations >= 1;
  // Below 1 MiB is left out; each region may leave up to one piece unused.
  ok = ok && total + heap + (1u << 20) + m.regions() * 64 * 1024 >= b.conventional_bytes;
  print(ok ? "memory demo ok\n" : "memory demo FAILED\n");
  return ok ? 0 : 1;
}
