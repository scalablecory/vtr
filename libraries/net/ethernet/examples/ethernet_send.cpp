// Sends IPv4 packets over Ethernet: finds out which machine each one goes to, and answers
// the others that ask for us.
#include <algorithm>
#include <array>
#include <cstdio>
#include <span>
#include <vtr/ethernet/resolver.hpp>

namespace ethernet = vtr::ethernet;
namespace ip = vtr::ip;
using vtr::io::ipv4_address;
using vtr::io::mac_address;
using vtr::time::instant;

constexpr mac_address my_mac{{0x02, 0x00, 0x00, 0x00, 0x00, 0x20}};
constexpr mac_address router_mac{{0x02, 0x00, 0x00, 0x00, 0x00, 0x01}};

struct text {
  char chars[18]{};
  explicit text(auto address) { vtr::io::format(address, chars); }
};

// The device. This one only tells what it is given.
void transmit(const ip::written& frame, instant now) {
  std::printf("%5lld ms  ", static_cast<long long>(now.ns / 1'000'000));
  if (!frame) {
    std::printf("sends nothing: %s\n", ip::describe(frame.error()));
    return;
  }
  const auto outer = ethernet::parse(*frame);
  if (!outer)
    return;
  if (outer->type != ethernet::type_arp)
    std::printf("sends %zu bytes to %s\n", frame->size(), text(outer->destination).chars);
  else if (const auto arp = ethernet::parse_arp(ethernet::payload_of(*frame)))
    std::printf("%s %s\n", arp->op == ethernet::arp_op::request ? "asks for" : "answers",
                text(arp->target_ip).chars);
}

// guide: port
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
// guide: end

int main() {
  port eth({.address = {0xc0a8'0114}, .prefix_length = 24, .gateway = {0xc0a8'0101}});
  const auto far_away = ipv4_address::from_octets(8, 8, 8, 8);
  const auto nobody = ipv4_address::from_octets(192, 168, 1, 99);
  const std::array<std::byte, 50> packet{};

  instant now{};
  if (eth.send(packet, far_away, now) == ethernet::answer::wait)
    std::puts("8.8.8.8 has to wait");
  eth.on_arp({ethernet::arp_op::reply, router_mac, {0xc0a8'0101}, my_mac, {0xc0a8'0114}},
             now += vtr::time::milliseconds(2));
  eth.send(packet, far_away, now);
  eth.send(packet, ipv4_address::from_octets(192, 168, 1, 255), now); // to all on this wire
  eth.on_arp({ethernet::arp_op::request, router_mac, {0xc0a8'0101}, {}, {0xc0a8'0114}}, now);
  const std::array<std::byte, 1501> too_long{};
  eth.send(too_long, far_away, now);

  eth.send(packet, nobody, now);
  while (eth.next_deadline() != instant::max()) { // nothing else to wait for
    now = std::max(now, eth.next_deadline());
    eth.on_timer(now);
  }

  now += vtr::time::seconds(60); // the router was last heard more than a minute ago
  for (int i = 0; i < 2; ++i)
    eth.send(packet, far_away, now += vtr::time::milliseconds(1));
}
