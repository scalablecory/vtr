// allocators: memory comes from a provider (here a span; on bare metal the firmware's
// memory map), is carved by an arena for long-lived objects with mark/rewind, and by a
// free-list heap for the rare variable-sized allocation. Then the allocator family
// (decision 0040): the per-CPU default pool, a request-scoped arena, objects built with
// their type's size and alignment, and a single-instance pool reusing one block.
#include <cstdint>
#include <cstdio>
#include <vtr/allocators/arena.hpp>
#include <vtr/allocators/heap.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/allocators/provider.hpp>
#include <vtr/allocators/single_instance.hpp>

namespace {
struct alignas(64) counters { // a cache line of its own
  unsigned long hits = 0, misses = 0;
};
} // namespace

int main() {
  alignas(64) static std::byte memory[64 * 1024];
  vtr::alloc::span_provider provider(memory);
  auto arena_mem = provider.allocate(16 * 1024, 64);
  auto heap_mem = provider.allocate(32 * 1024, 64);
  if (!arena_mem || !heap_mem)
    return 1;

  vtr::alloc::span_arena arena(*arena_mem);
  void* config = arena.allocate(256, 16);
  const auto mark = arena.mark();
  (void)arena.allocate(4096, 64); // scratch
  arena.rewind(mark);             // scratch gone, config kept
  std::printf("arena: %zu of %zu bytes used, high water %zu\n", arena.used(), arena.capacity(),
              arena.high_water());

  vtr::alloc::free_list_heap heap(*heap_mem);
  void* a = heap.allocate(1000, 16);
  void* b = heap.allocate(3000, 16);
  heap.deallocate(a);
  heap.deallocate(b);
  const auto s = heap.stats();
  std::printf("heap: %zu allocations, high water %zu bytes, %zu now\n", s.allocations, s.high_water,
              s.used);

  // The default pool: any size, freed with the same size (and alignment, natural here).
  using vtr::alloc::default_pool;
  void* block = default_pool::allocate(200);
  default_pool::deallocate(block, 200);
  // The bucket chosen at compile time, and an object with its type's size and alignment.
  void* again = default_pool::allocate<200>();
  default_pool pool;
  counters* c = vtr::alloc::create<counters>(pool);
  std::printf("pool: block reused %s, counters 64-byte aligned %s\n", again == block ? "yes" : "no",
              reinterpret_cast<std::uintptr_t>(c) % 64 == 0 ? "yes" : "no");
  vtr::alloc::destroy(pool, c);
  default_pool::deallocate<200>(again);

  // A request-scoped arena over tracked pages: everything goes back when it ends.
  {
    vtr::alloc::chunk_bump<vtr::alloc::pages, vtr::alloc::local> request;
    for (int i = 0; i < 100; ++i)
      (void)request.allocate(48);
    std::printf("request arena: %zu chunk(s), %zu bytes reserved\n", request.chunks(),
                request.reserved_bytes());
  }

  // A single-instance pool: one block for a call repeated in a loop. Its deallocate does
  // nothing; one allocation may be live at a time.
  vtr::alloc::single_instance_pool<> once;
  for (int i = 0; i < 10; ++i) {
    void* p = once.allocate(300);
    once.deallocate(p, 300);
  }
  std::printf("single instance: 10 allocations served by %zu block(s)\n", once.acquisitions());
  return config && a && b && once.acquisitions() == 1 ? 0 : 1;
}
