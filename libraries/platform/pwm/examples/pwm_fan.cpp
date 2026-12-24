// Sets the speed of a fan, looks at the pin to see that it got it, and at what can fail.
#include <algorithm>
#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/pwm/sim.hpp>

namespace pwm = vtr::pwm;

const char* say(pwm::error why) {
  switch (why) {
  case pwm::error::superseded:
    return "a newer one came";
  case pwm::error::unsupported:
    return "this channel cannot do that";
  case pwm::error::timeout:
    return "the counter stands still";
  case pwm::error::fault:
    return "the controller did not take it";
  default:
    return "refused";
  }
}

// guide: speed
// A fan with four wires takes 25 kHz, and `percent` of each period high.
pwm::waveform speed(unsigned percent) {
  constexpr std::uint32_t period = 1'000'000'000 / 25'000;
  return {.period_ns = period, .duty_ns = period / 100 * std::min(percent, 100u), .enabled = true};
}

vtr::task<void> set(pwm::channel auto& fan, pwm::waveform wanted) {
  const auto got = co_await fan.apply(wanted);
  if (got)
    std::printf("%u of %u ns\n", got->duty_ns, got->period_ns);
  else
    std::puts(say(got.error()));
}
// guide: end

int main() {
  // guide: bench
  pwm::sim::controller<1> timer({.clock_hz = 19'200'000, .can_invert = false});
  auto fan = timer.attach(0);
  if (!fan)
    return 1;
  const auto run = [&] {
    for (; timer.next_due() != vtr::time::instant::max(); timer.poll())
      timer.advance_to(timer.next_due());
  };

  vtr::start_detached(set(*fan, speed(30)));
  run();
  int high = 0; // what is on the pin, looked at a thousand times in one period
  for (int i = 0; i < 1000; ++i)
    high += timer.level_at(0, timer.now() + vtr::time::nanoseconds(40 * i)) ? 1 : 0;
  std::printf("high for %d of 1000 looks\n", high);
  // guide: end

  // guide: faults
  vtr::start_detached(set(*fan, speed(40)));
  vtr::start_detached(set(*fan, speed(50))); // before the first has begun
  run();
  vtr::start_detached(set(*fan, {.period_ns = 50, .duty_ns = 10, .enabled = true}));
  timer.fail_next(pwm::error::fault);
  vtr::start_detached(set(*fan, speed(60)));
  run();
  timer.stop_clock = true;
  vtr::start_detached(set(*fan, speed(70)));
  run();
  std::printf("still at %u ns\n", fan->current().duty_ns);
  // guide: end
}
