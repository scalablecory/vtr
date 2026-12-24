// Sends a block of a file from where it lies: the headers in one buffer, the data in another.
#include <algorithm>
#include <array>
#include <cstdio>
#include <span>
#include <vector>
#include <vtr/udp/packet.hpp>

namespace ip = vtr::ip;
namespace udp = vtr::udp;
using vtr::io::ipv4_address;
using vtr::io::ipv4_endpoint;

constexpr ipv4_endpoint me{ipv4_address::from_octets(192, 168, 1, 20), 40000};
constexpr ipv4_endpoint screen{ipv4_address::from_octets(192, 168, 1, 30), 5004};

// The bench: a device that is given two pieces and sends them as one packet.
void send(std::span<const std::byte> first, std::span<const std::byte> second) {
  std::vector<std::byte> wire(first.begin(), first.end());
  wire.insert(wire.end(), second.begin(), second.end());

  const auto outer = ip::parse(wire, ip::verify::yes);
  const auto got = outer ? udp::parse(*outer, ip::verify::yes) : std::unexpected(outer.error());
  std::printf("%zu bytes on the wire: %s\n", wire.size(),
              got ? "as sent" : ip::describe(got.error()));
}

int main() {
  std::vector<std::byte> picture(4000, std::byte{0x5a}); // from a camera, say
  // guide: send
  std::array<std::byte, 64> room;
  for (std::span<const std::byte> rest = picture; !rest.empty();) {
    const auto block = rest.first(std::min<std::size_t>(rest.size(), 1472)); // fits one frame
    if (const auto headers = udp::write_headers(room, me, screen, block))
      send(*headers, block); // two pieces, one packet
    rest = rest.subspan(block.size());
  }
  // guide: end
}
