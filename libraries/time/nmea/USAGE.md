# nmea: what a GPS receiver says, made into positions and time

A GPS module costs a few dollars and knows where it is and what time it is, to a fraction
of a microsecond. What it gives you is this, forever, down a serial wire:
`$GNGGA,110005.000,5128.6671,N,00000.0250,E,1,07,...`. Your program starts in the middle
of a line, the wire drops a byte now and then, half the fields are empty until the
receiver finds its satellites, and `5128.6671` is not 5128 of anything. This library
turns that into sentences you can trust and values you can use, on a PC or on a
microcontroller without an operating system.

## A first program

Where am I? Plug the module in, and send its serial port to this program's input. On
Linux: `stty -F /dev/ttyUSB0 9600 raw -echo`, then `./nmea_where < /dev/ttyUSB0`.

<!-- example: examples/nmea_where.cpp -->
```cpp
// Prints where you are, from what a GPS receiver sends to standard input.
#include <chrono>
#include <cstdio>
#include <vtr/nmea/receiver.hpp>

using namespace vtr;

time::instant now() { return {std::chrono::steady_clock::now().time_since_epoch().count()}; }

int main() {
  nmea::receiver gps({.released = {2026, 1, 1}}); // no date that it sends can be older
  bool heard = false;
  char line[128];
  while (std::fgets(line, sizeof line, stdin)) {
    if (!gps.feed(line, now()))
      continue; // nothing new yet
    heard = true;
    if (const auto at = gps.position(now()))
      std::printf("%.6f, %.6f, give or take %.0f m\n", at->latitude, at->longitude,
                  at->within_metres);
    else
      std::puts(describe(at.error()));
  }
  if (!heard) // not a receiver, or at another speed
    return std::puts(describe(gps.position(now()).error())), 1;
  if (std::fflush(stdout) != 0) // into a file, on a full disk
    return std::perror("the positions"), 1;
}
```

Somebody walks west through the park at Greenwich, across the line where east becomes
west:

<!-- output: examples/nmea_where.out -->
```text
the receiver has no fix: does its antenna see the sky?
the receiver has no fix: does its antenna see the sky?
51.477785, 0.000417, give or take 51 m
51.477788, 0.000225, give or take 10 m
51.477792, 0.000033, give or take 10 m
51.477787, -0.000158, give or take 10 m
51.477790, -0.000350, give or take 10 m
```

Paste a pair into any map. `feed` takes what you have, cut anywhere: a line, as here, what
one `read` of a port returned, or a single byte in a microcontroller's interrupt. It is
true when the receiver has told its state again, once a second for most. `now` is a clock
of your machine that never goes back; it need not know what time it is. The place is
within the metres it gives 19 times in 20. The first line says 51, because this receiver
tells how its satellites stand only in its second sentence, and before that the object
assumes a poor sky. There are `height_m`, `kmh` and `course` too, for what the receiver
tells. A place is an answer for five seconds, unless you set `.keeps_for`; then the error
says that the receiver is silent, or that it has lost its fix.

The library is headers only and allocates nothing (a `receiver` has about 1 KiB); link
`vtr::nmea`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Set a clock

The same object knows the time. An old receiver gets the date wrong: GPS counts weeks to
1024, almost twenty years, and starts again. Your program knows one thing that corrects
it, the date it was released, and that is why `released` has no default.

<!-- example: examples/nmea_clock.cpp#utc -->
```cpp
nmea::receiver gps({.released = {2026, 1, 1}});
char line[128];
while (std::fgets(line, sizeof line, stdin)) {
  gps.feed(line, now());
  if (const auto time = gps.time(now())) {
    std::printf("%s UTC, good to %.0f s\n", timebase::format(time->utc).c_str(),
                time->good_to.seconds());
    if (std::fflush(stdout) != 0) // into a file, on a full disk
      return std::perror("the time"), 1;
    return 0;
  }
}
```

Here is the walk, and then a receiver past its rollover, which said 5 November 2006:

