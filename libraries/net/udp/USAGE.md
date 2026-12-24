# udp: datagrams made and read without a socket

A door sensor has one line to say, and its processor has a network port but no operating
system. A tunnel gets whole packets and has to know what is in them. Both need the eight
bytes that UDP puts before the data, and the checksum in them, which covers addresses from
another header and has a rule of its own for zero. This library writes and checks those
eight bytes, and leaves everything else to you.

If your program runs on an operating system and wants to send a datagram, use a socket:
that is three calls, and the system fills in what this page shows. For sockets without an
operating system there is [netstack](../netstack/README.md), which uses this library.

## A first program

One line of a log becomes a whole IPv4 packet, for a log server at 192.168.1.2.

<!-- example: examples/udp_report.cpp -->
```cpp
// Makes one line of a log into a whole IPv4 packet: no socket, no operating system.
#include <algorithm>
#include <array>
#include <cstdio>
#include <span>
#include <string_view>
#include <vtr/udp/udp.hpp>

namespace ip = vtr::ip;
namespace udp = vtr::udp;
using vtr::io::ipv4_address;

// Writes the packet into `room` and returns the part that it fills, empty if it is too long.
std::span<std::byte> make_report(std::span<std::byte> room, std::string_view line,
                                 ipv4_address from, ipv4_address to) {
  const std::size_t size = ip::header_size + udp::header_size + line.size();
  if (size > room.size() || size > 1500) // 1500: what Ethernet carries in one frame
    return {};
  const auto packet = room.first(size);
  const auto datagram = packet.subspan(ip::header_size);
  std::ranges::copy(std::as_bytes(std::span(line)), datagram.begin() + udp::header_size);
  udp::finish(datagram, 40000, 514, from, to); // 514: where a log server listens

  ip::write(packet, {.total_length = static_cast<std::uint16_t>(size),
                     .dont_fragment = true,
                     .protocol = ip::proto::udp,
                     .source = from,
                     .destination = to});
  return packet;
}

int main() {
  std::array<std::byte, 128> room;
  const auto packet = make_report(room, "<14>cellar: door open", {0xc0a8'0114}, {0xc0a8'0102});

  for (std::size_t i = 0; i < packet.size(); ++i)
    std::printf("%02x%s", std::to_integer<unsigned>(packet[i]),
                i % 16 == 15 || i + 1 == packet.size() ? "\n" : " ");
}
```

<!-- output: examples/udp_report.out -->
```text
45 00 00 31 00 00 40 00 40 11 b7 55 c0 a8 01 14
c0 a8 01 02 9c 40 02 02 00 1d 2f 80 3c 31 34 3e
63 65 6c 6c 61 72 3a 20 64 6f 6f 72 20 6f 70 65
6e
```

The data goes in first, `udp::finish` writes the header before it, and `ip::write` the one
before that. The order matters: each checksum covers what is there when it is made. Link
`vtr::udp`, which brings [ip](../ip/USAGE.md).

This is what a tunnel device or a raw socket takes. On Ethernet, 14 more bytes go in
front: [ethernet](../ethernet/USAGE.md) writes them, and finds out whose address belongs
there.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Answer whoever asks

A thermometer at port 7007 answers each question with its reading. First, what came in:

<!-- example: examples/udp_answer.cpp#read -->
```cpp
struct question {
  ipv4_address from;
  std::uint16_t port;
  std::span<const std::byte> text; // inside the packet
};

// What a received packet asks of `service` at `me`, or nothing if it is not for us.
std::optional<question> read_question(std::span<const std::byte> packet, ipv4_address me,
                                      std::uint16_t service) {
  const auto outer = ip::parse(packet, true); // true: check the header's sum
  if (!outer || outer->h.protocol != ip::proto::udp || outer->h.destination != me)
    return {};
  if (outer->h.is_fragment()) // only a piece of a datagram
    return {};
  const ipv4_address from = outer->h.source;
  if (from == me || from.is_any() || from.is_broadcast() || from.is_multicast())
    return {}; // an address that nobody can send from
  const auto inner = udp::parse(outer->payload, from, me, true);
  if (!inner || inner->h.destination_port != service || inner->h.source_port == 0)
    return {};
  return question{from, inner->h.source_port, inner->payload};
}
```

`udp::parse` gets the addresses too, because the checksum covers them. It returns the
ports and the data, a view into the packet, so the packet must outlive it. The rest of the
function is what a socket does for its program: is this for me, is it whole, can it be
answered? The answer swaps the two ends:

<!-- example: examples/udp_answer.cpp#write -->
```cpp
// Writes `text` as a datagram from `me` to who asked. Empty: `room` is too small.
std::span<std::byte> write_answer(std::span<std::byte> room, std::string_view text,
                                  const question& asked, ipv4_address me, std::uint16_t service) {
  const std::size_t size = ip::header_size + udp::header_size + text.size();
  if (size > room.size() || size > 1500)
    return {};
  const auto datagram = room.first(size).subspan(ip::header_size);
  std::ranges::copy(std::as_bytes(std::span(text)), datagram.begin() + udp::header_size);
  udp::finish(datagram, service, asked.port, me, asked.from);
  ip::write(room, {.total_length = static_cast<std::uint16_t>(size),
                   .dont_fragment = true,
                   .protocol = ip::proto::udp,
                   .source = me,
                   .destination = asked.from});
  return room.first(size);
}
```

