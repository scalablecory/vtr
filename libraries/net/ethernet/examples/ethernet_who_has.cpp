// Answers "who has 192.168.1.20?", so that others on the wire can find this device.
#include <array>
#include <cstdio>
#include <optional>
#include <span>
#include <vtr/ethernet/frame.hpp>

namespace ethernet = vtr::ethernet;
using vtr::io::ipv4_address;
using vtr::io::mac_address;

constexpr mac_address my_mac{{0x02, 0x00, 0x00, 0x00, 0x00, 0x20}};
constexpr auto my_ip = ipv4_address::from_octets(192, 168, 1, 20);

// Turns a received question into the answer to it, in place. Nothing: it was not for us.
std::optional<std::span<std::byte>> answer(std::span<std::byte> frame) {
  const auto outer = ethernet::parse(frame);
  if (!outer || outer->type != ethernet::type_arp)
    return std::nullopt;
  const auto asked = ethernet::parse_arp(ethernet::payload_of(frame));
  if (!asked || asked->op != ethernet::arp_op::request || asked->target_ip != my_ip ||
      asked->sender_mac.is_multicast()) // the answer would go to many
    return std::nullopt;
  const auto reply = ethernet::write_arp_reply(frame, *asked, my_mac);
  return reply ? std::optional(*reply) : std::nullopt; // none: the frame was cut short
}

void show(std::span<const std::byte> frame) {
  for (std::size_t i = 0; i < ethernet::header_size + ethernet::arp_size; ++i)
    std::printf("%02x%s", std::to_integer<unsigned>(frame[i]), i % 14 == 13 ? "\n" : " ");
}

int main() {
  // The bench: a phone at 192.168.1.7 asks everyone on the wire.
  constexpr mac_address phone{{0x02, 0x00, 0x00, 0x00, 0x00, 0x07}};
  std::array<std::byte, ethernet::min_frame> room;
  for (const ipv4_address wanted : {my_ip, ipv4_address::from_octets(192, 168, 1, 21)}) {
    const auto question =
        ethernet::write_arp_frame(room, mac_address::broadcast(),
                                  {ethernet::arp_op::request, phone, {0xc0a8'0107}, {}, wanted});
    if (!question)
      return 1;
    show(*question);
    if (const auto reply = answer(*question)) {
      std::puts("for us, so we send");
      show(*reply);
    } else {
      std::puts("not ours: we say nothing");
    }
  }
}