<!-- output: examples/nmea_clock.out -->
```text
walk.nmea:
2026-06-21 11:00:05 UTC, good to 4 s
old_receiver.nmea:
2026-06-21 11:00:45 UTC, good to 4 s
```

There is no time before the receiver has a fix: until then it sends the time of its own
small clock. The correction is good for 1024 weeks after the date you put in `released`. A
recording from before that date gets a day twenty years ahead: for one, set `released` to
a day before it was made.

Four seconds are not much of a promise, and here is where they come from. A sentence names
a second that has already begun, and comes up to a second after it. The other three are
the leap seconds: a receiver just switched on may not know them, and its time then steps
by some seconds minutes later. GPS sends them once in 12.5 minutes, so after that long
with a fix the time is good to one second. If your receiver has a battery and has run
before, say `.knows_leap_seconds = true`.

Between the sentences, and when they stop, the time goes on by your machine's clock, and
`good_to` grows by 0.36 s an hour, or by what you say of that clock with `.clock`. A
receiver can also be wrong. When a sentence disagrees with the time so far, the time
stays, and `good_to` covers both; after ten that agree with each other, the time is
theirs, and `jumped()` tells you once by how much it moved. What nobody can see is a
receiver that is wrong by a second from the start.

## A clock right to some microseconds

Most receivers have a pin that rises when the second begins, called PPS or 1PPS. Tell the
object when that was by your clock, and how exactly you know it:

<!-- example: examples/nmea_pulse.cpp#pulse -->
```cpp
// In the handler of the pin, or right after it: the moment that the pulse began.
const time::instant caught = board_clock(second * 1'000'000);
gps.pulse(caught, {.caught_within = timebase::us(5)});
```

The sentences say which second it was, and between two pulses the time is as good as your
clock is over one second:

<!-- output: examples/nmea_pulse.out -->
```text
2026-06-21 11:00:00.500020, good to 55 us
2026-06-21 11:00:01.500020, good to 55 us
2026-06-21 11:00:02.500020, good to 55 us
an hour without the receiver:
2026-06-21 12:00:02.144000, good to 360019 us
```

An interrupt handler of a small chip catches a pulse within some microseconds; a PC that
watches a line of its serial port, within some milliseconds. Do not call `pulse` from the
handler itself while another part of the program feeds the object: keep the moment and
hand it over. To steer a quartz with the pulse, and get nanoseconds, take
[gpsdo](../gpsdo/USAGE.md); `second(now)` is the name that it wants for each pulse.

## Draw the sky

Why is the position poor by the window? Look at what the receiver hears: each satellite
where it stands in the sky, north up, the horizon at the rim. A larger disc is a stronger
signal, a ring is a satellite that should be there and is not heard.

![The sky: fifteen satellites of three systems around the zenith, two of them not heard](examples/nmea_sky.svg)

This is below the `receiver`: a `framer` finds the sentences and drops the damaged ones,
and `decode` reads one as the kind that you name, or says that it is another. GSV has the
satellites, four in each, and a few for each system. A receiver sends them again and
again, so the newest word on each satellite takes the place of the one before.

