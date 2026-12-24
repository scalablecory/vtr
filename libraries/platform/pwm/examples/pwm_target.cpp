// Target program of decision 0243: a servo in degrees and milliseconds, a fan in hertz and
// per cent, and a buzzer that plays a tone. In no CMakeLists.txt: it does not compile until the
// calls exist.
#include <algorithm>
#include <cstdio>
#include <vtr/coro/task.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/pwm/pwm.hpp>
#include <vtr/pwm/say.hpp>
#include <vtr/pwm/sim.hpp>
#include <vtr/sim/world.hpp>

namespace pwm = vtr::pwm;
using vtr::time::microseconds, vtr::time::milliseconds;

// guide: servo
// A servo reads its angle from the length of a pulse that comes every 20 ms. From 1 to 2 ms
// most turn by 90 degrees.
pwm::waveform angle(int degrees) {
  return pwm::pulse(milliseconds(20), microseconds(1000 + std::clamp(degrees, 0, 90) * 1000 / 90));
}

// One degree for each pulse: apply() returns when the new pulse begins.
vtr::task<pwm::result<void>> turn(pwm::channel auto& servo, int from, int to) {
  for (int at = from; at <= to; ++at)
    if (const auto done = co_await servo.apply(angle(at)); !done)
      co_return std::unexpected(done.error());
  co_return {};
}
// guide: end

// guide: words
vtr::task<void> show(const char* what, pwm::channel auto& pin, pwm::waveform wanted) {
  const auto got = co_await pin.apply(wanted);
  if (got)
    std::printf("%s: high for %u of %u ns\n", what, got->duty_ns, got->period_ns);
  else
    std::printf("%s: %s\n", what, describe(got.error()));
}

// Plays the A above middle C for half a second.
vtr::task<void> beep(vtr::exec::executor& time, pwm::channel auto& buzzer) {
  co_await show("tone", buzzer, pwm::duty(440, 0.5));
  co_await time.sleep_for(milliseconds(500));
  co_await show("silence", buzzer, {});
}
// guide: end

int main() {
  vtr::sim::world world;
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  pwm::sim::controller<3> timer; // on a counter of 100 MHz
  auto servo = timer.attach(0), fan = timer.attach(1), buzzer = timer.attach(2);
  if (!servo || !fan || !buzzer)
    return 1;

  // The simulated timer has a time of its own, and `run` keeps it in step with the world's.
  const auto turned = vtr::exec::run(time, turn(*servo, 0, 90), world, timer);
  std::puts(turned ? "the servo is there" : describe(turned.error()));
  vtr::exec::run(time, show("fan", *fan, pwm::duty(25'000, 0.30)), world, timer);
  vtr::exec::run(time, show("fan", *fan, pwm::duty(25'000, 1.30)), world, timer);
  vtr::exec::run(time, beep(time, *buzzer), world, timer);
}
// Prints:
//   the servo is there
//   fan: high for 12000 of 40000 ns
//   fan: there is no such channel, or the signal is not a valid one
//   tone: high for 1136360 of 2272730 ns
//   silence: high for 0 of 0 ns
