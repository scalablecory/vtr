# ethernet: be found on the local network, and find the others

You have a network device that takes frames and gives you frames, and nobody can reach you
yet. Before the first ping gets an answer, someone asks everyone on the wire "who has
192.168.1.20?", and your device has to say "I do". Before you can send, you have to ask
the same of others, remember what they said, ask again when they are silent, and give up
at some point. This library reads and writes those frames and keeps that memory. It never
touches the device or a clock: you hand it bytes and the time.

An operating system does all of this for its programs, and shows what it knows (`ip neigh`
on Linux). This is for those that get whole frames: a board without a system, a virtual
machine's network, a tool that reads a raw socket or a TAP device. For a whole network
stack over the same device, take [netstack](../netstack/README.md).

## A first program

A device with one address, and Linux looks for it. A TAP device is a network card on one
side, and on the other a file from which a program reads the frames sent there, one at a
time, and into which it writes its own:

<!-- example: examples/ethernet_who_has.cpp -->
```cpp
// Answers "who has 192.0.2.20?", so that Linux finds it at the other end of a wire: a TAP device.
#include <array>
#include <cstdio>
#include <fcntl.h>
#include <linux/if.h>
#include <linux/if_tun.h>
#include <span>
#include <sys/ioctl.h>
#include <unistd.h>
#include <vtr/ethernet/frame.hpp>

namespace ethernet = vtr::ethernet;
using vtr::io::ipv4_address;
using vtr::io::mac_address;

constexpr mac_address my_mac{{0x02, 0x00, 0x00, 0x00, 0x00, 0x20}};
constexpr auto my_ip = ipv4_address::from_octets(192, 0, 2, 20);

// Writes the answer to a question for us into `room`, which has 60 bytes at least and may be where
// the question lies. Empty: the frame is something else.
std::span<std::byte> answer(std::span<const std::byte> frame, std::span<std::byte> room) {
  const auto outer = ethernet::parse(frame);
  if (!outer || outer->type != ethernet::type_arp)
    return {};
  const auto asked = ethernet::parse_arp(frame.subspan(ethernet::header_size));
  if (!asked || asked->op != ethernet::arp_op::request || asked->target_ip != my_ip ||
      asked->sender_mac.is_multicast()) // the answer would go to many
    return {};
  const auto reply = ethernet::write_arp_reply(room, *asked, my_mac);
  return reply ? *reply : std::span<std::byte>{};
}

int main() {
  // A wire: one end is the network card tap0 of Linux, the other is this file.
  const int wire = open("/dev/net/tun", O_RDWR);
  ifreq device{{"tap0"}, {}};
  device.ifr_flags = IFF_TAP | IFF_NO_PI; // whole frames, and nothing around them
  if (wire < 0 || ioctl(wire, TUNSETIFF, &device) < 0) {
    std::perror("tap0");
    return 1;
  }
  std::puts("192.0.2.20 can be found");
  std::fflush(stdout);

  std::array<std::byte, 1514> room;
  for (ssize_t size; (size = read(wire, room.data(), room.size())) > 0;) {
    const auto reply = answer(std::span(room).first(static_cast<std::size_t>(size)), room);
    if (!reply.empty() && write(wire, reply.data(), reply.size()) < 0)
      std::perror("an answer is lost");
  }
  std::perror("tap0");
  return 1;
}
```

In a network that `unshare -rn` makes for one shell, you can try it without being root, if
your system has `/dev/net/tun` and allows such networks. In this repository the program is
the target `ethernet_who_has`; go to where it was built. `ip neigh add` with `use` makes
Linux ask for an address, and `ip neigh show` says what it knows:

<!-- output: examples/ethernet_who_has.out -->
```text
$ unshare -rn
# ip tuntap add dev tap0 mode tap
# ip address add 192.0.2.1/24 dev tap0
# ip link set tap0 up
# ./ethernet_who_has &
192.0.2.20 can be found
# ip neigh add 192.0.2.20 dev tap0 use
# ip neigh add 192.0.2.21 dev tap0 use
# ip neigh show dev tap0 | sort
192.0.2.20 lladdr 02:00:00:00:00:20 REACHABLE
192.0.2.21 INCOMPLETE
```

Linux has found 192.0.2.20, and still asks for 192.0.2.21, which nobody has. After three
seconds it gives up, and the last line says `FAILED`. The question is ARP, a protocol of
its own beside IP. It goes to every card on the wire, and the answer to the one that
asked. `parse` and `parse_arp` return nothing for bytes that are something else, so
`answer` can be given each frame that arrives.

The answer may be written over the question, but give `answer` the whole buffer for it,
not only the part that was read: Linux asks here with 42 bytes, and `write_arp_reply`
writes a whole frame, 60 bytes with the zeros that fill it up.

