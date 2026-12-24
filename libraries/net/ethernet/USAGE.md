# ethernet: be found on the wire, and find the others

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

A device with one address, and a phone that looks for it:

<!-- example: examples/ethernet_who_has.cpp -->
```cpp
// Answers "who has 192.168.1.20?", so that others on the wire can find this device.
#include <algorithm>
#include <array>
#include <cstdio>
#include <span>
#include <vtr/ethernet/ethernet.hpp>

namespace ethernet = vtr::ethernet;
using vtr::io::ipv4_address;
using vtr::io::mac_address;

constexpr mac_address my_mac{{0x02, 0x00, 0x00, 0x00, 0x00, 0x20}};
constexpr auto my_ip = ipv4_address::from_octets(192, 168, 1, 20);

using small_frame = std::array<std::byte, 60>; // no Ethernet frame is shorter

// Turns a received question into the answer to it, in place. False: it was not for us.
bool answer(std::span<std::byte> frame) {
  const auto outer = ethernet::parse(frame);
  if (!outer || outer->type != ethernet::type_arp)
    return false;
  const auto body = frame.subspan(ethernet::header_size);
  const auto asked = ethernet::parse_arp(body);
  if (!asked || asked->op != ethernet::arp_op::request || asked->target_ip != my_ip ||
      asked->sender_mac.is_multicast()) // the answer would go to many
    return false;

  ethernet::write(frame, {asked->sender_mac, my_mac, ethernet::type_arp});
  ethernet::write_arp(
      body, {ethernet::arp_op::reply, my_mac, my_ip, asked->sender_mac, asked->sender_ip});
  return true;
}

void show(std::span<const std::byte> frame) {
  for (std::size_t i = 0; i < ethernet::header_size + ethernet::arp_size; ++i)
    std::printf("%02x%s", std::to_integer<unsigned>(frame[i]), i % 14 == 13 ? "\n" : " ");
}

int main() {
  // The bench: a phone at 192.168.1.7 asks everyone on the wire.
  constexpr mac_address phone{{0x02, 0x00, 0x00, 0x00, 0x00, 0x07}};
  const auto question = [&](ipv4_address wanted) {
    small_frame frame{};
    ethernet::write(frame, {mac_address::broadcast(), phone, ethernet::type_arp});
    ethernet::write_arp(std::span(frame).subspan(ethernet::header_size),
                        {ethernet::arp_op::request, phone, {0xc0a8'0107}, {}, wanted});
    return frame;
  };

  small_frame frame = question(my_ip);
  show(frame);
  std::printf("%s\n", answer(frame) ? "for us, so we send" : "not for us");
  show(frame);

  frame = question(ipv4_address::from_octets(192, 168, 1, 21));
  std::printf("192.168.1.21 is %s\n", answer(frame) ? "ours" : "not ours: we say nothing");
}
```

<!-- output: examples/ethernet_who_has.out -->
```text
ff ff ff ff ff ff 02 00 00 00 00 07 08 06
00 01 08 00 06 04 00 01 02 00 00 00 00 07
c0 a8 01 07 00 00 00 00 00 00 c0 a8 01 14
for us, so we send
02 00 00 00 00 07 02 00 00 00 00 20 08 06
00 01 08 00 06 04 00 02 02 00 00 00 00 20
c0 a8 01 14 02 00 00 00 00 07 c0 a8 01 07
192.168.1.21 is not ours: we say nothing
```

The first line of each frame says to whom, from whom, and what is inside (`08 06` is ARP,
the protocol of that question). The answer goes out in the buffer in which the question
came. `parse` and `parse_arp` return nothing for bytes that are something else, so
`answer` can be given each frame that arrives. Link `vtr::ethernet`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Send to somebody

A packet names an IP address, and a frame needs a MAC address, the number of a network
card. If the IP address is on your own wire, it is the card of the machine that has it,
and otherwise the router's. `neighbor_cache` remembers which card belongs to which
address. This class puts the two together, with `interface_config` from
[ip](../ip/USAGE.md), which knows what is on the wire. `my_mac` and `transmit` stand for
your device:

<!-- example: examples/ethernet_send.cpp#port -->
```cpp
enum class outcome {
  sent,
  wait,  // the machine is being asked for: try again after the next on_arp
  never, // too long for a frame, or for another network and there is no router
};

class port {
public:
  explicit port(ip::interface_config net) : net_(net) {}

  // Sends one IPv4 packet.
  outcome send(std::span<const std::byte> packet, ipv4_address to, instant now) {
    std::array<std::byte, 1514> frame{};
    const std::size_t size = ethernet::header_size + packet.size();
    const ipv4_address hop = net_.next_hop(to); // `to` itself, or the router
    if (hop.is_any() || size > frame.size())
      return outcome::never;
    const auto mac = find(hop, now);
    if (!mac)
      return outcome::wait;
    ethernet::write(frame, {*mac, my_mac, ethernet::type_ipv4});
    std::ranges::copy(packet, frame.begin() + ethernet::header_size);
    transmit(std::span(frame).first(std::max(size, shortest)), now);
    return outcome::sent;
  }

  // Each ARP packet that comes in, question or answer.
  void on_arp(const ethernet::arp_packet& heard, instant now) {
    if (heard.sender_ip == net_.address) { // two machines with one address: neither works
      std::printf("another machine has %s too\n", text(net_.address).chars);
      return;
    }
    if (!net_.on_link(heard.sender_ip)) // none of ours, and it would take a place
      return;
    neighbors_.learn(heard.sender_ip, heard.sender_mac, now, heard.target_ip == net_.address);
  }

  // When this time has come, call on_timer.
  instant next_deadline() const { return neighbors_.next_deadline(); }
  void on_timer(instant now) {
    neighbors_.service(
        now, [&](ipv4_address who) { ask(who, now); },
        [&](ipv4_address who) { std::printf("%s does not answer\n", text(who).chars); });
  }

private:
  std::optional<mac_address> find(ipv4_address hop, instant now) {
    if (hop.is_multicast())
      return mac_address::for_ipv4_multicast(hop);
    if (hop.is_broadcast() || (net_.prefix_length < 31 && hop == net_.subnet_broadcast()))
      return mac_address::broadcast(); // a wire of two machines, /31, has none
    const auto known = neighbors_.lookup(hop, now);
    if (!known && neighbors_.want_request(hop, now)) // true once a second, four times
      ask(hop, now);
    return known;
  }

  void ask(ipv4_address who, instant now) {
    std::array<std::byte, shortest> frame{};
    ethernet::write(frame, {mac_address::broadcast(), my_mac, ethernet::type_arp});
    ethernet::write_arp(std::span(frame).subspan(ethernet::header_size),
                        {ethernet::arp_op::request, my_mac, net_.address, {}, who});
    transmit(frame, now);
  }

  ip::interface_config net_;
  ethernet::neighbor_cache<16> neighbors_; // 16 machines; the one unused longest gives way
};
```

The example sends to 8.8.8.8, which goes by way of the router at 192.168.1.1, then to
everyone on the wire, and then to an address that no machine has:

<!-- output: examples/ethernet_send.out -->
```text
    0 ms  asks for 192.168.1.1
8.8.8.8 has to wait
    2 ms  sends 64 bytes to ..:01
    2 ms  sends 64 bytes to ..:ff
    2 ms  asks for 192.168.1.99
 1002 ms  asks for 192.168.1.99
 2002 ms  asks for 192.168.1.99
 3002 ms  asks for 192.168.1.99
192.168.1.99 does not answer
64002 ms  sends 64 bytes to ..:01
64002 ms  asks for 192.168.1.1
the second packet has to wait
```

- **A packet that has to wait is still yours.** Keep it and send it again after the next
  `on_arp`, or drop it, as IP allows. The cache keeps no packets. Drop it at the latest
  when its machine is reported silent.
- **Call `on_timer` when `next_deadline()` has come.** The cache then has the question
  sent again, up to four times in all, a second apart, and a second after the last it
  says who did not answer. Without it, only your next `send` asks again, and after the
  fourth time nothing ever does. `next_deadline()` is `instant::max()` while there is
  nothing to wait for.
- **What was heard is good for a minute.** The first packet after that still goes to the
  card known last. The next ones wait until the machine has answered again, as the last
  two lines show. A device that sends all the time meets that once a minute.

Time is a `vtr::time::instant`, nanoseconds on a clock that never goes back, and the
distance between two is a duration: `now + vtr::time::milliseconds(2)`.

What each call of the cache does to an entry:

