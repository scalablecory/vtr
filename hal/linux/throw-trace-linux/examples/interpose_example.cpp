// throw-trace-linux: a program linked with throw-trace's capture throws from inside
// libstdc++.so (`vector::at`), catches it, and prints the trace the capture recorded and
// which shared object the runtime's `__cxa_throw` was found in.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <dlfcn.h>
#include <stdexcept>
#include <typeinfo>
#include <vector>
#include <vtr/throw_trace/linux.hpp>
#include <vtr/throw_trace/trace.hpp>

extern "C" [[noreturn]] void __wrap___cxa_throw(void* object, std::type_info* type, // NOLINT
                                                void (*destroy)(void*));

int main() {
  const std::vector<int> empty;
  try {
    std::vector<int> const* volatile v = &empty;
    std::printf("%d\n", v->at(1));
  } catch (const std::out_of_range& e) {
    const auto trace = vtr::throw_trace::find(e);
    if (!trace)
      return 1;
    std::printf("%s: %u frames\n", e.what(), trace->count);
    for (std::uint8_t i = 0; i < trace->count; ++i)
      std::printf("  #%u 0x%zx\n", i, static_cast<std::size_t>(trace->frames[i]));
  }
  const void* runtime = vtr::throw_trace::linux_runtime::next_definition(
      "__cxa_throw", reinterpret_cast<const void*>(&__wrap___cxa_throw));
  Dl_info info{};
  if (runtime == nullptr || dladdr(runtime, &info) == 0)
    return 1;
  std::printf("the runtime's __cxa_throw: %s\n", info.dli_fname);
  return 0;
}
