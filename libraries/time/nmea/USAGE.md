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
#include <cstdio>
#include <vtr/nmea/nmea.hpp>

namespace nmea = vtr::nmea;

double degrees(const nmea::coordinate& c) { return double(c.nanodegrees()) / 1e9; }

void show_position(const nmea::sentence& s) {
  const auto fix = nmea::parse(s).and_then(nmea::decode_gga);
  if (!fix || fix->quality == 0 || !fix->time || !fix->latitude || !fix->longitude)
    return; // another kind of sentence, or no position yet
  std::printf("%02d:%02d:%02d  %.6f, %.6f  %d satellites\n", fix->time->hour, fix->time->minute,
              fix->time->second, degrees(*fix->latitude), degrees(*fix->longitude),
              fix->satellites.value_or(0));
}

int main() {
  nmea::framer framer;
  for (int c; (c = std::getchar()) != EOF;) {
    const char byte = char(c);
    framer.feed_all({&byte, 1}, show_position);
  }
}
```

Somebody walks west through the park at Greenwich, across the line where east becomes
west:

<!-- output: examples/nmea_where.out -->
```text
11:00:05  51.477785, 0.000417  7 satellites
11:00:15  51.477788, 0.000225  8 satellites
11:00:25  51.477792, 0.000033  9 satellites
11:00:35  51.477787, -0.000158  10 satellites
11:00:45  51.477790, -0.000350  10 satellites
```

Paste a pair into any map. The `framer` finds the sentences and drops those with a wrong
checksum; `parse` splits one into fields; `decode_gga` reads the kind called GGA, which
has the position. The recording began in the middle of a sentence and had no fix at first:
neither printed anything. `feed_all` takes a `std::string_view` of as many bytes as you
have, one here; keep the end of each line in it, because that is what ends a sentence. The
library is headers only and allocates nothing; link `vtr::nmea`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Set a clock

RMC, another kind of sentence, has the date as well, and the position and the speed
(`speed_knots`; a knot is 1.852 km/h), so one handler for it is often enough. It gives the
year as two digits, and an old receiver gets even those wrong: GPS counts weeks to 1024,
almost twenty years, and starts again. Your program knows one thing that corrects both,
the date it was released.

<!-- example: examples/nmea_clock.cpp#utc -->
```cpp
constexpr sys_days released = 2026y / January / 1; // no time this program sees is older

