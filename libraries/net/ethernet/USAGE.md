# ethernet: be found on the wire, and find the others

You have a network device that takes frames and gives you frames, and nobody can reach you
yet. Before the first ping gets an answer, someone asks everyone on the wire "who has
192.168.1.20?", and your device has to say "I do". Before you can send, you have to ask
the same of others, remember what they said, ask again when they are silent, and give up
at some point. This library reads and writes those frames and keeps that memory. It never
touches the device or a clock: you hand it bytes and the time.

An operating system does all of this for its programs. This is for those that have the
wire to themselves: a board without a system, a virtual machine's network, a tool that
watches. For a whole network stack over the same device, take
[netstack](../netstack/README.md).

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
  if (!asked || asked->op != ethernet::arp_op::request || asked->target_ip != my_ip)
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

An IP packet says for which address it is, and a frame needs a machine. If the address is
on your own wire, that is the machine which has it, and otherwise it is the router.
`neighbor_cache` remembers who has which address. This class puts the two together, with
`interface_config` from [ip](../ip/USAGE.md), which knows what is on the wire:

<!-- example: examples/ethernet_send.cpp#port -->
```cpp
class port {
public:
  explicit port(ip::interface_config net) : net_(net) {}

  // Sends one IPv4 packet. False: not sent, since the way is not known, or not yet.
  bool send(std::span<const std::byte> packet, ipv4_address to, instant now) {
    std::array<std::byte, 1514> frame;
    const std::size_t size = ethernet::header_size + packet.size();
    const ipv4_address hop = net_.next_hop(to); // `to` itself, or the router
    if (hop.is_any() || size > frame.size())
      return false;
    const auto mac = find(hop, now);
    if (!mac)
      return false;
    ethernet::write(frame, {*mac, my_mac, ethernet::type_ipv4});
    std::ranges::copy(packet, frame.begin() + ethernet::header_size);
    transmit(std::span(frame).first(size), now);
    return true;
  }

  // Each ARP packet that comes in, question or answer.
  void on_arp(const ethernet::arp_packet& heard, instant now) {
    if (heard.sender_ip == net_.address) // another machine has our address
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
    if (hop.is_broadcast() || hop == net_.subnet_broadcast())
      return mac_address::broadcast();
    const auto known = neighbors_.lookup(hop, now);
    if (!known && neighbors_.want_request(hop, now)) // true once a second, four times
      ask(hop, now);
    return known;
  }

  void ask(ipv4_address who, instant now) {
    std::array<std::byte, 60> frame{};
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

- **`send` returned false: the packet is still yours.** Keep it and send it again after
  the next `on_arp`, or drop it, as IP allows. The cache keeps no packets.
- **Call `on_timer` when `next_deadline()` has come.** It sends the question again after a
  second, three times, and one second later says who did not answer. Without it, an
  address whose question was lost is never asked for again. `next_deadline()` is
  `instant::max()` while there is nothing to wait for.
- **What was heard is good for a minute.** The first packet after that still goes to the
  machine known last, and the next ones wait until it has answered again, as the last two
  lines show. A device that sends all the time meets that once a minute.

The numbers are settings: `neighbor_cache<16>` remembers 16 machines, and
`neighbor_cache<16>::config` has the minute (`reachable`), the second (`retry`) and the
three (`max_retries`). When a seventeenth comes, the one that was not used for the longest
time is forgotten. All of it is inside the object, less than a kilobyte for 16, and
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
      if (owners_.size() == 4096) // a stranger may invent addresses without end
        return;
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
  std::map<ipv4_address, mac_address> owners_;
};
```

<!-- output: examples/ethernet_watch.out -->
```text
192.168.1.7 is at 02:00:00:00:00:07
192.168.1.1 is at 02:00:00:00:00:01
CHANGED: 192.168.1.1 is now at 06:66:00:00:00:13
```

A change is not always an attack: a new router, or a spare machine that took over, looks
the same. And it hears only what reaches this device. Questions go to everyone, but a
switch sends an answer only to who asked, so a lie told to the phone alone passes by.

## When it goes wrong

Nothing throws. A frame that `parse` refuses is shorter than 14 bytes or older than
Ethernet II, with a length where the type should be. `parse_arp` refuses what is cut off,
what is not about IPv4 over Ethernet, and what is neither a question nor an answer.

What it lets through is yours to check:

- **For whom a frame is.** Compare `destination` with your own address, unless you know
  that the device does so.
- **Tagged frames.** On a wire with virtual networks the type is `0x8100`, and the real
  one comes four bytes later. This library does not take tags apart.
- **Lies.** `learn` believes any ARP packet, as the protocol asks. It refuses only what no
  machine can have: a broadcast or multicast address.

`write` and `write_arp` do not check their buffer: they need 14 and 28 bytes. A frame of
Ethernet has 60 or more, so a short one is filled up with zeros, by you or by the device.
If you do not see your answers leave, look there first.

## Testing your program

There is no device in any of these functions, so a test writes the frame that a machine
would send and calls yours. `ethernet_who_has.cpp` plays the phone that way. Time is a
number that you pass in: the example above goes through a minute in no time, and comes
out the same in each run.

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
- `if (!eth.send(packet, far_away, now))` breaks 4: once a minute a machine that is there
  and talks to us is treated like one that is not known. Wanted: `lookup` goes on giving
  its address while it is asked again.
- `std::printf("%02x:%02x:%02x:%02x:%02x:%02x\n", b[0], b[1], b[2], b[3], b[4], b[5]);`
  breaks 1: an IP address has `io::format`, and a MAC address has not. Wanted:
  `io::format(mac, chars)`.
- "VLAN tags (802.1Q)" breaks 4: a port that carries several networks needs them. Wanted:
  the tag in `header`.
- Held by the release check: `vtr/ethernet/ethernet.hpp config`.