On a board, the frames come from the driver of the network port. Link `vtr::ethernet`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Answer a ping

A `ping` to that program waits in vain, for it answers nothing but the question. With
[ip](../ip/USAGE.md), which comes with this library, `answer` can take the packets too:

<!-- example: examples/ethernet_ping.cpp#answer -->
```cpp
// Writes the answer to `frame` into `room`, which may be where the frame lies. Empty: none.
std::span<std::byte> answer(std::span<const std::byte> frame, std::span<std::byte> room) {
  const auto outer = ethernet::parse(frame);
  if (!outer || outer->source.is_multicast()) // the answer would go to many
    return {};
  const auto inside = frame.subspan(ethernet::header_size);

  if (outer->type == ethernet::type_arp) {
    const auto asked = ethernet::parse_arp(inside);
    if (!asked || asked->op != ethernet::arp_op::request || asked->target_ip != net.address ||
        asked->sender_mac.is_multicast())
      return {};
    return ethernet::write_arp_reply(room, *asked, my_mac).value_or(std::span<std::byte>{});
  }

  if (outer->type != ethernet::type_ipv4 || outer->destination != my_mac)
    return {};
  const auto packet = ip::parse(inside, ip::verify::yes);
  if (!packet || packet->h.destination != net.address || !net.can_answer(packet->h.source))
    return {};
  const auto ping = ip::parse_echo(*packet, ip::verify::yes);
  if (!ping || !ping->request)
    return {};
  return ip::write_echo(ethernet::payload_of(room), ip::reply_to(*ping), net.address,
                        packet->h.source)
      .and_then([&](std::span<std::byte> reply) { // it is in its place, and gets its header
        return ethernet::write_frame(room, {outer->source, my_mac, ethernet::type_ipv4}, reply);
      })
      .value_or(std::span<std::byte>{});
}
```

The rest of the program is the same. `net` has the address and the length of the network's
part of it, 24 bits. What answers here is the same frame, turned round: the ping's answer
goes over the ping, and the header before it over the old one, with the two cards
exchanged. `payload_of(room)` is where the packet lies in the frame.

<!-- output: examples/ethernet_ping.out -->
```text
$ unshare -rn
# ip tuntap add dev tap0 mode tap
# ip address add 192.0.2.1/24 dev tap0
# ip link set tap0 up
# ./ethernet_ping &
192.0.2.20 answers pings
# ping -c 3 -i 0.2 192.0.2.20
PING 192.0.2.20 (192.0.2.20) 56(84) bytes of data.
64 bytes from 192.0.2.20: icmp_seq=1 ttl=64 time=... ms
64 bytes from 192.0.2.20: icmp_seq=2 ttl=64 time=... ms
64 bytes from 192.0.2.20: icmp_seq=3 ttl=64 time=... ms

--- 192.0.2.20 ping statistics ---
3 packets transmitted, 3 received, 0% packet loss, time ...ms
rtt min/avg/max/mdev = ... ms
```

## Send to somebody

A packet names an IP address, and a frame needs a MAC address, the number of a network
card. If the IP address is on your own wire, it is the card of the machine that has it,
and otherwise the router's. A `resolver` knows your addresses, remembers whose card is
whose, and says what to do with a packet. This class puts it around a device, for which
`my_mac` and `transmit` stand:

<!-- example: examples/ethernet_send.cpp#port -->
```cpp
class port {
public:
  explicit port(const ip::interface_config& net) : who_(my_mac, net) {}

  // Sends one IPv4 packet, if the answer is `send`. `wait`: try again after the next on_arp.
  ethernet::answer send(std::span<const std::byte> packet, ipv4_address to, instant now) {
    const auto way = who_.find(to, now);
    if (way.answer == ethernet::answer::send)
      transmit(ethernet::write_frame(room_, {way.mac, my_mac, ethernet::type_ipv4}, packet), now);
    on_timer(now);
    return way.answer;
  }

  // Each ARP packet that comes in, question or answer.
  void on_arp(const ethernet::arp_packet& heard, instant now) {
    switch (who_.learn(heard, now)) {
    case ethernet::heard::question: // for our address
      return transmit(ethernet::write_arp_reply(room_, heard, my_mac), now);
    case ethernet::heard::conflict: // two machines with one address: neither works
      std::printf("another machine has %s too\n", text(heard.sender_ip).chars);
      return;
    case ethernet::heard::nothing:
      return;
    }
  }

  // When next_deadline() has come, call on_timer.
  instant next_deadline() const { return who_.next_deadline(); }
  void on_timer(instant now) {
    while (const auto out = who_.next_output(room_, now))
      if (out->unanswered())
        std::printf("%s does not answer\n", text(out->who).chars);
      else
        transmit(out->question, now);
  }

private:
  ethernet::resolver<16> who_; // 16 machines; the one unused longest gives way
  std::array<std::byte, 1514> room_;
};
```

