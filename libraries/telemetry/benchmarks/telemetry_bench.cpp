// What callers pay for in telemetry: formatting the counters. The web app's /stats page
// and its 30 s serial dump format about 150 counters in about 12 groups, with values from
// zero to large byte counts.
#include <vtr/bench/bench.hpp>
#include <vtr/telemetry/counters.hpp>

namespace {
void sink(void* ctx, std::string_view s) noexcept { *static_cast<std::size_t*>(ctx) += s.size(); }
} // namespace

BENCHMARK("telemetry: format a /stats page (12 groups, 144 counters)", n) {
  static const char* const names[12] = {"exec",    "http", "tcp",  "ip",  "pool.conn", "pool.rx",
                                        "pool.tx", "dhcp", "mdns", "nic", "frames",    "bulk"};
  vtr::telemetry::counter c[12][12];
  for (unsigned g = 0; g < 12; ++g)
    for (unsigned i = 0; i < 12; ++i) // 0, small, and byte counts up to 2^40
      c[g][i] = {"some_counter_name", i % 3 == 0 ? 0 : (1ull << (i * 3 + g % 4)) + i};
  std::size_t bytes = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    for (unsigned g = 0; g < 12; ++g)
      vtr::telemetry::dump(names[g], c[g], sink, &bytes);
  vtr::bench::do_not_optimize(bytes);
}

VTR_BENCH_MAIN