<!-- example: examples/nmea_sky.cpp#draw -->
```cpp
using sky_map = std::map<std::string, std::string>; // each satellite as it was reported last

void draw_satellites(const nmea::sentence& s, sky_map& sky) {
  const auto view = nmea::decode<nmea::gsv>(s);
  if (!view)
    return;
  const auto [letter, color] = style_of(view->talker); // "GP" is GPS, "GL" GLONASS, "GA" Galileo
  for (const nmea::gsv_satellite& sat : std::span(view->satellites).first(view->count)) {
    if (!sat.elevation_deg || !sat.azimuth_deg)
      continue; // it is somewhere, the receiver does not know where
    // Straight up is the middle of the picture, the horizon its edge.
    const double from_middle = (90 - *sat.elevation_deg) / 90.0 * 160;
    const double angle = *sat.azimuth_deg * std::numbers::pi / 180;
    const double x = 200 + from_middle * std::sin(angle);
    const double y = 200 - from_middle * std::cos(angle);
    std::string& drawn = sky[std::format("{} {}", view->talker, unsigned{sat.id})];
    if (sat.snr_dbhz) // heard: the larger the disc, the stronger
      drawn = std::format("<circle cx=\"{:.1f}\" cy=\"{:.1f}\" r=\"{:.1f}\" fill=\"{}\"/>\n", x, y,
                          *sat.snr_dbhz / 4.0, color);
    else
      drawn = std::format("<circle cx=\"{:.1f}\" cy=\"{:.1f}\" r=\"5\" fill=\"none\" "
                          "stroke=\"{}\"/>\n",
                          x, y, color);
    drawn += std::format("<text x=\"{:.1f}\" y=\"{:.1f}\">{}{}</text>\n", x, y + 24, letter,
                         unsigned{sat.id});
  }
}
```

A field that the receiver left empty is an empty `std::optional`, so "not heard" and "a
signal of 0" stay apart. A receiver that hears a satellite on two frequencies sends it
twice, at the same place, with another `signal_id`.

The main loop gives `framer.feed_all` the bytes and a lambda that calls this. It takes as
many bytes as you have; keep the end of each line in them, because that is what ends a
sentence.

