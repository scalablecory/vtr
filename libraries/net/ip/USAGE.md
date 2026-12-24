# ip: read, answer and make IP packets

A tunnel hands your program whole packets. A board has a network device and no system. A
tool wants to see what routers say. In each case bytes come in that a stranger wrote: a
header whose length may lie, a checksum, options that nobody has used for decades, a
packet in three pieces. This library takes them apart and tells you whether they hold
together, for IPv4 and IPv6, and writes the ones you send.

It decides nothing. A program on an operating system that wants to talk to another needs a
socket and none of this, and for a look at the way to a machine it has `ping` and
`traceroute`. For a stack that does the deciding, over the
same functions, there is [netstack](../netstack/README.md).

## A first program

The answer to a ping is the ping itself, with the ends swapped:

<!-- example: examples/ip_ping.cpp -->
```cpp
// Answers a ping: a packet comes in, and goes back out changed into its answer.
#include <array>
#include <cstdio>
#include <span>
#include <vtr/ip/ipv4.hpp>

namespace ip = vtr::ip;
using vtr::io::ipv4_address;

// Writes the type and the checksum of an ICMP message whose other bytes are in place.
void finish_icmp(std::span<std::byte> message, std::uint8_t type) {
  message[0] = std::byte{type};
  message[2] = message[3] = std::byte{0};
  vtr::store_be16(message.data() + 2, ip::checksum(message));
}

// Whether another machine can have this address. An answer to one that cannot goes to
// everybody, or to ourselves.
bool is_a_machine(ipv4_address from, const ip::interface_config& net) {
  const auto first = from.octet(0);
  if (first == 0 || first == 127 || first >= 224 || from == net.address)
    return false;
  return net.prefix_length >= 31 || from != net.subnet_broadcast();
}

// Turns a ping of our address into the answer, in place. False: it is something else.
bool answer_ping(std::span<std::byte> packet, const ip::interface_config& net) {
  const auto got = ip::parse(packet, true); // true: check the header's sum
  if (!got || got->h.destination != net.address || got->h.protocol != ip::proto::icmp)
    return false;
  if (got->h.is_fragment() || !got->options.empty() || !is_a_machine(got->h.source, net))
    return false;

  const auto message = packet.subspan(got->h.header_length, got->payload.size());
  if (message.size() < ip::icmp::header_size || ip::checksum(message) != 0 ||
      message[0] != std::byte{ip::icmp::echo_request})
    return false;
  finish_icmp(message, ip::icmp::echo_reply);

  ip::header back = got->h;
  back.source = got->h.destination;
  back.destination = got->h.source;
  back.ttl = 64;
  ip::write(packet, back);
  return true;
}

void show(std::span<const std::byte> packet) {
  const auto got = ip::parse(packet, true);
  char from[16]{}, to[16]{};
  vtr::io::format(got->h.source, from);
  vtr::io::format(got->h.destination, to);
  std::printf("%s > %s: type %d, %zu bytes, ttl %d\n", from, to,
              std::to_integer<int>(got->payload[0]), got->payload.size(), got->h.ttl);
}

int main() {
  constexpr ip::interface_config net{.address = ipv4_address::from_octets(192, 168, 1, 20),
                                     .prefix_length = 24};
  constexpr auto phone = ipv4_address::from_octets(192, 168, 1, 7);
  // The bench: a packet of 56 bytes behind the headers, as a phone's ping has them.
  const auto from = [&](ipv4_address source, std::uint8_t type) {
    std::array<std::byte, 84> packet{};
    finish_icmp(std::span(packet).subspan(ip::header_size), type);
    ip::write(packet, {.total_length = packet.size(),
                       .protocol = ip::proto::icmp,
                       .source = source,
                       .destination = net.address});
    return packet;
  };

  auto ping = from(phone, ip::icmp::echo_request);
  show(ping);
  if (!answer_ping(ping, net))
    return 1;
  show(ping);

  auto answer = from(phone, ip::icmp::echo_reply);
  std::printf("an answer: %s\n", answer_ping(answer, net) ? "answered" : "left alone");
  auto everyone = from(net.subnet_broadcast(), ip::icmp::echo_request);
  std::printf("a ping \"from\" 192.168.1.255: %s\n",
              answer_ping(everyone, net) ? "answered" : "left alone");
}
```

<!-- output: examples/ip_ping.out -->
```text
192.168.1.7 > 192.168.1.20: type 8, 64 bytes, ttl 64
192.168.1.20 > 192.168.1.7: type 0, 64 bytes, ttl 64
an answer: left alone
a ping "from" 192.168.1.255: left alone
```

