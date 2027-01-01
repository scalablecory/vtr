// The C allocation functions over the general heap, defined under the C library's names so that
// the dynamic linker binds every caller to them, the C library included. What each does with
// odd arguments is what glibc 2.39 does.
//
// A block the C library's malloc gave out (the dynamic linker's first ones, or one a library
// got by a private name) goes back to it: each function that takes a block asks the heap
// whether it is one of its own.
#include <vtr/malloc_shim/malloc_shim.hpp>

#include <algorithm>
#include <bit>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <dlfcn.h>
#include <malloc.h>
#include <stdlib.h>
#include <unistd.h>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators_hosted/mmap_provider.hpp>
#include <vtr/gheap/linux.hpp>

#define VTR_SHIM_EXPORT extern "C" [[gnu::visibility("default")]]

// glibc's own, by the names it exports for a malloc that wraps it.
extern "C" void __libc_free(void* block);
extern "C" void* __libc_realloc(void* block, std::size_t bytes);

namespace {

struct shim_system : vtr::gheap::linux_heap_system<vtr::alloc::mmap_provider> {};
using heap = vtr::gheap::system_heap<shim_system>;

constexpr std::size_t least_align = alignof(std::max_align_t);

// Whether `bytes`, a size or an alignment, is more than any machine has: a wrong argument, and
// not memory that ran out. Sets errno.
bool impossible(std::size_t bytes) noexcept {
  if (bytes <= vtr::alloc::max_request) [[likely]]
    return false;
  errno = ENOMEM;
  return true;
}

// `align` is a power of two. nullptr and errno for an impossible argument. Without memory the
// heap ends the program.
void* allocate(std::size_t bytes, std::size_t align = least_align) noexcept {
  if (impossible(bytes | align)) [[unlikely]]
    return nullptr;
  return heap::allocate(bytes, std::max(align, least_align));
}

bool foreign(const void* block) noexcept { return !heap::owns(block); }

} // namespace

namespace vtr::malloc_shim {

gheap::system_heap_stats stats() noexcept { return heap::stats(); }
bool owns(const void* block) noexcept { return heap::owns(block); }

} // namespace vtr::malloc_shim

VTR_SHIM_EXPORT void* malloc(std::size_t bytes) noexcept { return allocate(bytes); }

VTR_SHIM_EXPORT void free(void* block) noexcept {
  if (block == nullptr)
    return;
  const int before = errno; // POSIX: free leaves it alone, though an munmap may fail
  if (foreign(block)) [[unlikely]]
    __libc_free(block);
  else
    heap::deallocate(block);
  errno = before;
}

VTR_SHIM_EXPORT void* calloc(std::size_t count, std::size_t each) noexcept {
  std::size_t bytes;
  if (__builtin_mul_overflow(count, each, &bytes)) {
    errno = ENOMEM;
    return nullptr;
  }
  void* const block = allocate(bytes);
  if (block != nullptr) // a large block may be a cached one, so none is known to be zero
    std::memset(block, 0, bytes);
  return block;
}

VTR_SHIM_EXPORT void* realloc(void* block, std::size_t bytes) noexcept {
  if (block == nullptr)
    return allocate(bytes);
  if (bytes == 0) {
    ::free(block);
    return nullptr;
  }
  if (foreign(block)) [[unlikely]] // only its own malloc knows its size
    return __libc_realloc(block, bytes);
  if (impossible(bytes)) [[unlikely]]
    return nullptr;
  return heap::reallocate(block, bytes, least_align);
}

VTR_SHIM_EXPORT void* reallocarray(void* block, std::size_t count, std::size_t each) noexcept {
  std::size_t bytes;
  if (__builtin_mul_overflow(count, each, &bytes)) {
    errno = ENOMEM;
    return nullptr;
  }
  return ::realloc(block, bytes);
}

// The one that returns its error, leaving errno and `*out` alone.
VTR_SHIM_EXPORT int posix_memalign(void** out, std::size_t align, std::size_t bytes) noexcept {
  if (!std::has_single_bit(align) || align % sizeof(void*) != 0)
    return EINVAL;
  const int before = errno;
  void* const block = allocate(bytes, align);
  errno = before;
  if (block == nullptr)
    return ENOMEM;
  *out = block;
  return 0;
}

VTR_SHIM_EXPORT void* aligned_alloc(std::size_t align, std::size_t bytes) noexcept {
  if (!std::has_single_bit(align)) {
    errno = EINVAL;
    return nullptr;
  }
  return allocate(bytes, align);
}

// The old one: an alignment that is no power of two counts as the next.
VTR_SHIM_EXPORT void* memalign(std::size_t align, std::size_t bytes) noexcept {
  if (align > SIZE_MAX / 2 + 1) {
    errno = EINVAL;
    return nullptr;
  }
  return allocate(bytes, std::bit_ceil(align));
}

VTR_SHIM_EXPORT void* valloc(std::size_t bytes) noexcept {
  return allocate(bytes, static_cast<std::size_t>(::getpagesize()));
}

VTR_SHIM_EXPORT void* pvalloc(std::size_t bytes) noexcept {
  const auto page = static_cast<std::size_t>(::getpagesize());
  std::size_t end;
  if (__builtin_add_overflow(bytes, page - 1, &end)) {
    errno = ENOMEM;
    return nullptr;
  }
  return allocate(end & ~(page - 1), page);
}

VTR_SHIM_EXPORT std::size_t malloc_usable_size(void* block) noexcept {
  if (block == nullptr)
    return 0;
  if (foreign(block)) [[unlikely]] {
    using function = std::size_t (*)(void*);
    const auto next = reinterpret_cast<function>(::dlsym(RTLD_NEXT, "malloc_usable_size"));
    return next != nullptr ? next(block) : 0;
  }
  return heap::usable_size(block);
}

// C23's, which glibc 2.39 does not have. The hardened heap panics on a wrong size.
VTR_SHIM_EXPORT void free_sized(void* block, std::size_t bytes) noexcept {
  if (block == nullptr || foreign(block))
    return ::free(block);
  const int before = errno;
  heap::deallocate(block, bytes, least_align);
  errno = before;
}
VTR_SHIM_EXPORT void free_aligned_sized(void* block, std::size_t align,
                                        std::size_t bytes) noexcept {
  if (block == nullptr || foreign(block))
    return ::free(block);
  const int before = errno;
  heap::deallocate(block, bytes, std::max(align, least_align));
  errno = before;
}

// The calling thread's heap, those without a thread and the shared cache; `pad`, how much glibc
// would keep at its heap's top, means nothing here. 1 when something went back, as glibc says
// it.
VTR_SHIM_EXPORT int malloc_trim(std::size_t) noexcept {
  const auto kept = [] {
    const auto now = heap::stats().store;
    return now.held - now.returned;
  };
  const std::size_t before = kept();
  heap::give_back();
  return kept() < before ? 1 : 0;
}
