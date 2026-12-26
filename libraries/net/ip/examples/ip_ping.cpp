// Answers pings. Linux hands it whole packets, through a TUN device, and gets the answers back.
#include <array>
#include <cstdio>
#include <fcntl.h>
#include <linux/if.h>
#include <linux/if_tun.h>
#include <span>
#include <sys/ioctl.h>
#include <unistd.h>
#include <vtr/ip/echo.hpp>

namespace ip = vtr::ip;

// Writes the answer to a ping of our address over the ping. Empty: it is something else.
std::span<std::byte> answer_ping(std::span<std::byte> packet, const ip::interface_config& net) {
  const auto outer = ip::parse(packet, ip::verify::yes);
  if (!outer || outer->h.destination != net.address || !net.can_answer(outer->h.source))
    return {};
  const auto ping = ip::parse_echo(*outer, ip::verify::yes);
  if (!ping || !ping->request)
    return {};
  const auto answer = ip::write_echo(packet, ip::reply_to(*ping), net.address, outer->h.source);
  return answer ? *answer : std::span<std::byte>{}; // it always fits: it is no longer than the ping
}

int main() {
  // A wire: one end is the network interface tun0 of Linux, the other is this file.
  const int wire = open("/dev/net/tun", O_RDWR);
  ifreq device{{"tun0"}, {}};
  device.ifr_flags = IFF_TUN | IFF_NO_PI; // whole IP packets, and nothing around them
  if (wire < 0 || ioctl(wire, TUNSETIFF, &device) < 0) {
    std::perror("tun0");
    return 1;
  }
  constexpr ip::interface_config net{.address = vtr::io::ipv4_address::from_octets(192, 0, 2, 2),
                                     .prefix_length = 24};
  std::puts("192.0.2.2 answers pings");
  std::fflush(stdout);

  std::array<std::byte, 1500> room;
  for (ssize_t size; (size = read(wire, room.data(), room.size())) > 0;) {
    const auto answer = answer_ping(std::span(room).first(static_cast<std::size_t>(size)), net);
    if (!answer.empty() && write(wire, answer.data(), answer.size()) < 0)
      std::perror("an answer is lost");
  }
  std::perror("tun0");
  return 1;
}