The other kinds are `rmc` (place, speed and time), `gga` and `gns` (place, height and
satellites), `gll` (place), `vtg` (speed), `zda` (the date), `gsa` (which satellites the
place used), `gst` and `gbs` (the receiver's own errors) and `txt`, where a receiver says
in words that its antenna is off. `nmea::degrees(*fix->latitude)` is a coordinate as a map
takes it.

## Read a sentence the library does not know

There are many more kinds of sentence, and makers add their own. A decoder is a list of
the fields in the order that the receiver's manual gives. This one is Garmin's:

<!-- example: examples/nmea_speed.cpp#decoder -->
```cpp
// $PGRME,horizontal,M,vertical,M,spherical,M: Garmin's estimate of its errors
struct garmin_errors {
  std::optional<nmea::decimal> on_the_ground, in_height;

  static nmea::decoded<garmin_errors> from(const nmea::parsed& p) {
    garmin_errors out;
    nmea::field_reader fields(p.fields);
    if (!nmea::is_proprietary(p, "GRM", "E")) {
      fields.fail_address(nmea::errc::wrong_sentence);
    } else if (nmea::require_fields(p, 4, fields)) {
      out.on_the_ground = fields.next(nmea::parse_decimal);
      fields.unit('M');
      out.in_height = fields.next(nmea::parse_decimal);
      fields.unit('M');
    }
    return fields.result(out);
  }
};
```

With a function `from` like this one, it is used as the built-in ones are:

<!-- example: examples/nmea_speed.cpp#use -->
```cpp
bool show(const nmea::sentence& s) { // whether it was one of the two
  if (const auto errors = nmea::decode<garmin_errors>(s); errors && errors->on_the_ground) {
    if (const auto decimetres = errors->on_the_ground->at_scale(1))
      return std::printf("within %.1f m\n", double(*decimetres) / 10) > 0;
  } else if (const auto motion = nmea::decode<nmea::vtg>(s); motion && motion->speed_kmh) {
    if (const auto tenths = motion->speed_kmh->at_scale(1)) // whole tenths of a km/h
      return std::printf("%.1f km/h\n", double(*tenths) / 10) > 0;
  }
  return false;
}
```

<!-- output: examples/nmea_speed.out -->
```text
within 3.1 m
10.2 km/h
within 2.4 m
```

`next` takes a field and its parser; an empty field is an empty optional, and the first
malformed one is what `result` returns as the error, with its place. A `decimal` is exact,
digits and a scale, and `at_scale(1)` is the value in tenths, rounded. For a sentence that
does not start with `$P`, test `p.type != "DPT"` in place of `is_proprietary`.

## When it goes wrong

Mostly, there is no position. The error says why, and the counters say what was lost on
the way:

<!-- example: examples/nmea_check.cpp#check -->
```cpp
nmea::receiver gps({.released = {2026, 1, 1}});
char heard[2000];
const std::size_t size = std::fread(heard, 1, sizeof heard, stdin);
gps.feed({heard, size}, now());

if (const auto at = gps.position(now()); !at)
  std::puts(describe(at.error()));
else if (const auto damaged = gps.counters().rejected(); damaged > 0)
  std::printf("%d sentences arrived whole, %d damaged: look at the cable\n",
              int(gps.counters().sentences), int(damaged));
else
  std::puts("all is well");
```

<!-- output: examples/nmea_check.out -->
```text
a walk:      all is well
indoors:     the receiver has no fix: does its antenna see the sky?
wrong speed: bytes come, but no sentence: is the port's speed the receiver's?
loose cable: 15 sentences arrived whole, 4 damaged: look at the cable
no cable:    nothing has come from the receiver yet: is its TX connected?
```

(2000 bytes are about two seconds at 9600 baud. On a real port with no cable, `fread`
waits instead of ending.) `rejected()` is the number of damaged sentences; bytes outside
of any, such as the half line at the start, are in `garbage_bytes`. `counters()` has one
count for each reason. A `receiver` takes sentences of up to 256 characters. If you use a
`framer` and its `too_long` grows, the receiver sends sentences longer than the
standard's 82: make it a `nmea::basic_framer<256>`.

A decoder returns a `std::expected`. Its error is `wrong_sentence` for each sentence of
another kind, so it is no news; `bad_value`, `out_of_range` and `too_few_fields` mean that
the receiver sent something the format does not allow, in the field `error().field`,
counted from 0 after the name.

What a sentence points to (`talker`, the fields) lives in the framer until its next byte.
Numbers, times and coordinates are yours to keep.

## Testing your program

No receiver is needed: `writer` builds any sentence with its checksum, so a test can say
what the sky looks like today. `show` stands for the handler you want to test. A
`receiver` takes the time as an argument, so a test can also make an hour pass.

<!-- example: examples/nmea_write.cpp#fake -->
```cpp
nmea::framer framer;
for (const int quality : {0, 1}) { // no fix, then one
  nmea::writer w(text);
  w.address("GPGGA").field(nmea::utc_time{.hour = 12, .minute = 35, .second = 19});
  w.field("4807.038").field("N").field("01131.000").field("E");
  w.field(quality).field("08").field("0.9");
  w.field("545.4").field("M").field("46.9").field("M").field("").field("");
  if (const auto sent = w.finish())
    framer.feed_all(*sent, show); // show: what your program does with a sentence
  else
    std::puts(describe(sent.error()));
}
```

The same writer gives a receiver its orders:

<!-- example: examples/nmea_write.cpp#order -->
```cpp
std::array<char, nmea::standard_max_length> text;
// For a MediaTek receiver: a position every 200 ms.
const auto order = nmea::writer(text).address("PMTK220").field(200).finish();
if (order)
  std::fwrite(order->data(), 1, order->size(), stdout);
```

<!-- output: examples/nmea_write.out -->
```text
$PMTK220,200*2C
no position
a position
```

`finish()` returns an error instead of a sentence when the text does not fit or a field
has a character that would break it, such as a comma. The recordings in `examples/` are
text files; `examples/nmea_play.py` plays one into a program.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Ready for a real wire: the parser and the `receiver` are fuzzed, and tested on the samples
of several makers. It has not run on a receiver yet: how often the truth was within what
it says is counted on made-up ones. It sends no settings of its own; you write them.

- Held by the release check: `vtr/nmea/framer.hpp framer_config`.
- Held by the release check: `tests/fields_test.cpp`.
- Held by the release check: `tests/framer_test.cpp`.
- Held by the release check: `tests/pstm_writer_test.cpp`.
- Held by the release check: `tests/sentences_test.cpp`.
