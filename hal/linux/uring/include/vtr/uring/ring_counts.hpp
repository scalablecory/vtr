// What a ring asks the kernel for, and why each call was made: for a program that is built to be
// looked at, and for no other. The library is built without it, and then has no byte of it.
//
// A program that wants the counts compiles `src/ring.cpp` itself with VTR_URING_COUNTS defined
// (its own object then stands for the library's) and defines counts_of_this_thread(). Nothing in
// ring.hpp changes with it, so the rest of the library fits both. `ring::stats()` is there in
// every build and has the sums without the reasons.
//
// The counts are a thread's: a ring belongs to one. Somebody else may read them while they
// change, each number by itself, when they lie in memory that both see.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace vtr::uring {

// Why io_uring_enter was called.
enum class enter_reason : std::uint8_t {
  flush,     // ring::flush() by whoever called it: a write with io::flush, before it returns
  poll,      // the loop's pass: what the turn before it queued
  completed, // the loop's pass: completions that the kernel holds until somebody enters
  before,    // wait(): what was still queued, just before the sleep
  sleep,     // wait(): nothing is left to do until something completes or the time is over
  full,      // the submission queue had no room for the next operation
  close,     // close_fd(): the cancels of the operations on a descriptor
};
inline constexpr std::size_t enter_reasons = 7;
inline constexpr std::size_t counted_opcodes = 128; // IORING_OP_LAST is well below it

// Read by tools/perf/ring_counts.py as an array of 64-bit numbers in this order: change both.
struct ring_counts {
  std::array<std::uint64_t, enter_reasons> enters{};      // calls, by enter_reason
  std::array<std::uint64_t, enter_reasons> submitted{};   // operations that they gave the kernel
  std::array<std::uint64_t, counted_opcodes> by_opcode{}; // the same operations, by IORING_OP_*
};
static_assert(sizeof(ring_counts) == (2 * enter_reasons + counted_opcodes) * 8);

// Where this thread's counts are kept. Defined by the program, not by the library.
ring_counts& counts_of_this_thread() noexcept;

} // namespace vtr::uring
