# clocksim: a week of bad clocks in a moment

Your program keeps a clock right. Does it still do so when the crystal is a poor one, when
the antenna falls off the roof on Sunday, when the receiver comes back and is 100 ns
wrong? To find out on a real clock takes a week, and then you do not know how wrong the
clock was, because nothing better was there to compare it with.

Here the clocks are made up, and so you know. Twelve hours of an oscillator and a GPS
receiver run in a fraction of a second. The same seed gives the same week again, for as
long as it takes to find the mistake. It is a library for tests: nothing in a product
needs it.

![Twelve hours of a clock kept right by GPS; the antenna is gone from hour 4 to 7, the clock drifts by 2 microseconds and is brought back](examples/clocksim_outage.svg)

## A first program

How far off is a clock after a week, if nobody sets it?

<!-- example: examples/clocksim_first.cpp -->
```cpp
// Lets three oscillators run for a week, and says how far off a clock on each would be.
#include <cstdint>
#include <cstdio>
#include <utility>
#include <vtr/clocksim/clocksim.hpp>

namespace clocksim = vtr::clocksim;

int main() {
  // y0: how fast it runs at the start. q1, q2: how it jitters, and how its rate wanders.
  const clocksim::oscillator_params watch{.y0 = 5e-6, .noise = {.q1 = 1e-18, .q2 = 1e-19}};
  const clocksim::oscillator_params phone{.y0 = 5e-7, .noise = {.q1 = 1e-20, .q2 = 1e-22}};
  const clocksim::oscillator_params oven{.y0 = 1e-9, .noise = {.q1 = 1e-24, .q2 = 1e-29}};

  std::puts("                 after an hour     a day           a week");
  std::uint64_t seed = 1; // another seed is another oscillator of the same kind
  for (const auto& [name, kind] :
       {std::pair("watch crystal", watch), std::pair("phone (TCXO)", phone),
        std::pair("oven (OCXO)", oven)}) {
    clocksim::oscillator clock(kind, seed++);
    std::printf("%-14s", name);
    for (int minute = 1; minute <= 7 * 24 * 60; ++minute) {
      clock.step(60);
      if (minute == 60 || minute == 24 * 60 || minute == 7 * 24 * 60)
        std::printf("%+13.6f s", clock.phase());
    }
    std::puts("");
  }
}
```

<!-- output: examples/clocksim_first.out -->
```text
                 after an hour     a day           a week
watch crystal     +0.018016 s    +0.435299 s    +2.952420 s
phone (TCXO)      +0.001799 s    +0.043195 s    +0.303416 s
oven (OCXO)       +0.000004 s    +0.000086 s    +0.000604 s
```

`phase()` is what no real clock tells: its error against true time, in seconds. The
numbers for the three kinds are of the right size and no more than that; take yours from
the data sheet. `y0` is the frequency error, 1e-6 for each ppm. `q1` is the square of the
Allan deviation at one second, for an oscillator whose jitter is the usual kind. `q2`
makes the rate wander, so that the clock gets worse with time in a way that cannot be
predicted. There is more to set: ageing, warming up, temperature, and a control voltage.

They are off unless you set them.

A step can be a second, a minute or a day long; the noise is right for each. A clock that
is ahead has a positive `phase()`. It cannot be set: remember `phase()` when your program
sets its clock, and subtract it from then on. Another seed changes the noise and not `y0`,
so for five watches out of one box give each a `y0` of its own too. Link `vtr::clocksim`
into your tests.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Take the antenna away for three hours

This is the picture above. The program under test is the loop in the middle; put your own
there. It sees only what the hardware would show, the time between the receiver's pulse
and the clock's:

<!-- example: examples/clocksim_outage.cpp#outage -->
```cpp
clocksim::oscillator clock({.y0 = 2e-8, .noise = {.q1 = 1e-20, .q2 = 1e-22}}, 1);
clocksim::gnss_receiver gps({}, 2); // the defaults are those of a good timing receiver
gps.add_outage(4 * 3600, 7 * 3600); // the antenna is gone from 4 o'clock to 7

// The program under test: a loop with a time constant of ten minutes.
servo::pi_controller loop(servo::pi_gains::from_time_constant(600), -1e-6, 1e-6, 1);

for (std::int64_t second = 0; second < 12 * 3600; ++second) {
  if (const auto pulse = gps.pps(second); pulse.valid)
    loop.update(-(clock.phase() + pulse.error), 1); // what the hardware would measure
  clock.step(1, 25, 0, loop.output());              // 25 C, no DAC, steered by the loop
  draw(second, clock.phase());                      // the truth, which no hardware shows
}
```

