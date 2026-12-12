// The UART's per-character path on the host over a bus that answers at once (status
// read, FIFO write), and the divisor search init runs once.
#include <cstdint>
#include <vtr/bench/bench.hpp>
#include <vtr/cadence/uart.hpp>

namespace {
struct null_bus {
  std::uint32_t* last;
  template <vtr::regs::word T>
  T read(std::uint32_t) const noexcept {
    return 0; // never full, never anything received
  }
  template <vtr::regs::word T>
  void write(std::uint32_t, T v) const noexcept {
    *last = static_cast<std::uint32_t>(v);
  }
};
} // namespace

BENCHMARK("cadence: uart put", n) {
  std::uint32_t last = 0;
  vtr::cadence::uart<null_bus> u(null_bus{&last});
  for (std::uint64_t i = 0; i < n; ++i)
    (void)u.put(static_cast<char>(i));
  vtr::bench::do_not_optimize(last);
}

BENCHMARK("cadence: baud divisor search", n) {
  std::uint64_t sum = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    sum += vtr::cadence::uart_baud(100'000'000 + i, 115200)->cd;
  vtr::bench::do_not_optimize(sum);
}

VTR_BENCH_MAIN
