// gheap_page_footprint's object: the page's two operations in each build shape, beside what
// they would be written by hand for one core and no hardening. The gate holds the single-core
// ones to the hand-written size (an owner check or a remote list is more code), every atomic
// instruction to the probe_shared_ functions, and each descriptor's size, given as the size
// of an array, to its reference's.
#include <cstddef>
#include <cstdint>
#include <new>
#include <utility>
#include <vtr/gheap/page.hpp>

// A named namespace, so the probes that take these types have external linkage.
namespace gheap_probe {

using vtr::gheap::block_page;
using vtr::gheap::hardened;
using vtr::gheap::no_hardening;
using local = vtr::alloc::local;
using shared = vtr::alloc::concurrent;

using plain_page = block_page<local, no_hardening>;
using keyed_page = block_page<local, hardened>;
using shared_page = block_page<shared, no_hardening>;
using build_page = block_page<vtr::gheap::build_sync, hardened>;

struct reference_link {
  reference_link* next;
};
struct reference_page {
  reference_link *free, *local_free;
  std::uint32_t used, carved, capacity, block_bytes;

  // block_page's, with the lines for other heaps' frees and for encoding left out, in the same
  // form: a different one compiles to a few bytes more or less.
  bool refill(std::byte* blocks) noexcept {
    free = std::exchange(local_free, nullptr);
    if (free == nullptr && carved < capacity) {
      std::byte* const fresh = blocks + std::size_t{carved} * block_bytes;
      free = ::new (static_cast<void*>(fresh)) reference_link{nullptr};
      ++carved;
    }
    return free != nullptr;
  }
};
struct reference_keyed_page : reference_page {
  std::uintptr_t key;
};
struct reference_shared_page : reference_page {
  void* remote;
};

} // namespace gheap_probe
using namespace gheap_probe;

extern "C" {
extern const char size_reference_plain[sizeof(reference_page)] = {};
extern const char size_reference_keyed[sizeof(reference_keyed_page)] = {};
extern const char size_reference_shared[sizeof(reference_shared_page)] = {};
extern const char size_local_plain[sizeof(plain_page)] = {};
extern const char size_local_keyed[sizeof(keyed_page)] = {};
extern const char size_shared_plain[sizeof(shared_page)] = {};

[[gnu::noinline]] void probe_reference_free(reference_page& page, void* block) {
  page.local_free = ::new (block) reference_link{page.local_free};
  --page.used;
}
[[gnu::noinline]] void* probe_reference_allocate(reference_page& page, std::byte* blocks) {
  if (page.free == nullptr && !page.refill(blocks))
    return nullptr;
  reference_link* const top = page.free;
  page.free = top->next;
  ++page.used;
  return top;
}

[[gnu::noinline]] void probe_local_free(plain_page& page, void* block, plain_page::id owner,
                                        plain_page::id self) {
  page.deallocate(block, owner, self);
}
[[gnu::noinline]] void* probe_local_allocate(plain_page& page, std::byte* blocks) {
  return page.allocate(blocks);
}
[[gnu::noinline]] void probe_keyed_free(keyed_page& page, void* block, keyed_page::id owner,
                                        keyed_page::id self) {
  page.deallocate(block, owner, self);
}
[[gnu::noinline]] void* probe_keyed_allocate(keyed_page& page, std::byte* blocks) {
  return page.allocate(blocks);
}

// The only ones allowed atomic instructions, and required to have them.
[[gnu::noinline]] void probe_shared_free(shared_page& page, void* block, shared_page::id owner,
                                         shared_page::id self) {
  page.deallocate(block, owner, self);
}
[[gnu::noinline]] void* probe_shared_allocate(shared_page& page, std::byte* blocks) {
  return page.allocate(blocks);
}

#if !__STDC_HOSTED__ && VTR_ALLOC_MAX_CPUS == 1
// A single-core build's own page, as a program there gets it by default.
[[gnu::noinline]] void probe_build_free(build_page& page, void* block, build_page::id owner,
                                        build_page::id self) {
  page.deallocate(block, owner, self);
}
[[gnu::noinline]] void* probe_build_allocate(build_page& page, std::byte* blocks) {
  return page.allocate(blocks);
}
#endif
}
