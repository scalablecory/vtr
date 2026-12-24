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