`transmit` has to be done with the frame when it returns, because the next one is written
into the same `room_`. The router is the `gateway` of the `net` that you give.

The example sends to 8.8.8.8, which goes by way of the router at 192.168.1.1, then to
everyone on the wire. The router asks for us in turn. Then come a packet that is too long,
an address that no machine has, and 8.8.8.8 once more after a minute:

<!-- output: examples/ethernet_send.out -->
```text
    0 ms  asks for 192.168.1.1
8.8.8.8 has to wait
    2 ms  sends 64 bytes to 02:00:00:00:00:01
    2 ms  sends 64 bytes to ff:ff:ff:ff:ff:ff
    2 ms  answers 192.168.1.1
    2 ms  sends nothing: the packet does not fit into its buffer: send less at once, or use a larger buffer
    2 ms  asks for 192.168.1.99
 1002 ms  asks for 192.168.1.99
 2002 ms  asks for 192.168.1.99
 3002 ms  asks for 192.168.1.99
192.168.1.99 does not answer
64003 ms  sends 64 bytes to 02:00:00:00:00:01
64003 ms  asks for 192.168.1.1
64004 ms  sends 64 bytes to 02:00:00:00:00:01
```

- **A packet that has to wait is still yours.** Keep it and send it again after the next
  `on_arp`, or drop it, as IP allows. The resolver keeps no packets. Drop it at the latest
  when its machine is reported silent. The two other answers, `no_router` and `too_many`,
  mean that nothing will come of it.
- **Take what `next_output` has, until it has nothing,** after each packet and when
  `next_deadline()` has come. It gives the questions to send, up to four for each machine,
  a second apart, and a second after the last it says who did not answer.
  `next_deadline()` is `instant::max()` while there is nothing to wait for.
- **What was heard is good for a minute.** With the first packet after that the question
  goes out again, and the packets still go to the card known last, as the last lines show.
  If nobody answers within four seconds, that card is forgotten too.
- **At most eight machines are asked for at once,** half of the places. For one more the
  answer is `too_many`, and nothing reports it later, so its packet is dropped. Otherwise
  a program that tries many empty addresses would lose the machines it talks to.

