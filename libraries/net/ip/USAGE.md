# ip: read, answer and make IP packets

A tunnel hands your program whole packets. A board has a network device and no system. A
tool wants to see what routers say. In each case bytes come in that a stranger wrote: a
header whose length may lie, a checksum, options that nobody has used for decades, a
packet in three pieces. This library takes them apart, says what is wrong with them, puts
pieces together, and writes the ones you send, for IPv4 and IPv6.

It decides nothing. A program on an operating system that wants to talk to another needs a
socket and none of this, and for a look at the way to a machine it has `ping` and
`traceroute`. For a stack that does the deciding, over the
same functions, there is [netstack](../netstack/README.md).

## A first program

The answer to a ping is the ping itself, with the ends swapped. This program gives it, and
the one who asks is Linux. A TUN device is a network interface on one side, and on the
other a file from which a program reads the packets sent there, one at a time, and into
which it writes its own:

<!-- example: examples/ip_ping.cpp -->
```cpp
// Answers pings. Linux hands it whole packets, through a TUN device, and gets the answers back.
#include <array>
#include <cstdio>
#include <fcntl.h>
#include <linux/if.h>
#include <linux/if_tun.h>
#include <span>
#include <sys/ioctl.h>
#include <unistd.h>
#include <vtr/ip/echo.hpp>

namespace ip = vtr::ip;

// Writes the answer to a ping of our address over the ping. Empty: it is something else.
std::span<std::byte> answer_ping(std::span<std::byte> packet, const ip::interface_config& net) {
  const auto outer = ip::parse(packet, ip::verify::yes);
  if (!outer || outer->h.destination != net.address || !net.can_answer(outer->h.source))
    return {};
  const auto ping = ip::parse_echo(*outer, ip::verify::yes);
  if (!ping || !ping->request)
    return {};
  const auto answer = ip::write_echo(packet, ip::reply_to(*ping), net.address, outer->h.source);
  return answer ? *answer : std::span<std::byte>{}; // it always fits: it is no longer than the ping
}

int main() {
  // A wire: one end is the network interface tun0 of Linux, the other is this file.
  const int wire = open("/dev/net/tun", O_RDWR);
  ifreq device{{"tun0"}, {}};
  device.ifr_flags = IFF_TUN | IFF_NO_PI; // whole IP packets, and nothing around them
  if (wire < 0 || ioctl(wire, TUNSETIFF, &device) < 0) {
    std::perror("tun0");
    return 1;
  }
  constexpr ip::interface_config net{.address = vtr::io::ipv4_address::from_octets(192, 0, 2, 2),
                                     .prefix_length = 24};
  std::puts("192.0.2.2 answers pings");
  std::fflush(stdout);

  std::array<std::byte, 1500> room;
  for (ssize_t size; (size = read(wire, room.data(), room.size())) > 0;) {
    const auto answer = answer_ping(std::span(room).first(static_cast<std::size_t>(size)), net);
    if (!answer.empty() && write(wire, answer.data(), answer.size()) < 0)
      std::perror("an answer is lost");
  }
  std::perror("tun0");
  return 1;
}
```

In a network that `unshare -rn` makes for one shell, you can try it without being root, if
your system has `/dev/net/tun` and allows such networks. In this repository
`tools/check.py build -p linux-gcc ip_ping` builds the program, in
`build/linux-gcc/vtr/ip`:

<!-- output: examples/ip_ping.out -->
```text
$ unshare -rn
# ip tuntap add dev tun0 mode tun
# ip address add 192.0.2.1/24 dev tun0
# ip link set tun0 up
# ./ip_ping &
192.0.2.2 answers pings
# ping -c 3 -i 0.2 192.0.2.2
PING 192.0.2.2 (192.0.2.2) 56(84) bytes of data.
64 bytes from 192.0.2.2: icmp_seq=1 ttl=64 time=... ms
64 bytes from 192.0.2.2: icmp_seq=2 ttl=64 time=... ms
64 bytes from 192.0.2.2: icmp_seq=3 ttl=64 time=... ms

--- 192.0.2.2 ping statistics ---
3 packets transmitted, 3 received, 0% packet loss, time ...ms
rtt min/avg/max/mdev = ... ms
```

`parse` checks the version, the lengths and the header's checksum, and cuts off what the
network added behind the packet. `parse_echo` looks at what is inside: whole, a ping or an
answer, and undamaged. What they return are views into your buffer, so the buffer must
outlive them. Both return a `std::expected`, and `describe` is the text of its error.

