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
```

<!-- output: examples/pwm_servo.out -->
```text
90 degrees: there
1800 ms: a pulse of 2000 us
45 degrees: there
2720 ms: a pulse of 1500 us
```

`pulse` takes a period and how long of it the pin is active. `duty` says the same as a
rate in hertz and a part from 0 to 1, so a tone on a buzzer is `pwm::duty(440, 0.5)`. Both
make a `waveform`.

`attach` gives you one output of the timer until the variable ends. The output goes on
after that, until the timer's variable ends too, which must outlive its channels.
`exec::run` runs a task to its end, drives the timer meanwhile, and gives back what the
task returned.

To stop an output, `co_await servo.apply({})`: a waveform that is not `enabled`. The pin
then rests low.

A real arm jumps to the first angle at full speed, because nobody knows where it stood.
Give the servo a supply of its own, not the board's, and join the two grounds.

The pace comes for free. Each `apply` waits for the end of a period, so 90 steps take 90
periods of 20 ms, and no clock is needed. For a lamp, 1 kHz is a good start, and there 50
steps are over in 50 ms. To fade slowly, pause between two steps with an executor's
`sleep_for`, as [the adc guide](../adc/USAGE.md) does.

An `apply` allocates nothing. Each call of a task takes its frame from the heap. Link
`vtr::pwm` and `vtr::executor`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Set a fan, and see what it got

A computer's fan with four wires takes 25 kHz. A counter can rarely make exactly what you
ask for, so `apply` returns what is on the wire now:

<!-- example: examples/pwm_fan.cpp#speed -->
```cpp
vtr::task<void> set(pwm::channel auto& output, pwm::waveform wanted) {
  const auto got = co_await output.apply(wanted);
  if (got)
    std::printf("%u of %u ns\n", got->duty_ns, got->period_ns);
  else
    std::puts(describe(got.error()));
}

