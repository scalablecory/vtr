// netstack_ipv6_test: the stack on a device whose hardware address changed (set_mac and
// announce_ipv6; see ipv6_test.hpp).
#include "ipv6_test.hpp"

#include <algorithm>

namespace {
const io::mac_address other_mac{{0x02, 0, 0, 0, 0, 0x42}};

// The one advertisement: unsolicited, to every node, of `address` at other_mac.
void check_advertised(const raw_peer& peer, const io::ipv6_address& address) {
  const auto told = peer.icmp(icmp6::type::neighbor_advertisement);
  REQUIRE(told.size() == 1u);
  const sent& one = told[0];
  CHECK(one.dst_mac == mcast_mac(io::ipv6_address::all_nodes()));
  CHECK(one.h.destination == io::ipv6_address::all_nodes());
  CHECK(one.h.source == address);
  CHECK_EQ(one.h.hop_limit, 255);
  REQUIRE(one.upper.size() == 32u);
  CHECK_EQ(std::to_integer<int>(one.upper[4]), 0x20); // Override alone
  CHECK(v6::read_address(one.upper.data() + 8) == address);
  CHECK_EQ(std::to_integer<int>(one.upper[24]), int{nd::option::target_link_layer});
  CHECK(ethernet::load_mac(one.upper.data() + 26) == other_mac);
}

std::size_t reports_of(const raw_peer& peer, const io::ipv6_address& group) {
  std::size_t count = 0;
  for (const auto& s : peer.icmp(icmp6::type::mld_v2_report))
    for (std::size_t at = 8; at + 20 <= s.upper.size(); at += 20)
      count += v6::read_address(s.upper.data() + at + 4) == group ? 1 : 0;
  return count;
}
} // namespace

TEST_CASE("netstack-ipv6: another hardware address is advertised for each usable address, and "
          "the groups are reported again (RFC 4861 7.2.6)") {
  lab world;
  joined(world);
  net::stack& st = world.h.net;
  const io::ipv6_address own = world.ll();
  // A datagram that waits for a neighbor's hardware address, and an address still tentative.
  const auto neighbor = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x98);
  const auto tentative = io::ipv6_address::from_groups(0x2001, 0xdb8, 1, 0, 0, 0, 0, 2);
  fixed_buffer_pool<2048, 4> pool;
  auto udp = st.udp6_bind(5000);
  REQUIRE(send6(udp, pool, {neighbor, 9}, 10).status.has_value());
  REQUIRE(st.add_ipv6_address(tentative, 64));
  advance(world.n, milliseconds(1)); // what these two sent has arrived
  world.peer.captured.clear();

  st.set_mac(other_mac);
  st.announce_ipv6();
  advance(world.n, milliseconds(1));
  CHECK(world.ll() == own);
  check_advertised(world.peer, own);
  // The datagram that waited leaves with the new address.
  world.peer.send(icmp6_frame(other_mac, neighbor, own, na_msg(neighbor, true, true)));
  advance(world.n, milliseconds(1));
  CHECK_EQ(udp_sent(world.peer).size(), 1u);
  advance(world.n, seconds(3));
  CHECK_EQ(reports_of(world.peer, mdns_group), 2u); // Robustness Variable
  CHECK(std::ranges::all_of(world.peer.captured, [](const std::vector<std::byte>& f) {
    return ethernet::load_mac(f.data() + 6) == other_mac;
  }));
}
