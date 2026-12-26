// Sends each line that it reads to two log servers, one over IPv4 and one over IPv6. It has no
// socket: it writes whole packets into a TUN device, and Linux gets them as from a wire.
#include <array>
#include <cstdio>
#include <fcntl.h>
#include <iostream>
#include <linux/if.h>
#include <linux/if_tun.h>
#include <string>
#include <sys/ioctl.h>
#include <unistd.h>
#include <vtr/udp/packet.hpp>

namespace ip = vtr::ip;
namespace udp = vtr::udp;
using vtr::io::ipv4_address;
using vtr::io::ipv6_address;

bool send(int wire, const ip::written& packet) {
  if (!packet)
    return std::printf("not sent: %s\n", ip::describe(packet.error())), false;
  if (write(wire, packet->data(), packet->size()) < 0)
    return std::perror("not sent"), false;
  return true;
}

int main() {
  const int wire = open("/dev/net/tun", O_RDWR);
  ifreq device{{"tun0"}, {}};
  device.ifr_flags = IFF_TUN | IFF_NO_PI; // whole IP packets, and nothing around them
  if (wire < 0 || ioctl(wire, TUNSETIFF, &device) < 0) {
    std::perror("tun0");
    return 1;
  }
  constexpr auto cellar = ipv4_address::from_octets(192, 0, 2, 20);
  constexpr auto server = ipv4_address::from_octets(192, 0, 2, 1);
  constexpr auto cellar6 = ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 0x20);
  constexpr auto server6 = ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 1);

  std::array<std::byte, 1500> room; // the longest packet that the wire takes
  bool all = true;                  // left for the wire; whether they arrive, nobody says
  for (std::string line; std::getline(std::cin, line);) {
    line = "<14>cellar: " + line + "\n"; // 14: from a program, for information
    all &= send(wire, udp::write_packet(room, {cellar, 40000}, {server, 514}, line));
    all &= send(wire, udp::write_packet(room, {cellar6, 40000}, {server6, 514}, line));
  }
  return all ? 0 : 1;
}