The resolver is for IPv4 only. IPv6 finds its neighbours by other messages, which
[ip](../ip/USAGE.md#the-same-for-ipv6) reads and writes; whom to ask, when to ask again and
when to give up is your program's own work there today.

Time is a `vtr::time::instant`, nanoseconds on a clock that never goes back, and the
distance between two is a duration: `now + vtr::time::milliseconds(2)`.

The numbers are settings, the third argument of `resolver`: `{.reachable =
vtr::time::seconds(30)}`, and `retry` and `max_retries`. When a seventeenth address comes,
the one that was not used for the longest time is forgotten, but never one that is being
asked for. Only an ARP packet that is meant for you adds an address. A stranger who asks
for you in many names can still push out your router so, if you have not used it lately;
the next packet then has to wait for it once more. It is all inside the object, less than a
kilobyte for 16, and nothing is allocated.

## A packet and its frame in one buffer

The packet can be written where the frame has it, so that nothing is copied twice:
`payload_of(room)` is that place. This sends a line of a log over UDP, to a server that has
to be found first:

<!-- example: examples/ethernet_report.cpp#report -->
```cpp
class reporter {
public:
  // Sends `line`, unless the server is still being looked for or cannot be reached.
  ethernet::answer send(std::string_view line, instant now) {
    const auto way = who_.find(server.address(), now);
    if (way.answer == ethernet::answer::send)
      transmit(frame(way.mac, ethernet::type_ipv4, me, server, line));
    on_timer(now);
    return way.answer;
  }

  // The same to a group of IPv6, whose hardware address follows from its name.
  void send_to_all(std::string_view line) {
    constexpr ipv6_endpoint from{ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x20), 40000};
    constexpr ipv6_endpoint all{ipv6_address::all_nodes(), 514};
    transmit(frame(mac_address::for_ipv6_multicast(all.address()), ethernet::type_ipv6, from, all,
                   line));
  }

  void on_arp(const ethernet::arp_packet& heard, instant now) {
    if (who_.learn(heard, now) == ethernet::heard::question)
      transmit(ethernet::write_arp_reply(room_, heard, my_mac));
  }
  instant next_deadline() const { return who_.next_deadline(); }
  void on_timer(instant now) {
    while (const auto out = who_.next_output(room_, now))
      if (!out->unanswered())
        transmit(out->question);
  }

private:
  // The packet is written where the frame has it, so nothing is copied twice.
  ip::written frame(const mac_address& mac, std::uint16_t type, auto from, auto to,
                    std::string_view line) {
    return udp::write_packet(ethernet::payload_of(room_), from, to, line)
        .and_then([&](std::span<std::byte> packet) {
          return ethernet::write_frame(room_, {mac, my_mac, type}, packet);
        });
  }

  ethernet::resolver<4> who_{my_mac, net};
  std::array<std::byte, 1514> room_;
};
```

<!-- output: examples/ethernet_report.out -->
```text
a frame of 60 bytes
the server has to be found first
a frame of 63 bytes
a frame of 83 bytes
```

The second function sends over IPv6 without a resolver, since a group's MAC address follows
from its IP address.

A port that carries several networks marks each frame with a tag. `write_frame` takes a
`vlan_tag` before the packet, `vlan_tag{.id = 7}`, and `parse_tag` takes one apart:
`parse` says `type_vlan` for a tagged frame, and then `parse_tag(frame)` has the tag, the
real type and the payload.

## Notice a stranger

Anyone on the wire can claim to be the router, and ARP has no way to tell. What a program
can do is notice:

<!-- example: examples/ethernet_watch.cpp#watch -->
```cpp
class watcher {
public:
  // Give it each frame that the device receives.
  void on_frame(std::span<const std::byte> frame) {
    const auto outer = ethernet::parse(frame);
    if (!outer || outer->type != ethernet::type_arp)
      return;
    const auto heard = ethernet::parse_arp(frame.subspan(ethernet::header_size));
    if (!heard || heard->sender_ip.is_any()) // 0.0.0.0: only asks whether one is free
      return;
    char address[16]{}, mac[18]{};
    vtr::io::format(heard->sender_ip, address);
    vtr::io::format(heard->sender_mac, mac);

    const auto known = owners_.find(heard->sender_ip);
    if (known == owners_.end()) {
      if (owners_.size() == most) { // a stranger may invent addresses without end
        if (!std::exchange(full_, true))
          std::puts("too many addresses: new ones are not watched");
        return;
      }
      owners_.emplace(heard->sender_ip, heard->sender_mac);
      std::printf("%s is at %s\n", address, mac);
    } else if (known->second != heard->sender_mac) {
      std::printf("CHANGED: %s is now at %s\n", address, mac);
      known->second = heard->sender_mac;
    }
  }

private:
  static constexpr std::size_t most = 4096;
  std::map<ipv4_address, mac_address> owners_;
  bool full_ = false;
};
```

<!-- output: examples/ethernet_watch.out -->
```text
192.168.1.7 is at 02:00:00:00:00:07
192.168.1.1 is at 02:00:00:00:00:01
CHANGED: 192.168.1.1 is now at 06:66:00:00:00:13
```

A change is not always an attack: a new router, or a spare machine that took over, looks
the same. It trusts whom it hears first, and hears only what reaches this device.
Questions go to everyone, but a switch sends an answer only to who asked, so a lie told to
the phone alone passes by.

## When it goes wrong

Nothing throws, and a frame that is refused gives an empty optional. `parse` refuses what
is shorter than 14 bytes, and frames with a length where the type should be (802.3, which
switches use among themselves). `parse_arp` refuses what is cut off, what is not about
IPv4 over Ethernet, and what is neither a question nor an answer.

What they let through is yours to check:

- **For whom a frame is.** Take it if `destination` is your own address, or
  `is_broadcast()`, as the questions of ARP are, or a group that you want to hear. Many
  devices sort that out themselves.
- **Lies.** `learn` believes an ARP packet, as the protocol asks. It refuses only senders
  that cannot be a neighbour of yours, and tells you when another machine says that it has
  your address (`heard::conflict`).

`write_frame`, `write_arp_frame` and `write_arp_reply` return the frame, or an `ip::error`:
`no_room` if it does not fit into the buffer, which then is as it was. `next_output` needs
60 bytes, and stops the program with less. The two that write only a header, `write` and
`write_arp`, check nothing: they need 14 and 28 bytes, and go past the end of a shorter
buffer.

## Testing your program

There is no device in any of these functions, so a test writes the frame that a machine
would send and calls yours. `ethernet_watch.cpp` plays a router, a phone and a stranger
that way. Try some frames that are shorter than 60 bytes, too: on a cable there are none,
but a TAP device gives them out as they were written. You pass the time in, so
`ethernet_send.cpp` goes through a minute in no time, and comes out the same in each run.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

For IPv4 it does all that this page says: a frame is one call, and the way to a neighbour
is another. Tests have Linux look for the first program on this page and ping the second;
the others meet simulated neighbours.
The network stack of this repository finds its IPv4 neighbours with the memory underneath,
the `neighbor_cache`, and does not use the `resolver` yet.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "`resolver` is for IPv4 only" breaks 4: a program that speaks IPv6 to more than groups
  has to keep the list of its neighbours itself. Wanted: a resolver for IPv6, with the same
  calls.
- Held by the release check: `vtr/ethernet/ethernet.hpp config`.
