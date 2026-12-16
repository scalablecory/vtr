// Verifies the memory setup of a UEFI platform: platform::memory() holds every
// conventional region the platform takes (not only the largest), the system pages grow by
// chunks from it and give wholly free ones back (decision 0113), and the firmware memory
// map came through a pool buffer sized from the firmware's own answer.
#include <vtr/allocators/pages.hpp>
#include <vtr/platform/platform.hpp>

using namespace vtr;

namespace {

constexpr std::size_t run = 64 * 1024; // a tracked run of the system pages

// Takes runs of the system pages for `chunks` chunks' worth, then frees them: the heap
// must have taken that many chunks from memory() and given back all but the current one
// and a spare.
bool grows_and_gives_back(platform::memory_provider& m, std::size_t chunks) noexcept {
  auto& heap = alloc::system_page_heap();
  const auto before = heap.stats();
  const std::size_t used = m.used();
  constexpr std::size_t most = 128;
  void* runs[most];
  const std::size_t count = chunks * m.chunk_size() / run;
  if (count > most)
    return false;
  for (std::size_t i = 0; i < count; ++i)
    if (!(runs[i] = alloc::pages::allocate(run)))
      return false;
  const auto grown = heap.stats();
  const std::size_t taken = m.used() - used;
  for (std::size_t i = 0; i < count; ++i)
    alloc::pages::deallocate(runs[i], run);
  const auto after = heap.stats();
  platform::print("memory demo: %zu runs took %zu chunks (%zu KiB of memory), %zu given back\n",
                  count, grown.chunks - before.chunks, taken >> 10,
                  after.given_back - before.given_back);
  return grown.chunks >= before.chunks + chunks && taken >= chunks * m.chunk_size() &&
         after.given_back > before.given_back && after.chunks <= before.chunks + 2 &&
         m.used() < used + taken;
}

// A run above half a chunk comes from memory() for itself and goes straight back.
bool large_run_from_memory(platform::memory_provider& m) noexcept {
  const std::size_t used = m.used(), bytes = 2 * m.chunk_size();
  void* p = alloc::pages::allocate(bytes);
  const bool took = p && m.used() == used + bytes;
  alloc::pages::deallocate(p, bytes);
  return took && m.used() == used;
}

} // namespace

int vtr::platform::app_main() noexcept {
  auto& m = platform::memory();
  const auto& b = platform::info();
  bool ok = grows_and_gives_back(m, 3) && large_run_from_memory(m);
  // Take the rest a chunk at a time until none is left: the total must exceed what one
  // region holds, and come within the chunks each region's ends trim (two a region) and
  // the first MiB of the conventional memory, less what is in use.
  const std::size_t in_use = m.used(), chunk = m.chunk_size();
  // The chunks given back come first (the free list), then each region's bump: the
  // longest run of adjacent chunks is at most the largest region.
  std::size_t total = 0, largest_run = 0, run_bytes = 0;
  const std::byte* run_end = nullptr;
  for (;;) {
    auto s = m.allocate(chunk, chunk);
    if (!s)
      break;
    run_bytes = s->data() == run_end ? run_bytes + s->size() : s->size();
    run_end = s->data() + s->size();
    if (run_bytes > largest_run)
      largest_run = run_bytes;
    total += s->size();
  }
  print("memory demo: %zu regions, took %zu MiB, largest run %zu MiB, in use %zu KiB, "
        "conventional %llu MiB, map buffers %u\n",
        m.regions(), total >> 20, largest_run >> 20, in_use >> 10,
        static_cast<unsigned long long>(b.conventional_bytes >> 20), b.memory_map_allocations);
  ok = ok && m.regions() > 1 && total > largest_run && b.memory_map_allocations >= 1;
  ok = ok && total + in_use + (1u << 20) + m.regions() * 2 * chunk >= b.conventional_bytes;
  print(ok ? "memory demo ok\n" : "memory demo FAILED\n");
  return ok ? 0 : 1;
}
