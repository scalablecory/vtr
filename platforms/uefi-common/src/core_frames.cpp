// The coroutine frame allocator of a multicore image (decision 0037): each core takes
// frames from its own pools and heap, so no allocation is shared between cores and none
// takes a lock. Linked only through setup_core_frames (the platform's start_cores); its
// vtr_frame_allocate and vtr_frame_deallocate replace runtime.cpp's weak ones.
#include "frames.hpp"
#include <new>
#include <vtr/allocators/heap.hpp>
#include <vtr/platform/platform.hpp>

extern "C" [[noreturn]] void vtr_panic_handler(const char* message, const char* file,
                                               unsigned line) noexcept;

namespace vtr::platform::detail {
namespace {
struct core_frames {
  explicit core_frames(std::span<std::byte> heap_memory) noexcept
      : heap(heap_memory), pools(&fallback) {}
  alloc::free_list_heap heap;
  frame_resource fallback{&heap_allocate, &heap_deallocate};
  default_frame_pools pools;

  // The pools fall back on the running core's heap (they are that core's).
  static void* heap_allocate(frame_resource*, std::size_t n) noexcept;
  static void heap_deallocate(frame_resource*, void* p, std::size_t) noexcept;
};
core_frames* per_core[max_cores] = {};

void* core_frames::heap_allocate(frame_resource*, std::size_t n) noexcept {
  return per_core[this_core()]->heap.allocate(n, 16);
}
void core_frames::heap_deallocate(frame_resource*, void* p, std::size_t) noexcept {
  per_core[this_core()]->heap.deallocate(p);
}

default_frame_pools& this_core_pools() noexcept {
  const unsigned c = this_core();
  return c == 0 ? frame_pools() : per_core[c]->pools;
}
} // namespace

bool setup_core_frames(unsigned core) noexcept {
  VTR_ASSERT(core > 0 && core < max_cores);
  if (per_core[core])
    return true;
  auto state = memory().allocate(sizeof(core_frames), alignof(core_frames));
  auto heap_memory = memory().allocate(core_heap_bytes, 4096);
  if (!state || !heap_memory)
    return false;
  per_core[core] = new (state->data()) core_frames(*heap_memory);
  return true;
}
} // namespace vtr::platform::detail

extern "C" {
void* vtr_frame_allocate(std::size_t size) noexcept {
  auto& f = vtr::platform::detail::this_core_pools();
  void* p = f.allocate(&f, size);
  if (!p)
    vtr_panic_handler("coroutine frame allocation failed", __FILE__, __LINE__);
  return p;
}
void vtr_frame_deallocate(void* p, std::size_t size) noexcept {
  auto& f = vtr::platform::detail::this_core_pools();
  f.deallocate(&f, p, size);
}
}
