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
simulated by [clocksim](../clocksim/USAGE.md); the rest is what a real one runs:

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
  gps.add_outage(4 * hour, 12 * hour);

  gpsdo::discipline_config about;
  about.ocxo = {.q1 = 1e-24, .q2 = 1e-29, .q3 = 1e-38}; // how the quartz wanders, squared
  about.measurement_variance = 2.1e-9 * 2.1e-9;         // a pulse is off by about 2 ns
  gpsdo::discipline loop(about);

  double steering = 0; // the change of frequency that the quartz is held at
  auto mode = gpsdo::mode::warmup;
  for (int second = 0; second < 14 * hour; ++second) {
    // What you measure: the quartz's time at the pulse, less the time the pulse stands for.
    const auto pulse = gps.pps(second);
    const double seen = quartz.phase() + pulse.error + pulse.qerr;
    const auto now = loop.update({.valid = pulse.valid, .second = second, .phase = seen});
    steering += now.request;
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
    quartz.step(1, 25, 0, steering);
  }
}
```

<!-- output: examples/gpsdo_first.out -->
```text
 0:10  closing in   off by  -0.2 ns
 0:18  locked       off by   0.5 ns
 2:56  on its own   off by  -0.0 ns
 2:57  coming back  off by  -0.0 ns
 3:02  locked       off by  -0.7 ns
       if GPS goes now, in 8 hours it will be within 128 ns
 4:00  on its own   off by  -0.1 ns
12:00  coming back  off by -17.6 ns
12:05  locked       off by  -6.6 ns
```

Once a second: how far the quartz is from the pulse goes in, and the change of frequency
that you should make comes out. Make it with whatever turns your quartz, and tell with
`applied` what you really did. When there is no pulse, call `update` all the same with
`valid` false; it goes on steering for the ageing that it has learned.

A clock that starts more than 1 us off would take long to be steered right, so once,
before the first lock, `now.phase_step` may ask you to set it instead. The library then
counts from the new time: `loop.output_offset()` is the sum of what it asked for.

After eight hours alone the clock is 18 ns off. The promise of 128 is three times the
expected error, and it is only as good as the numbers that describe the quartz:
[stability](../stability/USAGE.md) measures them. `quartz.step` lets the simulated quartz
run for a second, at 25 C, with that steering; yours runs by itself. Link `vtr::gpsdo`,
and `vtr::clocksim` for as long as you simulate.

Look at 2:56, too. Nothing was wrong, and the library refused GPS for a minute, because
the pulses had by chance looked like a fault. In nine other simulated days that happened
two to eight times a day, and cost a few nanoseconds.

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

One blame is no news. Four good receivers were followed for nine simulated days, and one
or another was refused for a minute some ten to thirty times a day, by chance; the answer
stayed within 0.3 ns. A liar like the one here was named within a minute of its beginning
in nine tries of nine, and was then refused for more than half of the time. So count over
an hour before you send somebody up to the roof.

One that jumps, and stays there, is refused for a minute and then believed again: the
library has learned how far it is off and subtracts it.

The four have to be independent, and that is for you to know. Four receivers on one roof
hear the same satellites, and someone who sends false signals fools all of them. Put those
in one group (`clock_ensemble_config<4, 1>` has room for one: `.group = 0` in each of
them, and `about.groups[0]` for the size of the error that they share), and add a member
that hears something else. A member can also be another quartz, or a rubidium clock, with
the role `oscillator`; it cannot tell the time, but it helps to keep it while the
receivers are silent.

Cables of different length make receivers disagree by 5 ns for each metre. Subtract what
you know. For the rest set `bias_variance`, the square of how large it may be in seconds,
for all members but one; that one is what the others are measured by.

## Start from a timer

A microcontroller has no time to give you, only a timer that was caught by the pulse:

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
second is refused and the one after it is fine. Give `seen` to `loop.update`.

A timer at 240 MHz sees steps of 4 ns. `capture.hpp` does the same for a chip that sees
picoseconds, the AS6500.

## When it goes wrong

**One receiver jumps, and there is no other.** Then there is nothing to compare it with:

<!-- example: examples/gpsdo_trouble.cpp#jump -->
```cpp
clocksim::oscillator quartz({.noise = wander}, 7);
clocksim::gnss_receiver gps({}, 107);
gps.add_jump(7200, 1e-6); // after two hours each pulse is 1 us late

