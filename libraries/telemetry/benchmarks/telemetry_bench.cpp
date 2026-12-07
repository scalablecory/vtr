// Cost of formatting counters (the 30 s serial dump formats about 150).
#include <vtr/bench/bench.hpp>
#include <vtr/telemetry/counters.hpp>

namespace {
void sink(void* ctx, std::string_view s) noexcept { *static_cast<std::size_t*>(ctx) += s.size(); }
} // namespace

BENCHMARK("telemetry: dump 16 counters", n) {
  vtr::telemetry::counter c[16];
  for (unsigned i = 0; i < 16; ++i)
    c[i] = {"some_counter_name", 1234567ull * i};
  std::size_t bytes = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::telemetry::dump("group", c, sink, &bytes);
  vtr::bench::do_not_optimize(bytes);
}

VTR_BENCH_MAIN