std::optional<sys_seconds> utc(const nmea::sentence& s) {
  const auto fix = nmea::parse(s).and_then(nmea::decode_rmc);
  if (!fix || !fix->fix_ok() || !fix->date || !fix->time)
    return std::nullopt;
  const nmea::civil_date date = fix->date->in_century_from(1980); // GPS began in 1980
  sys_days day = year(date.year) / date.month / date.day;
  while (day < released) // GPS counts weeks to 1024 and starts again
    day += weeks(1024);
  return day + seconds(fix->time->second_of_day());
}
```

Here is the walk, and then a receiver past its rollover, which said 5 November 2006:

<!-- output: examples/nmea_clock.out -->
```text
walk.nmea:
2026-06-21 11:00:05 UTC, Unix time 1782039605
old_receiver.nmea:
2026-06-21 11:00:45 UTC, Unix time 1782039645
```

`fix_ok()` is what makes the time worth taking: a receiver without a fix sends the time of
its own small clock, or an estimate, and says so in the sentence. The same goes for the
position in it. The program waits for the fix, for as long as that takes. The correction
is good for 1024 weeks after the date you put in `released`.

The sentence names a second that has already begun, and arrives some tenths of a second
into it; how late is the receiver's affair and the wire's. That does for a clock on the
wall. For better, take the second's edge from the receiver's PPS pin and only its name
from here.

## Draw the sky

Why is the position poor by the window? Look at what the receiver hears: each satellite
where it stands in the sky, north up, the horizon at the rim. A larger disc is a stronger
signal, a ring is a satellite that should be there and is not heard.

![The sky: fifteen satellites of three systems around the zenith, two of them not heard](examples/nmea_sky.svg)

GSV sentences carry four satellites each, a few sentences for each system; draw them as
they come.

<!-- example: examples/nmea_sky.cpp#draw -->
```cpp
void draw_satellites(const nmea::sentence& s) {
  const auto view = nmea::parse(s).and_then(nmea::decode_gsv);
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
    if (sat.snr_dbhz) // heard: the larger the disc, the stronger
      std::printf("<circle cx=\"%.1f\" cy=\"%.1f\" r=\"%.1f\" fill=\"%s\"/>\n", x, y,
                  *sat.snr_dbhz / 4.0, color);
    else
      std::printf("<circle cx=\"%.1f\" cy=\"%.1f\" r=\"5\" fill=\"none\" stroke=\"%s\"/>\n", x, y,
                  color);
    std::printf("<text x=\"%.1f\" y=\"%.1f\">%c%u</text>\n", x, y + 24, letter, unsigned{sat.id});
  }
}
```

A field that the receiver left empty is an empty `std::optional`, so "not heard" and "a
signal of 0" stay apart. A receiver that hears a satellite on two frequencies sends it
twice, at the same place, with another `signal_id`.

The other decoders are `decode_gsa` (which satellites the position used, and how well they
are spread), `decode_zda` (the date with a full year), `decode_gns` and `decode_gbs`.

## Read a sentence the library does not know

There are many more kinds of sentence, and makers add their own. A decoder is a list of
the fields in the order that the receiver's manual gives. This one reads course and speed
from VTG (RMC has the speed too, in knots):

<!-- example: examples/nmea_speed.cpp#decoder -->
```cpp
// $--VTG,course,T,magnetic course,M,knots,N,km/h,K
struct vtg {
  std::optional<nmea::decimal> course, speed_kmh;
};

nmea::decoded<vtg> decode_vtg(const nmea::parsed& p) {
  vtg out;
  nmea::field_reader fields(p.fields);
  if (p.type != "VTG") {
    fields.fail_address(nmea::errc::wrong_sentence);
  } else if (nmea::require_fields(p, 8, fields)) {
    out.course = fields.next(nmea::parse_decimal);
    fields.unit('T');
    fields.next(nmea::parse_decimal); // the magnetic course
    fields.unit('M');
    fields.next(nmea::parse_decimal); // knots
    fields.unit('N');
    out.speed_kmh = fields.next(nmea::parse_decimal);
    fields.unit('K');
  }
  return fields.result(out);
}
```

It is used as the built-in ones are:

<!-- example: examples/nmea_speed.cpp#use -->
```cpp
void show_speed(const nmea::sentence& s) {
  const auto motion = nmea::parse(s).and_then(decode_vtg);
  if (!motion || !motion->course || !motion->speed_kmh)
    return;
  const auto tenths = motion->speed_kmh->at_scale(1); // whole tenths of a km/h
  const auto degrees = motion->course->at_scale(0);
  if (tenths && degrees)
    std::printf("%.1f km/h towards %.0f degrees\n", double(*tenths) / 10, double(*degrees));
}
```

<!-- output: examples/nmea_speed.out -->
```text
4.8 km/h towards 270 degrees
4.8 km/h towards 270 degrees
4.8 km/h towards 270 degrees
4.8 km/h towards 270 degrees
4.8 km/h towards 270 degrees
```

`next` takes a field and its parser; an empty field is an empty optional, and the first
malformed one is what `result` returns as the error, with its place. A `decimal` is exact,
digits and a scale, and `at_scale(1)` is the value in tenths, rounded. For a maker's own
sentence, one that starts with `$P`, test `is_proprietary(p, "STM", "UTC")` in place of
`p.type`.

## When it goes wrong

Mostly, nothing is printed at all. The framer counts what it drops, and the counters tell
the causes apart:

<!-- example: examples/nmea_check.cpp#check -->
```cpp
nmea::framer framer;
int positions = 0;
int bytes = 0;
for (int c; bytes < 2000 && (c = std::getchar()) != EOF; ++bytes) {
  const char byte = static_cast<char>(c);
  framer.feed_all({&byte, 1}, [&](const nmea::sentence& s) {
    const auto fix = nmea::parse(s).and_then(nmea::decode_gga);
    positions += fix && fix->quality > 0;
  });
}

