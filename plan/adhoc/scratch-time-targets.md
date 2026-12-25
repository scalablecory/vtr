# The target programs of 12m batch 8, time (decision 0249)

A scratch document. Each program becomes an example of its component when its part is
built, with its output checked by a test, and this file goes in the commit that lands the
last of them. None of it compiles today. The outputs are what the program should look
like; their numbers are made up until it runs.

Sections 1, 2, 3, 6, 7, 9 and 10 are examples now, in the shape that their guides show.
Sections 4 (`robust`), 5 (`stability`) and 8 (`estimation`, `oscillator`) are open.

The order is the record's: the board first, then what it is made of, then the rest.

## 1. A clock on a board, and the same clock on a desk

`gpsdo`: gpsdo_target.hpp. Nothing here names a chip, a noise parameter or a square.

```cpp
// A clock that follows a GPS receiver: a quartz with an oven, a voltage that pulls it, and
// a timer that catches the receiver's pulse. gpsdo_target.cpp runs this on a simulated
// board; yours has the same seven functions.
#pragma once

#include <vtr/gpsdo/clock.hpp>
#include <vtr/nmea/receiver.hpp>

namespace station {
using namespace vtr;

// guide: keep
void keep_time(auto& board, auto show) {
  gpsdo::clock clock({
      .quartz = gpsdo::quartz::ovenized,
      .receiver = {.jitter = timebase::ns(5)}, // its data sheet, "1PPS accuracy"
      .timer_hz = 240'000'000,
      .knob = {.lowest = 0, .highest = 65535, .pull = timebase::per_million(0.1)},
  });
  nmea::receiver gps({.released = {2026, 12, 24}}); // no date it sends can be older

  while (board.next_second()) {
    gps.feed(board.received(), board.now());
    clock.second({.caught = board.caught(), .name = gps.second()},
                 [&](std::int64_t code) { return board.set_dac(code); });
    show(clock.status());
  }
}
// guide: end

} // namespace station
```

gpsdo_target.cpp, on a desk:

```cpp
// Fourteen hours of a clock that follows GPS, eight of them without it, in a second.
#include <cstdio>
#include <vtr/clocksim/bench.hpp>

#include "gpsdo_target.hpp"

using namespace vtr;

int main() {
  clocksim::bench board({.quartz = clocksim::ocxo, .timer_hz = 240'000'000}, 7);
  board.gps().add_outage({.from = timebase::s(4 * 3600), .lasting = timebase::s(8 * 3600)});
  board.stop_after(timebase::s(14 * 3600));

  auto before = gpsdo::mode::warmup;
  station::keep_time(board, [&](const gpsdo::clock_status& now) {
    if (now.mode == before)
      return;
    before = now.mode;
    std::printf("%2lld:%02lld  %-14s good to %6.1f ns, and is off by %6.1f ns\n",
                now.seconds / 3600, now.seconds / 60 % 60, describe(now.mode),
                now.good_to.ns(), board.truth().size().ns());
  });
}
```

```text
 0:10  closing in     good to  120.0 ns, and is off by    0.2 ns
 0:18  locked         good to    6.0 ns, and is off by    0.5 ns
 4:00  on its own     good to    2.0 ns, and is off by    0.1 ns
12:00  coming back    good to   51.0 ns, and is off by    6.6 ns
12:05  locked         good to    6.0 ns, and is off by    2.6 ns
```

gpsdo_trouble_target.cpp, what the clock says when the receiver is wrong:

```cpp
// Breaks the receiver in every way that this library knows, and prints what the clock says.
int main() {
  clocksim::bench board({.quartz = clocksim::ocxo, .timer_hz = 240'000'000}, 7);
  auto& gps = board.gps();
  const auto hour = [](int n) { return timebase::s(n * 3600); };
  gps.add_outage({.from = hour(2), .lasting = timebase::s(600)});
  gps.add_jump({.from = hour(3), .later_by = timebase::us(1)});
  gps.miscount({.from = hour(5), .lasting = timebase::s(30), .by = 1});
  gps.announce_leap_second_at(hour(6));
  board.stop_after(hour(7));

  station::keep_time(board, [&, last = gpsdo::event::none](const auto& now) mutable {
    if (now.event != last && now.event != gpsdo::event::none)
      std::printf("%5.2f h  %s\n", double(now.seconds) / 3600, describe(now.event));
    last = now.event;
  });
}
```

