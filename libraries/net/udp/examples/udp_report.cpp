// Makes one line of a log into a whole IP packet: no socket, no operating system.
#include <array>
#include <cstdio>
#include <span>
#include <vtr/udp/packet.hpp>

namespace ip = vtr::ip;
namespace udp = vtr::udp;
using vtr::io::ipv4_address;
using vtr::io::ipv6_address;

void show(const ip::written& packet) {
  if (!packet) {
    std::printf("no packet: %s\n", ip::describe(packet.error()));
    return;
  }
  for (std::size_t i = 0; i < packet->size(); ++i)
    std::printf("%02x%s", std::to_integer<unsigned>((*packet)[i]),
                i % 16 == 15 || i + 1 == packet->size() ? "\n" : " ");
}

int main() {
  // guide: report
  constexpr auto cellar = ipv4_address::from_octets(192, 168, 1, 20);
  constexpr auto log_server = ipv4_address::from_octets(192, 168, 1, 2);
  std::array<std::byte, 1500> room; // what Ethernet carries in one frame

  show(udp::write_packet(room, {cellar, 40000}, {log_server, 514}, "<14>cellar: door open"));
  // guide: end

  // guide: six
  constexpr auto cellar6 = ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x20);
  constexpr auto log_server6 = ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 2);
  show(udp::write_packet(room, {cellar6, 40000}, {log_server6, 514}, "<14>cellar: door open"));
  // guide: end

  show(udp::write_packet(std::span(room).first(40), {cellar, 40000}, {log_server, 514},
                         "<14>cellar: door open"));
}
