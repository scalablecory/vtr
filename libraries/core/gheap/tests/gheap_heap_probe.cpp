// gheap_heap_footprint's object: the heap's two operations for one core with no hardening,
// beside the same written by hand. The gate holds each to the hand-written size (an owner
// check, a map lookup, a test of another list is more code), the heap object and the segment
// header to their references' sizes, and every atomic instruction to the probe_shared_
// functions and the concurrent instantiations.
#include <cstddef>
#include <cstdint>
#include <new>
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/paging.hpp>
#include <vtr/gheap/heap.hpp>

// A named namespace, so the probes that take these types have external linkage.
namespace gheap_probe {

using namespace vtr;
using provider = alloc::mapped_provider<alloc::span_provider, alloc::page_size_set{4096}>;
template <class Sync, class Hardening>
using heap_of = gheap::heap<gheap::segment_store<provider, gheap::heap_policy<Sync, Hardening>>>;
using plain_heap = heap_of<alloc::local, gheap::no_hardening>;
using keyed_heap = heap_of<alloc::local, gheap::hardened>;
using shared_heap = heap_of<alloc::concurrent, gheap::no_hardening>;

using classes = gheap::size_classes<gheap::build_shape>;
constexpr std::size_t segment_bytes = gheap::build_shape.segment_bytes;
constexpr std::size_t page_bytes = gheap::build_shape.page_bytes;

struct reference_link {
  reference_link* next;
};
struct reference_run {
  reference_link *free, *local_free;
  std::uint32_t used, carved, capacity, block_bytes;
  reference_run *next, *previous;
  std::uint8_t size_class, pages;
  bool full, idle;
};
struct reference_segment {
  std::uint8_t first_page[classes::pages];
  std::uint32_t free_pages, returned, longest;
  reference_segment *next, *previous, *ring_next, *ring_previous;
  reference_run runs[classes::pages];
};
struct reference_heap {
  void* store;
  struct {
    reference_run *first, *last;
  } available[classes::count];
  reference_segment* filed[classes::pages];
  std::uint32_t rooms;
  std::uint32_t round; // how far collect has come: any that says when it is done needs it
  std::size_t segments;
  // A bound on free memory needs what is in use, what went back, how much of that was wanted
  // again, and where to go on.
  std::uint32_t used, returned, missed;
  reference_segment *ring, *trim;
};

} // namespace gheap_probe
using namespace gheap_probe;

extern "C" {
extern const char size_reference_heap[sizeof(reference_heap)] = {};
extern const char size_local_heap[sizeof(plain_heap)] = {};
extern const char size_reference_segment[sizeof(reference_segment)] = {};
extern const char size_local_segment[sizeof(
    gheap::segment<alloc::local, gheap::no_hardening, gheap::build_shape>)] = {};

// Weak, as a template's functions are: GCC makes no tail call to a weak function on Arm.
[[gnu::weak]] void* reference_allocate_slow(reference_heap& heap, std::size_t cls);
[[gnu::weak]] void reference_after_free(reference_heap& heap, reference_run& run);
[[gnu::weak]] void* reference_allocate_large(void* store, std::size_t bytes, std::size_t align);
[[gnu::weak]] void reference_free_large(void* store, void* block);

// The heap's allocate and block_page's pop, in the same form: a different one compiles to a few
// bytes more or less.
[[gnu::always_inline]] inline void* reference_pop(reference_run& run) {
  reference_link* const top = run.free;
  if (top == nullptr)
    return nullptr;
  run.free = top->next;
  ++run.used;
  return top;
}
[[gnu::always_inline]] inline void* reference_class(reference_heap& heap, std::size_t cls) {
  if (reference_run* const run = heap.available[cls].first) [[likely]]
    if (void* const block = reference_pop(*run)) [[likely]]
      return block;
  return reference_allocate_slow(heap, cls);
}
inline void* reference_allocate(reference_heap& heap, std::size_t bytes, std::size_t align) {
  if (!alloc::valid_alignment(align)) [[unlikely]]
    return nullptr;
  if (classes::serves(bytes, align)) [[likely]]
    return reference_class(heap, classes::class_of(bytes, align));
  return reference_allocate_large(heap.store, bytes, align);
}
// Flattened, as the heap's are: a compiler that left a part out of line would hide its size.
[[gnu::noinline, gnu::flatten]] void* probe_reference_allocate(reference_heap& heap,
                                                               std::size_t bytes) {
  return reference_allocate(heap, bytes, 8);
}
[[gnu::noinline, gnu::flatten]] void probe_reference_free(reference_heap& heap, void* block) {
  if (block == nullptr)
    return;
  const auto at = reinterpret_cast<std::uintptr_t>(block);
  auto* const segment = reinterpret_cast<reference_segment*>(at & ~(segment_bytes - 1));
  if (static_cast<void*>(segment) == block) [[unlikely]]
    return reference_free_large(heap.store, block);
  reference_run& run = segment->runs[segment->first_page[(at & (segment_bytes - 1)) / page_bytes]];
  run.local_free = ::new (block) reference_link{run.local_free};
  --run.used;
  if (run.full || run.used == 0) [[unlikely]]
    reference_after_free(heap, run);
}

[[gnu::noinline, gnu::flatten]] void* probe_local_allocate(plain_heap& heap, std::size_t bytes) {
  return heap.allocate(bytes, 8);
}
[[gnu::noinline, gnu::flatten]] void probe_local_free(plain_heap& heap, void* block) {
  heap.deallocate(block);
}
[[gnu::noinline]] void probe_local_rest(plain_heap& heap) {
  heap.collect();
  heap.collect_all();
}
[[gnu::noinline]] void* probe_keyed_allocate(keyed_heap& heap, std::size_t bytes) {
  return heap.allocate(bytes);
}
[[gnu::noinline]] void probe_keyed_free(keyed_heap& heap, void* block) { heap.deallocate(block); }
[[gnu::noinline]] void probe_keyed_rest(keyed_heap& heap) { heap.collect(); }

// The only ones allowed atomic instructions, and required to have them.
[[gnu::noinline]] void* probe_shared_allocate(shared_heap& heap, std::size_t bytes) {
  return heap.allocate(bytes);
}
[[gnu::noinline]] void probe_shared_free(shared_heap& heap, void* block) { heap.deallocate(block); }
}
