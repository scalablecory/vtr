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

Each line that this program reads becomes a whole packet, for a log server at 192.0.2.1
and then for one with an IPv6 address. The packets go into a TUN device, which is a file
for the program, and for Linux a network interface from which they come in:

<!-- example: examples/udp_report.cpp -->
```cpp
// Sends each line that it reads to two log servers, one over IPv4 and one over IPv6. It has no
// socket: it writes whole packets into a TUN device, and Linux gets them as from a wire.
#include <array>
#include <cstdio>
#include <fcntl.h>
#include <iostream>
#include <linux/if.h>
#include <linux/if_tun.h>
#include <string>
#include <sys/ioctl.h>
#include <unistd.h>
#include <vtr/udp/packet.hpp>

namespace ip = vtr::ip;
namespace udp = vtr::udp;
using vtr::io::ipv4_address;
using vtr::io::ipv6_address;

bool send(int wire, const ip::written& packet) {
  if (!packet)
    return std::printf("not sent: %s\n", ip::describe(packet.error())), false;
  if (write(wire, packet->data(), packet->size()) < 0)
    return std::perror("not sent"), false;
  return true;
}

int main() {
  const int wire = open("/dev/net/tun", O_RDWR);
  ifreq device{{"tun0"}, {}};
  device.ifr_flags = IFF_TUN | IFF_NO_PI; // whole IP packets, and nothing around them
  if (wire < 0 || ioctl(wire, TUNSETIFF, &device) < 0) {
    std::perror("tun0");
    return 1;
  }
  constexpr auto cellar = ipv4_address::from_octets(192, 0, 2, 20);
  constexpr auto server = ipv4_address::from_octets(192, 0, 2, 1);
  constexpr auto cellar6 = ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 0x20);
  constexpr auto server6 = ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 1);

  std::array<std::byte, 1500> room; // the longest packet that the wire takes
  bool all = true;                  // left for the wire; whether they arrive, nobody says
  for (std::string line; std::getline(std::cin, line);) {
    line = "<14>cellar: " + line + "\n"; // 14: from a program, for information
    all &= send(wire, udp::write_packet(room, {cellar, 40000}, {server, 514}, line));
    all &= send(wire, udp::write_packet(room, {cellar6, 40000}, {server6, 514}, line));
  }
  return all ? 0 : 1;
}
```

The log servers are two `nc`, OpenBSD's netcat, with ordinary sockets of Linux. `-d` keeps
them away from the keyboard, which would stop them in the background. In a network that
`unshare -rn` makes for one shell, you can try it without being root, if your system has
`/dev/net/tun` and allows such networks. In this repository the program is the target
`udp_report`; go to where it was built:

<!-- output: examples/udp_report.out -->
```text
$ unshare -rn
# ip tuntap add dev tun0 mode tun
# ip address add 192.0.2.1/24 dev tun0
# ip address add 2001:db8::1/64 dev tun0
# ip link set tun0 up
# nc -dul 192.0.2.1 514 &
# nc -dul 2001:db8::1 514 &
# echo "door open" | ./udp_report
<14>cellar: door open
<14>cellar: door open
# seq -s , 500 | ./udp_report || echo "it says so in its exit status"
not sent: the packet does not fit into its buffer: send less at once, or use a larger buffer
not sent: the packet does not fit into its buffer: send less at once, or use a larger buffer
it says so in its exit status
```

Each server prints the line once: one got it over IPv4, the other over IPv6.

`write_packet` takes the memory to write into, where the datagram is from and to, and the
data, which may be text or bytes. It returns the part of the memory that it filled, or an
`ip::error` that says why there is none: the numbers up to 500 in one line are too long.
The memory is the limit, so a buffer of 1500 bytes never gives a packet that Ethernet
cannot carry.

An address and a port together are an endpoint, the type that sockets take as well. Two
IPv4 ones make an IPv4 packet, two IPv6 ones an IPv6 packet. Include
`<vtr/udp/packet.hpp>` and link `vtr::udp`, which brings [ip](../ip/USAGE.md).

A tunnel takes such packets as they are, like the TUN device. On Ethernet, 14 bytes more
go in front: [ethernet](../ethernet/USAGE.md) writes them, and finds out whose address
belongs there.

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

`udp::parse` gives the two ends, `from` and `to`, and the data, a view into the packet.
The answer goes from `to` to `from`. It may be written over the question, because the data
is moved before anything else is written; the views into the question are then no longer
good. Port 0 means that the sender wants no answer. The loop that reads packets from a
device and writes the answers back is in [ip](../ip/USAGE.md#a-first-program).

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
turn of this loop, and a picture that changes meanwhile no longer fits its checksum. Real
blocks also need a number each in front, since they may be lost or change places.

Many devices make the checksum themselves. Give `{.offload = ip::offload::yes}` as the
last argument, to `write_packet` or `write_headers`. The data is then not read, and only
the part that covers the addresses and the length is stored; the device adds the rest.
Tell the device so: a packet that leaves with only this part is dropped by whoever gets
it.

That last argument is an `ip::carriage`, and holds what is otherwise chosen for you: 64 for
`ttl`, 0 for `tos`, and a packet that no router may cut.

## When it goes wrong

Nothing throws or allocates. `parse` and the writers return a `std::expected`, and
`ip::describe(error)` is the text of its error. What `udp::parse` says beside the refusals
of [ip](../ip/USAGE.md):

| `ip::error` | What it is |
|---|---|
| `other_protocol` | not a datagram |
| `fragment` | a piece of one: [put it together](../ip/USAGE.md#packets-in-pieces) first |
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

Both sides of that test come from this library, and would agree on a mistake. So let
somebody else read your packets as well: Linux's sockets behind a TUN device, as in the
first program, get nothing if a length or a checksum is wrong, and `tcpdump -vvni tun0`
says what it sees.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Write a sensor, a beacon or a tunnel with it. A test has Linux's sockets take what the
first program on this page sends, over IPv4 and IPv6. The network stack of this repository
sends and receives its IPv4 datagrams through the older calls in `<vtr/udp/udp.hpp>`; the
ones on this page have their own tests, and no image uses them yet. It does not cut a
large datagram into fragments, and it cannot leave the checksum out, as IPv4 would allow.
