// Turns the arm of a model servo to an angle, slowly, on a simulated PWM channel.
#include <algorithm>
#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/pwm/sim.hpp>

namespace pwm = vtr::pwm;

// A servo reads its angle from the length of a pulse that comes every 20 ms. From 1 to 2 ms
// most turn by 90 degrees; see what yours takes, since past its end it strains.
pwm::waveform pulse_for(int degrees) {
  const auto part = static_cast<std::uint32_t>(std::clamp(degrees, 0, 90));
  return {.period_ns = 20'000'000, .duty_ns = 1'000'000 + part * 1'000'000 / 90, .enabled = true};
}

// One degree for each pulse: apply() returns when the new pulse begins.
vtr::task<void> turn(pwm::channel auto& servo, int from, int to) {
  for (int angle = from; angle != to; angle += angle < to ? 1 : -1)
    if (!co_await servo.apply(pulse_for(angle)))
      co_return;
  if (co_await servo.apply(pulse_for(to)))
    std::puts("there");
}

int main() {
  pwm::sim::controller<1> timer; // one channel, on a counter of 100 MHz
  auto servo = timer.attach(0);
  if (!servo)
    return 1;

  vtr::start_detached(turn(*servo, 0, 90));
  for (int ms = 0; ms <= 2000; ms += 500) {
    const auto then = vtr::time::instant{} + vtr::time::milliseconds(ms);
    for (; timer.next_due() <= then; timer.poll())
      timer.advance_to(timer.next_due());
    timer.advance_to(then);
    std::printf("%4d ms: a pulse of %u us\n", ms, servo->current().duty_ns / 1000);
  }
}
