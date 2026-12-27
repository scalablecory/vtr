# servo: put a clock or a motor right gently, and do not overshoot

Your clock is 40 ms behind. Set it, and time jumps: two events in a log change places, a
timer fires early. Better to let it run a little fast until it has caught up. How fast,
and when to ease off? Ease off late and it runs past; a clock that also loses time by
itself is still behind by a little in the end.

`clock_steering` decides that once for each measurement. It learns what the clock loses by
itself, it knows how far it may go, and it says when that is not enough. `controller` does
the same for other things that are steered by their speed: a tank and its valve, a
carriage and its motor. Beside them is what stands between a loop and a real knob: steps
that are too coarse, and a knob whose effect nobody has measured.

![A clock brought from 40 ms behind to right in two minutes; without a known limit it runs far past](examples/servo_limit.svg)

## A first program

<!-- example: examples/steer.cpp -->
```cpp
// Puts a clock right without a jump: it runs a little faster or slower until it agrees.
#include <cstdio>
#include <vtr/clocksim/clocksim.hpp>
#include <vtr/servo/clock_steering.hpp>

using namespace vtr;
using timebase::ms, timebase::per_million, timebase::s;

int main() {
  // In place of a real clock: one that loses 20 us each second and was set 40 ms too early.
  clocksim::oscillator clock(clocksim::quartz{.runs = timebase::slow(per_million(20))}, 1);
  const auto set_wrong_by = timebase::behind(ms(40));

  servo::clock_steering steer({.time_constant = s(30), .at_most = per_million(500)});

  std::puts("second   behind by    its rate is changed by");
  for (int second = 0; second <= 300; ++second) {
    const auto off = clock.offset() + set_wrong_by; // your measurement, each second
    const auto rate = steer.update(off, s(1));
    if (second % 60 == 0)
      std::printf("%4d   %+8.3f ms   %+7.1f ppm\n", second, off.behind().ms(),
                  rate.fast().per_million());
    if (steer.at_limit_for() == s(60))
      std::puts("       it has steered as hard as it may for a minute");
    clock.step(s(1), {.steered = rate}); // what the clock does in this second
  }
}
```

<!-- output: examples/steer.out -->
```text
second   behind by    its rate is changed by
   0    +40.000 ms    +500.0 ppm
  60    +11.200 ms    +500.0 ppm
       it has steered as hard as it may for a minute
 120     -1.872 ms     +43.0 ppm
 180     -0.757 ms      -5.7 ppm
 240     +0.048 ms     +16.8 ppm
 300     +0.045 ms     +21.2 ppm
```

The clock runs 500 parts in a million fast at first, all that is allowed, and eases off as
it comes near. It runs past by about two milliseconds, which are the minus signs, and
settles. The last column ends near +20 ppm, although the loop was not told the clock's own
rate: that is what this clock loses, and it goes on being made up for.

To use it on your clock, put your measurement in place of `off`: `behind(ms(40))`, or
`ahead` of it. Give `rate` to what sets the clock's speed. On Linux that is
`clock_adjtime`, whose `freq` is `rate.fast().per_million()` times 65536. `rate` is the
whole change to the clock's own speed, not something to add to the last one. The second
argument of `update` is the time since the last measurement: `s(4)` if you measure each 4
seconds, and `s(8)` after one that was missed. Link `vtr::servo`; `vtr::clocksim` is only
for the clock on the desk.

The time constant is the one number to choose. Short follows quickly, and follows the
noise of the measurement too; long is calm and slow. If you measure less than three times
in it, the loop is as calm as if it were three times the interval, because it would swing
otherwise.

A program that starts again need not learn again: keep `steer.holds()`, the change that
the clock needs to stay where it is, and give it to `start_from`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Something that is not a clock

For a tank, say what the valve does:

<!-- example: examples/servo_valve.cpp#valve -->
```cpp
vtr::servo::controller valve({.time_constant = s(30),
                              .effect = 0.2, // open by 1, it lets in 0.2 litres a second
                              .least = 0,
                              .most = 1});
for (int second = 0; second <= 300; ++second) {
  const double open = valve.update({.wanted = 50, .is = litres}, s(1));
  if (second % 60 == 0)
    std::printf("%4d     %6.2f   %.2f\n", second, litres, open);
  litres += 0.2 * open - 0.05; // it leaks; the loop finds out by itself
}
```

