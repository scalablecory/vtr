// The general heap of a Linux process (<vtr/gheap/system_heap.hpp> has its contract): a heap
// for each thread, over anonymous mappings the kernel is asked to back with huge pages.
//   general_heap   transparent huge pages (mmap_provider).
//   hugetlb_heap   the kernel's reserved huge pages first (hugetlb_provider), falling back to
//                  transparent ones. For a machine whose administrator has set some aside.
// Each is one heap for the process, beside the other. A program that names neither links
// nothing of them.
//
// A child made by fork() may use either, whatever the process's other threads were doing: at its
// first use the heap registers handlers (pthread_atfork) that hold its locks across the fork.
// They run after those a program registers later and before those it registered earlier, so a
// handler registered before the heap's first use must not allocate from it. Nothing covers a
// fork while another thread is still in the process's first call here: make that call before
// there are threads.
#pragma once

#include <cstddef>
#include <cstdint>
#include <pthread.h>
#include <sched.h>
#include <time.h>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/paging.hpp>
#include <vtr/allocators_hosted/mmap_provider.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/gheap/system_heap.hpp>
#include <vtr/random/entropy.hpp>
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
    random::getrandom_source kernel;
    hardened::seed drawn(0, 0);
    if (!random::make_key(kernel, drawn))
      vtr::panic("general_heap: no entropy");
    return drawn;
  }
  // Panics when the C library has no memory for three handlers more.
  template <class Heap>
  static void begun() noexcept {
    if (::pthread_atfork(&Heap::before_fork, &Heap::after_fork, &Heap::after_fork) != 0)
      vtr::panic("general_heap: no fork handlers");
  }
};

using general_heap = system_heap<linux_heap_system<alloc::mmap_provider>>;
using hugetlb_heap = system_heap<linux_heap_system<alloc::hugetlb_provider>>;

} // namespace vtr::gheap