```text
 2.00 h  no pulse: the clock goes on by itself
 2.17 h  the pulses are back, where they were
 3.00 h  the receiver's pulse has jumped: it is left out until it is steady
 3.02 h  the receiver stays where it jumped to: the clock goes there, slowly
 5.00 h  the receiver gives its pulses another number: the old one is kept for now
 5.01 h  the receiver counts as before
```

(The leap second at hour 6 prints nothing: the clock counts in TAI.)

gpsdo_three_target.cpp, the three times apart: the ensemble's, the steered quartz's and the
raw receiver's.

```cpp
gpsdo::clock clock({...}); // as above, with the first receiver
gpsdo::ensemble<3> all({
    .quartz = gpsdo::quartz::ovenized, // the one that `clock` steers, and all are read against
    .members = {gpsdo::receiver{.jitter = ns(5), .sky = "roof"},
                gpsdo::receiver{.jitter = ns(20), .sky = "roof"}, // the same satellites
                gpsdo::second_clock{.quartz = gpsdo::quartz::tcxo, .jitter = ns(1)}},
    .together = ns(3), // what satellites do to both receivers on the roof
});
while (board.next_second()) {
  gps.feed(board.received(), board.now());
  clock.second({.caught = board.caught(), .name = gps.second()}, set_dac);
  all.second(clock, {board.second_receiver(), board.tcxo()});

  const auto now = all.times();
  std::printf("quartz %s, receiver %s\n", text(now.quartz), text(now.receiver));
  if (const auto fault = all.blame())
    std::printf("number %d: %s\n", fault.member, describe(fault.why));
}
```

```text
quartz 0.4 ns ahead, give or take 1.2, receiver 3.1 ns behind, give or take 10.0
```

## 2. Where am I, and what time is it

`nmea`: nmea_target.cpp.

```cpp
// Prints where you are, how fast you go and what time it is, from a GPS receiver on a
// serial port: nmea_target < /dev/ttyUSB0
#include <chrono>
#include <cstdio>
#include <vtr/nmea/receiver.hpp>
#include <vtr/timebase/text.hpp>

using namespace vtr;

time::instant now() { return {std::chrono::steady_clock::now().time_since_epoch().count()}; }

int main() {
  nmea::receiver gps({.released = {2026, 12, 24}}); // no date that it sends can be older
  for (int c; (c = std::getchar()) != EOF;) {
    if (!gps.feed(char(c), now()))
      continue; // in the middle of a sentence
    if (const auto at = gps.position(now()))
      std::printf("%.6f, %.6f, give or take %.0f m, at %.1f km/h\n", at->latitude, at->longitude,
                  at->within_metres, at->kmh);
    else
      std::puts(describe(at.error()));
    if (const auto time = gps.time(now()))
      std::printf("%s UTC, good to %.3f s\n", timebase::format(time->utc).c_str(),
                  time->good_to.seconds());
  }
}
```

```text
nothing has come from the receiver yet
the receiver has no fix: does its antenna see the sky?
50.941357, 6.958307, give or take 6 m, at 0.0 km/h
2026-12-24 18:03:11 UTC, good to 1.000 s
```

nmea_pulse_target.cpp, the same receiver with its pulse on a pin:

```cpp
// guide: pulse
board.on_pulse([&](time::instant at) { gps.pulse(at, {.caught_within = timebase::us(5)}); });
// guide: end
```

nmea_sentence_target.cpp, for a program that wants one kind of sentence:

```cpp
framer.feed_all(bytes, [](const nmea::sentence& s) {
  if (const auto fix = nmea::decode<nmea::gga>(s); fix && fix->latitude && fix->longitude)
    std::printf("%.6f, %.6f\n", nmea::degrees(*fix->latitude), nmea::degrees(*fix->longitude));
});
```

## 3. A moment as text

`timebase`: timebase_target.cpp.

