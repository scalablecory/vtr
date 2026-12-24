// Sets the speed of a fan, looks at the pin to see that it got it, and at what can fail.
#include <cstdio>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/pwm/say.hpp>
#include <vtr/pwm/sim.hpp>

namespace pwm = vtr::pwm;

// guide: speed
vtr::task<void> set(pwm::channel auto& output, pwm::waveform wanted) {
  const auto got = co_await output.apply(wanted);
  if (got)
    std::printf("%u of %u ns\n", got->duty_ns, got->period_ns);
  else
    std::puts(describe(got.error()));
}

// A fan with four wires takes 25 kHz, and `part` of each period high, from 0 to 1.
pwm::waveform speed(double part) { return pwm::duty(25'000, part); }
// guide: end

vtr::task<void> set_twice(pwm::channel auto& output, pwm::waveform first, pwm::waveform second) {
  co_await vtr::when_all(set(output, first), set(output, second));
}

int main() {
  // guide: bench
  pwm::sim::controller<1> timer({.clock_hz = 19'200'000, .can_invert = false});
  auto fan = timer.attach(0);
  if (!fan)
    return 1;

  vtr::exec::run(set(*fan, speed(0.30)), timer);
  int high = 0; // what is on the pin, looked at a thousand times in one period
  for (int i = 0; i < 1000; ++i)
    high += timer.level_at(0, timer.now() + vtr::time::nanoseconds(40 * i)) ? 1 : 0;
  std::printf("high for %d of 1000 looks\n", high);
  // guide: end

  // guide: faults
  vtr::exec::run(set_twice(*fan, speed(0.40), speed(0.50)), timer); // both at once
  vtr::exec::run(set(*fan, speed(1.30)), timer);
  vtr::exec::run(set(*fan, pwm::duty(20e6, 0.5)), timer); // faster than the counter
  timer.fail_next(pwm::error::fault);
  vtr::exec::run(set(*fan, speed(0.60)), timer);
  timer.stop_clock = true;
  vtr::exec::run(set(*fan, speed(0.70)), timer);
  std::printf("still at %u ns\n", fan->current().duty_ns);
  // guide: end
}
