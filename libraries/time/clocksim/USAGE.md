# clocksim: a week of bad clocks, simulated in a moment

Your program keeps a clock right. Does it still do so when the crystal is a poor one, when
the antenna falls off the roof on Sunday, when the receiver comes back and is 100 ns
wrong? To find out on a real clock takes a week, and then you do not know how wrong the
clock was, because nothing better was there to compare it with.

Here the clocks are made up, and so you know. Twelve hours of an oscillator and a GPS
receiver run in a fraction of a second. The same seed gives the same week again, for as
long as it takes to find the mistake. It is a library for tests: nothing in a product
needs it.

![Twelve hours of a clock kept right by GPS; the antenna is gone from hour 4 to 7, the clock drifts by two microseconds and is brought back](examples/clocksim_outage.svg)

## A first program

How far off is a clock after a week, if nobody sets it? And how often is GPS away in a year
of a bad antenna?

<!-- example: examples/clocksim_first.cpp -->
```cpp
// Lets three clocks run for a week, and says how far off each is. Then a year of a GPS
// receiver whose antenna is gone for an hour each month.
#include <cstdint>
#include <cstdio>
#include <vtr/clocksim/clocksim.hpp>

using namespace vtr;

int main() {
  std::puts("                 after an hour     a day           a week");
  std::uint64_t seed = 3; // another seed is another one out of the same box
  using clocksim::quartz;
  for (const auto& kind : {quartz::watch_crystal, quartz::tcxo, quartz::ocxo}) {
    clocksim::oscillator clock(kind, seed++);
    std::printf("%-14s", kind.name);
    for (const int hours : {1, 23, 6 * 24}) {
      clock.run(timebase::s(hours * 3600));
      std::printf("%+13.6f s", clock.offset().ahead().seconds());
    }
    std::puts("");
  }

  clocksim::gnss_receiver gps({}, seed);
  const auto day = timebase::s(86'400);
  if (!gps.add_outage({.from = day * 10, .lasting = timebase::s(3600), .every = day * 30}))
    return 1; // it holds eight different ones
  int missing = 0;
  for (int second = 0; second < 365 * 86'400; ++second)
    missing += gps.pps(second).valid ? 0 : 1;
  std::printf("%d hours without a pulse in a year\n", missing / 3600);
}
```

<!-- output: examples/clocksim_first.out -->
```text
                 after an hour     a day           a week
watch crystal     +0.024279 s    +0.579833 s    +4.051516 s
TCXO              -0.001535 s    -0.036812 s    -0.252438 s
OCXO              +0.000130 s    +0.001622 s    +0.011869 s
12 hours without a pulse in a year
```

`offset()` is what no real clock tells: its error against true time. `ahead()` and
`behind()` read it, so the direction is always said. It cannot be set: remember it when
your program sets its clock, and subtract it from then on.

Another seed is another one out of the same box, which runs at a rate of its own. There is
a `plain_crystal` too, the one beside a processor. Their numbers are those that data sheets
print, and [quartz.hpp](include/vtr/clocksim/quartz.hpp) says for each where it is from.
What no data sheet gives, such as how a watch crystal's rate wanders, is of the right size
and no more than that. For the part on your own board, copy a kind and change what you
know: `auto mine = clocksim::quartz::ocxo; mine.at_1_s = 1e-12;`.

`run` is for a long time in which nothing changes. `step` is for a loop: it takes a time of
any length and what happens during it. Link `vtr::clocksim` into your tests.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Take the antenna away for three hours

This is the picture above. The program under test is the loop in the middle; put your own
there. It sees only what the hardware would show, the time between the receiver's pulse
and the clock's:

<!-- example: examples/clocksim_outage.cpp#outage -->
```cpp
const clocksim::quartz kind{.runs = fast(timebase::per_billion(20)),
                            .at_1_s = 1e-10,
                            .wanders = timebase::per_billion(3)};
clocksim::oscillator clock(kind, 1);
clocksim::gnss_receiver gps({}, 2); // the defaults are those of a good timing receiver
// The antenna is gone from 4 o'clock to 7.
if (!gps.add_outage({.from = timebase::s(4 * 3600), .lasting = timebase::s(3 * 3600)}))
  return 1; // it has eight already

// The program under test: a loop with a time constant of ten minutes.
servo::clock_steering loop(
    {.time_constant = timebase::s(600), .at_most = timebase::per_million(1)});

for (std::int64_t second = 0; second < 12 * 3600; ++second) {
  if (const auto pulse = gps.pps(second); pulse.valid) // what the hardware would measure
    loop.update(clock.offset() + ahead(timebase::s(pulse.error)), timebase::s(1));
  clock.step(timebase::s(1), {.steered = loop.steered()});
  draw(second, clock.phase()); // the truth, which no hardware shows
}
```

The receiver is not perfect either. Its pulses come out on the ticks of a clock of its
own, up to 8 ns late, in a slow pattern that an average does not always remove. It also
reports a correction for that, as real timing receivers do: `pulse.error + pulse.qerr` is
the pulse without the ticks. `add_jump` makes all pulses from some second on come later,
`.lasting` gives the receiver an error that stays for minutes, as satellites near the
horizon do, and `jump_frequency` gives the oscillator a sudden fault.

`.steered` is what your program does to the clock's rate. The other two things that a step
can be told are the temperature, `.celsius`, and the setting of a DAC, `.code`, for an
oscillator that has a use for them.

