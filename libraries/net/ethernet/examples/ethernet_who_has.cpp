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
