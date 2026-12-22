// The general heap of a Linux process (<vtr/gheap/system_heap.hpp> has its contract): a heap
// for each thread, over anonymous mappings the kernel is asked to back with huge pages.
//   general_heap   transparent huge pages (mmap_provider).
//   hugetlb_heap   the kernel's reserved huge pages first (hugetlb_provider), falling back to
//                  transparent ones. For a machine whose administrator has set some aside.
// Each is one heap for the process, beside the other. A program that names neither links
// nothing of them.
//
// Not for a child after fork() in a process with more than one thread: the heap's lock may
// have been held by a thread the child does not have.
#pragma once

#include <cstddef>
#include <cstdint>
#include <sched.h>
#include <span>
#include <time.h>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/paging.hpp>
#include <vtr/allocators_hosted/mmap_provider.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/gheap/system_heap.hpp>
#include <vtr/random/getrandom.hpp>

namespace vtr::gheap {

// alloc::concurrent for threads: whoever holds a lock may not be running, so a thread that
// waits for it gives up the CPU.
struct thread_sync : alloc::concurrent {
  static void relax() noexcept { ::sched_yield(); }
};

// A purge_clock: CLOCK_MONOTONIC_COARSE, a few milliseconds coarse and no system call.
struct coarse_clock {
  static std::uint64_t now_ms() noexcept {
    timespec now{};
    ::clock_gettime(CLOCK_MONOTONIC_COARSE, &now);
    return static_cast<std::uint64_t>(now.tv_sec) * 1000 +
           static_cast<std::uint64_t>(now.tv_nsec) / 1'000'000;
  }
};

// The heap_system of both: hardened, one huge page a segment. Derive from it to add
// options().
template <alloc::paging_provider Provider>
struct linux_heap_system {
  using provider = Provider;
  using policy = heap_policy<thread_sync, hardened, huge_page_shape, coarse_clock>;
  static provider& memory() noexcept {
    static constinit provider mappings;
    return mappings;
  }
  // From getrandom(2). Panics when the kernel gives none.
  static hardened::seed keys() noexcept {
    std::uint64_t bits = 0;
    if (!random::getrandom_source{}.fill(std::as_writable_bytes(std::span(&bits, 1))))
      vtr::panic("general_heap: no entropy");
    return hardened::seed(bits);
  }
};

using general_heap = system_heap<linux_heap_system<alloc::mmap_provider>>;
using hugetlb_heap = system_heap<linux_heap_system<alloc::hugetlb_provider>>;

} // namespace vtr::gheap
