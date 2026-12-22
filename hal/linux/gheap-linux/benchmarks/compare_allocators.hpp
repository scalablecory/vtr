// The allocators gheap_compare measures, each as the same four function pointers, so that every
// one is called the same way: ours hardened and not, the C library's, mimalloc's and
// tcmalloc's. The last two are development tools (decision 0206), looked for with dlopen when
// the program runs: nothing links them, and one that is not installed is not measured.
#pragma once

#include <cstddef>
#include <cstdlib>
#include <dlfcn.h>
#include <malloc.h>
#include <optional>
#include <string_view>
#include <unistd.h>
#include <vtr/allocators/pool.hpp>
#include <vtr/gheap/linux.hpp>

namespace compare {

struct allocator {
  std::string_view name;
  void* (*allocate)(std::size_t bytes) = nullptr;
  void (*deallocate)(void* block) = nullptr; // none: it must be told the size
  void (*deallocate_sized)(void* block, std::size_t bytes) = nullptr;
  void (*give_back)() = nullptr; // whatever its API has to return free memory to the system
};

// Ours. The default is what a program gets; the other shows what the checks cost.
struct unhardened_system : vtr::gheap::linux_heap_system<vtr::alloc::mmap_provider> {
  using policy = vtr::gheap::heap_policy<vtr::gheap::thread_sync, vtr::gheap::no_hardening,
                                         vtr::gheap::huge_page_shape, vtr::gheap::coarse_clock>;
  static policy::hardening::seed keys() noexcept { return {}; }
};

// Aligned as malloc's blocks are, and no more: this family's natural alignment (up to 64) would
// take larger classes for some sizes than the others' callers get.
template <class Heap>
constexpr allocator ours(std::string_view name) {
  return {.name = name,
          .allocate = [](std::size_t bytes) noexcept { return Heap::allocate(bytes, 16); },
          .deallocate = [](void* block) noexcept { Heap::deallocate(block); },
          .deallocate_sized =
              [](void* block, std::size_t bytes) noexcept { Heap::deallocate(block, bytes, 16); },
          .give_back =
              []() noexcept {
                // Free runs wait a second in the store's cache, and no call shortens that.
                for (int turn = 0; turn < 2; ++turn) {
                  for (int i = 0; i < 1000 && Heap::collect(SIZE_MAX); ++i) {
                  }
                  if (turn == 0)
                    ::usleep(1'100'000);
                }
              }};
}

inline constexpr std::string_view names[] = {"gheap",    "gheap-unhardened", "glibc",
                                             "mimalloc", "tcmalloc",         "default_pool"};

template <class F>
bool find(void* library, const char* symbol, F& out) {
  out = reinterpret_cast<F>(::dlsym(library, symbol));
  return out != nullptr;
}

// A peer from its shared library, which stays loaded.
inline std::optional<allocator> peer(std::string_view name, const char* library,
                                     const char* allocate, const char* deallocate,
                                     const char* sized, const char* give_back) {
  // A sanitizer's runtime and another malloc do not share a process.
  if (::dlsym(RTLD_DEFAULT, "__asan_init") != nullptr ||
      ::dlsym(RTLD_DEFAULT, "__tsan_init") != nullptr)
    return std::nullopt;
  void* const loaded = ::dlopen(library, RTLD_NOW | RTLD_LOCAL);
  allocator found{.name = name};
  if (loaded == nullptr || !find(loaded, allocate, found.allocate) ||
      !find(loaded, deallocate, found.deallocate) || !find(loaded, sized, found.deallocate_sized) ||
      !find(loaded, give_back, found.give_back))
    return std::nullopt;
  return found;
}

// nullopt when this machine does not have it.
inline std::optional<allocator> by_name(std::string_view name) {
  if (name == "gheap")
    return ours<vtr::gheap::general_heap>(name);
  if (name == "gheap-unhardened")
    return ours<vtr::gheap::system_heap<unhardened_system>>(name);
  if (name == "glibc")
    return allocator{
        .name = name,
        .allocate = &std::malloc,
        .deallocate = &std::free,
        .deallocate_sized = [](void* block, std::size_t) noexcept { std::free(block); },
        .give_back = []() noexcept { ::malloc_trim(0); }};
  if (name == "mimalloc") {
    static void (*collect)(bool) = nullptr; // mi_collect(force)
    auto found =
        peer(name, "libmimalloc.so.2", "mi_malloc", "mi_free", "mi_free_size", "mi_collect");
    if (found) {
      collect = reinterpret_cast<void (*)(bool)>(found->give_back);
      found->give_back = []() noexcept { collect(true); };
    }
    return found;
  }
  if (name == "tcmalloc")
    return peer(name, "libtcmalloc_minimal.so.4", "tc_malloc", "tc_free", "tc_free_sized",
                "MallocExtension_ReleaseFreeMemory");
  if (name == "default_pool") // coroutine frames' own: every free needs the size
    return allocator{
        .name = name,
        .allocate =
            [](std::size_t bytes) noexcept { return vtr::alloc::default_pool::allocate(bytes); },
        .deallocate_sized =
            [](void* block, std::size_t bytes) noexcept {
              vtr::alloc::default_pool::deallocate(block, bytes);
            },
        .give_back = []() noexcept {}};
  return std::nullopt;
}

} // namespace compare
