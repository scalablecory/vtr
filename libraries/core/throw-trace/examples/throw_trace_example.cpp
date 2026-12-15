// throw-trace: a failure raised two calls deep, caught, and the return addresses of the
// stack that raised it printed (symbolizing them is the host's: addr2line takes them).
#include <cstdio>
#include <vtr/core/failure.hpp>
#include <vtr/throw_trace/trace.hpp>

[[gnu::noinline]] void open_volume() { vtr::raise<vtr::state_conflict>(vtr::errc::closed); }
[[gnu::noinline]] void mount() {
  open_volume();
  std::puts("not reached");
}

int main() {
  try {
    mount();
  } catch (const vtr::failure& e) {
    const auto trace = vtr::throw_trace::find(e);
    if (!trace)
      return 1;
    std::printf("%s: %u frames%s\n", e.what(), trace->count, trace->truncated ? " (more)" : "");
    for (std::uint8_t i = 0; i < trace->count; ++i)
      std::printf("  #%u 0x%zx\n", i, static_cast<std::size_t>(trace->frames[i]));
    return trace->count >= 3 ? 0 : 1;
  }
  return 1;
}
