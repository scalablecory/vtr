// Watches a wire for an address that changes hands: a machine swapped, or a stranger who
// says that he is the router.
#include <array>
#include <cstdio>
#include <map>
#include <span>
#include <utility>
#include <vtr/ethernet/ethernet.hpp>

namespace ethernet = vtr::ethernet;
using vtr::io::ipv4_address;
using vtr::io::mac_address;

// guide: watch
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
// guide: end

int main() {
  constexpr mac_address router{{0x02, 0, 0, 0, 0, 0x01}}, phone{{0x02, 0, 0, 0, 0, 0x07}},
      stranger{{0x06, 0x66, 0, 0, 0, 0x13}};
  constexpr auto router_ip = ipv4_address::from_octets(192, 168, 1, 1);
  constexpr auto phone_ip = ipv4_address::from_octets(192, 168, 1, 7);

  watcher watch;
  const auto hear = [&](ethernet::arp_op op, mac_address from, ipv4_address says, mac_address to,
                        ipv4_address about) {
    std::array<std::byte, 60> frame{};
    ethernet::write(frame, {to, from, ethernet::type_arp});
    ethernet::write_arp(std::span(frame).subspan(ethernet::header_size),
                        {op, from, says, {}, about});
    watch.on_frame(frame);
    watch.on_frame(std::span(frame).first(30)); // cut off: says nothing
  };
  hear(ethernet::arp_op::request, phone, phone_ip, mac_address::broadcast(), router_ip);
  hear(ethernet::arp_op::reply, router, router_ip, phone, phone_ip);
  hear(ethernet::arp_op::reply, router, router_ip, phone, phone_ip);
  hear(ethernet::arp_op::reply, stranger, router_ip, phone, phone_ip);
}
