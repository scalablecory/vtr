// Fading an LED on a simulated PWM channel: a 1 kHz waveform whose duty steps from 0 to
// full and back, each step taking effect at a period boundary, so the light never
// flickers with a runt pulse.
#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/pwm/sim.hpp>

namespace pwm = vtr::pwm;

namespace {
vtr::task<void> fade(pwm::sim::controller<1>::channel& led, int& applied, bool& ok) {
  constexpr std::uint32_t period = 1'000'000; // 1 kHz
  for (int step = 0; step <= 20; ++step) {
    const std::uint32_t level = static_cast<std::uint32_t>(step <= 10 ? step : 20 - step);
    auto r = co_await led.apply({period, period / 10 * level, pwm::polarity::normal, true});
    ok = ok && r.has_value();
    applied += r.has_value() ? 1 : 0;
  }
}
} // namespace

int main() {
  pwm::sim::controller<1> ctl; // a 100 MHz counter
  auto led = ctl.attach(0);
  if (!led)
    return 1;
  int applied = 0;
  bool ok = true;
  vtr::start_detached(fade(*led, applied, ok));
  for (int i = 0; i < 1000 && applied < 21 && ok; ++i)
    if (!ctl.poll())
      ctl.advance_to(ctl.next_due());
  std::printf("%d duty steps applied, last duty %u ns, %.1f ms of fade\n", applied,
              led->current().duty_ns, static_cast<double>(ctl.now().ns) / 1e6);
  return ok && applied == 21 && led->current().duty_ns == 0 ? 0 : 1;
}
