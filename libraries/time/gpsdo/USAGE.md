# gpsdo: the time from GPS, also when GPS lies or is gone

A GPS receiver gives a pulse each second that is right to some nanoseconds, for years. But
each single pulse jitters, the antenna falls off the roof, and a receiver can be simply
wrong. A good quartz is the opposite: smooth from second to second, and a little more off
each day. Together they make a clock that is better than either.

This library is that clock. You bring the pulses, and a voltage that pulls the quartz. It
turns the voltage, decides whether to believe the receiver, and says how far off it is at
most, now and by tomorrow if the antenna is gone. And when you
have several receivers and one of them begins to lie, so slowly that no single pulse looks
wrong, you still get the right time:

![One of four receivers drifts away to 540 ns; the average of the four follows it to 135 ns; the answer stays at zero](examples/gpsdo_liar.svg)

## A first program

[clocksim](../clocksim/USAGE.md) plays the board. Yours has the same functions: what the
timer caught, what the receiver sent, and one that sets the DAC.

<!-- example: examples/gpsdo_first.cpp -->
```cpp
// A clock that follows a GPS receiver, for fourteen hours, eight of them without it. The board is
// simulated: a quartz in an oven, a DAC whose voltage pulls it, a timer that the quartz runs and
// that catches the receiver's pulse, and a serial line for the receiver's sentences.
#include <cmath>
#include <cstdio>
#include <vtr/clocksim/bench.hpp>
#include <vtr/gpsdo/clock.hpp>
#include <vtr/nmea/receiver.hpp>

using namespace vtr;
using timebase::ns, timebase::s;

int main() {
  gpsdo::clock clock({
      .quartz = gpsdo::quartz::ovenized,
      .receiver = {.jitter = ns(5)}, // its data sheet, "1PPS accuracy"
      .timer_hz = 240'000'000,
      .knob = {.lowest = 0, .highest = 65535, .pull = timebase::per_million(0.1)}, // the DAC
  });
  nmea::receiver gps({.released = {2026, 12, 24}}); // no date that it sends can be older

  clocksim::bench board({.quartz = clocksim::quartz::ocxo}, 7);
  if (!board.gps().add_outage({.from = s(4 * 3600), .lasting = s(8 * 3600)}))
    return 1;
  board.stop_after(s(14 * 3600));

  auto before = clock.status().mode;
  while (board.next_second()) {
    gps.feed(board.received(), board.now());
    clock.second({.caught = board.caught(),
                  .correction = board.correction(), // if your receiver reports one
                  .name = gps.second(board.now())},
                 [&](std::int64_t code) { return board.set_dac(code); });

    const auto& now = clock.status();
    if (now.seconds == 4 * 3600)
      std::printf("       alone for 8 hours it would be good to %.0f ns\n",
                  clock.after(s(8 * 3600)).ns());
    const auto time = clock.time_at(board.count());
    if (now.mode != before && time)
      std::printf("%2d:%02d  %-12s good to %6.1f ns, off by %6.1f ns\n", int(now.seconds / 3600),
                  int(now.seconds / 60 % 60), describe(now.mode), now.good_to.ns(),
                  std::fabs(board.off(*time).ahead().ns())); // which only a simulation knows
    before = now.mode;
  }
}
```

<!-- output: examples/gpsdo_first.out -->
```text
 0:42  closing in   good to   11.6 ns, off by    0.4 ns
 0:48  locked       good to   11.1 ns, off by    0.1 ns
       alone for 8 hours it would be good to 2551 ns
 4:00  on its own   good to    4.7 ns, off by    1.4 ns
12:00  coming back  good to  812.8 ns, off by  798.6 ns
12:21  locked       good to   15.2 ns, off by   10.9 ns
```

Call `second` once a second, also when there was no pulse. Then the clock goes on by
itself, with the ageing that it has learned. It waits for the oven first, about forty
minutes here. What the DAC does to the quartz, and which code is right, it finds out:
`.pull` is how far the data sheet says the quartz goes from the middle of the range to its
end, and half of that, or a half more, is fine, if it still reaches.

What time is it? `clock.time_at(count)` answers for any count of the timer: that of a
photon, a packet, or your own output. The answer is a
[`timebase::instant`](../timebase/USAGE.md), or nothing as long as no pulse has had a
name. [nmea](../nmea/USAGE.md) gives the name.