// A fan with four wires takes 25 kHz, and `part` of each period high, from 0 to 1.
pwm::waveform speed(double part) { return pwm::duty(25'000, part); }
```

On a counter of 19.2 MHz the first line is `11979 of 40000 ns` for 30 percent: 230 ticks
of 768. `fan.quantize(speed(0.30))` tells you the same without changing the output.

Two tasks may set one channel. The newest wins, and the older `apply` returns
`superseded`. That is not a failure: a fan wants the last speed, not all of them. On a
board the older one may be on its way into the timer already. Then it takes effect first
and the newest follows.

## Put it on a board

This cools a box: the warmer it gets, the faster the fan turns. The thermometer is a
TMP117, a small chip on two wires ([the i2c guide](../i2c/USAGE.md)):

<!-- example: examples/pwm_cooler.hpp#cool -->
```cpp
// The part of its full speed at which the fan turns: 0.3 up to 30 degrees, and 1 from 50 on. Take
// for 0.3 the lowest at which your fan still turns.
constexpr double speed_at(double celsius) {
  return std::clamp(0.3 + (celsius - 30) * 0.035, 0.3, 1.0);
}

// Looks at the thermometer, a TMP117, and sets the fan, once a second until `stop`, which leaves
// it at full speed. `dog` starts the board anew when no speed was set for eight seconds: a fan goes
// on by itself, at the speed that it had.
// A thermometer that has come loose measures the room, and keeps the fan slow. And nothing here
// sees whether the fan turns: what overheats without it needs a cut-out of its own.
vtr::task<void> cool(auto& time, auto& thermometer, vtr::pwm::channel auto& fan, auto& dog,
                     void (*say)(const char*), vtr::io::cancel_token stop = {}) {
  bool was_set = true;
  while (!stop.requested()) {
    if (was_set)
      dog.start(vtr::time::seconds(8));
    const auto now = co_await thermometer.latest({.cycle = 2}); // four measurements a second
    if (!now)
      say(describe(now.error()));

    const double speed = now ? speed_at(now->celsius()) : 1; // full while nobody knows
    const auto set = co_await fan.apply(vtr::pwm::duty(25'000, speed));
    was_set = set.has_value();
    if (!was_set)
      say(describe(set.error())); // the fan goes on as it did
    co_await vtr::io::pause_until(time, time.now() + vtr::time::seconds(1), stop);
  }
  if (const auto full = co_await fan.apply(vtr::pwm::duty(25'000, 1)); !full)
    say(describe(full.error()));
}
```

Nothing ends it but `stop`. While the thermometer has no new temperature, the fan turns at
full speed, and the next look asks again. The first look finds none yet, so the fan begins
fast. A TMP117 that has stopped measuring still answers, with its last value: `latest`
does not take it for a new one.

When a program hangs, its fan goes on at the speed that it had. So does a fan whose timer
refuses the new one. So each round that set a speed starts the board's watchdog again,
which restarts the board when eight seconds pass without one.

On a Raspberry Pi Pico 2 with no operating system the program names what it uses of the
board, and starts it:

<!-- example: examples/pwm_pico2.hpp#pico2 -->
```cpp
namespace pico = vtr::pico2;

// GPIO 16 drives a transistor that pulls the fan's control wire low, so the fan turns at full
// speed when nobody decides. The thermometer has SDA on GPIO 2 and SCL on GPIO 3. What the
// program says can be read on GPIO 0, at 115,200 baud.
constexpr pico::parts wires(pico::pwm<16, pico::inverted>, pico::i2c<2, 3>, pico::text<0>,
                            pico::watchdog);

void run(auto& computer, vtr::io::cancel_token stop = {}) {
  auto [fan, bus, text, dog] = computer.start(); // in the order of the list
  vtr::ti::tmp117::thermometer thermometer(bus.chip(0x48), computer.time());
  computer.run(cool(computer.time(), thermometer, fan, dog, pico::say, stop));
}
```

A [main of three lines](../../../platforms/rp2350-pico2/examples/cooler.cpp) makes it a
program, and [rp2350-pico2](../../../platforms/rp2350-pico2/README.md) the file that you
copy onto the board. **It has not run on a board yet**: a test runs this program on a
simulated one, with the thermometer. When the board does not start or the program panics,
the fan turns at full speed. When the watchdog restarts the board, the pin first stands
still, high or low, until the program starts again.

It takes 45,018 bytes of flash, 1,608 bytes of memory besides the stack, and 772 bytes of
coroutine frames.

The same task runs on a Raspberry Pi 3 with no operating system. The fan is on GPIO 18,
which is pin 12 of the header, and the thermometer on pins 3 and 5:

<!-- example: examples/pwm_pi.cpp#board -->
```cpp
namespace pi = vtr::bcm2835;
using registers = vtr::regs::mmio_bus<>;

struct watchdog {
  pi::pm<registers> power;
  void start(vtr::time::duration limit) {
    if (!power.watchdog_start(limit)) // it counts up to 16 s
      vtr::raise<vtr::invalid_argument>(vtr::errc::invalid_argument);
  }
};

// Returns only when something failed, and has said what. The fan then turns at full speed: the pin
// lets go of the transistor however this ends.
void cooler_on_pi(void (*say)(const char*)) try {
  pi::system_clock<registers> clock{registers(0x3f00'3000)};
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  pi::gpio_bank<registers> pins(registers(0x3f20'0000));
  struct let_go {
    pi::gpio_bank<registers>& pins;
    ~let_go() { (void)pins.select(vtr::gpio::static_index<18>{}, pi::gpio_function::input); }
  } at_the_end{pins};

  vtr::paged_buffer_pool<> buffers(16); // before the bus, which writes to them
  // 400 MHz is the most that this chip's core runs at. If it is slower, so is the bus.
  pi::bsc bus(registers(0x3f80'4000), clock,
              {.core_hz = 400'000'000, .restart_may_become_stop_start = true}); // a TMP117 may
  auto chip = vtr::i2c::chip_at(bus, buffers, 0x48, 100'000);
  if (!chip || !pi::route(pins, pi::pin_groups::bsc1))
    return say("the thermometer's bus did not start");
  vtr::ti::tmp117::thermometer thermometer(*std::move(chip), time);

  pi::cprman<registers> clocks(registers(0x3f10'1000), 19'200'000); // the crystal
  pi::pwm_block timer(registers(0x3f20'c000), clocks, clock);
  auto fan = vtr::pwm::attach_inverted(timer, 0); // the transistor turns the signal round
  if (!fan || !pins.select(vtr::gpio::static_index<18>{}, pi::gpio_function::alt5))
    return say("the fan's timer has no such output");

  watchdog dog{pi::pm(registers(0x3f10'0000))};
  vtr::exec::run(time, cool(time, thermometer, *fan, dog, say), bus, timer);
} catch (const vtr::failure& e) {
  say(e.what());
}
```

Such a fan pulls its control wire up to 5 V, more than the pins of either board are made
for. So the pin drives a small transistor through a resistor of about 1000 ohms, and the
transistor pulls the wire low. It turns the signal around, so the channel is taken with
`inverted` in the list, or with `attach_inverted`: from then on a pulse, and what
`current()` says, is what the fan gets. The fan has its own 12 V, and its ground is joined
to the board's. When the pin lets go, the fan runs at full speed, which is the safe side.

**The Pi's program has not run**, on a Pi or in QEMU, which has no PWM. The driver is
tested against a model of its registers, and [its first
comment](../../../hal/bcm2835/include/vtr/bcm2835/pwm.hpp) lists what the manual leaves
open. One thing is that a new pulse waits for the end of the old period. A change of the
period itself takes two writes there, and one period can be a mix of both.

The Pi's own analogue sound uses the same timer. If the firmware has started it, the
constructor throws, and the last line says so. The start-up maps the memory from
0x3f00'0000 on as device memory, and [the gpio guide](../gpio/USAGE.md) says how a program
shares its pins and its loop. Link `vtr::bcm2835` and `vtr::ti` too.

The Pi 5's timer is in [hal/rp1](../../../hal/rp1/README.md). There is none for the timers
that Linux gives a program (`/sys/class/pwm`).

## When it goes wrong

`apply` does not throw. It returns a `pwm::error`, which `describe` puts into words, and
`current()` still says what is on the wire:

<!-- example: examples/pwm_fan.cpp#faults -->
```cpp
vtr::exec::run(set_twice(*fan, speed(0.40), speed(0.50)), timer); // both at once
vtr::exec::run(set(*fan, speed(1.30)), timer);
vtr::exec::run(set(*fan, pwm::duty(20e6, 0.5)), timer); // faster than the counter
timer.fail_next(pwm::error::fault);
vtr::exec::run(set(*fan, speed(0.60)), timer);
timer.stop_clock = true;
vtr::exec::run(set(*fan, speed(0.70)), timer);
std::printf("still at %u ns\n", fan->current().duty_ns);
```

<!-- output: examples/pwm_fan.out -->
```text
11979 of 40000 ns
high for 300 of 1000 looks
a newer signal took its place
20000 of 40000 ns
there is no such channel, or the signal is not a valid one
this channel cannot make that signal: check the period
the controller did not take the signal
the counter stands still: does its clock run?
still at 20000 ns
```

- `unsupported`: the period does not fit the counter, or the channel cannot invert.
- `invalid_argument`: longer active than the period, a period of 0, or one of more than
  4.29 s. What `pulse` and `duty` cannot say ends here too, so there is one place to look.
- `superseded`: a newer `apply` came before this one took effect.
- `fault`: the controller did not take the new values. The old ones go on.
- `timeout`: the counter stands still, so no period ends. Not every controller notices:
  the Pi's does not. A limit of your own, with
  [`io::within`](../../io/async-io/README.md), ends as `timed_out`.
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

vtr::exec::run(set(*fan, speed(0.30)), timer);
int high = 0; // what is on the pin, looked at a thousand times in one period
for (int i = 0; i < 1000; ++i)
  high += timer.level_at(0, timer.now() + vtr::time::nanoseconds(40 * i)) ? 1 : 0;
std::printf("high for %d of 1000 looks\n", high);
```

`exec::run` moves the simulated time to what is due next, so nothing here waits.
`fail_next` and `stop_clock` make the faults above. A counter of another rate or without
inversion is an option of the constructor, and `.commits = true` makes it take an older
`apply` first, as a board may.

The box above runs in simulated time too, with a model of the thermometer. In the test the
thermometer comes off for a second, the timer fails once, and at last the thermometer
answers but measures no more:

<!-- example: examples/pwm_cooler.cpp#bench -->
```cpp
vtr::serial_bus::sim::clock measures; // the thermometer's own time
vtr::ti::testing::tmp117_model part(measures);
vtr::serial_bus::sim::i2c_controller<1> wire;
vtr::pwm::sim::controller<1> timer({.clock_hz = 19'200'000});
vtr::fixed_buffer_pool<16, 1> buffers;
vtr::i2c::immediate bus(wire, 100'000);
auto chip = vtr::i2c::chip_at(bus, buffers, 0x48, 100'000);
auto fan = vtr::pwm::attach_inverted(timer, 0);
if (!wire.attach(0x48, part) || !chip || !fan)
  return 1;
// An earlier program has stopped the thermometer, which still has its value of then.
measures.advance(1'000'000);
vtr::serial_bus::i2c_device before(wire, 0x48);
if (!before.write(vtr::serial_bus::bytes(0x01, 0x06, 0x20)))
  return 1;

vtr::sim::world world;
vtr::sim::virtual_clock clock(world);
vtr::exec::executor time{vtr::time::clock_ref(clock)};
vtr::ti::tmp117::thermometer thermometer(*std::move(chip), time);
struct {
  void start(vtr::time::duration) {}
} dog; // nothing here can hang
int second = 0;
for (const double celsius : {25.0, 38.0, 50.0, 38.0, 38.0, 25.0, 50.0, 38.0, 38.0}) {
  world.after(vtr::time::milliseconds(1000 * second + 500), [&, second, celsius] {
    const auto now = fan->current();
    std::printf("%d s: %.0f %%\n", second, 100.0 * now.duty_ns / now.period_ns);
    part.celsius = celsius;
    part.nak = second == 3; // it comes off, for a second
    if (second == 4)
      timer.fail_next(vtr::pwm::error::fault);
    part.never_converts = second == 6; // it answers, but measures no more
    measures.advance(1'000'000);
  });
  ++second;
}
```

<!-- output: examples/pwm_cooler.out -->
```text
the device has nothing to read yet
0 s: 100 %
1 s: 30 %
2 s: 58 %
3 s: 100 %
nobody answers at this address: check the wiring and the address pins
4 s: 100 %
the controller did not take the signal
5 s: 100 %
6 s: 30 %
the device has nothing to read yet
7 s: 100 %
8 s: 58 %
the end: 100 %
```

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The idea is a good one: a change is an `await`, and the simulated timer never cuts a
pulse. On a board that is not shown yet.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `pi::pwm_block timer(registers(0x3f20'c000), clocks, clock);` breaks 1: the program
  looks up where each block of the chip is. Wanted: a board that knows its own.
