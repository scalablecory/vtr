# udp: datagrams made and read without a socket

A door sensor has one line to say, and its processor has a network port but no operating
system. A tunnel gets whole packets and has to know what is in them. Both need the eight
bytes that UDP puts before the data, and the checksum in them, which covers addresses from
another header. This library writes the whole packet around your data and reads one that
came in, for IPv4 and IPv6 alike.

If your program runs on an operating system and wants to send a datagram, use a socket:
that is three calls, and the system does the rest. For sockets without an operating
system there is [netstack](../netstack/README.md), which uses this library.

## A first program

One line of a log becomes a whole packet, for a log server at 192.168.1.2 and then for one
with an IPv6 address:

<!-- example: examples/udp_report.cpp -->
```cpp
// Makes one line of a log into a whole IP packet: no socket, no operating system.
#include <array>
#include <cstdio>
#include <span>
#include <vtr/udp/packet.hpp>

namespace ip = vtr::ip;
namespace udp = vtr::udp;
using vtr::io::ipv4_address;
using vtr::io::ipv6_address;

void show(const ip::written& packet) {
  if (!packet) {
    std::printf("no packet: %s\n", ip::describe(packet.error()));
    return;
  }
  for (std::size_t i = 0; i < packet->size(); ++i)
    std::printf("%02x%s", std::to_integer<unsigned>((*packet)[i]),
                i % 16 == 15 || i + 1 == packet->size() ? "\n" : " ");
}

int main() {
  constexpr auto cellar = ipv4_address::from_octets(192, 168, 1, 20);
  constexpr auto log_server = ipv4_address::from_octets(192, 168, 1, 2);
  std::array<std::byte, 1500> room; // what Ethernet carries in one frame

  show(udp::write_packet(room, {cellar, 40000}, {log_server, 514}, "<14>cellar: door open"));

  constexpr auto cellar6 = ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x20);
  constexpr auto log_server6 = ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 2);
  show(udp::write_packet(room, {cellar6, 40000}, {log_server6, 514}, "<14>cellar: door open"));

  show(udp::write_packet(std::span(room).first(40), {cellar, 40000}, {log_server, 514},
                         "<14>cellar: door open"));
}
```

<!-- output: examples/udp_report.out -->
```text
45 00 00 31 00 00 40 00 40 11 b7 55 c0 a8 01 14
c0 a8 01 02 9c 40 02 02 00 1d 2f 80 3c 31 34 3e
63 65 6c 6c 61 72 3a 20 64 6f 6f 72 20 6f 70 65
6e
60 00 00 00 00 1d 11 40 fe 80 00 00 00 00 00 00
00 00 00 00 00 00 00 20 fe 80 00 00 00 00 00 00
00 00 00 00 00 00 00 02 9c 40 02 02 00 1d b5 c3
3c 31 34 3e 63 65 6c 6c 61 72 3a 20 64 6f 6f 72
20 6f 70 65 6e
no packet: the packet does not fit into its buffer: send less at once, or use a larger buffer
```

`write_packet` takes the memory to write into, where the datagram is from and to, and the
data, which may be text or bytes. It returns the part of the memory that it filled, or an
`ip::error` that says why there is none; the last call shows one. The memory is the limit,
so a buffer of 1500 bytes never gives a packet that Ethernet cannot carry.

An address and a port together are an endpoint, the type that sockets take as well. Two
IPv4 ones make an IPv4 packet, two IPv6 ones an IPv6 packet. Include
`<vtr/udp/packet.hpp>` and link `vtr::udp`, which brings [ip](../ip/USAGE.md).

A tunnel takes these bytes as they are. On Ethernet, 14 more go in front:
[ethernet](../ethernet/USAGE.md) writes them, and finds out whose address belongs there.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Answer whoever asks

A thermometer at port 7007 answers each question with its reading. `net` is the device's
own address and mask, `service` that address with the port:

<!-- example: examples/udp_answer.cpp#answer -->
```cpp
// Writes the answer to `packet` into `room`, which may be the packet itself. Empty: it is not
// for our service, or not fit to be answered.
std::span<std::byte> answer(std::span<const std::byte> packet, std::span<std::byte> room) {
  constexpr std::string_view text = "21.5 C";
  const auto outer = ip::parse(packet, ip::verify::yes);
  if (!outer)
    return {};
  const auto asked = udp::parse(*outer, ip::verify::yes);
  if (!asked || asked->to != service || asked->from.port() == 0)
    return {};
  if (!net.can_answer(asked->from.address()) || asked->from.port() == service.port())
    return {}; // everybody, nobody, or the answer of another service like this one
  if (text.size() > asked->payload.size()) // a forged sender must not get more than was sent
    return {};
  const auto sent = udp::write_packet(room, asked->to, asked->from, text);
  return sent ? *sent : std::span<std::byte>{};
}
```

