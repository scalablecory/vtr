// Sends IPv4 packets over Ethernet: finds out which machine each one goes to.
#include <algorithm>
#include <array>
#include <cstdio>
#include <optional>
#include <span>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/ip/ipv4.hpp>

namespace ethernet = vtr::ethernet;
namespace ip = vtr::ip;
using vtr::io::ipv4_address;
using vtr::io::mac_address;
using vtr::time::instant;

constexpr mac_address my_mac{{0x02, 0x00, 0x00, 0x00, 0x00, 0x20}};
constexpr mac_address router_mac{{0x02, 0x00, 0x00, 0x00, 0x00, 0x01}};
constexpr std::size_t shortest = 60; // a shorter frame is filled up with zeros

struct text {
  char chars[16]{};
  explicit text(ipv4_address a) { vtr::io::format(a, chars); }
};

// The device. This one only tells what it is given.
void transmit(std::span<const std::byte> frame, instant now) {
  const auto outer = ethernet::parse(frame);
  std::printf("%5lld ms  ", static_cast<long long>(now.ns / 1'000'000));
  if (outer->type == ethernet::type_arp)
    std::printf("asks for %s\n",
                text(ethernet::parse_arp(frame.subspan(ethernet::header_size))->target_ip).chars);
  else
    std::printf("sends %zu bytes to ..:%02x\n", frame.size(), outer->destination.bytes[5]);
}

// guide: port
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
// guide: end

int main() {
  port eth({.address = {0xc0a8'0114}, .prefix_length = 24, .gateway = {0xc0a8'0101}});
  const auto far_away = ipv4_address::from_octets(8, 8, 8, 8);
  const auto nobody = ipv4_address::from_octets(192, 168, 1, 99);
  const std::array<std::byte, 50> packet{};

  instant now{};
  if (eth.send(packet, far_away, now) == outcome::wait)
    std::puts("8.8.8.8 has to wait");
  eth.on_arp({ethernet::arp_op::reply, router_mac, {0xc0a8'0101}, my_mac, {0xc0a8'0114}},
             now += vtr::time::milliseconds(2));
  eth.send(packet, far_away, now);
  eth.send(packet, ipv4_address::from_octets(192, 168, 1, 255), now); // to all on this wire

  eth.send(packet, nobody, now);
  while (eth.next_deadline() != instant::max()) { // nothing else to wait for
    now = std::max(now, eth.next_deadline());
    eth.on_timer(now);
  }

  now += vtr::time::seconds(60); // the router was last heard more than a minute ago
  for (int i = 0; i < 2; ++i)
    if (eth.send(packet, far_away, now) == outcome::wait)
      std::puts("the second packet has to wait");
}