Link `vtr::gpsdo` and `vtr::nmea`, and `vtr::clocksim` for as long as you simulate.
[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## What `good_to` promises

`status().good_to` is how far the clock is off at most, 19 times in 20. It grows while
there is no GPS, and `clock.after(time)` says how far it will have grown. What it does not
know it assumes to be as in cheap parts, so the more you tell, the smaller it gets:

<!-- example: examples/gpsdo_events.cpp#sheet -->
```cpp
gpsdo::clock clock({
    .quartz = gpsdo::quartz::data_sheet({.at_1_s = 4e-11, .at_1000_s = 6e-12}),
    .receiver = {.jitter = ns(2.1), .lasting = ns(1)},
    .timer_hz = 240'000'000,
    .knob = {.lowest = 0, .highest = 65535, .pull = timebase::per_million(0.1)},
});
```

It is counted against the pulse. **A clock is as good as its one receiver is**: a receiver
that drifts away slowly takes the clock with it, and so does the cable of its antenna, 5 ns
for each metre. Say how long the cable is, `.cable = ns(50)` for ten metres. A receiver
that reports no `correction` lets each pulse wait for the next tick of its clock: add half
a tick to `.cable`.

In simulated days the clock kept the promise in 28 of 30 situations, among them: the first
hour, 8 hours alone, coming back from them, a receiver that jumps, a DAC that pulls half of
what it should (`tests/gpsdo_coverage_test.cpp`). These two it did not keep:

- **A quartz that is worse than its name.** `ovenized` and `tcxo` are what cheap parts of
  that name keep. One six times worse was off by 2 to 9 times `good_to` after 8 hours alone.
  With pulses the promise held. With the numbers of its data sheet, "short term stability"
  or "Allan deviation", it holds again.
- **A TCXO, and a receiver whose error lasts.** As satellites come and go, a receiver is off
  by the same nanosecond or three for minutes. A quartz in an oven is steady enough to
  notice, so the clock finds out how large that is, in some hours, and allows for it:
  `status().lasting`. A TCXO is not, and its clock takes the lasting error to be as large as
  the jitter. With 3 ns where it took 2.1, the promise held 94 times in 100. If you know
  better, tell, as above.

A jump of the receiver that is smaller than `status().blind_below` may be taken for the
truth. That is some 20 ns, for the same reason: pulses that are off by a little are normal.

## Ask more than one

A clock goes where its receiver goes, also when that goes wrong. An `ensemble_clock` beside
it asks everyone who knows something: other receivers, and clocks that nothing steers. It
weighs each by how good it is, and tells three times apart: its own, that of the clock's
steered quartz, and that of the raw receiver.

<!-- example: examples/gpsdo_three.cpp#ensemble -->
```cpp
const gpsdo::receiver mine{.jitter = ns(2.1)};
gpsdo::clock clock({.quartz = gpsdo::quartz::ovenized,
                    .receiver = mine,
                    .timer_hz = 240'000'000,
                    .knob = {.lowest = 0, .highest = 65535, .pull = timebase::per_million(0.1)}});
gpsdo::ensemble_clock<3> all(
    {.members = {mine, gpsdo::receiver{.jitter = ns(6)},
                 gpsdo::second_clock{.quartz = gpsdo::quartz::tcxo, .jitter = ns(1)}}});
```

The pulse of each is caught by the same timer. Tell the clock first, then all of them:

<!-- example: examples/gpsdo_three.cpp#second -->
```cpp
const gpsdo::clock_reading first{.caught = board.caught(),
                                 .correction = board.correction(),
                                 .name = gps.second(board.now())};
clock.second(first, [&](std::int64_t code) { return board.set_dac(code); });
all.second(clock, {first, second, third});

const auto& now = all.times();
if (board.seconds() % 3600 == 0 && now.receiver) {
  std::printf("%lld h  ", static_cast<long long>(board.seconds() / 3600));
  print("all", now.ensemble);
  print("   quartz", now.quartz);
  print("   receiver", *now.receiver);
  std::printf("\n");
}
const auto fault = all.fault();
if (fault.kind != blamed.kind)
  std::printf("%.2f h  number %d: %s\n", double(board.seconds()) / 3600, fault.member,
              describe(fault.kind));
blamed = fault;
```

<!-- output: examples/gpsdo_three.out -->
```text
how far ahead each is, and how good it is, in ns
1 h  all    0.0 (  4.0)   quartz    3.0 (  7.0)   receiver   -1.4 (  5.4)
2 h  all    0.0 (  3.3)   quartz    2.6 (  5.9)   receiver    0.3 (  3.7)
3 h  all    0.0 (  3.2)   quartz    1.5 (  4.7)   receiver    4.5 (  7.7)
4 h  all    0.0 (  3.2)   quartz   -1.6 (  4.8)   receiver   -0.4 (  3.6)
5 h  all    0.0 (  3.1)   quartz   -0.5 (  3.7)   receiver    1.7 (  4.8)
6 h  all    0.0 (  3.1)   quartz   -1.3 (  4.4)   receiver   -5.0 (  8.1)
6.02 h  number 0: one of them is off
7 h  all    0.0 (  3.7)   quartz  -41.2 ( 44.9)   receiver  -41.2 ( 44.9)
8 h  all    0.0 (  3.6)   quartz  -40.3 ( 43.9)   receiver  -40.1 ( 43.7)
9 h  all    0.0 (  3.6)   quartz  -41.0 ( 44.6)   receiver  -42.5 ( 46.1)
In truth the ensemble is off by 0.2 ns.
```

After six hours the first receiver goes wrong by 40 ns, for good. The clock follows it. The
ensemble names it and stays where it was: `all.time_at(clock, count)` is the time to use.
In simulated days it was off by a third of what the clock was, about 0.5 ns, with two more
receivers and a TCXO to ask (`tests/gpsdo_ensemble_clock_test.cpp`). It steers nothing. If
the clock should follow it, give the clock another receiver.

Who was found wrong has no say (`all.trusts(0)` is false) until it agrees with the rest
again for a minute. While nobody else is left, the ensemble grows unsure, and believes that
one again when its error is no longer more than that.

- **Two receivers on one roof** hear the same satellites and can be wrong together. Say so,
  `mine.under("roof")` and `other.under("roof")`, and by how much:
  `.together = timebase::ns(3)`. They weigh as one then. Any word will do, if it is the same.
- **Two receivers are not enough.** One that jumps is found out at once. When two drift apart
  only the quartz can say which one it is, and only if they part faster than it wanders by
  itself: for `ovenized` that is 0.05 ns each second or more, for `tcxo` no drift that we
  tried. Slower than that, `fault()` is `blame::either` and names nobody. Both are heard
  then, and `good_to` grows with what lies between them. In 576 simulated days no wrong one
  was named, and `good_to` held 98 times in 100 or more. Ask three, better four.
- **`good_to`** is what it is for `clock`, against the time that the receivers share. It
  held 97 times in 100 or more in ten situations, among them 4 hours without any
  receiver. Someone who sends false signals to all of them fools it as well.

## Ask four receivers, and let one lie

This is the picture above, made with the filter below `ensemble_clock`. Take it when you
have phases instead of counts, or members that `ensemble_clock` does not know: two outputs of
one clock, or an output of your own that you read back. It takes bare numbers, in seconds and
seconds squared. All four are read against the same quartz:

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

## The same clock from its parts

`clock` is made of parts that you can have without it: when the quartz takes a frequency
instead of a voltage, or when you know its noise better than any data sheet. `pps_phase`
makes a time out of the timer's count, `discipline` says how to change the frequency, and
[servo](../servo/USAGE.md) knows what the DAC does. You tell the loop what you really did,
with `applied`:

<!-- example: examples/gpsdo_dac.cpp#dac -->
```cpp
gpsdo::discipline_config about;
about.ocxo = {.q1 = 1e-24, .q2 = 1e-29, .q3 = 1e-38}; // how the quartz wanders, squared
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

Two more things that `gpsdo::clock` sees to and that are yours here. An error of the
receiver that lasts for minutes looks like a fault: with 1 ns of it the loop refused GPS 66
to 82 times a day. Add three times that error to `bias_allowance` and its square to
`measurement_variance`, and it never did in nine days (`examples/gpsdo_days.cpp`). And a
clock that starts more than 1 us off would take long to be steered right, so once, before
the first lock, `now.phase_step` asks you to move your output instead. Go on measuring as
before: the time at your output is that of the quartz plus `loop.output_offset()`.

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

**The receiver fails.** `status().event` is what happened in the last second, and
`describe` says it in words. This breaks a receiver in four ways:

<!-- example: examples/gpsdo_events.cpp#break -->
```cpp
const auto hour = [](int n) { return s(n * 3600); };
auto& gps = board.gps();
if (!gps.add_outage({.from = hour(2), .lasting = s(600)}))
  return 1;
if (!gps.add_jump({.from = hour(3), .later_by = timebase::us(1)}))
  return 1;
gps.miscount({.from = hour(5), .lasting = s(30), .by = 1});
gps.leap_second_at(hour(6));
board.stop_after(hour(7));

auto last = gpsdo::event::none;
while (board.next_second()) {
  from_gps.feed(board.received(), board.now());
  clock.second({.caught = board.caught(),
                .correction = board.correction(),
                .name = from_gps.second(board.now())},
               [&](std::int64_t code) { return board.set_dac(code); });

  const auto& now = clock.status();
  if (now.event != last && now.event != gpsdo::event::none)
    std::printf("%.2f h  %s\n", double(now.seconds) / 3600, describe(now.event));
  last = now.event;
}
```

<!-- output: examples/gpsdo_events.out -->
```text
2.00 h  no pulses: the clock goes on by itself
2.17 h  the pulses are back
3.00 h  a pulse was far from where it should be: it is left out
3.00 h  the pulses have moved: they are left out until they are steady
3.02 h  the pulses stay where they moved to: the clock goes there, slowly
5.00 h  the receiver counts its seconds differently: the old count is kept for now
5.01 h  the receiver counts its seconds as before
6.00 h  the receiver counts its seconds differently: the old count is kept for now
6.02 h  the receiver keeps to its other count of the seconds: the clock takes it
```

It refuses the new time for a minute. If the receiver stays with it, the clock goes there
without a step, because it might as well be the old time that was wrong. It moves by at
most 5 ns each second: a jump of some microseconds takes less than an hour, one of 100
takes more than five. Meanwhile `good_to` contains the way that is left, and `status().off`
is that way alone. If you would rather stop than follow, stop at `gpsdo::event::followed`.

At hour 6 a leap second comes that the program has never heard of, and that looks like a
receiver that miscounts and stays with it. Give `nmea::receiver` a table that has it.

**The DAC cannot do it.** `status().knob_used` goes to 1 as the code goes to an end of the
range, and there the event is `dac_at_its_end`. The quartz is too far off for its DAC, or
has aged for too long.

**It gets warm.** Give `second` the temperature of the quartz, `.celsius`, if you have it:
while that changes, a clock without pulses promises less.

**A receiver drifts away**, too slowly for any single pulse to look wrong. One receiver
takes the clock with it, as far as this in an hour and a half:

<!-- output: examples/gpsdo_trouble.out -->
```text
the worst of nine tries, in ns
lie grows by  one receiver     two   three   four
1.000 ns/s         5399.1     0.3     0.3    0.3
0.100 ns/s          540.0     0.4     0.3    0.3
0.010 ns/s           54.3     0.6     0.4    0.4
0.001 ns/s            5.7     5.6     0.7    0.5
```

With two, only the quartz can say which one moves, and it can say so only of a lie that is
faster than its own wandering. At 0.001 ns each second it could not: in 58 of 60 simulated
days the answer ended more than 20 ns off. With a quartz ten times as restless as this
one, a lie of 0.01 went through in 17 of 60 days, by up to 640 ns. So two are not enough
for a clock that must be right. With four and the restless quartz, in 30 days with either
lie, the answer stayed within 1 ns.

A `clock` or a `clock_ensemble` whose configuration contradicts itself stops the program; ask
`gpsdo::clock_ensemble<4>::valid(about)` first if the numbers come from a file.
What you left out is not noticed: without `about.local` it takes the quartz to be perfect,
and `discipline` without `measurement_variance` the pulses.

**You correct the cable's delay while it runs.** To a `clock_ensemble` or a `discipline`
that looks as if the receiver had jumped. Tell `pps_phase` with `set_delay`, and the other
two with `zero_moved` by how much the phases change: a delay that is longer by 10 ns makes
them smaller by 10 ns. Then nobody is blamed, and `discipline` steers the way that is left.

## Testing your program

Put `clocksim` where the hardware goes, as all the programs here do, and break something.
How often `good_to` is true for your quartz and your receiver you can count there. The
number of receivers that you need is a question you can answer the same way. The table
above comes from this:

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

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

So far it has met only simulated quartzes and receivers, never a real one: count on its
promises when you have seen them hold on your board. The firmware of the GPSDO HAT is built
on the classes below `clock` and `ensemble_clock`, which take bare numbers. A receiver that
says that it has moved its time is found out from its pulses only, after some were refused.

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