<!-- output: examples/servo_valve.out -->
```text
second   litres   the valve is open by
   0      38.00   1.00
  60      46.91   0.89
 120      50.42   0.29
 180      50.20   0.22
 240      49.99   0.25
 300      49.99   0.25
```

`effect` is what an output of 1 does to the measured value in a second. It need not be
exact: with twice the true effect the loop is slower, with half of it quicker and less
calm. If more output makes the value go down, as cooling does, it is negative.

## Tell it how far the knob turns

Every knob has an end. A loop that does not know it goes on asking for more, and has to
unlearn all of that once the clock is right. In the picture above both loops steer the
same clock, which takes at most 500 ppm. This is the difference between them:

<!-- example: examples/servo_limit.cpp#limit -->
```cpp
const auto calm = s(30);
draw("#257de0", servo::clock_steering({.time_constant = calm, .at_most = most})); // it knows
draw("#f47230", servo::clock_steering({.time_constant = calm, .at_most = per_million(1e6)}));
```

At its limit the loop learns only what leads back, so one wild measurement does not undo
what it knew. `at_limit_for()` tells how long it has been there.

## Get in between two steps of the hardware

The loop asks for 3.1, and the hardware has a 3 and a 4. Give it mostly threes:

<!-- example: examples/servo_between.cpp#between -->
```cpp
vtr::servo::between_steps led(0, 255); // the PWM's steps

double sum = 0;
for (int frame = 1; frame <= 1000; ++frame) {
  const auto step = led.next(3.1); // step 3 is too dark, step 4 far too bright
  sum += double(step);
  if (frame <= 24)
    std::printf("%d ", int(step));
}
std::printf("...\non average %.3f\n", sum / 1000);
```

<!-- output: examples/servo_between.out -->
```text
3 3 3 3 3 4 3 3 3 3 3 3 3 3 3 4 3 3 3 3 3 3 3 3 ...
on average 3.100
```

The error is carried from one step to the next, so the average does not drift away from
what you asked for.

Something slow has to smooth the steps: the eye here, a filter behind a DAC. There is one
4 in ten, so call it a thousand times a second for an eye; at 60 it blinks.
`sigma_delta<2>` in `vtr/servo/actuator.hpp` pushes the flicker to higher frequencies,
where a filter takes out more of it, but it needs some steps of room at the ends of the
range. `nco_actuator`, beside it, is for the rate register of a network card's clock.

## Learn what the knob does

A data sheet says "about 1 ppm", and yours pulls 1.3 and sits a little high. Measure at a
few settings and ask the other way round, from the wanted rate to the code:

<!-- example: examples/servo_knob.cpp#learn -->
```cpp
servo::knob knob({.lowest = 0, .highest = 65535, .pull = per_million(1)}); // the data sheet's
const auto wanted = fast(per_million(0.5));
ask("by the data sheet:", knob, wanted);

knob.learn(32'000, measured(32'000)); // set it, wait, measure, tell
ask("one measurement:", knob, wanted);

for (const int code : {8000, 20'000, 44'000, 56'000})
  knob.learn(code, measured(code));
ask("five:", knob, wanted);

if (!knob.reaches(fast(per_million(2))))
  std::puts("it cannot be made 2 ppm fast");
```

<!-- output: examples/servo_knob.out -->
```text
by the data sheet: code 49151 gives +0.8750 ppm
one measurement:   code 42839 gives +0.6090 ppm
five:              code 40181 gives +0.4992 ppm
it cannot be made 2 ppm fast
```

One measurement tells it how high the clock sits; how hard the knob pulls it can only
learn from different settings. Go on calling `learn` where the loop has settled, for
months if you like. The knob follows the oscillator as it ages, over some ten thousand
measurements, and keeps what it knows of the pull, about which one setting says nothing.
If your measurements are noisier than a hundredth of the pull, say so with `.noise`.

`code_for` gives the end of the range for a rate that is out of reach, and `reaches` tells
you so. `setting_for` is the same with its fraction, for `between_steps`. For a coarse DAC
and a fine one that work on the same pin there is `two_dac_actuator`: it moves the coarse
one without a bump in the frequency.

## When it goes wrong

A loop cannot repair these, but it tells you of each:

