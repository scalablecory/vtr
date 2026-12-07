// ethernet: frame headers, ARP packets and the bounded neighbor cache (IPv4 address to
// MAC with reachability timeouts and retries), all without allocation.
#include <cstdio>
#include <vtr/ethernet/ethernet.hpp>

using namespace vtr;

int main() {
  const io::mac_address me{{0x02, 0, 0, 0, 0, 1}}, peer{{0x02, 0, 0, 0, 0, 2}};
  const auto my_ip = io::ipv4_address::from_octets(10, 0, 0, 1);
  const auto peer_ip = io::ipv4_address::from_octets(10, 0, 0, 2);

  // An ARP request for the peer, as it goes on the wire.
  std::byte frame[ethernet::header_size + ethernet::arp_size]{};
  ethernet::write(frame, {io::mac_address::broadcast(), me, ethernet::type_arp});
  ethernet::write_arp(std::span(frame).subspan(ethernet::header_size),
                      {ethernet::arp_op::request, me, my_ip, {}, peer_ip});

  // The receiving side parses it.
  auto h = ethernet::parse(frame);
  auto a = h ? ethernet::parse_arp(std::span(frame).subspan(ethernet::header_size)) : std::nullopt;
  if (!a)
    return 1;
  std::printf("type %04x, ARP op %d asks for %08x\n", h->type, static_cast<int>(a->op),
              a->target_ip.value);

  // The asker learns the answer and finds it in the cache until it expires.
  ethernet::neighbor_cache<4> cache;
  time::instant now{0};
  (void)cache.want_request(peer_ip, now); // a resolution is in progress
  cache.learn(peer_ip, peer, now, true);
  auto mac = cache.lookup(peer_ip, now + time::seconds(1));
  std::printf("peer resolved: %s\n", mac && *mac == peer ? "yes" : "no");
  return mac ? 0 : 1;
}