```cpp
// What time it is on GPS's own count, and on a timer of 48 MHz that was read at that moment.
#include <cstdio>
#include <vtr/timebase/clock_map.hpp>
#include <vtr/timebase/text.hpp>
#include <vtr/timebase/timescale.hpp>

using namespace vtr;

int main() {
  const auto leaps = timebase::leap_table::builtin();
  const auto moment = timebase::from_gnss(timebase::gps, {2450, 389'000, 0});

  const auto utc = leaps.to_utc(moment);
  if (!utc) {
    std::puts(describe(utc.error()));
    return 1;
  }
  std::puts(timebase::format(*utc).c_str());
  std::puts(timebase::format(*utc, {.digits = 3, .minutes_east = 60}).c_str());
  std::printf("it is %02u:%02u\n", timebase::civil(*utc).hour, timebase::civil(*utc).minute);

  const timebase::counter_map timer(0, moment, timebase::period_from_hz(48'000'000));
  std::puts(timebase::format(*leaps.to_utc(timer.apply(1'000'001)), {.digits = 9}).c_str());
}
```

```text
2026-12-24 12:03:02
2026-12-24 13:03:02.000+01:00
it is 12:03
2026-12-24 12:03:02.020833354
```

## 4. Throw out what cannot be, and find what creeps

`robust`: robust_target.cpp.

```cpp
// Throws out the readings of a thermometer that cannot be, a reading each minute, in degrees.
#include <cstdio>
#include <vtr/robust/outliers.hpp>

namespace robust = vtr::robust;

int main() {
  robust::outliers<31> odd({.sigmas = 10, .step = 0.01}); // what it shows changes in 0.01 C
  double sum = 0;
  int good = 0;
  for (double celsius; std::scanf("%lf", &celsius) == 1;) {
    if (odd.add(celsius)) {
      std::printf("%.2f C thrown out\n", celsius);
      continue;
    }
    sum += celsius;
    ++good;
  }
  std::printf("average: %.2f C; %d readings were no number\n", sum / good, int(odd.not_numbers()));
}
```

robust_creep_target.cpp:

```cpp
robust::creep watch({.usual = 140, .spread = 12}); // watts
for (double watts; std::scanf("%lf", &watts) == 1;)
  if (const auto found = watch.add(watts))
    std::printf("%+.0f W since %d readings ago\n", found->by, int(found->readings_ago));
```

## 5. How good is this clock

`stability`: stability_target.cpp.

```cpp
// Says how steady a clock is, from a day of how far it was ahead, in nanoseconds, a line each
// second, "-" where a second is missing.
#include <cstdio>
#include <cstdlib>
#include <vtr/robust/outliers.hpp>
#include <vtr/stability/steadiness.hpp>

using namespace vtr;

int main() {
  static stability::steadiness<10'000> clock({.sample_every = timebase::s(1)});
  static robust::outliers<31> odd({.sigmas = 20, .step = 1});
  for (char line[64]; std::scanf("%63s", line) == 1;) {
    char* end;
    const double ns = std::strtod(line, &end);
    if (end == line || odd.add(ns))
      clock.skip(); // missing, or it cannot be
    else
      clock.add(timebase::ahead(timebase::ns(ns)));
  }
  std::printf("%d of %d seconds missing\nover        rate changes by, and 19 times in 20 from, to\n",
              int(clock.skipped()), int(clock.count()));
  for (const auto& over : clock.table()) // 1, 10, 100, ... seconds, as far as it has them
    std::printf("%5.0f s     %.1e   %.1e   %.1e\n", over.span.seconds(), over.deviation, over.low,
                over.high);
}
```

stability_alone_target.cpp:

```cpp
// guide: alone
// Up to 14,400 seconds alone, after 3600 in which it learns the rate.
static stability::left_alone<14'400, 3600> clock({.sample_every = timebase::s(1)});
// ... clock.add(...) and clock.skip() for each second of a good day ...
for (const auto& after : clock.table({timebase::s(60), timebase::s(3600), timebase::s(14'400)}))
  std::printf("%5.0f min alone: typically %.2f us off, at worst %.2f\n", after.span.seconds() / 60,
              after.typical.us(), after.worst.us());
// guide: end
```

