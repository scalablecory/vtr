// ip: IPv4 headers with checksums, parsed back with validation, and the interface
// configuration that decides where a datagram goes next.
#include <cstdio>
#include <vtr/ip/ipv4.hpp>

using namespace vtr;

int main() {
  std::byte packet[ip::header_size + 4]{std::byte{0}};
  ip::header h;
  h.total_length = sizeof packet;
  h.protocol = ip::proto::udp;
  h.source = io::ipv4_address::from_octets(192, 168, 1, 10);
  h.destination = io::ipv4_address::from_octets(8, 8, 8, 8);
  ip::write(packet, h); // fills in the header checksum

  auto p = ip::parse(packet, true);
  if (!p)
    return 1;
  std::printf("protocol %u, ttl %u, payload %zu bytes, header checksum %s\n", p->h.protocol,
              p->h.ttl, p->payload.size(),
              ip::checksum(std::span(packet, ip::header_size)) == 0 ? "valid" : "bad");

  packet[8] = std::byte{1}; // corrupt the TTL: parsing with verification refuses it
  ip::parse_error why{};
  const bool refused = !ip::parse(packet, true, &why) && why == ip::parse_error::bad_checksum;
  std::printf("corrupted header refused: %s\n", refused ? "yes" : "no");

  ip::interface_config cfg{io::ipv4_address::from_octets(192, 168, 1, 10), 24,
                           io::ipv4_address::from_octets(192, 168, 1, 1)};
  char a[16], b[16];
  a[io::format(cfg.next_hop(io::ipv4_address::from_octets(192, 168, 1, 77)), a)] = 0;
  b[io::format(cfg.next_hop(h.destination), b)] = 0;
  std::printf("next hop for 192.168.1.77: %s, for 8.8.8.8: %s\n", a, b);
  return refused ? 0 : 1;
}
