// core-cache: two cores' caches over one region. Core 0 allocates; core 1 frees core 0's
// blocks (a remote free, batched); core 0 collects them at its idle point and reuses them.
// Single-threaded here, to show the order of events.
#include <cstdio>
#include <vtr/core-cache/core_cache.hpp>

using namespace vtr;

int main() {
  alignas(64) static std::byte region[1 << 16];
  core_cache::core_heaps<2, 4> heaps(region);
  auto& core0 = heaps.on(0);
  auto& core1 = heaps.on(1);
  void* blocks[4];
  for (auto& b : blocks)
    b = core0.allocate(100); // the 128-byte class, from core 0's span
  for (auto* b : blocks)
    core1.deallocate(b); // owned by core 0: batched; the fourth fills the batch and sends it
  const std::size_t returned = core0.collect();
  void* again = core0.allocate(120);
  bool reused = false;
  for (auto* b : blocks)
    reused |= b == again;
  std::printf("core 1 freed %llu of core 0's blocks in %llu batch; core 0 collected %zu and "
              "reused one: %s\n",
              static_cast<unsigned long long>(core1.stats().remote_frees),
              static_cast<unsigned long long>(core1.stats().batches_sent), returned,
              reused ? "yes" : "no");
  return returned == 4 && reused ? 0 : 1;
}