The checks in the middle are yours, because only you know your address. Anyone can write
any source address, so `can_answer` matters: it refuses those that no other machine can
have, and an answer to 192.0.2.255 would go to all. `request` matters too: two machines
that answer each other's answers never stop.

`write_echo` may write over the ping, because it moves the data first. It gets a buffer as
its limit and returns the part that it filled. All writers here do so, and refuse a buffer
that is too small.

A ping with more than 1472 bytes of data (`ping -s 2000`) gets no answer: it comes in
pieces, which `parse_echo` refuses. [The next program](#packets-in-pieces) puts them
together, and cuts its answer.

On a board, the packets come from a network driver in place of the file. An Ethernet port
gives frames, with a packet in each: [ethernet](../ethernet/USAGE.md#answer-a-ping) has
this program for one. Link `vtr::ip`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Find the way to a machine

Each router takes one off a packet's `ttl`, and the one that reaches zero drops it and
tells the sender. So a ping with `ttl` 1 names the first router, one with 2 the second:

<!-- example: examples/ip_way.cpp#ping -->
```cpp
// A ping that router number `hops` drops and reports, if there are so many on the way.
ip::written write_ping(std::span<std::byte> room, ipv4_address to, std::uint8_t hops) {
  return ip::write_echo(room, {.id = my_id, .sequence = hops}, me, to, {.ttl = hops});
}
```

<!-- example: examples/ip_way.cpp#loop -->
```cpp
for (std::uint8_t hops = 1; hops <= 30; ++hops) {
  const auto ping = write_ping(room, target, hops);
  if (!ping)
    break;
  const auto answer = net.carry(*ping); // empty: nothing came in time
  const auto found = read_answer(answer, target, hops);
  if (!found) {
    std::printf("%2d  no answer\n", hops);
    continue;
  }
  char who[16]{};
  vtr::io::format(found->who, who);
  std::printf("%2d  %s%s\n", hops, who, found->arrived ? ", arrived" : "");
  if (found->arrived || found->why != ip::icmp::time_exceeded)
    break; // there, or a router that knows no way
}
```

<!-- output: examples/ip_way.out -->
```text
 1  192.168.1.1
 2  no answer
 3  203.0.113.1
 4  203.0.113.9, arrived
```

`net` is a small internet of the example's own, whose second router keeps silent, as many
do. On a real one other packets come in meanwhile, so go on reading for a second, until
`read_answer` finds something.

The braces at the end of `write_echo` are an `ip::carriage`, which every writer takes. It
holds what is otherwise chosen for you: `ttl` 64, `tos` 0, and `dont_fragment`, so that no
router cuts the packet.

A router's answer is an ICMP error, which quotes the beginning of the packet that it is
about. `parse_error` finds the quote's parts, and `quoted_echo` the ping in it, with our
own number:

<!-- example: examples/ip_way.cpp#read -->
```cpp
struct finding {
  ipv4_address who;
  bool arrived;     // it is the target itself
  std::uint8_t why; // the ICMP type otherwise: 11 for a router on the way
};

// What a received packet says of our ping number `hops`; nothing if it is not about it.
std::optional<finding> read_answer(std::span<const std::byte> packet, ipv4_address to,
                                   std::uint8_t hops) {
  const auto outer = ip::parse(packet, ip::verify::yes);
  if (!outer || outer->h.destination != me)
    return {};
  if (const auto echo = ip::parse_echo(*outer, ip::verify::yes)) {
    if (!echo->request && outer->h.source == to && echo->id == my_id && echo->sequence == hops)
      return finding{to, true, 0};
    return {};
  }

  // An error quotes the beginning of the packet that it is about.
  const auto message = ip::carried_by(*outer, ip::proto::icmp);
  if (!message || ip::checksum(message->bytes) != 0)
    return {};
  const auto error = ip::icmp::parse_error(message->bytes, message->from);
  if (!error || (error->type != ip::icmp::time_exceeded && // the others are only advice
                 error->type != ip::icmp::dest_unreachable))
    return {};
  const auto ping = ip::quoted_echo(*error);
  if (error->original_source != me || error->original_destination != to || !ping ||
      !ping->request || ping->id != my_id || ping->sequence != hops)
    return {};
  return finding{error->reporter, false, error->type};
}
```

Anybody can send an error, so compare the quote with what you have sent before you believe
it. `carried_by` gives what a whole packet carries for one protocol, and is the way to read
any other that this library has no function for. It leaves the checksum in there to you.

The other errors are read the same way. A packet that is too big for a link comes back as
`dest_unreachable`, its `code` `icmp::fragmentation_needed`. Then `next_hop_mtu` is the
largest whole packet, header included, that would fit. Do not trust it blindly: an old
router says 0 (`icmp::plateau_below(error->quoted_length)` is the usual guess then), and a
stranger can say anything, so take only what is smaller than what you sent, and nothing
below 68. Some routers drop such a packet and say nothing at all.

## Packets in pieces

A packet that does not fit a link is cut, and its pieces come in any order, twice, or not
all. This one answers pings of any size. What comes in goes through a `reassembler`, cut
or not, which gives back whole packets:

<!-- example: examples/ip_ping_large.cpp#answer -->
```cpp
// Up to four packets at a time whose pieces have not all come, each of any size.
ip::reassembler<4, 65515> incoming;

// Writes the answer into `room` if `packet` is a ping of our address, or the piece that makes one
// whole. Empty: there is nothing to answer, or not yet.
std::span<std::byte> answer_ping(std::span<const std::byte> packet, std::span<std::byte> room) {
  const auto outer = ip::parse(packet, ip::verify::yes);
  if (!outer || outer->h.destination != net.address || !net.can_answer(outer->h.source))
    return {};
  const auto whole = incoming.add(*outer, now());
  if (!whole)
    return {};
  const auto ping = ip::parse_echo(*whole, ip::verify::yes);
  if (!ping || !ping->request)
    return {};
  const auto answer = ip::write_echo(room, ip::reply_to(*ping), net.address, whole->h.source);
  return answer.value_or(std::span<std::byte>{}); // the room is as large as any packet
}
```

`now()` is the time on `std::chrono::steady_clock`, as a `vtr::time::instant`. What goes
out goes through `pieces_of`. It is a loop over the pieces of a packet, here for a device
that takes 1500 bytes at a time, headers included:

<!-- example: examples/ip_ping_large.cpp#loop -->
```cpp
constexpr std::size_t mtu = 1500;                             // what tun0 takes at a time
auto id = static_cast<std::uint16_t>(std::random_device{}()); // of the next packet that is cut

static std::array<std::byte, 65535> room;
for (ssize_t size; (size = read(wire, room.data(), room.size())) > 0;) {
  const auto packet = std::span(room).first(static_cast<std::size_t>(size));
  const auto answer = answer_ping(packet, room);
  for (const std::span<std::byte> piece : ip::pieces_of(answer, mtu, id))
    if (write(wire, piece.data(), piece.size()) < 0)
      std::perror("a piece is lost");
  if (answer.size() > mtu)
    ++id;
}
```

<!-- output: examples/ip_ping_large.out -->
```text
$ unshare -rn
# ip tuntap add dev tun0 mode tun
# ip address add 192.0.2.1/24 dev tun0
# ip link set tun0 up
# ./ip_ping_large &
192.0.2.2 answers pings of any size
# ping -c 2 -i 0.2 -s 4000 192.0.2.2
PING 192.0.2.2 (192.0.2.2) 4000(4028) bytes of data.
4008 bytes from 192.0.2.2: icmp_seq=1 ttl=64 time=... ms
4008 bytes from 192.0.2.2: icmp_seq=2 ttl=64 time=... ms

--- 192.0.2.2 ping statistics ---
2 packets transmitted, 2 received, 0% packet loss, time ...ms
rtt min/avg/max/mdev = ... ms
# ping -c 1 -s 8000 192.0.2.2
PING 192.0.2.2 (192.0.2.2) 8000(8028) bytes of data.
8008 bytes from 192.0.2.2: icmp_seq=1 ttl=64 time=... ms

--- 192.0.2.2 ping statistics ---
1 packets transmitted, 1 received, 0% packet loss, time ...ms
rtt min/avg/max/mdev = ... ms
```

The whole program is [`ip_ping_large.cpp`](examples/ip_ping_large.cpp); the two are in
`<vtr/ip/reassembler.hpp>` and `<vtr/ip/pieces.hpp>`. An answer that fits is its own only
piece, unchanged, and an empty one has none, so the loop needs no case for either.

`pieces_of` copies nothing and takes no memory. Each piece lies in the packet itself, and
its header is written over the end of the piece before. So send a piece before the loop
goes on: `write` has copied it when it returns. A call that only begins to send, as with a
network card's ring or `io_uring`, still needs the bytes when the loop writes over them;
there, copy each piece first.

The number, `id`, is how the other end knows which pieces belong together. Two packets on
their way to one machine with the same number are mixed up, and a stranger who guesses the
number can slip in a piece. So the first is random, and the next one counts on. That keeps
out who never gets an answer; whoever may ping you sees the number, and knows the next.
Where that matters, count for each destination, each from a random start of its own.

Cut only what you have written. `pieces_of` clears "don't fragment", which the writers of
whole packets set unless you ask them not to. That is yours to decide, and never a
router's. A packet with options, or one that is a piece already, is a mistake of the
program, and stops it. IPv6 packets are not cut by this library.

Send less at once where you have the choice: when one piece is lost, the whole packet is.

The rest of this section is about the pieces that come in. Here they come in an order that
a network seldom shows:

<!-- example: examples/ip_pieces.cpp#reassembler -->
```cpp
ip::reassembler<4, 4096> pieces; // up to four packets at a time, of 4096 bytes of data each

const auto hear = [&](const char* what, std::span<const std::byte> packet) {
  const auto outer = ip::parse(packet, ip::verify::yes);
  if (!outer)
    return;
  if (const auto got = pieces.add(*outer, now)) // a whole packet comes back as it is
    std::printf("%s: %zu bytes from %u.%u.%u.%u\n", what, got->payload.size(),
                got->h.source.octet(0), got->h.source.octet(1), got->h.source.octet(2),
                got->h.source.octet(3));
  else
    std::printf("%s: not whole\n", what);
};
```

<!-- output: examples/ip_pieces.out -->
```text
the last piece: not whole
the first: not whole
the first again: not whole
the middle: 3000 bytes from 192.168.1.7
another packet: not whole
a piece that writes over it: not whole
the right one again: not whole
and the rest: not whole
a third packet: not whole
its end, too late: not whole
one that was never cut: 3000 bytes from 192.168.1.7
1 whole, 1 spoiled, 1 given up
over IPv6: 60000 bytes, as sent
```

What comes back is a packet like one that was never cut, for `udp::parse`, `tcp::parse` or
`parse_echo`. It is good until the next `add`. `now` is the time, a `vtr::time::instant`
from a clock that never goes back. There is no timer to call: a packet that is not whole
after a minute is given up at the next `add`. The counts are of packets that came in
pieces, so the one that was never cut is not among them.

What costs something here is not the pieces but the waiting. The reassembler has all its
memory inside itself, here four times 4096 bytes and about 180 more for each, and
allocates nothing. The one that answered pings of any size holds 262 KB, so it is a global
and not on the stack. A stranger can send first pieces only, and each holds a place. So
when all are taken, a sender who has half of them loses his own oldest, and else the
oldest of all goes. A stranger who writes many source addresses still pushes out the
others. Take pieces only if you must.

A piece that would write over other data spoils its packet, and what still comes of it is
thrown away: programs that took such pieces have been tricked into seeing another packet
than their firewall did. That is RFC 5722's rule for IPv6, and this library's for both.

A packet may have up to 65,515 bytes of data. For large ones the memory inside the object
is a waste, so it can come from elsewhere, for the time that a packet needs it. The program
names the place, three functions, and here it takes up to eight packets of IPv6:

<!-- example: examples/ip_pieces.cpp#store -->
```cpp
// Takes 64 KiB from the heap for a packet that has begun, and gives them back when it is over.
struct from_heap {
  using buffer = std::unique_ptr<std::byte[]>;
  static constexpr std::size_t size = 65536;

  // For the packet in this place, 0 to 7; nothing if there is no memory now.
  std::optional<buffer> acquire(std::size_t /*place*/) noexcept {
    buffer b(new (std::nothrow) std::byte[size]);
    return b ? std::optional(std::move(b)) : std::nullopt;
  }
  std::span<std::byte> bytes(buffer& b) noexcept { return {b.get(), size}; }
  void release(buffer& b) noexcept { b.reset(); }
};
using large_pieces = ip::v6::reassembler_in<from_heap, 8>;
```

A stack that has a pool of buffers gives those out in the same way. A piece for which there
is no memory is lost, and counted in `stats().no_memory`.

What has arrived of one packet may lie in up to eight places with gaps between them. More
is refused, and the packet is spoiled.

## The same for IPv6

A device that can be reached over IPv6 answers two questions, both of them ICMPv6
messages: "who has this address?", and the ping:

<!-- example: examples/ip_six.cpp#answer -->
```cpp
// Writes the answer to `packet` into `room`. An error, or nothing in it: do not answer.
ip::written answer(std::span<const std::byte> packet, std::span<std::byte> room) {
  const auto outer = v6::parse(packet);
  if (!outer)
    return std::unexpected(outer.error());
  const ipv6_address from = outer->h.source;

  // "Who has this address?" goes to a group that our address belongs to. No extension header
  // stands before it, for neighbours do not send any.
  if (outer->h.next_header == v6::next::icmp6) {
    const auto asked = icmp6::nd::parse_ns(outer->h, outer->payload); // checks its sum, too
    if (asked && asked->target == me)
      return icmp6::nd::write_reply(room, *asked, from, my_mac);
  }

  const auto ping = ip::parse_echo(*outer, ip::verify::yes);
  if (!ping)
    return std::unexpected(ping.error());
  if (!ping->request || outer->h.destination != me || !v6::can_answer(from, me))
    return std::span<std::byte>{};
  return ip::write_echo(room, ip::reply_to(*ping), me, from);
}
```

<!-- output: examples/ip_six.out -->
```text
who has it?: type 136 to fe80::7
may I have it?: type 136 to ff02::1
ping: type 129 to fe80::7
ping with options: type 129 to fe80::7
a bit flipped: the packet was damaged on its way, or its sender made no checksum
```

`parse_echo` and `write_echo` are the same names as for IPv4. In IPv6 other headers can
stand between the packet's header and the message, and `parse_echo` steps over those that a
host may ignore, as the fourth line shows. If you want to report one that it may not
ignore, `v6::walk` says what the report has to name.

`parse_ns` takes this question alone, with its length, its checksum and the hop limit
right, and `parse_na`, `parse_ra` and `parse_redirect` do the same for theirs. Type 136 is
the neighbour's answer, 129 the ping's.

On a wire, this function is not enough to be found. The network card must pass on what
goes to the group `ipv6_address::solicited_node(me)`, and some switches want to be told
that you are in it (`icmp6::mld`). The answer goes to the machine whose MAC address the
question carries, in `asked->opts.source_link_layer`, and to a group's own address if it
goes to a group (`mac_address::for_ipv6_multicast`). And before a device uses an address,
it asks whether somebody has it.

## When it goes wrong

Nothing here throws or allocates. What reads or writes a whole packet returns a
`std::expected` whose error is an `ip::error`, the same type for this library, `udp`, `tcp`
and `ethernet`, and `ip::describe(error)` is its text.

| `ip::error` | What it is |
|---|---|
| `truncated` | shorter than its header |
| `bad_version` | the other IP, or no IP at all |
| `bad_header_length`, `bad_length` | a length that does not fit what is there |
| `bad_checksum` | a byte changed on the way |
| `bad_options`, `source_route` | IPv4 options or IPv6 headers that nobody can follow, or that want to choose the packet's way |
| `fragment` | a piece: give it to a `reassembler` |
| `other_protocol`, `not_an_echo` | in order, but not what you asked for |
| `no_room`, `too_long` | from a writer: your buffer is too small, or the data is larger than any packet |

`ip::parse` alone does not look at everything: a piece of a packet is a packet to it, and
so is one with odd options. `parse_echo`, `carried_by`, `udp::parse` and `tcp::parse` refuse
both. Go through one of them and never through `payload` directly.

Underneath are the functions that write one header, `ip::write`, `v6::write`,
`icmp::seal`. They check nothing: they need room for what they write, and believe
`total_length`. You need them only for what no whole-packet function covers, as a header
with options.

## Testing your program

A test is a packet in an array, as in the examples: write a good one, break one thing, and
look at the answer. The bench of `ip_way.cpp` is a whole internet in twenty lines,
silent router included. To see the packets of a real network, `tcpdump -x` prints their
bytes.

For the parsers themselves you need no tests of random bytes: this repository has them
([README](README.md#verification)). Your own function that takes the parsed packet does
need them.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Answer pings, trace a way, or read what a tunnel brings. Tests have Linux's own `ping` ask
the first two programs on this page; the other examples meet only packets that this
library wrote. The network stack of this repository uses the parsers and writers of single
headers underneath, in images that serve web pages; the functions for whole packets and
the `reassembler` have their own tests, and no image uses them yet. It does not cut IPv6
packets into pieces for you, and it does not route.

- Held by the release check: `vtr/ip/ipv4.hpp interface_config`.
- Held by the release check: `tests/ipv6_test.cpp`.