The receiver is not perfect either. Its pulses come out on the ticks of a clock of its
own, up to 8 ns late, in a slow pattern that an average does not always remove. It also
reports a correction for that, as real timing receivers do: `pulse.error + pulse.qerr` is
the pulse without the ticks. `add_jump` makes all pulses from some second on come later,
and `jump_frequency` gives the oscillator a sudden fault.

The last argument of `step` is what your program does to the clock's rate: with +1e-6 it
gains 1 us more each second. The two before it are the temperature and the setting of a
DAC, for an oscillator that you gave a use for them.

If your program reads a timer rather than a time, `capture_count` gives the count that a
timer on this oscillator would show, with its bits cut off.

## When it goes wrong

Nothing here reports an error. Two things are worth knowing:

<!-- example: examples/clocksim_hundred.cpp#fooled -->
```cpp
std::printf("the same seed twice: %s\n",
            after_loss(1) == after_loss(1) ? "the same" : "different");

clocksim::gnss_receiver gps({}, 1);
for (int hour = 0; hour < 10; ++hour)
  gps.add_outage(hour * 3600, hour * 3600 + 60); // ten outages of a minute
int missing = 0;
for (std::int64_t second = 0; second < 36000; ++second)
  missing += gps.pps(second).valid ? 0 : 1;
std::printf("pulses missing in ten outages of 60 s: %d\n", missing);
```

<!-- output: examples/clocksim_hundred.out -->
```text
three hours alone: half are within 4.4 us, 90 of 100 within 9.8 us, the worst is 15.9 us off
the same seed twice: the same
pulses missing in ten outages of 60 s: 480
```

- **480 and not 600**: a receiver keeps eight outages, and drops the ninth without a word.
  For more, leave out the pulses yourself. The ninth `add_jump` returns false.
- **The same twice** is the point of a seed. It also means that two oscillators with the
  same seed err in the same way, and a comparison between them looks far too good. Give
  each its own.

Call `pps` once for each second, in order, also for the seconds that you do not look at:
the receiver's own clock moves with each call.

## Testing your program

One good day proves little. In the picture the clock was 2 us off after three hours
without GPS. Was that the program, or luck? Ask a hundred clocks:

<!-- example: examples/clocksim_hundred.cpp#loss -->
```cpp
// How far off a clock is after four hours with GPS and three without.
double after_loss(std::uint64_t seed) {
  clocksim::oscillator clock({.y0 = 2e-8, .noise = {.q1 = 1e-20, .q2 = 1e-22}}, seed);
  clocksim::gnss_receiver gps({}, seed + 1000);
  gps.add_outage(4 * 3600, 7 * 3600);
  servo::pi_controller loop(servo::pi_gains::from_time_constant(600), -1e-6, 1e-6, 1);
  for (std::int64_t second = 0; second < 7 * 3600; ++second) {
    if (const auto pulse = gps.pps(second); pulse.valid)
      loop.update(-(clock.phase() + pulse.error), 1);
    clock.step(1, 25, 0, loop.output());
  }
  return std::fabs(clock.phase());
}
```

<!-- example: examples/clocksim_hundred.cpp#hundred -->
```cpp
std::array<double, 100> off;
for (std::uint64_t seed = 0; seed < off.size(); ++seed)
  off[seed] = after_loss(seed);
std::sort(off.begin(), off.end());
std::printf("three hours alone: half are within %.1f us, 90 of 100 within %.1f us, the worst is "
            "%.1f us off\n",
            off[49] * 1e6, off[89] * 1e6, off[99] * 1e6);
```

Partly luck: half of them are more than 4 us off, and the worst nearly 16. The hundred
take a few seconds without optimization. For a test that has to pass each time, keep the
seeds fixed and set the limit from such a list, not from one run.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

This project's network time client, its GPS-disciplined oscillator and the libraries
beside them are tested against it. How the oscillator's jitter grows with time is compared
with the formula. No model was compared with a real oscillator yet. `hat.hpp` is the
simulation of one board, the GPSDO HAT, and of no use without it.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `const clocksim::oscillator_params watch{.y0 = 5e-6, .noise = {.q1 = 1e-18, .q2 = 1e-19}};`
  breaks 1: nobody has these numbers at hand. Wanted: `clocksim::watch_crystal`, `tcxo`
  and `ocxo`, each with a source for its numbers.
- `clock.step(1, 25, 0, loop.output());` breaks 2: four bare numbers, two of them only
  there to reach the last. Wanted: `clock.step(1s, {.steered_by = loop.output()})`.
- `gps.add_outage(hour * 3600, hour * 3600 + 60);` breaks 4: the ninth is lost, and the
  test then passes for the wrong reason. Wanted: `bool`, as `add_jump` has.
- Held by the release check: `tests/hat_loop_test.cpp`.
- Held by the release check: `tests/hat_test.cpp`.
