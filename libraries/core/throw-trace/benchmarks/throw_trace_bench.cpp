// What tracing adds to a throw: a raise caught at once, with the capture linked (every
// raise walks the stack into the ring), and `find` of a caught failure's record; and what
// naming a frame costs: a name table's lookup, in a table of hello_web's 2,618 functions
// (trace_names.py's `bench_fixture`, which CMake writes beside this program).
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string_view>
#include <vector>

#include <vtr/bench/bench.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/throw_trace/names.hpp>
#include <vtr/throw_trace/trace.hpp>

namespace {

[[gnu::noinline]] void raise_closed() { vtr::raise<vtr::state_conflict>(vtr::errc::closed); }
void (*volatile raise_fn)() = raise_closed;

// The table's bytes, read once: from the file `VTR_TRACE_NAMES_BENCH` names in the
// environment (a saved copy of an older build reads its own table), else from CMake's.
const std::vector<std::byte>& bench_table() {
  static const std::vector<std::byte> bytes = [] {
    std::vector<std::byte> out;
    const char* path = std::getenv("VTR_TRACE_NAMES_BENCH");
    if (std::FILE* f = std::fopen(path != nullptr ? path : VTR_TRACE_NAMES_BENCH, "rb")) {
      for (int c = std::fgetc(f); c != EOF; c = std::fgetc(f))
        out.push_back(static_cast<std::byte>(c));
      std::fclose(f);
    }
    return out;
  }();
  return bytes;
}

// The fixture's functions start at 0x1000 and end 2,778,547 bytes past it.
constexpr std::uint32_t first_function = 0x1000;
constexpr std::uint32_t span = 2'778'547;

} // namespace

BENCHMARK("throw-trace: name a return address in a table of 2,618 functions", n) {
  const std::optional<vtr::throw_trace::name_table> table =
      vtr::throw_trace::name_table::open(bench_table());
  if (!table || table->functions() != 2618) {
    std::fputs("throw_trace_bench: no bench table\n", stderr);
    return;
  }
  char out[256];
  std::uint32_t at = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    // Addresses spread over the table by a multiplicative step, a few past its end.
    at = (at + 2'654'435'761U) % (span + 100'000);
    std::uint32_t into = 0;
    const std::string_view name = table->function_at(first_function + at, out, into);
    vtr::bench::do_not_optimize(name);
    vtr::bench::do_not_optimize(into);
  }
}

BENCHMARK("throw-trace: raise and catch, the trace captured", n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    try {
      raise_fn();
    } catch (const vtr::state_conflict& e) {
      vtr::bench::do_not_optimize(e);
    }
  }
}

BENCHMARK("throw-trace: find a caught failure's record", n) {
  try {
    raise_fn();
  } catch (const vtr::state_conflict& e) {
    for (std::uint64_t i = 0; i < n; ++i) {
      auto r = vtr::throw_trace::find(e);
      vtr::bench::do_not_optimize(r);
    }
  }
}

VTR_BENCH_MAIN
