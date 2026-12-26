# hatproto: how the GPSDO HAT talks to its Raspberry Pi

This library is of use to you only if you have the GPSDO HAT, a board of this project that
gives a Raspberry Pi the time from GPS, or if you change its firmware. It is the language
that the two speak. If you are looking for a protocol for a board of your own, take the
idea and not the library: its records are all about clocks.

With the board, it answers what you want to know before you trust a time stamp: is the
clock locked to GPS this second, or on its own, and how far off can it be?

| Wire | From the board | To the board |
|---|---|---|
| SPI, bytes | a record each second: `frame_decoder` | requests, settings, firmware: `encode_frame` |
| Serial, text | the most important of it, a line each second: `text_reader` | commands: `format_command` |

## A first program

On the Pi: read what the board sent, and say how good the time is.

<!-- example: examples/hatproto_read.cpp -->
```cpp
// Reads what the GPSDO HAT sent over SPI, and says how good its clock is this second.
#include <array>
#include <cstddef>
#include <cstdio>
#include <span>
#include <vtr/hatproto/frame.hpp>
#include <vtr/hatproto/payloads.hpp>
#include <vtr/timebase/text.hpp>

using namespace vtr;

// In the place of the board: one second's record, among idle bytes.
void transfer(std::span<std::byte> out) {
  hatproto::epoch second{.tai_seconds = 1'797'000'037, .mode = hatproto::mode::holdover};
  second.time_sigma = 6 * hatproto::scaled_ns_per_ns;
  if (!hatproto::encode_frame(out.subspan(20), 41, second))
    std::puts("no room for the record");
}

int main() {
  hatproto::frame_decoder decoder; // one for as long as the link is up
  std::array<std::byte, 256> buffer{};
  transfer(buffer); // here you read your SPI

  std::span<const std::byte> bytes = buffer;
  while (const auto frame = decoder.next(bytes)) {
    const auto second = frame->as<hatproto::epoch>();
    if (!second)
      continue; // another kind of record, or one that makes no sense
    std::printf("%s TAI: %s, good to %.0f ns; %s from GPS\n",
                timebase::format_tai(second->time()).c_str(), describe(second->mode),
                second->good_to().ns(), second->gnss_pulse() ? "a pulse" : "no pulse");
  }
}
```

<!-- output: examples/hatproto_read.out -->
```text
2026-12-11 14:40:37 TAI: on its own, good to 12 ns; no pulse from GPS
```

SPI gives you as many bytes as you ask for, and most of them are idle. The decoder finds
the records among them. A record that is cut in two by the end of a transfer is not lost:
keep the decoder, and the rest comes with the next transfer. `frame->payload` lies inside
the decoder, so take what you need before you ask for the next one. `next` moves the start
of `bytes` past what it has read; call it until it gives nothing, as here.

`second->mode` is `warm_up`, `acquire`, `lock`, `holdover` or `recovery`; `describe` has the
words. In `holdover` the board goes on from what it has learned, and `good_to` grows. In any
of them, compare `good_to` with what you need. The board's time is off by less than that 19
times in 20, against its GPS receiver: it does not know of an error that the receiver itself
keeps for minutes, which can be some nanoseconds.

TAI is the scale of the atomic clocks, which has no leap seconds. It is 37 seconds ahead
of UTC since 2017, so subtract 37 for Unix time; the record does not carry that number,
and [timebase](../timebase/USAGE.md) has the table.

On the wire are whole numbers in small units, 1/65536 of a nanosecond for times, so that
both ends agree to the last bit. You can have those too: `second->time_sigma` is what the
board sent, one standard deviation, and `good_to` is twice that. Link `vtr::hatproto`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Listen on the serial line

If only the serial line is connected, you still hear the most important of it. This program
prints all of it:

<!-- example: examples/hatproto_watch.cpp -->
```cpp
// Prints what the GPSDO HAT says on its serial line: hatproto_watch < /dev/ttyAMA0
#include <cstdio>
#include <vtr/hatproto/text_reader.hpp>
#include <vtr/timebase/text.hpp>

using namespace vtr;

int main() {
  hatproto::text_reader hat;
  for (int c; (c = std::getchar()) != EOF;) {
    if (!hat.feed(char(c)))
      continue; // in the middle of a line, or one of the receiver's
    if (const auto* second = hat.as<hatproto::pvtrt>()) {
      std::printf("%s UTC, %s", timebase::format(second->utc()).c_str(), describe(second->mode));
      if (const auto good_to = second->good_to())
        std::printf(", good to %.1f ns", good_to->ns());
      if (const auto pulse = second->gnss_pulse())
        std::printf("; the pulse of GPS came %+.1f ns after it", pulse->behind().ns());
      std::puts("");
    } else if (const auto* state = hat.as<hatproto::pvtrs>()) {
      std::printf("%d satellites; %s\n", state->satellites,
                  hatproto::describe_alarms(state->alarms));
    } else if (const auto* at = hat.as<hatproto::pvtrx>()) {
      std::printf("PPS was at your clock %llu.%06u\n",
                  static_cast<unsigned long long>(at->count.cycles), at->count.millionths());
    } else if (const auto* answer = hat.as<hatproto::command>()) {
      std::printf("%.*s:", int(answer->name.size()), answer->name.data());
      for (int i = 0; i < answer->arg_count; ++i)
        std::printf(" %.*s", int(answer->args[i].size()), answer->args[i].data());
      std::puts("");
    }
  }
  if (const auto wire = hat.counters(); wire.damaged > 0)
    std::printf("%llu damaged lines\n", static_cast<unsigned long long>(wire.damaged));
  if (std::fflush(stdout) != 0) // into a file, on a full disk
    return std::perror("what it said"), 1;
}
```

Started with `hatproto_watch < /dev/ttyAMA0`, or here with a recording that we made up:

<!-- output: examples/hatproto_watch.out -->
```text
2026-12-24 18:03:11 UTC, locked, good to 2.7 ns; the pulse of GPS came +3.1 ns after it
12 satellites; all is well
PPS was at your clock 123456789012.531250
2026-12-24 18:03:12 UTC, locked, good to 2.7 ns; the pulse of GPS came -1.9 ns after it
PPS was at your clock 123456889012.774301
BAUD: OK
2026-12-24 18:03:13 UTC, on its own, good to 2.7 ns
0 satellites; the receiver says that something is wrong with the antenna or its cable
1 damaged lines
```

`PPS was at your clock` is the best that the board can do for the Pi. It counts a clock that
the Pi gives it on a pin, and says where that count was when the second began, to a fraction
of a step. The Pi's own interrupt sees the pulse later, by a time that changes; the two
together tell how much ([the protocol](../../../design/hardware/gpsdo-hat-protocol.md) says
how). A second in which the board is not sure of the count has no such line, and a count
that is smaller than the last one has begun again from 0.

The receiver's own sentences come on the same line. They are passed over, and
[nmea](../nmea/USAGE.md) reads them: give each character to both.

## Send a command

From a shell: `hatproto_say BAUD 230400 > /dev/ttyAMA0`, with `examples/hatproto_say.cpp`. In
a program:

The serial line takes text, with a checksum at the end that nobody wants to work out by
hand:

<!-- example: examples/hatproto_command.cpp#command -->
```cpp
std::array<char, hatproto::max_sentence> line;
const std::array<std::string_view, 1> speed{"230400"};
const auto length = hatproto::format_command(line, "BAUD", speed);
if (!length)
  return 1; // a character that a line cannot hold, or too many of them
std::fwrite(line.data(), 1, *length, stdout); // to the serial port

for (const std::string_view typed :
     {std::string_view(line.data(), *length), std::string_view("$PVTRC,BAUD,230401*54\r\n")}) {
  if (const auto command = hatproto::parse_command(typed))
    std::printf("%.*s with %.*s\n", int(command->name.size()), command->name.data(),
                int(command->args[0].size()), command->args[0].data());
  else
    std::puts(describe(command.error()));
}
```