## 6. Bring a clock right, gently

`servo`: servo_target.cpp.

```cpp
// Brings a clock right without a jump, and says so when it cannot be done.
#include <cstdio>
#include <vtr/clocksim/clocksim.hpp>
#include <vtr/servo/clock_steering.hpp>

using namespace vtr;

int main() {
  clocksim::oscillator clock({.runs = timebase::slow(timebase::per_million(20))}, 1);
  servo::clock_steering steer({.time_constant = timebase::s(30),
                               .at_most = timebase::per_million(500)});
  const auto set_wrong_by = timebase::behind(timebase::ms(40));

  for (int second = 0; second <= 300; ++second) {
    const auto off = clock.offset() + set_wrong_by;
    const auto rate = steer.update(off, timebase::s(1));
    if (second % 60 == 0)
      std::printf("%4d   %7.3f ms behind   runs %6.1f ppm fast\n", second, off.behind().ms(),
                  rate.fast().per_million());
    if (steer.at_limit_for() == timebase::s(60))
      std::puts("it has pulled as hard as it may for a minute");
    clock.step(timebase::s(1), {.steered = rate});
  }
  std::printf("%d measurements were no number\n", int(steer.refused()));
}
```

servo_valve_target.cpp, for something that is not a clock:

```cpp
// guide: valve
servo::controller valve({.time_constant = timebase::s(30),
                         .effect = 0.2, // open by 1, it lets in 0.2 litres a second
                         .least = 0, .most = 1});
const double open = valve.update({.wanted = 50, .is = litres}, timebase::s(1));
// guide: end
```

servo_knob_target.cpp and servo_between_target.cpp:

```cpp
servo::knob knob({.lowest = 0, .highest = 65535, .pull = timebase::per_million(1),
                  .noise = timebase::per_million(0.01)});
for (const int code : {8000, 20'000, 32'000, 44'000, 56'000})
  knob.learn(code, measured(code)); // as often as you like, also at one code for a month
board.set_dac(knob.code_for(timebase::fast(timebase::per_million(0.5))));

servo::between_steps led(0, 255);
for (;;)
  pwm.write(led.next(3.1)); // mostly 3, one in ten a 4
```

## 7. A clock over a network

`estimation`: estimation_target.cpp.

```cpp
// How far off a computer's clock is, from readings over a network that are off by 5 ms
// themselves. At minute 100 somebody sets the clock a second ahead.
#include <cstdio>
#include <vtr/clocksim/clocksim.hpp>
#include <vtr/estimation/clock_filter.hpp>

using namespace vtr;

int main() {
  estimation::clock_filter clock({.kind = estimation::plain_crystal,
                                  .offset_within = timebase::ms(1000),
                                  .rate_within = timebase::per_million(100)});
  clocksim::oscillator real(clocksim::plain_crystal, 1);
  clocksim::normal_source noise(2);
  for (int minute = 0; minute <= 180; ++minute) {
    const auto set = timebase::ahead(timebase::ms(minute < 100 ? 0 : 1000));
    const auto seen = real.offset() + set + timebase::ahead(timebase::ms(5 * noise.normal()));
    const auto became = clock.add(seen, {.give_or_take = timebase::ms(5)});
    if (became == estimation::reading::started_again)
      std::printf("minute %d: the clock was set\n", minute);
    if (minute % 30 == 0)
      std::printf("minute %3d: %7.1f ms ahead, within %.1f\n", minute, clock.now().ahead().ms(),
                  clock.within().ms());
    clock.pass(timebase::s(60));
    real.step(timebase::s(60));
  }
}
```

## 8. Know your crystal

`oscillator`: oscillator_target.cpp.