`parse` checks the version, the lengths and the header's checksum, and cuts off what the
network added behind the packet. `payload` is a view into your buffer, so the buffer must
outlive it. The checks in the middle are yours, because only you know your address. Anyone
can write any source address, so the last two matter: two machines that answer answers
never stop, and an answer to 192.168.1.255 goes to all.

With this function behind a virtual network device, Linux's own `ping` gets its answers.
What a frame on a wire needs besides is in [ethernet](../ethernet/USAGE.md). Link
`vtr::ip`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Find the way to a machine

Each router takes one off a packet's `ttl`, and the one that reaches zero drops it and
tells the sender. So a ping with `ttl` 1 names the first router, one with 2 the second:

<!-- example: examples/ip_way.cpp#ping -->
```cpp
// A ping that router number `hops` drops and reports, if there are so many on the way.
ping make_ping(ipv4_address to, std::uint8_t hops) {
  ping packet{};
  const auto message = std::span(packet).subspan(ip::header_size);
  message[0] = std::byte{ip::icmp::echo_request};
  vtr::store_be16(message.data() + 4, my_id);
  vtr::store_be16(message.data() + 6, hops); // its number, which comes back
  vtr::store_be16(message.data() + 2, ip::checksum(message));
  ip::write(packet, {.total_length = packet.size(),
                     .ttl = hops,
                     .protocol = ip::proto::icmp,
                     .source = me,
                     .destination = to});
  return packet;
}
```

<!-- example: examples/ip_way.cpp#loop -->
```cpp
for (std::uint8_t hops = 1; hops <= 30; ++hops) {
  const auto answer = net.carry(make_ping(target, hops)); // empty: nothing came in time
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

A router's answer is an ICMP error, which quotes the beginning of the packet that it is
about. `parse_error` finds the quote's parts. `transport` is what stood behind the IP
header, 8 bytes or more, and there our own number is again:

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
  const auto got = ip::parse(packet, true);
  if (!got || got->h.destination != me || got->h.protocol != ip::proto::icmp ||
      got->h.is_fragment() || ip::checksum(got->payload) != 0)
    return {};
  const auto is_ours = [&](std::span<const std::byte> message) {
    return vtr::load_be16(message.data() + 4) == my_id &&
           vtr::load_be16(message.data() + 6) == hops;
  };

  // An error quotes our packet's beginning, and 8 bytes or more of what was in it.
  if (const auto error = ip::icmp::parse_error(got->payload, got->h.source)) {
    if (error->type != ip::icmp::time_exceeded && error->type != ip::icmp::dest_unreachable)
      return {}; // only advice: the ping went on
    if (error->original_source != me || error->original_destination != to ||
        error->protocol != ip::proto::icmp || !is_ours(error->transport))
      return {};
    return finding{error->reporter, false, error->type};
  }
  if (got->payload.size() >= ip::icmp::header_size && got->h.source == to &&
      got->payload[0] == std::byte{ip::icmp::echo_reply} && is_ours(got->payload))
    return finding{got->h.source, true, 0};
  return {};
}
```

Anybody can send an error, so compare the quote with what you have sent before you believe
it. `parse_error` does not check the ICMP checksum, and the function above does.

The other errors are read the same way. A packet that you write with `.dont_fragment =
true` and that is too big for a link comes back as `dest_unreachable`, its `code`
`icmp::fragmentation_needed`. Then `next_hop_mtu` is the largest whole packet, header
included, that would fit. Do not trust it blindly: an old router says 0
(`icmp::plateau_below(error->quoted_length)` is the usual guess then), and a stranger can
say anything, so take only what is smaller than what you sent, and nothing below 68. Some
routers drop such a packet and say nothing at all.

## Put the pieces together

A packet that does not fit a link is cut into pieces, which come in any order, twice, or
not all. `fragment_tracker` knows which bytes of one packet are there. The buffer, the
time limit and which piece belongs to which packet are the caller's:

<!-- example: examples/ip_pieces.cpp#collector -->
```cpp
// Collects the pieces of up to four packets at a time, of 4096 bytes of data at most.
class collector {
public:
  // Takes a piece. Returns the packet's data when that was the last one missing, valid
  // until the next call; empty otherwise.
  std::span<const std::byte> add(const ip::parsed& piece, instant now) {
    slot& s = slot_for(piece.h, now);
    if (s.spoiled)
      return {};
    const auto result =
        s.pieces.add(s.data, piece.h.fragment_offset * 8u, piece.payload, piece.h.more_fragments);
    using enum ip::fragment_tracker::result;
    if (result == complete) {
      s.free = true;
      return std::span(s.data).first(s.pieces.payload_length());
    }
    s.spoiled = result != incomplete; // too big, or two pieces that contradict each other
    return {};
  }

private:
  struct slot {
    bool free = true;
    bool spoiled = false; // takes the packet's other pieces, and forgets them
    ip::header head;      // of its first piece to come
    instant until;
    ip::fragment_tracker pieces;
    std::array<std::byte, 4096> data;
  };

  slot& slot_for(const ip::header& h, instant now) {
    for (slot& s : slots_)
      if (!s.free && now < s.until && s.head.id == h.id && s.head.source == h.source &&
          s.head.destination == h.destination && s.head.protocol == h.protocol)
        return s;
    // A free slot, or one whose time is over, or the oldest.
    slot& s = *std::ranges::min_element(
        slots_, {}, [](const slot& x) { return x.free ? instant::min() : x.until; });
    s.free = s.spoiled = false;
    s.head = h;
    s.until = now + vtr::time::seconds(30);
    s.pieces.reset();
    return s;
  }
  std::array<slot, 4> slots_;
};
```

<!-- output: examples/ip_pieces.out -->
```text
the last piece: not whole
the first: not whole
the first again: not whole
the middle: 3000 bytes, as sent
another packet: not whole
a piece that writes over it: not whole
the right one again: not whole
and the rest: not whole
a third packet: not whole
its end, too late: not whole
```

What costs something here is not the pieces but the waiting. A stranger can send first
pieces only, and each holds a slot for 30 seconds. So there is a fixed number of slots,
and the oldest gives way, which means that four small packets from a stranger lose you a
real one. Take pieces only if you must.

A piece that would write over other data spoils its packet, and what still comes of it is
thrown away: programs that took such pieces have been tricked into seeing another packet
than their firewall did.

A packet may have up to 65,515 bytes of data behind its header. What has arrived of it may
lie in up to eight places with gaps between them. More is refused (`too_big`,
`too_many_holes`).

## The same for IPv6

A device that can be reached over IPv6 answers two questions, both of them ICMPv6
messages: "who has this address?", and the ping:

<!-- example: examples/ip_six.cpp#answer -->
```cpp
// Writes the answer to `packet` into `room` and returns it; empty if there is none, or if
// `room` is too small. As many bytes as the packet has are enough, but at least 72.
std::span<std::byte> answer(std::span<const std::byte> packet, std::span<std::byte> room) {
  const auto got = v6::parse(packet);
  if (!got || got->h.source.is_multicast() || got->h.source.is_loopback() || got->h.source == me)
    return {};
  const auto inside = v6::walk(*got, nullptr); // past the extension headers
  if (!inside || inside->protocol != v6::next::icmp6 || inside->upper.empty() ||
      room.size() < v6::header_size + 32) // 32: the answer to the first question
    return {};
  const ipv6_address from = got->h.source;
  const auto message = inside->upper;
  const auto out = room.subspan(v6::header_size);

  // "Who has this address?" goes to a group that our address belongs to.
  if (message[0] == std::byte{icmp6::type::neighbor_solicitation}) {
    const auto asked = icmp6::nd::parse_ns(got->h, message);
    if (!asked || asked->target != me || inside->fragment) // nobody sends this in pieces
      return {};
    const bool nobody = from.is_any(); // asked by one who wants to take the address
    const auto size = icmp6::nd::write_na(out, me, !nobody, true, my_mac);
    return finish(room, size, me, nobody ? ipv6_address::all_nodes() : from);
  }

  if (got->h.destination != me || from.is_any() || message.size() < icmp6::header_size ||
      message.size() > out.size() || icmp6::verify(from, me, message) != 0 ||
      message[0] != std::byte{icmp6::type::echo_request})
    return {};
  std::ranges::copy(message, out.begin());
  out[0] = std::byte{icmp6::type::echo_reply};
  out[2] = out[3] = std::byte{0};
  return finish(room, message.size(), me, from);
}
```

<!-- example: examples/ip_six.cpp#finish -->
```cpp
// Finishes the packet in `room`, whose ICMPv6 message of `size` bytes is in place.
std::span<std::byte> finish(std::span<std::byte> room, std::size_t size, ipv6_address from,
                            ipv6_address to) {
  icmp6::seal(from, to, room.subspan(v6::header_size, size)); // the checksum
  v6::write(room, {.payload_length = static_cast<std::uint16_t>(size),
                   .next_header = v6::next::icmp6,
                   .hop_limit = 255, // neighbours believe nothing that a router passed on
                   .source = from,
                   .destination = to});
  return room.first(v6::header_size + size);
}
```

