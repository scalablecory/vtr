# servo: put it right gently, and do not overshoot

Your clock is 40 ms behind. Set it, and time jumps: two events in a log change places, a
timer fires early. Better to let it run a little fast until it has caught up. How fast,
and when to ease off? Ease off late and it runs past; a clock that also loses time by
itself is still behind by a little in the end.

`pi_controller` decides that once for each measurement. It learns what the clock loses by
itself, and it knows how far it may turn the knob. The same loop fits other things that
drift with time and are steered by their speed: a tank and its valve, a carriage and its
motor. Beside it is what stands between a loop and a real knob: steps that are too coarse,
and a knob whose effect nobody has measured.

![A clock brought from 40 ms behind to right in two minutes; without a known limit it runs 23 ms past](examples/servo_limit.svg)

## A first program

<!-- example: examples/steer.cpp -->
```cpp
// Puts a clock right without a jump: it runs a little faster or slower until it agrees.
#include <cstdio>
#include <vtr/servo/pi.hpp>

namespace servo = vtr::servo;

int main() {
  double off = -0.040;            // the clock is 40 ms behind
  const double own_rate = -20e-6; // and loses 20 us more each second

  // A time constant of 30 seconds, and 500 parts in a million of steering at most.
  servo::pi_controller steer(servo::pi_gains::from_time_constant(30), -500e-6, 500e-6, 1);

  std::puts("second   off by      its rate is changed by");
  for (int second = 0; second <= 300; ++second) {
    const double change = steer.update(0 - off, 1.0); // wanted minus measured, each second
    if (second % 60 == 0)
      std::printf("%4d   %+8.3f ms   %+7.1f ppm\n", second, off * 1e3, change * 1e6);
    off += own_rate + change; // what the clock does in this second
  }
}
```

<!-- output: examples/steer.out -->
```text
second   off by      its rate is changed by
   0    -40.000 ms    +500.0 ppm
  60    -11.700 ms    +424.3 ppm
 120     +0.802 ms     +67.6 ppm
 180     +0.704 ms      +1.2 ppm
 240     +0.007 ms     +16.0 ppm
 300     -0.038 ms     +20.7 ppm
```

The clock runs 500 parts in a million fast at first, all that is allowed, and eases off as
it comes near. It goes past zero by about a millisecond, between the lines printed for 120
and 180 seconds, and settles. The last column ends
near +20 ppm, although the loop was not told the clock's own rate: that is what this clock
loses, and it goes on being made up for.

To use it on your clock, put your measurement in place of `off`, and give `change` to what
sets the rate (on Linux, `clock_adjtime`). The second argument of `update`, 1.0 here, is
the seconds since the last measurement: 4 if you measure each 4 seconds, and 8 after one
that was missed. `change` is the whole correction to the clock's own rate, not something
to add to the last one. `clock_adjtime` wants it in millionths, times 65536.

The time constant, also in seconds, is the one number to choose. Short follows quickly,
and follows the noise of the measurement too; long is calm and slow. Keep it at 5 times
the interval between measurements or more: close to one interval the loop swings to and
fro, and below that it need not settle at all. Link `vtr::servo`.

For something other than a clock, one more step. The time constant is true where an output
of 1 moves the measurement by 1 each second, as a rate does a clock. If a valve lets in
0.2 litres a second when it is opened by 1, divide `kp` and `ki` of the gains by 0.2;
without that, a loop can take hours or never come to rest.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Tell it how far the knob turns

Every knob has an end. A loop that does not know it goes on asking for more, and has to
unlearn all of that once the clock is right. In the picture above both loops steer the
same clock, which takes at most 500 ppm. This is the difference between them:

<!-- example: examples/servo_limit.cpp#limit -->
```cpp
const auto gains = servo::pi_gains::from_time_constant(30);
draw("#257de0", servo::pi_controller(gains, -most, most, 1)); // it knows the limit
draw("#f47230", servo::pi_controller(gains, -1, 1, 1));       // it does not
```

The last argument is the most that the output may change in one update, however long ago
the last one was, for a knob that should not be yanked; 1 is more than any change here, so
it does nothing. `set_gains(gains, error)` turns a quick loop into a calm one while it
runs, without a jump in the output, and `set_output(rate, error)` starts from a rate that
you already know. `error` is wanted minus measured, as for `update`.