The example asks it six times:

<!-- output: examples/udp_answer.out -->
```text
a question           34 bytes, to port 40001
another port         no answer
a bit flipped        no answer
the same, no sum     34 bytes, to port 40001
cut off              no answer
from 255.255.255.255 no answer
```

The fourth line is no mistake. Over IPv4 a sender may leave the checksum out and write
zero, and then nobody notices the flipped bit. If your data must be right, refuse it: the
checksum is the two bytes at `outer->payload[6]`, and `parse` does not say that they were
zero.

Two things to know before you put a service like this on a network. Anyone can write any
source address, so keep the answer no longer than the question, or others will use you to
flood a third party. And never answer an answer: two such services that hear each other
would go on for good.

## Send from where the data lies

A camera's picture is in memory already, and the network device can take a packet in two
pieces. `write_header` reads the data for the checksum and writes only the header:

<!-- example: examples/udp_in_place.cpp#headers -->
```cpp
using headers = std::array<std::byte, ip::header_size + udp::header_size>;

// The 28 bytes that go before `data`, which is read for its checksum and not copied. At
// most 1472 bytes of it, so that both fit one Ethernet frame.
headers headers_for(std::span<const std::byte> data) {
  headers out;
  const auto [ip_part, udp_part] =
      std::pair(std::span(out).first<ip::header_size>(), std::span(out).last<udp::header_size>());
  udp::write_header(udp_part, 40000, 5004, me, screen, data);
  ip::write(ip_part, {.total_length = static_cast<std::uint16_t>(out.size() + data.size()),
                      .dont_fragment = true,
                      .protocol = ip::proto::udp,
                      .source = me,
                      .destination = screen});
  return out;
}
```

<!-- example: examples/udp_in_place.cpp#send -->
```cpp
for (std::span<const std::byte> rest = picture; !rest.empty();) {
  const auto block = rest.first(std::min<std::size_t>(rest.size(), 1472));
  const headers before = headers_for(block);
  send(before, block); // two pieces, one packet
  rest = rest.subspan(block.size());
}
```

<!-- output: examples/udp_in_place.out -->
```text
1500 bytes on the wire, checksum right
1500 bytes on the wire, checksum right
1084 bytes on the wire, checksum right
```

`send` stands for your device. The data must stay as it is until the device has sent it: a
picture that changes meanwhile no longer fits its checksum.

Many devices make the checksum themselves. Then `udp::finish(datagram, 40000, 5004, me,
screen, true)` stores only the part that covers the addresses and the length, and the
device adds the rest. Tell the device so: a packet that leaves with only this part is
dropped by whoever gets it.

## When it goes wrong

`parse` returns nothing, and never throws, when

- there are fewer than 8 bytes, or fewer than the header says;
- the length in the header is below 8;
- the checksum is wrong. That is also so when you give it other addresses than the
  packet's, or when the sender left the checksum to a device that never made it, as
  happens between programs on one machine.

It does not say which. Bytes after the datagram's end are left out of `payload`.

`finish` and `write_header` cannot fail, and check nothing. Two mistakes are yours to
avoid:

- **A buffer shorter than 8 bytes** is written past its end.
- **More than 65,535 bytes**, header included, do not fit the length field, which then
  holds a wrong number without a word. An IPv4 packet has room for 65,507 bytes of data.
  Most networks want far less: 1472 fit in one Ethernet frame, and more must be cut into
  fragments, which this library does not do.

UDP itself promises nothing: a datagram may be lost, come twice or come late, and the
sender is not told.

## Testing your program

There is nothing to replace. A packet is an array of bytes, so a test makes one with
`udp::finish` and `ip::write`, changes what it wants to be wrong, and calls the function.
`udp_answer.cpp` is such a test: its `received` makes the phone's packet with the same
`write_answer`, the ends swapped, and then flips a bit.

Both sides of that test come from this library, and would agree on a mistake. The first
example's bytes were computed a second time by a short Python program; for your own
format, save a packet and let `tcpdump -vv -r` or Wireshark read it.

Nothing here allocates, waits or keeps anything between two calls.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

What it does is right and small, and the network stack of this repository sends and
receives each of its IPv4 datagrams through it. As something to write a program with, it
stops too early: the packet around the datagram is yours to lay out, and there is no IPv6.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `const std::size_t size = ip::header_size + udp::header_size + line.size();` breaks 1:
  each program adds up the headers and cuts the buffer by hand. Wanted:
  `udp::write_packet(room, {from, 40000}, {to, 514}, line)`, which returns the packet or
  nothing.
- `udp::finish(datagram, 40000, 514, from, to); // 514: where a log server listens` breaks
  2: two ports and two addresses in a row, and nothing notices when two are swapped.
  Wanted: `udp::finish(datagram, {from, 40000}, {to, 514})`, with the endpoints that
  sockets take.
- `const auto inner = udp::parse(outer->payload, from, me, true);` breaks 2: `true` says
  nothing where it is read, and a refusal has no reason. Wanted:
  `udp::parse(*outer, ip::verify::yes, &why)`.
- "The IPv6 pseudo-header" breaks 4: a program that speaks both writes the header for one
  of them by hand, as `netstack` does. Wanted: `finish` and `parse` for
  `io::ipv6_address`.
