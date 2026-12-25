# gpsdo: the time from GPS, also when GPS lies or is gone

A GPS receiver gives a pulse each second that is right to some nanoseconds, for years. But
each single pulse jitters, the antenna falls off the roof, and a receiver can be simply
wrong. A good quartz is the opposite: smooth from second to second, and a little more off
each day. Together they make a clock that is better than either.

This library is the mathematics of such a clock. You bring the times of the pulses and
something to steer the quartz with. It tells you how far to turn, whether to believe the
receiver, and how far off you will be by tomorrow if the antenna is gone. And when you
have several receivers and one of them begins to lie, so slowly that no single pulse looks
wrong, you still get the right time:

![One of four receivers drifts away to 540 ns; the average of the four follows it to 135 ns; the answer stays at zero](examples/gpsdo_liar.svg)

## A first program

Fourteen hours of a clock, eight of them without GPS. The quartz and the receiver are
simulated by [clocksim](../clocksim/USAGE.md). A real one runs the same loop; a timer and
a DAC take their places [further down](#from-the-pulse-to-the-dac):

<!-- example: examples/gpsdo_first.cpp -->
```cpp
// Makes a quartz as good as GPS, takes the antenna away for eight hours, and compares how far off
// the clock then is with what the library had promised. Quartz and receiver are simulated.
#include <cstdio>
#include <vtr/clocksim/clocksim.hpp>
#include <vtr/gpsdo/discipline.hpp>

namespace clocksim = vtr::clocksim;
namespace gpsdo = vtr::gpsdo;

int main() {
  clocksim::oscillator quartz({.y0 = 2e-8, .noise = {.q1 = 1e-24, .q2 = 1e-29}}, 7);
  clocksim::gnss_receiver gps({}, 107);
  const int hour = 3600;
  if (!gps.add_outage(4 * hour, 12 * hour))
    return 1;

  gpsdo::discipline_config about;
  about.ocxo = {.q1 = 1e-24, .q2 = 1e-29, .q3 = 1e-38}; // how the quartz wanders, squared
  about.measurement_variance = 2.1e-9 * 2.1e-9;         // a pulse is off by about 2 ns
  gpsdo::discipline loop(about);

  auto mode = gpsdo::mode::warmup;
  for (int second = 0; second < 14 * hour; ++second) {
    // What you measure: the quartz's time at the pulse, less the time the pulse stands for.
    const auto pulse = gps.pps(second);
    const double seen = quartz.phase() + pulse.error + pulse.qerr;
    const auto now = loop.update({.valid = pulse.valid, .second = second, .phase = seen});
    loop.applied(now.request);

    if (now.m != mode) {
      const char* names[] = {"warming up", "closing in", "locked", "on its own", "coming back"};
      std::printf("%2d:%02d  %-11s  off by %5.1f ns\n", second / hour, second % hour / 60,
                  names[int(now.m)], (quartz.phase() + loop.output_offset()) * 1e9);
      mode = now.m;
    }
    if (second == 4 * hour - 1)
      std::printf("       if GPS goes now, in 8 hours it will be within %.0f ns\n",
                  3 * loop.holdover_sigma(8 * hour) * 1e9);
    quartz.step(1, 25, 0, loop.steering());
  }
}
```

<!-- output: examples/gpsdo_first.out -->
```text
 0:10  closing in   off by  -0.2 ns
 0:18  locked       off by   0.5 ns
       if GPS goes now, in 8 hours it will be within 51 ns
 4:00  on its own   off by   0.1 ns
12:00  coming back  off by  -6.6 ns
12:05  locked       off by  -2.6 ns
```

Once a second: how far the quartz is from the pulse goes in, and the change of frequency
that you should make comes out. Make it with whatever turns your quartz, and tell with
`applied` what you really did. When there is no pulse, call `update` all the same with
`valid` false; it goes on steering for the ageing that it has learned.

`pulse.qerr` is what the receiver itself says about this pulse: it can only place one on a
tick of its own clock, and many report by how much that missed. If yours does not, set
`about.monitor.bias_allowance` to half such a tick, 4 ns here. Without either, this clock
left the lock 4 to 15 times a day and was up to 12 ns off.

A clock that starts more than 1 us off would take long to be steered right, so once,
before the first lock, `now.phase_step` may ask you to move your output by that much
instead. Go on measuring `seen` against the quartz as before, which has not moved: the
library adds the step itself. The time at your output is that of the quartz plus
`loop.output_offset()`.

After eight hours alone the clock is 7 ns off. The promise of 51 is three times the
expected error, and it is only as good as `about.ocxo`, the numbers that describe the
quartz. Record yours for a day beside something better:
[stability](../stability/USAGE.md) says how it wanders, and `fit_noise` of
[estimation](../estimation/USAGE.md) makes these numbers from that. With several receivers
the library [learns them itself](#ask-four-receivers-and-let-one-lie).

`quartz.step` lets the simulated quartz run for a second, at 25 C, steered as the loop has
asked so far; yours runs by itself. Link `vtr::gpsdo`, and `vtr::clocksim` for as long as
you simulate.

A good receiver like this one is refused by mistake about twice a year: 31 times in 6000
simulated days. That needs an honest `measurement_variance`, so round the pulse error up:
told 10% too small, the loop refused a good receiver once in 37 days, and told 20% too
small, once in 1.7 days. Told too large, it only notices a real fault later.

Also, each pulse here misses on its own. The error of a real receiver can also last, for
minutes, as satellites come and go. With 1 ns of that, the loop refused GPS 66 to 82 times
a day (`examples/gpsdo_days.cpp`). Set `bias_allowance` to three times such an error, and
add its square to `measurement_variance`: then it never did in nine days. This has a
price. With 3 ns allowed, a jump of 5 ns is still noticed within a minute and a half, but
one of 2 ns is not, nor in most tries a drift of 0.01 ns each second.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Ask four receivers, and let one lie

This is the picture above. All four are read against the same quartz:

<!-- example: examples/gpsdo_liar.cpp#four -->
```cpp
gpsdo::clock_ensemble_config<4> about;
about.local = {.q1 = 1e-24, .q2 = 1e-29, .q3 = 1e-38}; // the quartz that all are read against
for (auto& receiver : about.members)
  receiver = {.role = gpsdo::member_role::reference, .variance = 2.1e-9 * 2.1e-9};
gpsdo::clock_ensemble<4> all(about);

clocksim::oscillator quartz({.y0 = 2e-8, .noise = {.q1 = 1e-24, .q2 = 1e-29}}, 1);
std::array<clocksim::gnss_receiver, 4> receivers{{{{}, 10}, {{}, 11}, {{}, 12}, {{}, 13}}};

for (std::int64_t second = 0; second < 7200; ++second) {
  std::array<gpsdo::phase_sample, 4> seen;
  for (std::size_t i = 0; i < 4; ++i) {
    const auto pulse = receivers[i].pps(second);
    seen[i] = {pulse.valid, second, quartz.phase() + pulse.error + pulse.qerr};
  }
  if (second >= 1800)
    seen[2].phase += 1e-10 * double(second - 1800); // number 2 lies, 0.1 ns more each second

  all.update(seen);

  // The picture: each less the truth.
  const double sum = seen[0].phase + seen[1].phase + seen[2].phase + seen[3].phase;
  liar.add(second, seen[2].phase - quartz.phase());
  average.add(second, sum / 4 - quartz.phase());
  answer.add(second, all.time().phase - quartz.phase());
  quartz.step(1);
}
```

`time().phase` is how far the quartz is ahead of the true time, as the library sees it.
`status(2)` is about number 2, and its `used` tells whether it was believed this second.
`update` gives back who is to blame: with `const auto fault = all.update(seen).fault`,
`fault.kind` is `gpsdo::blame::member` for one receiver, which is then `fault.member`;
`several` and `local`, the quartz itself, are others. The class is in
`vtr/gpsdo/clock_ensemble.hpp`.

In nine simulated days no good receiver was refused, and a liar like the one here was
named within a minute of its beginning on all nine (`examples/gpsdo_days.cpp`). It is not
blamed all the time: the library tries it again and again, and believed it for almost half
of the day, less the error that it had learned. The answer stayed within 0.2 ns. If your
receivers have errors that last, allow for them in `about.monitor.bias_allowance` as
above; without it, good ones are blamed too.

How good are your quartz and your receivers? The data sheets seldom say it in these
numbers. Three clocks or more, read side by side for a day, tell on each other:

<!-- example: examples/gpsdo_learn.cpp#learn -->
```cpp
static gpsdo::characterizer<3, 13> learn; // three receivers, over 1, 2, 4 ... 4096 seconds
for (std::int64_t second = 0; second < 86400; ++second)
  learn.add(read_all(second));

const int found = int(learn.configure(about, {true, true, true, true})); // the quartz, and all
```

<!-- output: examples/gpsdo_learn.out -->
```text
found 4 of 4
quartz: q1 0.0e+00, q2 1.2e-27
a receiver jitters by 2.0 ns
a receiver jitters by 3.0 ns
a receiver jitters by 8.0 ns
```

`read_all` gives one `phase_sample` for each receiver, as `seen` above. The receivers come
out as they were simulated. The quartz does so only as far as the receivers let it be
seen: its `q1` was 1e-22, which is hidden under their jitter and came out as 0, and
another day it may be `q2`. So look at the numbers before you use them, and put a small
one where there is a 0. `configure` returns how many of the four it could fill in; what it
could not is left as it was, and in one try of nine that happened: record longer then. The
same `about.local` serves as `about.ocxo` of the first program. The class is in
`vtr/gpsdo/characterize.hpp`.

This ensemble only says what time it is. If you also steer the quartz that it reads, tell
it with `all.applied_local(change)`, as you tell the loop.

One that jumps, and stays there, is refused for a minute and then believed again: the
library has learned how far it is off and subtracts it.

The four have to be independent, and that is for you to know. Four receivers on one roof
hear the same satellites, and someone who sends false signals fools all of them. Put those
in one group (`clock_ensemble_config<4, 1>` has room for one: `.group = 0` in each of
them, and `about.groups[0].variance` for the error that they share, in seconds and
squared), and add a member that hears something else. A member can also be another quartz,
or a rubidium clock, with the role `oscillator`; it cannot tell the time, but it helps to
keep it while the receivers are silent.

Cables of different length make receivers disagree by 5 ns for each metre. Subtract what
you know. For the rest set `bias_variance`, the square of how large it may be in seconds,
for all members but one; that one is what the others are measured by.

## From the pulse to the DAC

On a board there is no `seen` and no quartz that takes a frequency. There is a timer that
the pulse has caught, and a DAC whose voltage pulls the quartz. This is the whole way from
the one to the other:

<!-- example: examples/gpsdo_dac.cpp#dac -->
```cpp
gpsdo::discipline_config about;
about.ocxo = {.q1 = 1e-24, .q2 = 1e-29, .q3 = 1e-38}; // the quartz, as in the first program
about.measurement_variance = 2.4e-9 * 2.4e-9;         // the pulse, and the timer's 4 ns steps
about.monitor.bias_allowance = 2.1e-9;                // half such a step, see below
about.max_steer = 1e-7;                               // the DAC can do no more
gpsdo::discipline loop(about);

gpsdo::pps_phase<32> times({.capture_hz = 240'000'000});
servo::efc_model knob(0, 65535, 1e-7);       // the data sheet: 0.1 ppm to each side of the middle
servo::sigma_delta<2> between(0, 65535, 16); // for settings between two steps of the DAC
double setting = 32768;

for (std::int64_t second = 0; second < 3 * 3600; ++second) {
  const auto caught = hardware.caught_at(second);
  const auto now = loop.update(times.add(caught, second, hardware.correction()));

  const double before = knob.frequency(setting);
  setting = knob.inverse(before + now.request);   // stops at the end of the DAC's range,
  loop.applied(knob.frequency(setting) - before); // so this can be less than was asked for
  hardware.set_dac(between.next(std::llround(setting * 65536)));

  if (second >= 2 * 3600)
    sum += std::pow(hardware.truth() + loop.output_offset(), 2);
}
```

`hardware` stands for your board: `caught_at` is the value that the timer caught,
`correction` the receiver's word on the pulse, and `set_dac` writes a code. (`truth`, how
far off the quartz really is, only the simulation knows; the last two lines are for the
result below.) Run with three different quartzes, it ends like this:

<!-- output: examples/gpsdo_dac.out -->
```text
as in the data sheet: DAC at 22937, locked, off by 6 ns
pulls a third more:   DAC at 25376, locked, off by 7 ns
too fast for the DAC: DAC at     0, not locked, off by 425232 ns
```

The first two lines are the good news: a quartz that pulls a third more than its data
sheet says ends at another code, and the clock is as good. The third quartz is 0.15 ppm
too fast and the DAC can only pull 0.1. No loop can help that, so look at the code now and
then: near 0 or 65535 there is no room left. How to measure what a step of the DAC does,
and what `sigma_delta` needs from the filter behind it, is in the guide of
[servo](../servo/USAGE.md).

A timer at 240 MHz sees steps of 4 ns, and once the clock is locked, their error no longer
averages out, because each pulse falls on the same place between two ticks. That is what
`bias_allowance` tells the loop. Without it, it left the lock up to three times in each of
nine simulated days and was up to 6 ns off; with it, never, and up to 3.

## Start from a timer

A timer starts again at 0, pulses go missing, and a receiver can miscount its seconds.
`pps_phase` sorts that out:

<!-- example: examples/gpsdo_timer.cpp#timer -->
```cpp
// A 32-bit timer at 240 MHz: it starts again at 0 every 18 seconds.
gpsdo::pps_phase<32> times({.capture_hz = 240'000'000});

for (std::int64_t second = 0; second <= 3700; ++second) {
  const auto caught = clocksim::capture_count(double(second), quartz.phase(), 240e6, 32);
  quartz.step(1);
  if (second > 60 && second < 3660)
    continue;                                                // an hour without a pulse
  const std::int64_t label = second == 3680 ? 3681 : second; // the receiver miscounts, once

  const auto seen = times.add(caught, label, 0.0); // 0.0: no correction from the receiver
  if (!seen.valid)
    std::printf("second %4lld: timer at %10llu, refused\n", static_cast<long long>(label),
                static_cast<unsigned long long>(caught));
  else if (second % 3660 == 0 || second == 60 || second == 3700)
    std::printf("second %4lld: timer at %10llu, ahead by %8.2f us\n",
                static_cast<long long>(label), static_cast<unsigned long long>(caught),
                seen.phase * 1e6);
}
```

<!-- output: examples/gpsdo_timer.out -->
```text
second    0: timer at          0, ahead by     0.00 us
second   60: timer at 1515141312, ahead by   180.00 us
second 3660: timer at 2229306816, ahead by 10980.00 us
second 3681: timer at 2734353920, refused
second 3700: timer at 3239401024, ahead by 11100.00 us
```

The timer began again 200 times during the hour without a pulse, and nothing is lost,
since the quartz cannot have moved by half a turn meanwhile. The pulse with the wrong
second is refused and the one after it is fine.

Two limits. If the very first pulse has the wrong second, all the right ones after it are
refused; call `times.restart()` when that goes on. And after some 10,000 seconds
without a pulse, a wrong second is no longer noticed. `capture.hpp` does the same work for
a chip that sees picoseconds, the AS6500.

## When it goes wrong

**One receiver jumps, and there is no other.** Then there is nothing to compare it with:

<!-- example: examples/gpsdo_trouble.cpp#jump -->
```cpp
clocksim::oscillator quartz({.noise = wander}, 7);
clocksim::gnss_receiver gps({}, 107);
if (!gps.add_jump(7200, 1e-6)) // after two hours each pulse is 1 us late
  return;

gpsdo::discipline_config about;
about.ocxo = wander;
about.measurement_variance = pulse_variance;
gpsdo::discipline loop(about);
for (std::int64_t second = 0; second <= 10800; ++second) {
  const auto pulse = gps.pps(second);
  const auto now = loop.update({pulse.valid, second, quartz.phase() + pulse.error + pulse.qerr});
  loop.applied(now.request);
  if (second == 7199 || second == 7250 || second == 7500 || second == 10800)
    std::printf("second %5lld: GPS is %s, off by %.0f ns\n", static_cast<long long>(second),
                now.used ? "used" : "refused",
                std::fabs(quartz.phase() + loop.output_offset()) * 1e9);
  quartz.step(1, 25, 0, loop.steering());
}
```

<!-- output: examples/gpsdo_trouble.out -->
```text
second  7199: GPS is used, off by 0 ns
second  7250: GPS is refused, off by 0 ns
second  7500: GPS is used, off by 545 ns
second 10800: GPS is used, off by 999 ns

the worst of nine tries, in ns
lie grows by  one receiver     two   three   four
1.000 ns/s         5399.1     0.3     0.3    0.3
0.100 ns/s          540.0     0.4     0.3    0.3
0.010 ns/s           54.3     0.6     0.4    0.4
0.001 ns/s            5.7     5.6     0.7    0.5
```

It refuses the new time for a minute. If the receiver stays with it, the library goes
there without a step, because it might as well be the old time that was wrong. It moves by
at most 5 ns each second: a jump of some microseconds takes less than an hour, one of 100
takes more than five. If you would rather stop than follow, look at `now.phase` when the
mode becomes `recovery`: it is how far the new time is from the old, 1 us here, and a few
nanoseconds after a false alarm. `now.last_fault` alone does not tell the two apart;
`describe` has its text for a log.

**Two receivers disagree.** The table shows how far a lie gets in an hour and a half. With
two, only the quartz can say which one moves, and it can say so only of a lie that is
faster than its own wandering. At 0.001 ns each second it could not: in 58 of 60 simulated
days the answer ended more than 20 ns off. With a quartz ten times as restless as this
one, a lie of 0.01 went through in 17 of 60 days, by up to 640 ns. So two are not enough
for a clock that must be right. With four and the restless quartz, in 30 days with either
lie, the answer stayed within 1 ns.

**The quartz is not as good as you said.** Then its own wandering looks like a fault of
GPS, and the loop refuses pulses again and again. Heat does this too. Give `update` the
temperature as a second argument and set `tempco_bound`.

A `clock_ensemble` whose configuration contradicts itself stops the program; ask
`gpsdo::clock_ensemble<4>::valid(about)` first if the numbers come from a file.
What you left out is not noticed: without `about.local` it takes the quartz to be perfect,
and `discipline` without `measurement_variance` the pulses.

## Testing your program

Put `clocksim` where the hardware goes, as all the programs here do, and break something:
`add_outage`, `add_jump`, `jump_frequency`. The number of receivers that you need is a
question you can answer the same way. The lower half of the table above comes from this:

<!-- example: examples/gpsdo_trouble.cpp#worst -->
```cpp
// How far one liar among `Receivers`, `rate` seconds further off each second, moves the answer.
template <std::size_t Receivers>
double moved(double rate, std::uint64_t seed) {
  gpsdo::clock_ensemble_config<Receivers> about;
  about.local = wander;
  for (auto& receiver : about.members)
    receiver = {.role = gpsdo::member_role::reference, .variance = pulse_variance};
  gpsdo::clock_ensemble<Receivers> all(about);

  clocksim::oscillator quartz({.noise = wander}, seed);
  clocksim::normal_source noise(seed + 100);
  double furthest = 0;
  for (std::int64_t second = 0; second < 7200; ++second) {
    std::array<gpsdo::phase_sample, Receivers> seen;
    for (auto& one : seen)
      one = {true, second, quartz.phase() + 2.1e-9 * noise.normal()};
    if (second >= 1800)
      seen[0].phase += rate * double(second - 1800);
    all.update(seen);
    if (second >= 1800)
      furthest = std::fmax(furthest, std::fabs(all.time().phase - quartz.phase()));
    quartz.step(1);
  }
  return furthest;
}
```

Call it with several seeds and take the worst: one lucky try proves nothing.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It was written for one board, the GPSDO HAT, whose firmware uses it. So far it has met
only simulated quartzes and receivers, never a real one.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `about.ocxo = {.q1 = 1e-24, .q2 = 1e-29, .q3 = 1e-38}; // how the quartz wanders, squared`
  breaks 1: nobody knows these for the quartz on the desk. Wanted:
  `gpsdo::quartz::ovenized`, and for a clock with one receiver what `characterizer` does
  for several.
- `loop.applied(now.request);` breaks 1: forget it, and the loop does not know what you
  did. Wanted: `loop.update(seen, [&](double frequency) { set_voltage(frequency); })`.
- `about.monitor.bias_allowance = 2.1e-9;` breaks 5: `pps_phase` knows the steps of its
  timer, and you have to say them again. Wanted: `gpsdo::discipline loop(about, times)`.
- "An error that lasts looks like a fault" breaks 3: you have to know how large such errors
  are, and no data sheet says it. Wanted: a loop that finds out while it runs, and says so.
- `receiver = {.role = gpsdo::member_role::reference, .variance = 2.1e-9 * 2.1e-9};`
  breaks 2: an error is given squared. Wanted: `gpsdo::receiver{.jitter = 2.1e-9}`.
- "receiver time-jump detection from receiver messages" breaks 4: a receiver that
  says it has moved its time is found out from its pulses only, after they were refused.
  Wanted: `phase_sample::jumped`.
- Held by the release check: `vtr/gpsdo/capture.hpp converter_config`.
- Held by the release check: `vtr/gpsdo/capture.hpp density_config`.
- Held by the release check: `vtr/gpsdo/capture.hpp frequency_config`.
- Held by the release check: `vtr/gpsdo/clock_ensemble.hpp member_config`.
- Held by the release check: `vtr/gpsdo/clock_ensemble.hpp group_config`.
- Held by the release check: `vtr/gpsdo/clock_ensemble.hpp clock_ensemble_config`.
- Held by the release check: `vtr/gpsdo/compensation.hpp feedforward_config`.
- Held by the release check: `vtr/gpsdo/compensation.hpp calibration_config`.
- Held by the release check: `vtr/gpsdo/compensation.hpp dither_config`.
- Held by the release check: `vtr/gpsdo/discipline.hpp discipline_config`.
- Held by the release check: `vtr/gpsdo/ensemble.hpp ensemble_config`.
- Held by the release check: `vtr/gpsdo/pps.hpp pps_config`.
- Held by the release check: `tests/capture_test.cpp`.
- Held by the release check: `tests/clock_ensemble_test.cpp`.
