// The stack trace of a thrown exception, captured where it was thrown (decision 0105).
//
// The capture replaces the C++ runtime's throw at link time: a program linked with
// `vtr::throw-trace-capture` (CMakeLists.txt; `--wrap` in an image, interposition on Linux
// through hal/linux/throw-trace-linux) sends every `__cxa_throw` through this component's
// `__wrap___cxa_throw`, which walks the throwing core's machine stack with
// `_Unwind_Backtrace` (the toolchain's unwinder when hosted, libraries/core/unwind's in an
// image) into a record in a fixed ring (no heap, no lock; hosted, one ring per thread),
// then throws. Every throw is
// recorded: a `vtr::raise`, an application's own `throw`, and the standard library's
// (libstdc++.so's own calls of `__cxa_throw` bind to the program's interposed one).
// A program that does not opt in has no wrap and none of this code; `vtr::raise` holds
// nothing for it.
//
// A catch finds the record of the exception it holds with `find`, by the thrown object's
// address: the newest record of that address, whose object a later allocation of an
// exception at the same address has not replaced (the allocation wrap forgets the old
// record). A program that calls `find` without the wrap does not link (the undefined
// `__real___cxa_allocate_exception`), so a forgotten opt-in is never a silent "no trace".
//
// Rethrow: `throw;`, `std::rethrow_exception` and a copy of a `std::exception_ptr` raise
// the same object again without `__cxa_throw`, so `find` answers the original throw's
// record (where it was first thrown, not where it was rethrown). An exception caught and a
// different object thrown in its place has its own record. An exception made by
// `std::make_exception_ptr` was never thrown: no record, even once rethrown.
//
// What a record holds is return addresses, the frame that called `__cxa_throw` first (for
// a raise, `vtr::raise`'s own): the frames of the throw site and its callers, as the
// machine stack held them (a coroutine resumed by an executor shows the resume path, not
// who awaited it). Then its awaited part (decision 0107 items 1 to 3): when the exception
// first leaves a vtr coroutine's body, the capture's wrap of that boundary
// (`vtr_coro_keep_exception`, src/awaited.cpp) walks from that coroutine through each one
// awaiting it (vtr/coro/async_frame.hpp) and keeps each one's destroy function, which
// names it. Turning an address into a name is the host's (web's error page asks its
// host's symbols).
#pragma once

#include <cstddef>
#include <cstdint>
#include <exception>
#include <optional>

namespace vtr::throw_trace {

// The frames a record holds; a deeper stack keeps the innermost ones (record::truncated).
inline constexpr std::size_t max_frames = 16;
// The records in the ring: the newest `slots` throws. Decision 0096 item 9's exception
// pool holds four exceptions per core at once, so four records cover every exception
// alive on one core. Hosted, where any thread may throw, each thread has a ring of its
// own (src/capture.cpp), so the newest `slots` throws are the calling thread's.
inline constexpr std::size_t slots = 4;

// One throw: the object thrown, the return addresses of the stack that threw it, and the
// coroutines awaiting the one it left (none when it left no vtr coroutine, or not yet).
struct record {
  const void* object = nullptr;        // the thrown object, as `__cxa_throw` was given it
  std::uint8_t count = 0;              // frames held, at most max_frames
  bool truncated = false;              // the stack was deeper than max_frames
  std::uint8_t awaited = 0;            // awaited frames held, at most max_frames
  bool awaited_truncated = false;      // the chain went on past max_frames
  std::uintptr_t frames[max_frames]{}; // return addresses, the throwing frame first
  // Each coroutine's destroy function (a function's start, not a return address): the
  // one the exception left first, then the one awaiting it, and so on outward.
  std::uintptr_t awaiters[max_frames]{};
};

// The record of `thrown`'s throw: the newest whose object is thrown's most derived object.
// std::nullopt when it was never thrown (`std::make_exception_ptr`), or its record was
// overwritten by `slots` later throws. Called from a catch on the core that threw
// (hosted: the thread that threw; an exception carried to another thread, as a
// `std::exception_ptr`, is answered from that thread's ring: none, unless that thread
// threw an object at the same address among its last `slots` throws, whose record then
// answers).
[[nodiscard]] std::optional<record> find(const std::exception& thrown) noexcept;

// Throws seen since the program started (hosted: by the calling thread), and the records
// a later throw overwrote while `find` copied them (it skipped them). Both wrap at 2^32.
struct stats {
  std::uint32_t thrown = 0;
  std::uint32_t torn = 0;
};
[[nodiscard]] stats counters() noexcept;

} // namespace vtr::throw_trace