| Call | |
|---|---|
| `learn(ip, mac, now, create)` | known, for a minute from now. `create` adds an address that is not there yet: say `true` only if the machine spoke to you |
| `lookup(ip, now)` | the MAC address. Only this makes an old entry one that has to be asked for |
| `want_request(ip, now)` | adds the address if it is missing. `true`: send a question now |
| `service(now, ask, silent)` | asks again for all that wait, and forgets those that were silent |

To watch whether a machine is still there, call `lookup` from time to time, more seldom
than an entry stays good, and let `service` do the rest. `want_request` alone never asks
again about one that is known.

The numbers are settings, `neighbor_cache<16>::config` with `reachable`, `retry` and
`max_retries`, for the constructor: `neighbor_cache<16> cache({.reachable =
vtr::time::seconds(30)})`. When a seventeenth address comes, the one that was not used for
the longest time is forgotten, **without a word**, even if it is being asked for and a
packet waits for it. `known(ip)` tells. A stranger who asks for you in many names can
push out your router so. It is all inside the object, less than a kilobyte for 16, and
nothing is allocated.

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
    char address[16]{};
    vtr::io::format(heard->sender_ip, address);

    const auto known = owners_.find(heard->sender_ip);
    if (known == owners_.end()) {
      if (owners_.size() == most) { // a stranger may invent addresses without end
        if (!std::exchange(full_, true))
          std::puts("too many addresses: new ones are not watched");
        return;
      }
      owners_.emplace(heard->sender_ip, heard->sender_mac);
      std::printf("%s is at ", address);
      show(heard->sender_mac);
    } else if (known->second != heard->sender_mac) {
      std::printf("CHANGED: %s is now at ", address);
      show(heard->sender_mac);
      known->second = heard->sender_mac;
    }
  }

private:
  static void show(mac_address mac) {
    const auto& b = mac.bytes;
    std::printf("%02x:%02x:%02x:%02x:%02x:%02x\n", b[0], b[1], b[2], b[3], b[4], b[5]);
  }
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
- **Tagged frames.** On a wire with virtual networks the type is `0x8100`, and the real
  one comes four bytes later. This library does not take tags apart.
- **Lies.** `learn` believes any ARP packet, as the protocol asks. It refuses only the
  addresses 0.0.0.0, 255.255.255.255 and those of groups, and a MAC address of a group.

`write` and `write_arp` do not check their buffer: they need 14 and 28 bytes, and go past
the end of a shorter one. A frame of Ethernet has 60 or more, so a short one is filled up
with zeros, by you or by the device. If your answers do not leave the device, look first
whether they are too short.

## Testing your program

There is no device in any of these functions, so a test writes the frame that a machine
would send and calls yours. `ethernet_who_has.cpp` plays the phone that way. You pass the
time in, so the example above goes through a minute in no time, and comes out the same in
each run.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The frames are right, and the network stack of this repository finds its IPv4 neighbours
with the same cache. Around it, a program still writes a good part itself.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `ethernet::write(frame, {asked->sender_mac, my_mac, ethernet::type_arp});` breaks 1:
  each answer and each question is two writes and a subspan. Wanted:
  `ethernet::write_arp_reply(frame, *asked, my_mac)`, for the whole frame.
- `if (!known && neighbors_.want_request(hop, now)) // true once a second, four times`
  breaks 4: the way from an address to a frame, with its broadcasts and its question, is
  written by each user, and `netstack` has it too. Wanted: a resolver that says "send to
  this machine", "ask this" or "wait".
- `if (eth.send(packet, far_away, now) == outcome::wait)` breaks 4: once a minute a
  machine that is there and talks to us is treated like one that is not known. Wanted:
  `lookup` goes on giving its address while it is asked again.
- `ethernet::neighbor_cache<16> neighbors_; // 16 machines; the one unused longest gives way`
  breaks 4: one that gives way while it is asked for is not reported, so its packets wait
  for good. Wanted: `service` reports it as silent.
- `std::printf("%02x:%02x:%02x:%02x:%02x:%02x\n", b[0], b[1], b[2], b[3], b[4], b[5]);`
  breaks 1: an IP address has `io::format`, and a MAC address has not. Wanted:
  `io::format(mac, chars)`.
- "VLAN tags (802.1Q)" breaks 4: a port that carries several networks needs them. Wanted:
  the tag in `header`.
- Held by the release check: `vtr/ethernet/ethernet.hpp config`.