## Get in between two steps of the hardware

The loop asks for 3.1, and the hardware has a 3 and a 4. Give it mostly threes:

<!-- example: examples/servo_between.cpp#between -->
```cpp
servo::sigma_delta<1> led(0, 255, 8);  // steps 0 to 255, asked for in 256ths of a step
const int wanted = 3 * 256 + 256 / 10; // 3.1: step 3 is too dark, step 4 far too bright

double sum = 0;
for (int frame = 1; frame <= 1000; ++frame) {
  const auto step = led.next(wanted); // what to write to the PWM in this frame
  sum += double(step);
  if (frame <= 24)
    std::printf("%d ", int(step));
}
std::printf("...\non average %.3f\n", sum / 1000);
```

<!-- output: examples/servo_between.out -->
```text
3 3 3 3 3 4 3 3 3 3 3 3 3 3 3 4 3 3 3 3 3 3 3 3 ...
on average 3.098
```

(0.1 is 25.6 of 256 parts and the request has 25, hence 3.098. More fraction bits come
closer; there can be 30.) The error is carried from one step to the next, so the average
does not drift away from what you asked for. This one is in `vtr/servo/actuator.hpp`.

Something slow has to smooth the steps: the eye here, a filter behind a DAC. There is one
4 in ten, so call it a thousand times a second for an eye; at 60 it blinks.
`sigma_delta<2>` pushes the flicker to higher frequencies, where a filter takes out more
of it, but swings further, over steps 2 to 5 for 3.1. Near the ends of the range it has no
room for that and the average is wrong: 0.25 when asked for 0.1. Stay some steps away from
them, or use `sigma_delta<1>`. `nco_actuator` does this for the rate register of a network
card's clock.

## Learn what the knob does

A data sheet says "about 1 ppm", and yours pulls 1.3 and sits a little high. Measure at a
few settings and ask the other way round, from the wanted frequency to the code:

<!-- example: examples/servo_knob.cpp#learn -->
```cpp
servo::efc_model knob(0, 65535, 1e-6); // the data sheet's 1 ppm, to start with
std::printf("before: for +0.5 ppm, code %.0f gives %+.4f ppm\n", knob.inverse(0.5e-6),
            measured_ppm(knob.inverse(0.5e-6)));

for (const double code : {8000, 20000, 32000, 44000, 56000})
  knob.learn(code, measured_ppm(code) * 1e-6); // set it, wait, measure, tell

std::printf("after:  for +0.5 ppm, code %.0f gives %+.4f ppm\n", knob.inverse(0.5e-6),
            measured_ppm(knob.inverse(0.5e-6)));
```

<!-- output: examples/servo_knob.out -->
```text
before: for +0.5 ppm, code 49151 gives +0.8750 ppm
after:  for +0.5 ppm, code 40180 gives +0.4992 ppm
```

Give it two settings at least before the loop relies on it: from one, it cannot tell a
frequency that sits high from a knob that pulls hard. That holds later too. The oldest
measurements fade over some ten thousand new ones, and a loop that has settled stays near
one setting. Go on calling `learn` there, and the model forgets what the knob does. In
nine simulated runs with 0.01 ppm of noise and a measurement a second, it was up to a
tenth off after a day, and after three days three of them had the sign wrong. Learn while
the settings vary, then stop, and go through a few settings again when the oscillator has
aged.

For a coarse DAC and a fine one that work on the same pin there is `two_dac_actuator`: it
moves the coarse one without a bump in the frequency.

## When it goes wrong

A controller reports no error, whatever happens. Look at two things yourself: the
difference that you feed it, and whether its output has been at the limit for long.

<!-- example: examples/servo_trouble.cpp#trouble -->
```cpp
show("all well:", steer({-0.040, -20e-6}));
show("a minute unmeasured:", steer({-0.040, -20e-6}, 200, 260));
show("never measured:", steer({-0.040, -20e-6}, 0, 600));
show("too fast to hold:", steer({-0.040, 700e-6}));
show("connected backwards:", steer({-0.040, -20e-6, -1}));
```

