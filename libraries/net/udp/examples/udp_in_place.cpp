// Sends a block of a file from where it lies: the headers in one buffer, the data in another.
#include <algorithm>
#include <array>
#include <cstdio>
#include <span>
#include <vector>
#include <vtr/udp/udp.hpp>

namespace ip = vtr::ip;
namespace udp = vtr::udp;
using vtr::io::ipv4_address;

constexpr auto me = ipv4_address::from_octets(192, 168, 1, 20);
constexpr auto screen = ipv4_address::from_octets(192, 168, 1, 30);

// guide: headers
using headers = std::array<std::byte, ip::header_size + udp::header_size>;

// The 28 bytes that go before `data`, which is read for its checksum and not copied. At
// most 1472 bytes of it, so that both fit one Ethernet frame.
headers headers_for(std::span<const std::byte> data) {
  headers out;
  const auto [ip_part, udp_part] =
      std::pair(std::span(out).first<ip::header_size>(), std::span(out).last<udp::header_size>());
  udp::write_header(udp_part, 40000, 5004, me, screen, data);
  ip::write(ip_part, {.total_length = static_cast<std::uint16_t>(out.size() + data.size()),
                      .dont_fragment = true,
                      .protocol = ip::proto::udp,
                      .source = me,
                      .destination = screen});
  return out;
}
// guide: end

// The bench: a device that is given two pieces and sends them as one packet.
void send(std::span<const std::byte> first, std::span<const std::byte> second) {
  std::vector<std::byte> wire(first.begin(), first.end());
  wire.insert(wire.end(), second.begin(), second.end());

  const auto outer = ip::parse(wire, true);
  const auto inner = outer ? udp::parse(outer->payload, me, screen, true) : std::nullopt;
  std::printf("%zu bytes on the wire, checksum %s\n", wire.size(), inner ? "right" : "wrong");
}

int main() {
  std::vector<std::byte> picture(4000, std::byte{0x5a}); // from a camera, say
  // guide: send
  for (std::span<const std::byte> rest = picture; !rest.empty();) {
    const auto block = rest.first(std::min<std::size_t>(rest.size(), 1472));
    const headers before = headers_for(block);
    send(before, block); // two pieces, one packet
    rest = rest.subspan(block.size());
  }
  // guide: end
}
