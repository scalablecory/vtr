// The general heap of a Windows process (<vtr/gheap/system_heap.hpp> has its contract): a
// heap for each thread, over memory from VirtualAlloc2 in pages of 4 KiB. One heap for the
// program, beside the C library's, and one for each DLL that names it: a block is freed in the
// module that allocated it. What does not name it links nothing of it.
//
// Memory that it gives back leaves the process at once, but Windows goes on counting it
// against the system's commit limit until a whole segment (2 MiB) of it goes: footprint()
// is what the heap has from Windows without it, and Task Manager's "commit size" is more.
//
// Not from a DLL's DllMain or its static destructors at the end of the process: Windows has
// ended the other threads by then, and one of them may have held the heap's lock.
#pragma once

#include <cstdint>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators_windows/virtual_provider.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/gheap/system_heap.hpp>
#include <vtr/random/bcrypt.hpp>
#include <vtr/random/entropy.hpp>

namespace vtr::gheap {

// alloc::concurrent for threads: whoever holds a lock may not be running, so a thread that
// waits for it gives up the processor (SwitchToThread, and a sleep when no other is ready).
struct thread_sync : alloc::concurrent {
  static void relax() noexcept;
};

// A purge_clock: GetTickCount64, some 16 milliseconds coarse and no system call.
struct tick_clock {
  static std::uint64_t now_ms() noexcept;
};

// The heap_system of general_heap: hardened, 2 MiB a segment. Derive from it to add options().
struct windows_heap_system {
  using provider = alloc::virtual_provider;
  using policy = heap_policy<thread_sync, hardened, huge_page_shape, tick_clock>;
  static provider& memory() noexcept {
    static constinit provider regions;
    return regions;
  }
  // From BCryptGenRandom. Panics when Windows gives none.
  static hardened::seed keys() noexcept {
    random::bcrypt_source system;
    hardened::seed drawn(0, 0);
    if (!random::make_key(system, drawn))
      vtr::panic("general_heap: no entropy");
    return drawn;
  }
};

using general_heap = system_heap<windows_heap_system>;

} // namespace vtr::gheap