<!-- example: examples/servo_trouble.cpp#trouble -->
```cpp
const auto set = behind(ms(40));
const auto own = slow(per_million(20));
show("all well:", steer(set, own));
show("a minute unmeasured:", steer(set, own, {.from = 200, .until = 260}));
show("never measured:", steer(set, own, {.until = 600}));
show("too wrong to hold:", steer(set, fast(per_million(700))));
show("connected backwards:", steer(set, own, {.backwards = true}));
```

<!-- output: examples/servo_trouble.out -->
```text
all well:            off by   0.000 ms, at its limit for   0 s, refused 0
a minute unmeasured: off by   0.000 ms, at its limit for   0 s, refused 60
never measured:      off by  51.980 ms, at its limit for   0 s, refused 600
too wrong to hold:   off by 117.997 ms, at its limit for 544 s, refused 0
connected backwards: off by 351.480 ms, at its limit for 599 s, refused 0
100 clocks: at most 0.000 ms off after ten minutes, 3.0 ms past right before
```

- **A minute unmeasured**: a measurement that is no number is counted in `refused()`, and
  the last rate stays, so a clock that had settled stays about right. If there was never a
  measurement, the clock drifts as if there were no loop.
- **Too wrong to hold**: the clock gains 700 ppm by itself and may be slowed by 500. The
  loop stays at its limit and the error grows. No setting helps; the limit or the clock
  has to change.
- **Connected backwards**: the offset and the rate carry their directions, so this is the
  last piece of wire: hardware that slows down when it is told to go faster. Each
  correction makes it worse, and the loop stays at its limit too.

Watch `at_limit_for()`. How long is too long follows from your numbers: a clock that is
40 ms off and may be steered by 500 ppm needs 80 seconds.

A configuration that cannot work, such as a time constant of zero, stops the program.

## Testing your program

The loop needs no hardware, only something that moves as yours does. For a clock that is
`clocksim::oscillator`:

<!-- example: examples/servo_trouble.cpp#loop -->
```cpp
struct trouble {
  int from = 0, until = 0; // the seconds in which each measurement is a NaN
  bool backwards = false;  // the hardware slows down when it is told to go faster
};

struct outcome {
  timebase::offset off;             // at the end
  timebase::fine_duration past;     // the furthest that it went past right
  timebase::fine_duration at_limit; // how long it has steered as hard as it may
  int refused;                      // the measurements that were no number
};

// Ten minutes of the program's loop, with a clock that is set behind and runs at `own`.
outcome steer(timebase::offset set, timebase::rate own, trouble with = {}) {
  clocksim::oscillator clock(clocksim::quartz{.runs = own}, 1);
  servo::clock_steering steering({.time_constant = s(30), .at_most = per_million(500)});
  outcome seen{};
  for (int second = 0; second < 600; ++second) {
    seen.off = clock.offset() + set;
    seen.past = std::max(seen.past, set.behind() > s(0) ? seen.off.ahead() : seen.off.behind());
    const bool lost = second >= with.from && second < with.until;
    const auto measured = lost ? behind(s(std::numeric_limits<double>::quiet_NaN())) : seen.off;
    const auto rate = steering.update(measured, s(1));
    clock.step(s(1), {.steered = with.backwards ? slow(rate.fast()) : rate});
  }
  seen.at_limit = steering.at_limit_for();
  seen.refused = int(steering.refused());
  return seen;
}
```

Then try many of them, not one, and look at how far they ran past as well as at the end: a
loop with too little margin often shows it there first.

<!-- example: examples/servo_trouble.cpp#hundred -->
```cpp
timebase::fine_duration off, past;
for (int i = 0; i < 100; ++i) {
  // Up to 50 ms wrong to either side, and up to 90 ppm.
  const auto seen = steer(behind(ms(i - 49.5)), slow(per_million((i % 10 - 4.5) * 20)));
  off = std::max(off, seen.off.size());
  past = std::max(past, seen.past);
}
std::printf("100 clocks: at most %.3f ms off after ten minutes, %.1f ms past right before\n",
            off.ms(), past.ms());
```

The last line of the output above is its result. For a clock with the noise of a real one,
take a `clocksim::quartz::tcxo` in place of the perfect one.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The limit, the coarse steps and the learned knob are the parts that a home-made loop
lacks. No program here runs a loop on a real clock: they are simulated. The project's own
GPS-disciplined oscillator is built on the classes below these, `pi_controller`,
`efc_model` and `two_dac_actuator`, which take bare numbers in seconds and fractions.
