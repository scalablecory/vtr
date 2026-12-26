// A machine that Linux finds and pings: it answers "who has 192.0.2.20?" and then the pings, on a
// TAP device.
#include <array>
#include <cstdio>
#include <fcntl.h>
#include <linux/if.h>
#include <linux/if_tun.h>
#include <span>
#include <sys/ioctl.h>
#include <unistd.h>
#include <vtr/ethernet/frame.hpp>
#include <vtr/ip/echo.hpp>

namespace ethernet = vtr::ethernet;
namespace ip = vtr::ip;

constexpr vtr::io::mac_address my_mac{{0x02, 0x00, 0x00, 0x00, 0x00, 0x20}};
constexpr ip::interface_config net{.address = vtr::io::ipv4_address::from_octets(192, 0, 2, 20),
                                   .prefix_length = 24};

// guide: answer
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
// guide: end

int main() {
  const int wire = open("/dev/net/tun", O_RDWR);
  ifreq device{{"tap0"}, {}};
  device.ifr_flags = IFF_TAP | IFF_NO_PI; // whole frames, and nothing around them
  if (wire < 0 || ioctl(wire, TUNSETIFF, &device) < 0) {
    std::perror("tap0");
    return 1;
  }
  std::puts("192.0.2.20 answers pings");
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