const nmea::framer_counters& seen = framer.counters();
if (bytes == 0)
  std::puts("nothing arrives: check the wire from the receiver's TX");
else if (seen.sentences == 0)
  std::puts("bytes, but no sentence: is the port's speed the receiver's?");
else if (seen.rejected() > 0)
  std::printf("%d sentences arrived whole, %d damaged: look at the cable\n",
              static_cast<int>(seen.sentences), static_cast<int>(seen.rejected()));
else if (positions == 0)
  std::puts("the receiver works and has no position yet: give it sky, and some minutes");
else
  std::puts("all is well");
```

<!-- output: examples/nmea_check.out -->
```text
a walk:      all is well
indoors:     the receiver works and has no position yet: give it sky, and some minutes
wrong speed: bytes, but no sentence: is the port's speed the receiver's?
loose cable: 15 sentences arrived whole, 4 damaged: look at the cable
no cable:    nothing arrives: check the wire from the receiver's TX
```

(2000 bytes are about two seconds at 9600 baud. On a real port with no cable, `getchar`
waits instead of ending.) `rejected()` is the number of damaged sentences; bytes outside
of any, such as the half line at the start, are in `garbage_bytes`. `counters()` has one
count for each reason. If `too_long` grows, the receiver sends sentences longer than the
standard's 82 characters: make the framer a `nmea::basic_framer<256>`.

A decoder returns a `std::expected`. Its error is `wrong_sentence` for each sentence of
another kind, so it is no news; `bad_value`, `out_of_range` and `too_few_fields` mean that
the receiver sent something the format does not allow, in the field `error().field`,
counted from 0 after the name.

What a sentence points to (`talker`, the fields) lives in the framer until its next byte.
Numbers, times and coordinates are yours to keep.

## Testing your program

No receiver is needed: `writer` builds any sentence with its checksum, so a test can say
what the sky looks like today. `show` stands for the handler you want to test.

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

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The framing and the decoders are ready for a real wire: the stream parser is fuzzed, and
tested on the samples of several makers. It has not run on a receiver yet. Turning what
it decodes into what a program wants, degrees and a point in time, is still your part.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `double degrees(const nmea::coordinate& c) { return double(c.nanodegrees()) / 1e9; }`
  breaks 4: each program that shows a position needs this line. Wanted:
  `fix->latitude->degrees()`.
- `if (!fix || fix->quality == 0 || !fix->time || !fix->latitude || !fix->longitude)`
  breaks 1: five tests for "is there a position". Wanted:
  `if (const auto at = fix->position())`.
- `const auto fix = nmea::parse(s).and_then(nmea::decode_gga);` breaks 1: a step that each
  handler repeats, and that means nothing to its reader. Wanted: `nmea::decode<gga>(s)`.
- `sys_days day = year(date.year) / date.month / date.day;` breaks 4: from a sentence to
  the time takes six lines and knowledge of the rollover. Wanted: `fix->utc(released)`.
- "standard types (VTG, GLL, GST, TXT and so on" breaks 4: receivers send VTG and GLL from
  the factory, and TXT is where they complain about their antenna. Wanted: a decoder for
  each.
- `if (const auto sent = w.finish())` breaks 2: when it is false, the error has a name in
  the source and no text. Wanted: `describe(sent.error())`.
- Held by the release check: `vtr/nmea/framer.hpp framer_config`.
- Held by the release check: `tests/fields_test.cpp`.
- Held by the release check: `tests/framer_test.cpp`.
- Held by the release check: `tests/pstm_writer_test.cpp`.
- Held by the release check: `tests/sentences_test.cpp`.
