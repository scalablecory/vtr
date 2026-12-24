# pwm: servos, fans and lamps set by the length of a pulse

A pin has two levels, but a fan has many speeds. So the pin goes up and down thousands of
times a second, and the share of the time that it is high is the message. A timer in the
chip makes the pulses. The hard part is to change them: written at the wrong moment, one
pulse comes out short or long, and a servo jumps.

Here a new pulse takes over when the old period has ended, and `co_await servo.apply(...)`
returns when it has.

## A first program

This turns the arm of a model servo from one end to the other, at the speed of its pulses:

<!-- example: examples/pwm_servo.cpp -->
```cpp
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
```

<!-- output: examples/pwm_servo.out -->
```text
   0 ms: a pulse of 1000 us
 500 ms: a pulse of 1277 us
1000 ms: a pulse of 1555 us
1500 ms: a pulse of 1833 us
there
2000 ms: a pulse of 2000 us
```

A `waveform` is a period and how much of it the pin is active, in nanoseconds. `attach`
gives you one output of the timer until the variable ends. The output goes on after that,
until the timer's variable ends too, which must outlive its channels.

To stop an output, `co_await servo.apply({})`: a waveform that is not `enabled`. The pin
then rests at its inactive level. For an output with inverted `polarity` that is high, so
give the polarity again when you stop it.

A real arm jumps to the first angle at full speed, because nobody knows where it stood.
Give the servo a supply of its own, not the board's, and join the two grounds.

The pace comes for free. Each `apply` waits for the end of a period, so 90 steps take 90
periods of 20 ms, and no clock is needed. For a lamp, 1 kHz is a good start, and there 50
steps are over in 50 ms. To fade slowly, pause between two steps with an executor's
`sleep_for`, as [the adc guide](../adc/USAGE.md) does.

An `apply` allocates nothing. Each call of a task takes its frame from the heap. Link
`vtr::pwm`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Set a fan, and see what it got

A computer's fan with four wires takes 25 kHz. A counter can rarely make exactly what you
ask for, so `apply` returns what is on the wire now:

<!-- example: examples/pwm_fan.cpp#speed -->
```cpp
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
```

On a counter of 19.2 MHz the first line is `11979 of 40000 ns` for 30 percent: 230 ticks
of 768. `fan.quantize(speed(30))` tells you the same without changing the output.

Two tasks may set one channel. The newest wins, and the older `apply` returns
`superseded`. That is not a failure: a fan wants the last speed, not all of them. On a
board the older one may be on its way into the timer already. Then it takes effect first
and the newest follows.

## Put it on a board

A Raspberry Pi 3 with no operating system, and a fan on GPIO 18, which is pin 12 of the
header:

<!-- example: examples/pwm_pi.cpp#board -->
```cpp
namespace pi = vtr::bcm2835;
namespace pwm = vtr::pwm;
using registers = vtr::regs::mmio_bus<>;

vtr::task<void> hold(pwm::channel auto& fan, pwm::waveform wanted,
                     std::optional<pwm::result<pwm::waveform>>& out_got) {
  out_got = co_await fan.apply(wanted);
}

// Follows `wanted`, a speed in percent, for ever. False when the board does not start.
bool fan_on_pi(unsigned (*wanted)()) try {
  pi::system_clock<registers> clock{registers(0x3f00'3000)};
  pi::cprman<registers> clocks(registers(0x3f10'1000), 19'200'000); // the crystal
  pi::pwm_block timer(registers(0x3f20'c000), clocks, clock);
  auto fan = timer.attach(0);

  pi::gpio_bank<registers> pins(registers(0x3f20'0000));
  if (!fan || !pins.select(vtr::gpio::static_index<18>{}, pi::gpio_function::alt5))
    return false;
  while (true) {
    const pwm::waveform speed{.period_ns = 40'000,
                              .duty_ns = 400 * std::min(wanted(), 100u),
                              .polarity = pwm::polarity::inverted, // the transistor turns it back
                              .enabled = true};
    std::optional<pwm::result<pwm::waveform>> got; // empty until it is in effect or has failed
    if (!vtr::start_detached(hold(*fan, speed, got)))
      return false; // no memory for the task
    while (!got.has_value())
      timer.poll();
  }
} catch (const vtr::failure&) { // the PWM clock did not start, or something else uses it
  return false;
}
```

