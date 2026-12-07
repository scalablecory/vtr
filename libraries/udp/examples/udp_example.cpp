// udp: a datagram finished in place (header and checksum over the pseudo-header) and
// parsed back with checksum verification.
#include <cstdio>
#include <cstring>
#include <vtr/udp/udp.hpp>

using namespace vtr;

int main() {
  const auto src = io::ipv4_address::from_octets(10, 0, 0, 1);
  const auto dst = io::ipv4_address::from_octets(10, 0, 0, 2);
  std::byte seg[udp::header_size + 5];
  std::memcpy(seg + udp::header_size, "hello", 5); // the payload goes in first
  udp::finish(seg, 40000, 9, src, dst);

  auto p = udp::parse(seg, src, dst, true);
  if (!p)
    return 1;
  std::printf("%u -> %u, %zu payload bytes: %.*s\n", p->h.source_port, p->h.destination_port,
              p->payload.size(), static_cast<int>(p->payload.size()),
              reinterpret_cast<const char*>(p->payload.data()));
  // The same bytes claimed by another source fail the pseudo-header checksum.
  const bool refused = !udp::parse(seg, io::ipv4_address::from_octets(10, 0, 0, 3), dst, true);
  std::printf("wrong source refused: %s\n", refused ? "yes" : "no");
  return refused ? 0 : 1;
}
