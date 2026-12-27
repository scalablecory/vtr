// What a measured function uses, on every target: values that the compiler may not leave out, and
// a smaller problem for a smoke run. bench.hpp includes it.
#pragma once

#include <cstdint>
#include <string_view>

namespace vtr::bench {

// Has the compiler make `value`: for a result nothing else reads.
template <class T>
inline void do_not_optimize(T const& value) {
  asm volatile("" : : "r,m"(value) : "memory");
}
// Has the compiler make `value` and then forget what it knows about it: for an input, which
// would otherwise be a known constant that the measured code is specialized for.
// do_not_optimize only reads its argument, so a constant passed through it stays known.
template <class T>
inline void hide(T& value) {
  asm volatile("" : "+m"(value) : : "memory");
}
inline void clobber() { asm volatile("" : : : "memory"); }

// True during a `--quick` smoke run (ctest's `<name>_smoke`). A benchmark whose problem
// size makes the smoke run slow picks a smaller size for it with `size()`, so the
// measured size is not shrunk to fit the smoke timeout.
inline bool& smoke_flag() {
  static bool quick = false;
  return quick;
}
inline bool smoke() { return smoke_flag(); }
template <class T>
inline T size(T smoke_size, T measured_size) {
  return smoke() ? smoke_size : measured_size;
}

// A benchmark: what does the measured work so many times.
struct entry {
  std::string_view name;
  void (*fn)(std::uint64_t iterations);
};

} // namespace vtr::bench
