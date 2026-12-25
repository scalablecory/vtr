// The stack trace of a thrown exception, captured where it was thrown (decision 0105).
//
// The capture replaces the C++ runtime's throw at link time: a program linked with
// `vtr::throw-trace-capture` (CMakeLists.txt; `--wrap` in an image, interposition on Linux through
// hal/linux/throw-trace-linux) sends every `__cxa_throw` through this component's
// `__wrap___cxa_throw`, which walks the throwing core's machine stack with `_Unwind_Backtrace` (the
// toolchain's unwinder when hosted, libraries/core/unwind's in an image) into a record, then
// throws. An image has a static record for each exception slot of a core, and for an exception in
// memory one in the same piece; hosted records share a table across threads (no lock on Linux).
// Every throw is observed: a `vtr::raise`, an application's own `throw`, and the standard library's
// (libstdc++.so's own calls of `__cxa_throw` bind to the program's interposed one). A program that
// does not opt in has no wrap and none of this code; `vtr::raise` holds nothing for it.
//
// A catch finds the record of the exception it holds with `find`, by the thrown object's
// address. A record lives until its exception's final release. A hosted program that holds
// more exceptions than there are static records has further ones in blocks of memory from
// the system, which it keeps; only a throw that finds no memory for its record goes without,
// and is counted. The allocation wrap clears reused storage, including never-thrown objects.
// A call without the capture does not link (the undefined `__real___cxa_allocate_exception`,
// on Windows `find` itself), so a forgotten opt-in is never a silent "no trace".
//
// On Windows the capture is hal/windows/throw-trace-windows, which wraps the Microsoft
// runtime's functions instead; the rest of this comment holds there too, but that a rethrown
// std::exception_ptr is a copy, with the original throw's record.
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
// names it. print.hpp prints a record with the names of its addresses.
#pragma once

#include <cstddef>
#include <cstdint>
#include <exception>
#include <optional>

namespace vtr::throw_trace {

// Whether this system has a capture to link. Every one has.
inline constexpr bool captures = true;

// The frames a record holds; a deeper stack keeps the innermost ones (record::truncated).
inline constexpr std::size_t max_frames = 16;
// The static records of each core of an image: one for each of its exception slots
// (vtr/cxxabi/runtime.hpp, `slots_per_core`).
inline constexpr std::size_t slots = 4;
// The static records of a hosted process, for the exceptions that all its threads hold at a time;
// for more it takes memory from the system. On Windows std::current_exception and
// std::rethrow_exception copy the object, and each copy has a record: an exception that is held
// takes one, and one more while it is caught.
#ifdef _WIN32
inline constexpr std::size_t hosted_slots = 32;
#else
inline constexpr std::size_t hosted_slots = 16;
#endif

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

// A copy of the live exception's original trace, matched by its most derived address.
// std::nullopt for a never-thrown object, and hosted when the throw found no memory for it.
// Images retain cxxabi's core-local exception ownership; hosted exception_ptrs may move
// between threads and outlive their producing thread. No allocation; does not throw.
[[nodiscard]] std::optional<record> find(const std::exception& thrown) noexcept;
// The same for whatever exception `thrown` holds, also one that is no std::exception;
// std::nullopt for a null pointer.
[[nodiscard]] std::optional<record> find(const std::exception_ptr& thrown) noexcept;

// Throws observed, interrupted image record copies skipped, and hosted traces dropped for
// want of memory. Hosted counters are per calling thread; image counters span cores.
// All wrap independently at 2^32; wrapping does not affect lookup or lifetime.
struct stats {
  std::uint32_t thrown = 0;
  std::uint32_t torn = 0;
  std::uint32_t dropped = 0;
};
[[nodiscard]] stats counters() noexcept;

} // namespace vtr::throw_trace