`udp::parse` gives the two ends, `from` and `to`, and the data, a view into the packet. The
answer goes from `to` to `from`. It may be written over the question, because the data is
moved before anything else is written; the views into the question are then no longer good.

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

The fourth line is no mistake. Over IPv4 a sender may leave the checksum out, and then
nobody notices the flipped bit. `asked->checked` is false for such a datagram; look at it
if your data must be right. Over IPv6 a datagram without a checksum is refused.

Three of the refusals are there because anyone can write any source address:

- **A question shorter than the answer.** Otherwise a stranger asks in somebody else's
  name, and your device floods that machine with more than the stranger had to send. If
  your answers are longer, have the question filled up with zeros to the same length.
- **A question from the service's own port.** Two such services would take each other's
  answers for questions, and never stop. Against a service on another port this does not
  help: there, a byte in the data has to say whether it is a question or an answer.
- **A question from an address that no other machine can have,** such as everybody's. That
  is `can_answer`.

## Send from where the data lies

A camera's picture is in memory already, and the network device can take a packet in two
pieces. `write_headers` reads the data for the checksum and writes only what goes before
it:

<!-- example: examples/udp_in_place.cpp#send -->
```cpp
std::array<std::byte, 64> room;
for (std::span<const std::byte> rest = picture; !rest.empty();) {
  const auto block = rest.first(std::min<std::size_t>(rest.size(), 1472)); // fits one frame
  if (const auto headers = udp::write_headers(room, me, screen, block))
    send(*headers, block); // two pieces, one packet
  rest = rest.subspan(block.size());
}
```

<!-- output: examples/udp_in_place.out -->
```text
1500 bytes on the wire: as sent
1500 bytes on the wire: as sent
1084 bytes on the wire: as sent
```

`send` stands for your device, and is done with both pieces when it returns. One that
sends later needs both to stay as they are until then: `room` is written again in each
turn of this loop, and a picture that changes meanwhile no longer fits its checksum.

Many devices make the checksum themselves. Give `{.offload = ip::offload::yes}` as the
last argument, to `write_packet` or `write_headers`. The data is then not read, and only
the part that covers the addresses and the length is stored; the device adds the rest.
Tell the device so: a packet that leaves with only this part is dropped by whoever gets
it.

That last argument is an `ip::carriage`, and holds what is otherwise chosen for you: 64 for
`ttl`, 0 for `tos`, and a packet that no router may cut.

## When it goes wrong

Nothing throws or allocates. Both ways return a `std::expected`, and `ip::describe(error)`
is its text. What `udp::parse` says beside the refusals of [ip](../ip/USAGE.md):

| `ip::error` | What it is |
|---|---|
| `other_protocol` | not a datagram |
| `fragment` | a piece of one: [put it together](../ip/USAGE.md#put-the-pieces-together) first |
| `truncated`, `bad_length` | shorter than its header, or than the header says |
| `bad_checksum` | damaged on the way. Also a sender who left the sum to a device that never made it, as happens between programs on one machine |

The writers say `no_room` when the packet does not fit into your memory, and `too_long`
when it would not fit into any: IPv4 has room for 65,507 bytes of data. Most networks want
far less, 1472 in one Ethernet frame, or 1452 over IPv6. More must be cut into fragments,
which this library does not do. The memory is as it was after a refusal.

UDP itself promises nothing: a datagram may be lost, come twice or come late, and the
sender is not told.

## Testing your program

There is nothing to replace. A packet is an array of bytes, so a test makes one with
`write_packet`, changes what it wants to be wrong, and calls the function.
`udp_answer.cpp` is such a test: its `question` is the phone's packet, in which it then
flips a bit.

Both sides of that test come from this library, and would agree on a mistake. The first
example's IPv4 bytes were computed a second time by a short Python program; for your own
format, save a packet and let `tcpdump -vv -r` or Wireshark read it.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Write a sensor, a beacon or a tunnel with it. The network stack of this repository sends
and receives its IPv4 datagrams through the older calls in `<vtr/udp/udp.hpp>`; the ones on
this page have their own tests, and no image uses them yet. It does not cut a large
datagram into fragments, and it always makes a checksum.
