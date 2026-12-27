// A free block of default_pool: its first word, the link of the list that it is on, and under
// AddressSanitizer its poison. The pool takes its chunks whole, so without it a read or a
// write of a freed block, a coroutine's frame above all, would look like any other access of
// the chunk. A block taken again at once is live again: an old pointer to it is not found.
//
// In other builds hide_block and show_block are empty, and the link is a plain load or store.
#pragma once

#include <cstddef>
#include <vtr/allocators/allocator.hpp>

#if defined(__SANITIZE_ADDRESS__)
#define VTR_ALLOC_POISONS_ 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define VTR_ALLOC_POISONS_ 1
#endif
#endif
#ifdef VTR_ALLOC_POISONS_
// The compiler's own, with -fsanitize=address; <sanitizer/asan_interface.h> declares them so.
extern "C" {
void __asan_poison_memory_region(const volatile void* at, std::size_t bytes);
void __asan_unpoison_memory_region(const volatile void* at, std::size_t bytes);
}
#define VTR_ALLOC_READS_POISON_ __attribute__((no_sanitize("address")))
#else
#define VTR_ALLOC_READS_POISON_ VTR_ALLOC_FORCE_INLINE
#endif

namespace vtr::alloc::pool_detail {

#ifdef VTR_ALLOC_POISONS_
inline constexpr bool hides_free_blocks = true;
#else
inline constexpr bool hides_free_blocks = false;
#endif

// The block after `block` on its list, or nullptr; `block` may be the list's head.
VTR_ALLOC_READS_POISON_ inline void* next_free(const void* block) noexcept {
  return *static_cast<void* const*>(block);
}
VTR_ALLOC_READS_POISON_ inline void link_free(void* block, void* next) noexcept {
  *static_cast<void**>(block) = next;
}

// From here on an access of the n bytes at p, but by the two functions above, is reported.
// So is this call for bytes that are hidden already: a block freed twice.
inline void hide_block([[maybe_unused]] void* p, [[maybe_unused]] std::size_t n) noexcept {
#ifdef VTR_ALLOC_POISONS_
  if (n != 0)
    (void)*static_cast<const volatile char*>(p);
  __asan_poison_memory_region(p, n);
#endif
}
// The n bytes at p may be used again.
inline void show_block([[maybe_unused]] void* p, [[maybe_unused]] std::size_t n) noexcept {
#ifdef VTR_ALLOC_POISONS_
  __asan_unpoison_memory_region(p, n);
#endif
}

} // namespace vtr::alloc::pool_detail
