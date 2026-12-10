// allocators: memory comes from a provider (here a span; on bare metal the firmware's
// memory map), is carved by an arena for long-lived objects with mark/rewind, and by a
// free-list heap for the rare variable-sized allocation.
#include <cstdio>
#include <vtr/allocators/arena.hpp>
#include <vtr/allocators/heap.hpp>
#include <vtr/allocators/provider.hpp>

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
  return config && a && b ? 0 : 1;
}