If your program reads a timer rather than a time, `capture_count` gives the count that a
timer on this oscillator would show, with its bits cut off.

## A whole board

A program for a board does not see offsets. It sees a timer's count, a DAC, and bytes on a
serial port. `bench` has those, and the ways in which receivers fail:

<!-- example: examples/clocksim_board.cpp#board -->
```cpp
clocksim::bench board({.quartz = clocksim::quartz::ocxo}, 3);
if (!board.gps().add_outage({.from = timebase::s(600), .lasting = timebase::s(1800)}))
  return 1;
board.gps().miscount({.from = timebase::s(3000), .lasting = timebase::s(400), .by = 2});
board.stop_after(timebase::s(3600));

nmea::receiver gps({.released = {2026, 12, 1}}); // the program under test
while (board.next_second()) {
  gps.feed(board.received(), board.now());
  const auto time = gps.time(board.now());
  if (time && board.seconds() % 300 == 60)
    std::printf("minute %2d: %4.0f ms off, good to %4.0f ms%s\n", int(board.seconds() / 60),
                (time->tai - board.truth()).seconds_double() * 1e3, time->good_to.ms(),
                board.caught() ? "" : ", no pulse");
}
```

<!-- output: examples/clocksim_board.out -->
```text
minute  1: -400 ms off, good to 4000 ms
minute  6: -400 ms off, good to 4000 ms
minute 11: -399 ms off, good to 4006 ms, no pulse
minute 16: -393 ms off, good to 4036 ms, no pulse
minute 21: -387 ms off, good to 4066 ms, no pulse
minute 26: -381 ms off, good to 4096 ms, no pulse
minute 31: -375 ms off, good to 4126 ms, no pulse
minute 36: -369 ms off, good to 4156 ms, no pulse
minute 41: -400 ms off, good to 4000 ms
minute 46: -400 ms off, good to 4000 ms
minute 51: 1600 ms off, good to 4000 ms
minute 56: 1600 ms off, good to 1000 ms
```

For half an hour the receiver does not see the sky, and the time goes on by the board's own
clock, a little less sure each minute. Then the receiver counts two seconds too many for
several minutes. In minute 51 the program still doubts the leap seconds, and what it says is
true. In minute 56 it is not: 1.6 s off, and good to 1 s, it says. That is a fault worth
knowing, and no fault of the program: with one receiver there is nobody else to ask.

`bench` also has `caught()`, the timer at the pulse, `set_dac()`, which pulls the quartz,
and `off()`, how wrong a clock is that your program made of the two. The
[guide of gpsdo](../gpsdo/USAGE.md) builds one. A setting of the DAC counts from the pulse
on, as if your program had answered at once.

## When it goes wrong

Nothing here reports an error. Two things are worth knowing:

<!-- example: examples/clocksim_hundred.cpp#fooled -->
```cpp
std::printf("the same seed twice: %s\n",
            after_loss(1) == after_loss(1) ? "the same" : "different");

clocksim::gnss_receiver gps({}, 1);
for (int hour = 0; hour < 10; ++hour) // ten outages of a minute
  if (!gps.add_outage({.from = timebase::s(hour * 3600), .lasting = timebase::s(60)}))
    std::printf("the outage of hour %d was refused\n", hour);
```

<!-- output: examples/clocksim_hundred.out -->
```text
three hours alone: half are within 3.5 us, 90 of 100 within 7.2 us, the worst is 13.3 us off
the same seed twice: the same
the outage of hour 8 was refused
the outage of hour 9 was refused
```

- **Refused**: a receiver keeps eight outages and eight jumps. One that comes again and
  again counts once: give it an `.every`. The compiler warns if you do not look at the
  answer: a test whose outage never came passes for nothing.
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
// How far off a clock is, in microseconds, after four hours with GPS and three without.
double after_loss(std::uint64_t seed) {
  clocksim::oscillator clock(clocksim::quartz::tcxo, seed);
  clocksim::gnss_receiver gps({}, seed + 1000);
  if (!gps.add_outage({.from = timebase::s(4 * 3600), .lasting = timebase::s(3 * 3600)}))
    std::abort(); // no outage, no test
  servo::clock_steering loop(
      {.time_constant = timebase::s(600), .at_most = timebase::per_million(5)});
  for (std::int64_t second = 0; second < 7 * 3600; ++second) {
    if (const auto pulse = gps.pps(second); pulse.valid)
      loop.update(clock.offset() + ahead(timebase::s(pulse.error)), timebase::s(1));
    clock.step(timebase::s(1), {.steered = loop.steered()});
  }
  return clock.offset().size().us();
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
            off[49], off[89], off[99]);
```

Mostly luck: half of them are more than 3 us off, and the worst more than 13. The hundred
take a few seconds without optimization. For a test that has to pass each time, keep the
seeds fixed and set the limit from such a list, not from one run.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

This project's network time client, its GPS-disciplined oscillator and the libraries
beside them are tested against it. How the oscillator's jitter grows with time is compared
with the formula. No model was compared with a real oscillator yet. `hat.hpp` is the
simulation of one board, the GPSDO HAT, with the clock that a Raspberry Pi gives it, and of
no use without that board.

- Held by the release check: `tests/hat_loop_test.cpp`.
- Held by the release check: `tests/hat_test.cpp`.
