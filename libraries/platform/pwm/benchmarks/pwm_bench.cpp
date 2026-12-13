// The cost of the PWM machinery: quantizing a waveform (what every apply does first), and
// an apply through the update slot and the simulated controller to its boundary (virtual
// time, so the number is the code's cost, not the period's).
#include <cstdint>
#include <vtr/bench/bench.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/pwm/sim.hpp>

namespace pwm = vtr::pwm;

namespace {
vtr::task<void> loop(pwm::sim::controller<1>::channel& ch, std::uint64_t n, std::uint64_t& sum) {
  for (std::uint64_t i = 0; i < n; ++i) {
    auto r = co_await ch.apply(
        {100'000, static_cast<std::uint32_t>(i % 100'000), pwm::polarity::normal, true});
    sum += r ? r->duty_ns : 0;
  }
}
} // namespace

BENCHMARK("pwm: quantize a waveform at 19.2 MHz", n) {
  std::uint64_t sum = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(i);
    const auto q = pwm::quantize(
        {static_cast<std::uint32_t>(1'000 + (i & 0xffff)), 500, pwm::polarity::normal, true},
        19'200'000, 2, 0xffff'ffff);
    sum += q ? q->period_ns : 0;
  }
  vtr::bench::do_not_optimize(sum);
}

BENCHMARK("pwm: apply to the boundary through the simulated controller", n) {
  pwm::sim::controller<1> ctl;
  auto ch = ctl.attach(0);
  std::uint64_t sum = 0;
  vtr::start_detached(loop(*ch, n, sum));
  for (std::uint64_t i = 0; i < 4 * n + 4; ++i)
    if (!ctl.poll()) {
      if (ctl.next_due() == vtr::time::instant::max())
        break;
      ctl.advance_to(ctl.next_due());
    }
  vtr::bench::do_not_optimize(sum);
}

VTR_BENCH_MAIN