Such a fan pulls its control wire up to 5 V, which the pins of a Pi do not survive. So
the pin drives a small transistor through a resistor of about 1000 ohms, and the
transistor pulls the wire low. It turns the signal around, and `inverted` turns it back.
The fan has its own 12 V, and its ground is joined to the Pi's. When the pin lets go, the
fan runs at full speed, which is the safe side.

**This has not run**, on a Pi or in QEMU, which has no PWM. The driver is tested against a
model of its registers, and
[its first comment](../../../hal/bcm2835/include/vtr/bcm2835/pwm.hpp) lists what the
manual leaves open. One thing is that a new pulse waits for the end of the old period. A
change of the period itself takes two writes there, and one period can be a mix of both.

The Pi's own analogue sound uses the same timer. If the firmware has started it, the
constructor throws and this returns `false`. The start-up maps the memory from 0x3f00'0000
on as device memory, and [the gpio guide](../gpio/USAGE.md) says how a program shares its
pins and its loop. Link `vtr::bcm2835` too.

The Pi 5's timer is in [hal/rp1](../../../hal/rp1/README.md). There is none for the timers
that Linux gives a program (`/sys/class/pwm`).

## When it goes wrong

`apply` does not throw. It returns a `pwm::error`, and `current()` still says what is on
the wire:

<!-- example: examples/pwm_fan.cpp#faults -->
```cpp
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
```

<!-- output: examples/pwm_fan.out -->
```text
11979 of 40000 ns
high for 300 of 1000 looks
a newer one came
20000 of 40000 ns
this channel cannot do that
the controller did not take it
the counter stands still
still at 20000 ns
```

- `unsupported`: the period does not fit the counter, or the channel cannot invert.
- `invalid_argument`: longer active than the period, or a period of 0.
- `superseded`: a newer `apply` came before this one took effect.
- `fault`: the controller did not take the new values. The old ones go on.
- `timeout`: the counter stands still, so no period ends. Not every controller notices:
  the Pi's does not.
- `canceled`: its token was requested. That may come too late, so look at `current()`.

What no error tells you: whether the fan turns. PWM only sends.

## Testing your program

The simulated timer has a pin that the test can look at, at any moment:

<!-- example: examples/pwm_fan.cpp#bench -->
```cpp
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
```

Time passes only when the test moves it, so nothing here waits. `fail_next` and
`stop_clock` make the faults above. A counter of another rate or without inversion is an
option of the constructor, and `.commits = true` makes it take an older `apply` first, as
a board may.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The idea is a good one: a change is an `await`, and the simulated timer never cuts a
pulse. On a board that is not shown yet. And every program computes nanoseconds by hand,
and drives the timer in a loop of its own.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `return {.period_ns = 20'000'000, .duty_ns = 1'000'000 + part * 1'000'000 / 90, .enabled = true};`
  breaks 1: a servo is described in degrees and milliseconds. Wanted:
  `pwm::pulse(20ms, 1ms + 1ms * degrees / 90)`.
- `return {.period_ns = period, .duty_ns = period / 100 * std::min(percent, 100u), .enabled = true};`
  breaks 1: a fan is described by a frequency and a share. Wanted:
  `pwm::duty(25_kHz, 0.30)`.
- `vtr::task<void> hold(pwm::channel auto& fan, pwm::waveform wanted,` breaks 1: a caller
  that has no task needs one for a single `apply`. Wanted: `timer.run(fan.apply(speed))`.
- `for (; timer.next_due() != vtr::time::instant::max(); timer.poll())` breaks 4: each
  program writes the loop that drives the timer. Wanted: `timer.run_until_idle()`.
- `const char* say(pwm::error why) {` breaks 2: the errors have names in the source and no
  text. Wanted: `describe(why)`.
