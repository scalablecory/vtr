// The cost of the ADC machinery: the code conversion (what a driver does per sample), and
// a read and a 64-sample capture through the simulated converter (virtual time, so the
// number is the code's cost, not the conversion's).
#include <cstdint>
#include <vtr/adc/sim.hpp>
#include <vtr/bench/bench.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace adc = vtr::adc;

namespace {
using conv = adc::sim::converter<1>;

vtr::task<void> reads(conv::channel& ch, std::uint64_t n, std::uint64_t& sum) {
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto r = co_await ch.read();
    sum += r ? *r : 0;
  }
}

vtr::task<void> captures(conv::channel& ch, vtr::fixed_buffer_pool<128, 2>& pool, std::uint64_t n,
                         std::uint64_t& sum) {
  for (std::uint64_t i = 0; i < n; ++i) {
    auto c = co_await ch.capture(pool.try_acquire(), 64, 100'000);
    sum += c.transferred;
  }
}

void run(conv& ctl, std::uint64_t steps) {
  for (std::uint64_t i = 0; i < steps; ++i)
    if (!ctl.poll()) {
      if (ctl.next_due() == vtr::time::instant::max())
        break;
      ctl.advance_to(ctl.next_due());
    }
}
} // namespace

BENCHMARK("adc: code for a voltage, 12 bits at 3.3 V", n) {
  std::uint64_t sum = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(i);
    sum += adc::code_for(i & 0x3f'ffff, 12, 3'300'000);
  }
  vtr::bench::do_not_optimize(sum);
}

BENCHMARK("adc: a read through the simulated converter", n) {
  conv ctl;
  auto ch = ctl.attach(0);
  ctl.set_input(0, 1'650'000);
  std::uint64_t sum = 0;
  vtr::start_detached(reads(*ch, n, sum));
  run(ctl, 4 * n + 4);
  vtr::bench::do_not_optimize(sum);
}

BENCHMARK("adc: a 64-sample capture through the simulated converter", n) {
  conv ctl;
  vtr::fixed_buffer_pool<128, 2> pool;
  auto ch = ctl.attach(0);
  std::uint64_t sum = 0;
  vtr::start_detached(captures(*ch, pool, n, sum));
  run(ctl, 80 * n + 4);
  vtr::bench::do_not_optimize(sum);
}

VTR_BENCH_MAIN
