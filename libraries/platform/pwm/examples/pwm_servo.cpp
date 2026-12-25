// Turns the arm of a model servo to an angle, slowly, on a simulated PWM channel.
#include <algorithm>
#include <cstdio>
#include <vtr/exec/run.hpp>
#include <vtr/pwm/say.hpp>
#include <vtr/pwm/sim.hpp>

namespace pwm = vtr::pwm;
using vtr::time::microseconds, vtr::time::milliseconds;

// A servo reads its angle from the length of a pulse that comes every 20 ms. From 1 to 2 ms
// most turn by 90 degrees; see what yours takes, since past its end it strains.
pwm::waveform angle(int degrees) {
  return pwm::pulse(milliseconds(20), microseconds(1000 + std::clamp(degrees, 0, 90) * 1000 / 90));
}

// One degree for each pulse: apply() returns when the new pulse begins.
vtr::task<pwm::result<void>> turn(pwm::channel auto& servo, int from, int to) {
  for (int at = from;; at += at < to ? 1 : -1) {
    if (const auto got = co_await servo.apply(angle(at)); !got)
      co_return std::unexpected(got.error());
    if (at == to)
      co_return pwm::result<void>{};
  }
}

int main() {
  pwm::sim::controller<1> timer; // one channel, on a counter of 100 MHz
  auto servo = timer.attach(0);
  if (!servo)
    return 1;
  for (const int to : {90, 45}) {
    const auto turned = vtr::exec::run(turn(*servo, to == 90 ? 0 : 90, to), timer);
    std::printf("%d degrees: %s\n", to, turned ? "there" : describe(turned.error()));
    std::printf("%4lld ms: a pulse of %u us\n", static_cast<long long>(timer.now().ns / 1'000'000),
                servo->current().duty_ns / 1000);
  }
}