<!-- output: examples/hatproto_command.out -->
```text
$PVTRC,BAUD,230400*54
BAUD with 230400
the line was damaged on its way
```

The second line has another speed than the one its checksum was made for, and is refused.
It is a weak checksum, the one of all GPS receivers: two characters that change places
pass. So read what the board answers: `text_reader` has it as a `command` with the same name
and `OK`, or `ERR` and a reason. The library knows how a command is written, not which ones
there are; those are in [the protocol](../../../design/hardware/gpsdo-hat-protocol.md).

Settings and new firmware go over SPI, with `config_writer` and `fw_chunk`.

## When it goes wrong

A damaged record is dropped and counted, and the next good one is found again. There is no
error to handle for it, so watch the numbers in `decoder.counters()`: `bad_crc` grows with
a loose wire. `noise_bytes` counts the idle bytes too and says little. A record that is
damaged in its first bytes may be under `bad_version`, `bad_length` or only there. To know
how many seconds you missed, look for steps of more than one in `tai_seconds`.

`frame->as` refuses a record of another kind, and one whose values make no sense: its
`error()` says which, and `describe` says it in words. `encode_frame` refuses to write such a
record. Look at its result; the compiler does not insist.

On the serial line, `hat.counters()` has `damaged`, for a loose wire or a wrong speed, and
`refused`, for whole lines that make no sense, which a newer firmware would send.

Noise that looks like the beginning of a long record makes the decoder wait for up to
1036 bytes, and good records behind it wait too. They come out afterwards. On SPI, go on
reading while the board says that it has something; at the end of a file, give the decoder
1036 zero bytes more.

## Testing your program

Without a board, write its records yourself and spoil them. Here one byte in a thousand is
wrong, and the bytes come in pieces of any size:

<!-- example: examples/hatproto_noise.cpp#noise -->
```cpp
std::mt19937 random{1};
std::vector<std::byte> wire;
for (std::uint16_t i = 0; i < 10000; ++i) {
  hatproto::epoch second;
  second.tai_seconds = 1'797'000'000 + i;
  std::array<std::byte, hatproto::max_frame> frame;
  const auto size = hatproto::encode_frame(frame, i, second);
  if (!size)
    return 1;
  wire.insert(wire.end(), frame.begin(), frame.begin() + std::ptrdiff_t(*size));
}
for (std::byte& one : wire)
  if (random() % 1000 == 0)
    one ^= std::byte(1 + random() % 255);

hatproto::frame_decoder decoder;
int right = 0, wrong = 0;
for (std::span<const std::byte> left = wire; !left.empty();) {
  auto piece = left.first(std::min<std::size_t>(left.size(), 1 + random() % 100));
  left = left.subspan(piece.size());
  while (const auto frame = decoder.next(piece)) {
    const auto second = frame->as<hatproto::epoch>();
    ++(second && second->tai_seconds == 1'797'000'000 + frame->seq ? right : wrong);
  }
}
std::printf("%d of 10000 arrive, %d of them wrong; %llu failed the checksum\n", right + wrong,
            wrong, static_cast<unsigned long long>(decoder.counters().bad_crc));
```

<!-- output: examples/hatproto_noise.out -->
```text
9474 of 10000 arrive, 0 of them wrong; 480 failed the checksum
```

One record in twenty is lost, and none of the others is wrong. (526 are lost and 480
failed the checksum; the rest were damaged where the decoder looks for a beginning.) That
is what the checksum is for: it always catches one damaged byte in the contents, and other
damage all but once in about four thousand million.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric), for
what a board can say.

The board's [firmware](../../../platforms/rp2350-gpsdo-hat/README.md) uses it, against
simulated hardware so far; no board has been built. The firmware sends all three kinds of
line and does what `BAUD`, `DELAY` and `OUTPUT` ask, until it is started again: it refuses
`SAVE`, and `SURVEY`, for now. It sends no `cross` record and reads no settings over SPI.
