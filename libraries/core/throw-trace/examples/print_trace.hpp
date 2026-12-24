// Prints where an exception was thrown, by the names that the build wrote into the program.
#pragma once

#include <cstdint>
#include <cstdio>
#include <exception>
#include <vtr/throw_trace/appended.hpp>
#include <vtr/throw_trace/trace.hpp>

// guide: print
// Where the program starts in memory. The linker knows it by this name.
extern "C" const char __ehdr_start[]; // NOLINT(*-reserved-identifier,*-identifier-naming)

inline void print_trace(const std::exception& e) {
  static const vtr::throw_trace::linux_runtime::appended_names self("/proc/self/exe");
  const auto trace = vtr::throw_trace::find(e);
  if (!trace || !self.table()) {
    std::puts("  (no trace)");
    return;
  }
  const auto print = [](const char* before, std::uintptr_t address) {
    const auto offset = address - reinterpret_cast<std::uintptr_t>(__ehdr_start);
    char text[128];
    std::uint32_t into = 0;
    if (offset > UINT32_MAX) // in a shared library, which has no names here
      return;
    const auto name = self.table()->function_at(static_cast<std::uint32_t>(offset), text, into);
    if (!name.empty())
      std::printf("  %s%.*s\n", before, static_cast<int>(name.size()), name.data());
  };
  for (int i = 0; i < trace->count; ++i)
    print("", trace->frames[i] - 1); // where a call returns to, so the call is before it
  for (int i = 0; i < trace->awaited; ++i)
    print("task ", trace->awaiters[i]);
}
// guide: end