```cpp
// Learns how a clock's rate follows the temperature. Reads a line for each comparison with a
// better clock: seconds since the start, how far ahead the clock was (s), the temperature.
#include <cstdio>
#include <vtr/oscillator/crystal.hpp>

using namespace vtr;

int main() {
  oscillator::crystal clock({.kind = oscillator::watch_crystal,
                             .compared_to = timebase::ms(1)}); // how well you compare
  double now, off, celsius;
  while (std::scanf("%lf %lf %lf", &now, &off, &celsius) == 3)
    clock.compare({.at = timebase::s(now), .offset = timebase::ahead(timebase::s(off)),
                   .celsius = celsius});
  std::puts("at       gains in a day");
  for (const int degrees : {0, 5, 10, 15, 20, 25}) {
    const auto day = clock.predict(timebase::s(now), degrees);
    std::printf("%2d C     %+.2f s, give or take %.2f%s\n", degrees,
                day.rate.gained_in(timebase::s(86'400)).ahead().seconds(),
                day.within.gained_in(timebase::s(86'400)).seconds(),
                day.seen ? "" : "  (it was never that cold or warm)");
  }
}
```

oscillator_choose_target.cpp:

```cpp
// guide: choose
static oscillator::steadiest<2> best({.over = timebase::s(16)});
for (;;) {
  // `first` and `second`: how far each was ahead at this pulse, or nothing without one.
  const auto use = best.add({first, second});
  std::puts(!use ? "cannot tell" : *use == 0 ? "the first" : "the second");
}
// guide: end
```

## 9. A year of bad clocks

`clocksim`: clocksim_target.cpp.

```cpp
// Three oscillators for a week, and a receiver that is gone for an hour each month of a year.
#include <cstdio>
#include <vtr/clocksim/clocksim.hpp>

using namespace vtr;

int main() {
  std::puts("                 after an hour     a day           a week");
  std::uint64_t seed = 1; // another seed is another oscillator out of the same box
  for (const auto& kind : {clocksim::watch_crystal, clocksim::tcxo, clocksim::ocxo}) {
    clocksim::oscillator clock(kind, seed++);
    std::printf("%-14s", kind.name);
    for (const int minutes : {60, 23 * 60, 6 * 24 * 60}) {
      clock.run(timebase::s(minutes * 60));
      std::printf("%+13.6f s", clock.offset().ahead().seconds());
    }
    std::puts("");
  }

  const auto day = timebase::s(86'400);
  clocksim::gnss_receiver gps({}, seed);
  if (!gps.add_outage({.from = day * 10, .lasting = timebase::s(3600), .every = day * 30}))
    return 1; // it holds eight different ones
  int missing = 0;
  for (std::int64_t second = 0; second < 365 * 86'400; ++second)
    missing += gps.pps(second).valid ? 0 : 1;
  std::printf("%d seconds without a pulse in a year\n", missing); // 12 hours
}
```

## 10. What the HAT says

`hatproto`: hatproto_target.cpp, and on a Pi `hatproto_watch`, which is the same reading a
file.

```cpp
// Reads what the GPSDO HAT sent over SPI, and says how good its clock is this second.
while (const auto frame = decoder.next(bytes)) {
  const auto second = frame->as<hatproto::epoch>();
  if (!second)
    continue; // another kind of record, or one that makes no sense: second.error() says which
  std::printf("%s TAI: %s, good to %.0f ns; %s from GPS\n",
              timebase::format_tai(second->time()).c_str(), describe(second->mode),
              second->time_uncertainty.ns(),
              second->edges & hatproto::edge::gnss ? "a pulse" : "no pulse");
}
```

hatproto_watch.cpp, with only the serial line connected (`hatproto_watch < /dev/ttyAMA0`):

```cpp
for (int c; (c = std::getchar()) != EOF;) {
  const auto heard = hat.feed(char(c)); // hatproto::text_reader
  if (const auto* second = heard.as<hatproto::second_line>())
    std::printf("%s UTC, %s, good to %.3f ns\n", timebase::format(second->utc).c_str(),
                describe(second->mode), second->uncertainty.ns());
  else if (const auto* state = heard.as<hatproto::status_line>())
    std::printf("%d satellites, %.1f C%s\n", state->satellites, state->celsius,
                state->alarms.antenna ? ", the antenna is not connected" : "");
}
```

hatproto_say.cpp: `hatproto_say BAUD 230400 > /dev/ttyAMA0` writes the line with its
checksum, and refuses a word that a line cannot hold.