gpsdo::discipline_config about;
about.ocxo = wander;
about.measurement_variance = pulse_variance;
gpsdo::discipline loop(about);
double steering = 0;
for (std::int64_t second = 0; second <= 10800; ++second) {
  const auto pulse = gps.pps(second);
  const auto now = loop.update({pulse.valid, second, quartz.phase() + pulse.error + pulse.qerr});
  steering += now.request;
  loop.applied(now.request);
  if (second == 7199 || second == 7250 || second == 7500 || second == 10800)
    std::printf("second %5lld: GPS is %s, off by %.0f ns\n", static_cast<long long>(second),
                now.used ? "used" : "refused",
                std::fabs(quartz.phase() + loop.output_offset()) * 1e9);
  quartz.step(1, 25, 0, steering);
}
```

<!-- output: examples/gpsdo_trouble.out -->
```text
second  7199: GPS is used, off by 0 ns
second  7250: GPS is refused, off by 0 ns
second  7500: GPS is used, off by 545 ns
second 10800: GPS is used, off by 999 ns

lie grows by  one receiver   two   three   four
1.000 ns/s     5399.0 ns     0.3     0.3    0.2
0.100 ns/s      539.9 ns     0.3     0.3    0.2
0.010 ns/s       54.0 ns     0.3     0.3    0.3
0.001 ns/s        5.5 ns     5.4     0.4    0.3
```

It refuses the new time for a minute. If the receiver stays with it, the library goes
there, without a step but within the hour, because it might as well be the old time that
was wrong. If you would rather stop than follow, look at `now.phase` when the mode becomes
`recovery`: it is how far the new time is from the old, 1 us here, and a few nanoseconds
after a false alarm. `now.last_fault` alone does not tell the two apart.

**Two receivers disagree.** The table shows how far a lie gets that grows slowly. Two are
often enough, because the quartz speaks against the one that moves; but at 1 ps each
second the quartz wanders as fast itself, and the liar gets in. With three or four it did
not.

**The quartz is not as good as you said.** Then its own wandering looks like a fault of
GPS, and the loop refuses pulses again and again. Heat does this too. Give `update` the
temperature as a second argument and set `tempco_bound`.

A `clock_ensemble` whose configuration contradicts itself stops the program; ask
`gpsdo::clock_ensemble<4>::valid(about)` first if the numbers come from a file.
`discipline` does not check: with `measurement_variance` left out it takes the pulses to
be perfect.

## Testing your program

Put `clocksim` where the hardware goes, as all the programs here do, and break something:
`add_outage`, `add_jump`, `jump_frequency`. The number of receivers that you need is a
question you can answer the same way. The lower half of the table above comes from this:

<!-- example: examples/gpsdo_trouble.cpp#worst -->
```cpp
// How far one liar among `Receivers`, `rate` seconds further off each second, moves the answer.
template <std::size_t Receivers>
double moved(double rate) {
  gpsdo::clock_ensemble_config<Receivers> about;
  about.local = wander;
  for (auto& receiver : about.members)
    receiver = {.role = gpsdo::member_role::reference, .variance = pulse_variance};
  gpsdo::clock_ensemble<Receivers> all(about);

  clocksim::oscillator quartz({.noise = wander}, 1);
  clocksim::normal_source noise(2);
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

It is one run with one seed; ask more of them before you rely on it.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It was written for one board, the GPSDO HAT, whose firmware uses it. So far it has met
only simulated quartzes and receivers, never a real one.

- `about.ocxo = {.q1 = 1e-24, .q2 = 1e-29, .q3 = 1e-38}; // how the quartz wanders, squared`
  breaks 1: nobody knows these for the quartz on the desk. Wanted:
  `gpsdo::quartz::ovenized`, and a call that learns them while running.
- `steering += now.request;` breaks 1: each user keeps this sum and has to report it.
  Wanted: `loop.update(seen, [&](double frequency) { set_voltage(frequency); })`.
- `receiver = {.role = gpsdo::member_role::reference, .variance = 2.1e-9 * 2.1e-9};`
  breaks 2: an error is given squared. Wanted: `gpsdo::receiver{.jitter = 2.1e-9}`.
- "receiver time-jump detection from receiver messages" breaks 4: many receivers say
  themselves that they are lost. Wanted: `phase_sample::trusted`.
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
