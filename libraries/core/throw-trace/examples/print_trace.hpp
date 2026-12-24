// Prints where an exception was thrown, by the names that the build wrote into the program.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <exception>
#include <link.h>
#include <sys/auxv.h>
#include <vtr/throw_trace/appended.hpp>
#include <vtr/throw_trace/trace.hpp>

// guide: print
// The names, opened before main: later there may be no file descriptor left for it.
inline const vtr::throw_trace::linux_runtime::appended_names own_names("/proc/self/exe");

// Prints the function at `address`. One without a name here, as in a shared library, is
// printed as its file and the place in it.
inline void print_function(std::FILE* to, const char* before, std::uintptr_t address) {
  // Linux says where the program's segments are listed: right behind its first header.
  const std::uintptr_t start = getauxval(AT_PHDR) - sizeof(ElfW(Ehdr));
  char text[128];
  std::uint32_t into = 0;
  std::string_view name;
  if (own_names.table() && address - start <= UINT32_MAX)
    name = own_names.table()->function_at(static_cast<std::uint32_t>(address - start), text, into);
  Dl_info in{};
  if (!name.empty()) {
    std::fprintf(to, "  %s%.*s\n", before, static_cast<int>(name.size()), name.data());
  } else if (dladdr(reinterpret_cast<const void*>(address), &in) != 0) {
    const char* slash = std::strrchr(in.dli_fname, '/');
    std::fprintf(to, "  %s(%s+0x%zx)\n", before, slash != nullptr ? slash + 1 : in.dli_fname,
                 address - reinterpret_cast<std::uintptr_t>(in.dli_fbase));
  }
}

inline void print_trace(const std::exception& e, std::FILE* to = stdout) {
  const auto trace = vtr::throw_trace::find(e);
  if (!trace) {
    std::fputs("  (no trace)\n", to);
    return;
  }
  for (int i = 0; i < trace->count; ++i)
    print_function(to, "", trace->frames[i] - 1); // a frame says where its call returns to
  if (trace->truncated)
    std::fputs("  (and their callers, for which the trace has no room)\n", to);
  for (int i = 0; i < trace->awaited; ++i)
    print_function(to, "task ", trace->awaiters[i]);
  if (trace->awaited_truncated)
    std::fputs("  (and the tasks that wait for these)\n", to);
}
// guide: end
