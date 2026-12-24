// Makes one line of a log into a whole IPv4 packet: no socket, no operating system.
#include <algorithm>
#include <array>
#include <cstdio>
#include <span>
#include <string_view>
#include <vtr/udp/udp.hpp>

namespace ip = vtr::ip;
namespace udp = vtr::udp;
using vtr::io::ipv4_address;

// Writes the packet into `room` and returns the part that it fills, empty if it is too long.
std::span<std::byte> make_report(std::span<std::byte> room, std::string_view line,
                                 ipv4_address from, ipv4_address to) {
  const std::size_t size = ip::header_size + udp::header_size + line.size();
  if (size > room.size() || size > 1500) // 1500: what Ethernet carries in one frame
    return {};
  const auto packet = room.first(size);
  const auto datagram = packet.subspan(ip::header_size);
  std::ranges::copy(std::as_bytes(std::span(line)), datagram.begin() + udp::header_size);
  udp::finish(datagram, 40000, 514, from, to); // 514: where a log server listens

  ip::write(packet, {.total_length = static_cast<std::uint16_t>(size),
                     .dont_fragment = true,
                     .protocol = ip::proto::udp,
                     .source = from,
                     .destination = to});
  return packet;
}

int main() {
  std::array<std::byte, 128> room;
  const auto packet = make_report(room, "<14>cellar: door open", {0xc0a8'0114}, {0xc0a8'0102});

  for (std::size_t i = 0; i < packet.size(); ++i)
    std::printf("%02x%s", std::to_integer<unsigned>(packet[i]),
                i % 16 == 15 || i + 1 == packet.size() ? "\n" : " ");
}
