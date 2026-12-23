// What a log line costs the loop on Windows: a record formatted and copied into the ring,
// with a writer thread that is awake and with one that has to be woken, and against the
// same line written by the loop itself. The output is NUL, so no console's cost is in it.
#include <cstdint>
#include <vtr/bench/bench.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/log/windows.hpp>

#define NOMINMAX
#include <Windows.h>

namespace {
using vtr::log::windows_console::console_out;

struct bench_clock {
  std::int64_t ns = 0;
  vtr::time::instant now() noexcept { return vtr::time::instant{++ns}; }
};
HANDLE nul() {
  static const HANDLE opened =
      ::CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
  return opened;
}
struct direct_out {
  void write(std::string_view piece) noexcept {
    DWORD written = 0;
    ::WriteFile(nul(), piece.data(), static_cast<DWORD>(piece.size()), &written, nullptr);
  }
};

// `pause` lets the writer thread go to sleep between two lines.
template <class Out>
void lines(Out out, std::uint64_t n, bool pause) {
  using console = vtr::log::console_sink<Out>;
  bench_clock clock;
  vtr::log::logger<vtr::log::config, vtr::log::sinks<console>> lg(
      vtr::time::clock_ref(clock),
      vtr::log::sinks<console>(console(std::move(out), {.colors = true, .uptime_origin = {}})));
  for (std::uint64_t i = 0; i < n; ++i) {
    lg.template info<vtr::log::cat::http, "GET {path} {status}">("/items/42", 200u);
    lg.drain_some(1);
    if (pause)
      for (int spin = 0; spin < 400; ++spin)
        ::YieldProcessor();
  }
}
} // namespace

BENCHMARK("log-windows: a record's line into the ring, one after another", n) {
  lines(console_out({.handle = nul()}), n, false);
}
BENCHMARK("log-windows: the same after a pause of 400 spins, its cost included", n) {
  lines(console_out({.handle = nul()}), n, true);
}
BENCHMARK("log-windows: the same written by the loop itself", n) { lines(direct_out{}, n, false); }

VTR_BENCH_MAIN