<!-- output: examples/servo_trouble.out -->
```text
all well:            off by    -0.000 ms, at its limit   7% of the time
a minute unmeasured: off by    +0.000 ms, at its limit   7% of the time
never measured:      off by   -52.000 ms, at its limit   0% of the time
too fast to hold:    off by  +108.903 ms, at its limit  90% of the time
connected backwards: off by  -352.000 ms, at its limit 100% of the time
100 clocks: at most 0.000 ms off after ten minutes, 3.0 ms past zero before
```

- **A minute unmeasured**: a NaN keeps the last output, so a clock that had settled stays
  about right. Nothing counts the NaNs; if there was never a measurement, the clock drifts
  as if there were no loop.
- **Too fast to hold**: the clock gains 700 ppm by itself and may be slowed by 500. The
  output stays at its limit and the error grows. No setting helps; the limit or the clock
  has to change.
- **Connected backwards**: each correction makes it worse, so the output goes to its limit
  and stays there too. The error is wanted minus measured, and more output must make the
  measured value rise.

## Testing your program

The loop needs no hardware, only something that moves as yours does. For a clock that is
one line, and ten minutes take microseconds:

<!-- example: examples/servo_trouble.cpp#loop -->
```cpp
// The clock, in place of the real one.
struct simulated_clock {
  double off;      // seconds
  double own_rate; // seconds a second
  double wiring = 1;
  void run(double change) { off += own_rate + wiring * change; }
};

struct outcome {
  double off;     // at the end
  double past;    // the furthest it went past zero, to the other side
  double at_most; // the part of the time in which the steering was at its limit
};

// Ten minutes of the program's loop; no measurement arrives between `lost` and `found`.
outcome steer(simulated_clock clock, int lost = 0, int found = 0) {
  servo::pi_controller steering(servo::pi_gains::from_time_constant(30), -500e-6, 500e-6, 1);
  const double side = clock.off < 0 ? -1 : 1;
  outcome seen{};
  for (int second = 0; second < 600; ++second) {
    const double off =
        second >= lost && second < found ? std::numeric_limits<double>::quiet_NaN() : clock.off;
    clock.run(steering.update(-off, 1));
    seen.past = std::max(seen.past, -side * clock.off);
    seen.at_most += std::fabs(steering.output()) == 500e-6 ? 1 / 600.0 : 0;
  }
  seen.off = clock.off;
  return seen;
}
```

Then try many of them, not one, and look at how far they ran past as well as at the end: a
loop with too little margin often shows it there first.

<!-- example: examples/servo_trouble.cpp#hundred -->
```cpp
double worst_off = 0, worst_past = 0;
for (int i = 0; i < 100; ++i) {
  const auto seen = steer({(i - 49.5) * 1e-3, (i % 10 - 4.5) * 20e-6}); // 50 ms, 90 ppm
  worst_off = std::max(worst_off, std::fabs(seen.off));
  worst_past = std::max(worst_past, seen.past);
}
std::printf("100 clocks: at most %.3f ms off after ten minutes, %.1f ms past zero before\n",
            worst_off * 1e3, worst_past * 1e3);
```

The last line of the output above is its result. `vtr::clocksim` has clocks with the noise
of real ones.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The loop is a few lines to use, and the limit, the coarse steps and the learned knob are
the parts that a home-made one lacks. This project's GPS-disciplined oscillator is built
on them. The numbers have no units and the loop says nothing about its state, which leaves
the reader to find the two mistakes that people make.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `servo::pi_controller steer(servo::pi_gains::from_time_constant(30), -500e-6, 500e-6, 1);`
  breaks 3: it is made for a clock, and what an output of 1 does to anything else has no
  place in it. And three bare numbers, of which one means nothing here. Wanted:
  `{.time_constant = 30s, .effect = 1.0, .at_most = 500e-6}`, without the step limit.
- `knob.learn(code, measured_ppm(code) * 1e-6); // set it, wait, measure, tell` breaks 2:
  told the same setting for a day, it forgets the slope. Wanted: a model that keeps what a
  new measurement says nothing about.
- `seen.at_most += std::fabs(steering.output()) == 500e-6 ? 1 / 600.0 : 0;` breaks 4: the
  controller knows that it is at its limit, and does not say. Wanted:
  `steering.limited()`, and a count of the measurements it refused.
- `servo::sigma_delta<1> led(0, 255, 8);` breaks 1: the reader counts in 256ths.
  Wanted: `led.next(3.1)`.
