# udp: datagrams made and read without a socket

A door sensor has one line to say, and its processor has a network port but no operating
system. A tunnel gets whole packets and has to know what is in them. Both need the eight
bytes that UDP puts before the data, and the checksum in them, which covers addresses from
another header. This library writes and checks those eight bytes for IPv4, and leaves
everything else to you.

If your program runs on an operating system and wants to send a datagram, use a socket:
that is three calls, and the system fills in what this page shows. For sockets without an
operating system, and for IPv6, there is [netstack](../netstack/README.md), which uses
this library.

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

The data has to be there before `udp::finish`, which reads it for the checksum and writes
the header in front of it. `ip::write` adds the header before that. An address is a number
here; `ipv4_address::from_octets(192, 168, 1, 2)` is the same one, and `vtr::io::format`
makes text of it. Link `vtr::udp`, which brings [ip](../ip/USAGE.md).

A tunnel takes these bytes as they are, if its own limit allows so many. On Ethernet, 14
more go in front: [ethernet](../ethernet/USAGE.md) writes them, and finds out whose
address belongs there.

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

// Whether another machine can have this address. An answer to one that cannot goes to
// everybody, or to ourselves.
bool is_a_machine(ipv4_address from, const ip::interface_config& net) {
  const auto first = from.octet(0);
  if (first == 0 || first == 127 || first >= 224 || from == net.address)
    return false;
  return net.prefix_length >= 31 || from != net.subnet_broadcast();
}

// What a received packet asks of our `service`, or nothing if it is not for us.
std::optional<question> read_question(std::span<const std::byte> packet,
                                      const ip::interface_config& net, std::uint16_t service) {
  const auto outer = ip::parse(packet, true); // true: check the header's sum
  if (!outer || outer->h.protocol != ip::proto::udp || outer->h.destination != net.address)
    return {};
  const ipv4_address from = outer->h.source;
  if (outer->h.is_fragment() || !is_a_machine(from, net)) // a fragment: not a whole datagram
    return {};
  const auto inner = udp::parse(outer->payload, from, net.address, true); // its sum, too
  if (!inner || inner->h.destination_port != service || inner->h.source_port == 0)
    return {};
  if (inner->h.source_port == service) // the answer of another service like this one
    return {};
  return question{from, inner->h.source_port, inner->payload};
}
```

`udp::parse` gets the addresses too, because the checksum covers them. It returns the
ports and the data, a view into the packet, so the packet must outlive it. The data may be
empty. The rest of the function is what a socket does for its program: is this for me, is
it whole, can it be answered? The answer swaps the two ends:

<!-- example: examples/udp_answer.cpp#write -->
```cpp
// Writes `text` as a datagram from `me` to who asked. Empty: `room` is too small, or the
// answer would be longer than the question.
std::span<std::byte> write_answer(std::span<std::byte> room, std::string_view text,
                                  const question& asked, ipv4_address me, std::uint16_t service) {
  const std::size_t size = ip::header_size + udp::header_size + text.size();
  if (size > room.size() || size > 1500 || text.size() > asked.text.size())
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

The example asks it eight times, as a phone would, or a stranger:

<!-- output: examples/udp_answer.out -->
```text
a question           34 bytes, to port 40001
another port         no answer
a bit flipped        no answer
the same, no sum     34 bytes, to port 40001
cut off              no answer
a short one          no answer
from port 7007       no answer
from 192.168.1.255   no answer
```

The fourth line is no mistake. Over IPv4 a sender may leave the checksum out and write
zero, and then nobody notices the flipped bit. `parse` does not tell you. If your data
must be right, look yourself: bytes 6 and 7 of `outer->payload` are both zero then.

Three of the refusals are there because anyone can write any source address:

- **A question shorter than the answer.** Otherwise a stranger asks in somebody else's
  name, and your device floods that machine with more than the stranger had to send. If
  your answers are longer, have the question filled up with zeros to the same length.
- **A question from the service's own port.** Two such services would take each other's
  answers for questions, and never stop. Against a service on another port this does not
  help: there, a byte in the data has to say whether it is a question or an answer.
- **A question from the address of everybody**, which the answer would go to.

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

`send` stands for your device, and is done with both pieces when it returns. One that
sends later needs both to stay as they are until then: `before` is gone with each turn of
this loop, and a picture that changes meanwhile no longer fits its checksum.

Many devices make the checksum themselves. If the datagram is in one piece, `finish` with
`true` as its last argument stores only the part that covers the addresses and the
length, and the device adds the rest. Tell the device so: a packet that leaves with only
this part is dropped by whoever gets it. `write_header` cannot do that.

## When it goes wrong

`parse` returns nothing, and never throws, when

- there are fewer than 8 bytes, or fewer than the header says;
- the length in the header is below 8;
- the checksum is wrong, if the last argument is `true`. That is also so when you give it
  other addresses than the packet's, or when the sender left the checksum to a device that
  never made it, as happens between programs on one machine.

It does not say which. Bytes after the datagram's end are left out of `payload`.

`finish` and `write_header` cannot fail, and check nothing. Two mistakes are yours to
avoid:

- **A buffer shorter than 8 bytes** is written past its end.
- **More than 65,535 bytes**, header included, do not fit the length field, which then
  silently holds a wrong number. An IPv4 packet has room for 65,507 bytes of data.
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
- `const auto inner = udp::parse(outer->payload, from, net.address, true); // its sum, too`
  breaks 2: `true` says nothing where it is read, a refusal has no reason, and nothing
  tells that no checksum was sent. Wanted: `udp::parse(*outer, ip::verify::yes, &why)`,
  and `inner->checked`.
- `udp::write_header(udp_part, 40000, 5004, me, screen, data);` breaks 4: a device that
  makes the checksum cannot take the data from where it lies. Wanted: the same with the
  part for the addresses alone, as `finish` has it.
- "The IPv6 pseudo-header" breaks 4: a program that speaks both writes the header for one
  of them by hand, as `netstack` does. Wanted: `finish` and `parse` for
  `io::ipv6_address`.
