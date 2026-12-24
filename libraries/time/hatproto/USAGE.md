# hatproto: how the GPSDO HAT talks to its Raspberry Pi

This library is of use to you only if you have the GPSDO HAT, a board of this project that
gives a Raspberry Pi the time from GPS, or if you change its firmware. It is the language
that the two speak. If you are looking for a protocol for a board of your own, take the
idea and not the library: its records are all about clocks.

With the board, it answers what you want to know before you trust a time stamp: is the
clock locked to GPS this second, or on its own, and how far off can it be?

| Wire | From the board | To the board |
|---|---|---|
| SPI, bytes | a record each second: `frame_decoder`, `decode` | requests, settings, firmware: `encode_frame` |
| Serial, text | the most important of it, a line each second; this library does not read it | commands: `format_command` |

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

namespace hatproto = vtr::hatproto;

// In the place of the board: one second's record, among idle bytes.
void transfer(std::span<std::byte> out) {
  hatproto::epoch second{.tai_seconds = 1'797'000'037, .mode = hatproto::mode::holdover};
  second.time_uncertainty = 12 * hatproto::scaled_ns_per_ns;
  if (!hatproto::encode_frame(out.subspan(20), 41, second))
    std::puts("no room for the record");
}

int main() {
  hatproto::frame_decoder decoder; // one for as long as the link is up
  std::array<std::byte, 256> buffer{};
  transfer(buffer); // here you read your SPI

  std::span<const std::byte> bytes = buffer;
  while (const auto frame = decoder.next(bytes)) {
    hatproto::epoch second;
    if (frame->type != hatproto::frame_type::epoch || !hatproto::decode(frame->payload, second))
      continue; // another kind of record, or one that makes no sense
    const double ns = 1.0 / hatproto::scaled_ns_per_ns;
    const char* modes[] = {"warming up", "closing in", "locked", "on its own", "coming back"};
    std::printf("TAI %lld: %s, good to %.0f ns; %s from GPS\n",
                static_cast<long long>(second.tai_seconds), modes[int(second.mode)],
                double(second.time_uncertainty) * ns,
                second.edges & hatproto::edge::gnss ? "a pulse" : "no pulse");
  }
}
```

<!-- output: examples/hatproto_read.out -->
```text
TAI 1797000037: on its own, good to 12 ns; no pulse from GPS
```

SPI gives you as many bytes as you ask for, and most of them are idle. The decoder finds
the records among them. A record that is cut in two by the end of a transfer is not lost:
keep the decoder, and the rest comes with the next transfer. `frame->payload` lies inside
the decoder, so take what you need before you ask for the next one. `next` moves the start
of `bytes` past what it has read; call it until it gives nothing, as here.

`second.mode` is `warm_up`, `acquire`, `lock`, `holdover` or `recovery`, in the order of
the words above. In `holdover` the board goes on from what it has learned, and the
uncertainty grows. In any of them, compare the uncertainty with what you need.

TAI is the scale of the atomic clocks, which has no leap seconds. It is 37 seconds ahead
of UTC since 2017, so subtract 37 for Unix time; the record does not carry that number,
and [timebase](../timebase/USAGE.md) has the table.

The numbers are whole numbers in small units, 1/65536 of a nanosecond for times, so that
both ends agree to the last bit. The uncertainty is one standard deviation: about a third
of the time the error is larger. Link `vtr::hatproto`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Send a command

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
    std::puts(command.error() == hatproto::error::bad_checksum ? "damaged on the way"
                                                               : "refused");
}
```

<!-- output: examples/hatproto_command.out -->
```text
$PVTRC,BAUD,230400*54
BAUD with 230400
damaged on the way
```

The second line has another speed than the one its checksum was made for, and is refused.
It is a weak checksum, the one of all GPS receivers: two characters that change places
pass. So read what the board answers.
The library knows how a command is written, not which ones there are; those are in
[the protocol](../../../design/hardware/gpsdo-hat-protocol.md).

Settings and new firmware go over SPI, with `config_writer` and `fw_chunk`.

## When it goes wrong

A damaged record is dropped and counted, and the next good one is found again. There is no
error to handle for it, so watch the numbers in `decoder.counters()`: `bad_crc` grows with
a loose wire. `noise_bytes` counts the idle bytes too and says little. A record that is
damaged in its first bytes may be under `bad_version`, `bad_length` or only there. To know
how many seconds you missed, look for steps of more than one in `tai_seconds`.

`decode` refuses a record whose values make no sense, and `encode_frame` refuses to write
one. Look at both results; the compiler does not insist. `decode` does not know which kind
the record was: compare `frame->type` first, as above.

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
    hatproto::epoch second;
    const bool good = hatproto::decode(frame->payload, second).has_value() &&
                      second.tai_seconds == 1'797'000'000 + frame->seq;
    ++(good ? right : wrong);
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

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The board's [firmware](../../../platforms/rp2350-gpsdo-hat/README.md) uses it, against
simulated hardware so far. There is no program for the Pi yet; the first one above is
where it would begin.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `if (frame->type != hatproto::frame_type::epoch || !hatproto::decode(frame->payload, second))`
  breaks 2: the type is checked by hand, and a mistake reads one record as another.
  Wanted: `if (const auto second = frame->as<hatproto::epoch>())`.
- `const double ns = 1.0 / hatproto::scaled_ns_per_ns;` breaks 1: each program needs this
  line. Wanted: `second.time_uncertainty.ns()`.
- "Parsing the `$PVTRT`, `$PVTRS` and `$PVTRX` sentences" breaks 4: a Pi with only the
  serial line connected cannot read what the board says on it. Wanted: a decoder for each.
- "a terminal user needs a tool to append it" breaks 4: nobody can type a command into a
  serial terminal. Wanted: a small command-line program for the Pi.