<!-- output: examples/ip_six.out -->
```text
who has it?: type 136 to fe80::7
may I have it?: type 136 to ff02::1
ping: type 129 to fe80::7
ping with options: type 129 to fe80::7
a bit flipped: no answer
```

`walk` is what IPv4 does not need: other headers can stand between the IPv6 header and the
message, and it steps over those that a host may ignore. When it refuses one, its second
argument gets the code and the place that an ICMPv6 error to the sender would name; send
one only if its `icmp` is true.

`parse_ns` checks the message's length, its checksum and the hop limit, but not that it is
this question at all: compare the type first, as above, for it and for `parse_na`,
`parse_ra` and `parse_redirect`. For the ping, `verify` is our own call. Type 136 is the
neighbour's answer, 129 the ping's.

On a wire, this function is not enough to be found. The network card must pass on what
goes to the group `ipv6_address::solicited_node(me)`, and some switches want to be told
that you are in it (`icmp6::mld`). The answer goes to the machine whose MAC address the
question carries, in `asked->opts.source_link_layer`, and to a group's own address if it
goes to a group (`mac_address::for_ipv6_multicast`). And before a device uses an address,
it asks whether somebody has it.

## When it goes wrong

Nothing here throws or allocates. A parser that refuses returns an empty optional. Most do
not say why; `ip::parse` and `v6::parse` do, if you give them the address of a
`parse_error` as the last argument.

| `parse_error` | What it is |
|---|---|
| `truncated` | shorter than a header |
| `bad_version` | the other IP, or no IP at all |
| `bad_header_length`, `bad_length` | a length that does not fit what is there |
| `bad_checksum` | IPv4 only: a byte changed on the way |

Some things pass that you may not want:

- **A piece of a packet is a packet** to `parse`. Without `is_fragment()` you would take
  the middle of some data for a header. For IPv6, `walk` stops there, with the protocol
  `v6::next::fragment`.
- **IPv4 options** are in `options`, unread. `check_options` says whether they are well
  formed, and whether they try to choose the packet's way (`source_route`), which hosts
  refuse.
- **The checksum of the payload** is not `parse`'s. For ICMP it is `ip::checksum`, which
  is 0 over a message that is right; for ICMPv6, `icmp6::verify`; for the others there are
  [udp](../udp/USAGE.md) and [tcp](../tcp/README.md).

The writers check nothing. `write` needs room for the header and believes
`total_length`; a packet of more than 65,535 bytes does not fit that field, and a cast
hides it. A `fragment_offset` counts in units of 8 bytes, so each piece but the last has a
multiple of 8.

## Testing your program

A test is a packet in an array, as in the examples: write a good one, break one thing, and
look at the answer. The bench of `ip_way.cpp` is a whole internet in twenty lines,
silent router included. To see the packets of a real network, `tcpdump -x` prints their
bytes.

For the parsers themselves you need no tests of random bytes: this repository has them
([README](README.md#verification)). Your own function that takes the parsed packet does
need them.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

What it reads and writes is what the network stack of this repository reads and writes, in
images that serve web pages. For a program of your own, IPv6 is further along than IPv4:
there the messages have functions, here you count bytes.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `message[2] = message[3] = std::byte{0};` breaks 1: an ICMP message of IPv4 is built and
  sealed byte by byte. Wanted: `ip::icmp::write_echo` and `ip::icmp::seal`, as `icmp6` has
  them.
- `return vtr::load_be16(message.data() + 4) == my_id &&` breaks 1: the numbers of a ping
  are read at offsets that only the standard explains. Wanted:
  `ip::icmp::parse_echo(message)`.
- `const auto got = ip::parse(packet, true); // true: check the header's sum` breaks 2:
  the word `true` says nothing. Wanted: `ip::verify::yes`.
- `bool is_a_machine(ipv4_address from, const ip::interface_config& net) {` breaks 4: each
  program lists the senders that cannot be, and forgets one. Wanted:
  `net.can_answer(from)`.
- `if (message[0] == std::byte{icmp6::type::neighbor_solicitation}) {` breaks 5: without
  this line, `parse_ns` takes any other message for the question, and a program answers an
  answer. Wanted: the parsers of `nd` compare the type.
- `room.size() < v6::header_size + 32) // 32: the answer to the first question` breaks 2:
  a writer goes past the end of a buffer that is too small, so the program has to know the
  size of what it writes. Wanted: writers that refuse.
- `slot& slot_for(const ip::header& h, instant now) {` breaks 4: the slots, their time and
  whose turn it is are written by each user of `fragment_tracker`. Wanted: the collector
  above, in the library.
- Held by the release check: `vtr/ip/ipv4.hpp interface_config`.
- Held by the release check: `tests/ipv6_test.cpp`.
