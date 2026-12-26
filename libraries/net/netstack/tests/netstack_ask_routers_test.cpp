// netstack_ipv6_test: the stack after its cable was out (ask_routers_again; see ipv6_test.hpp).
#include "ipv6_test.hpp"

#include <algorithm>

namespace {
const io::ipv6_address prefix2 = io::ipv6_address::from_groups(0x2001, 0xdb8, 2, 0, 0, 0, 0, 0);
const io::ipv6_address fixed = io::ipv6_address::from_groups(0x2001, 0xdb8, 3, 0, 0, 0, 0, 5);

void advertise(lab& world, std::vector<prefix_opt> prefixes) {
  world.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                              io::ipv6_address::all_nodes(), ra_msg(std::move(prefixes))));
}
// The host's usable address with this prefix; any() without one.
io::ipv6_address address_in(lab& world, const io::ipv6_address& prefix) {
  for (const auto& each : world.h.net.ipv6_addresses())
    if (each.usable() && each.address.matches(prefix, 64))
      return each.address;
  return {};
}
std::size_t routers_of(lab& world) {
  return static_cast<std::size_t>(std::ranges::count_if(
      world.h.net.ipv6_routers(), [](const net::v6::router& each) { return !each.ip.is_any(); }));
}
// A host with an address from the peer's prefix1, which has nothing more to say.
void settled(lab& world) {
  joined(world);
  advertise(world, {{}});
  advance(world.n, seconds(15));
  REQUIRE(!address_in(world, prefix1).is_any());
  REQUIRE(routers_of(world) == 1u);
  world.peer.captured.clear();
}
} // namespace

TEST_CASE("netstack-ipv6: after a moment without the cable, what a router repeats stays (RFC 4861 "
          "6.3.7)") {
  lab world;
  settled(world);
  const io::ipv6_address before = address_in(world, prefix1);
  world.h.net.ask_routers_again(seconds(10));
  advance(world.n, seconds(1));
  CHECK_EQ(world.peer.count(icmp6::type::router_solicitation), 1u);
  CHECK(address_in(world, prefix1) == before); // in use while the router is asked
  CHECK_EQ(dad_solicitations(world.peer, before), 0u);
  advertise(world, {{}});
  advance(world.n, seconds(60));
  CHECK(address_in(world, prefix1) == before);
  CHECK_EQ(routers_of(world), 1u);
  CHECK_EQ(world.peer.count(icmp6::type::router_solicitation), 1u); // it was answered
}

TEST_CASE("netstack-ipv6: after a moment without the cable, what no router repeats goes in the "
          "time given") {
  for (const bool another_answers : {false, true}) {
    lab world;
    settled(world);
    REQUIRE(world.h.net.add_ipv6_address(fixed, 64));
    advance(world.n, seconds(3));
    world.h.net.ask_routers_again(seconds(10));
    if (another_answers) {
      advance(world.n, seconds(1));
      advertise(world, {{.prefix = prefix2}});
    }
    advance(world.n, milliseconds(another_answers ? 8900 : 9900));
    CHECK(!address_in(world, prefix1).is_any());
    advance(world.n, milliseconds(200));
    CHECK(address_in(world, prefix1).is_any());
    CHECK_EQ(address_in(world, prefix2).is_any(), !another_answers);
    CHECK_EQ(routers_of(world), another_answers ? 1u : 0u);
    CHECK(address_in(world, fixed) == fixed); // no router gave it
    CHECK_EQ(world.peer.count(icmp6::type::router_solicitation), another_answers ? 1u : 3u);
  }
}

TEST_CASE("netstack-ipv6: a check that the cable interrupted begins again") {
  lab world;
  settled(world);
  REQUIRE(world.h.net.add_ipv6_address(fixed, 64));
  advance(world.n, milliseconds(500)); // asked once, not yet its own
  REQUIRE(dad_solicitations(world.peer, fixed) == 1u);
  world.h.net.ask_routers_again(seconds(10));
  advance(world.n, seconds(3));
  CHECK_EQ(dad_solicitations(world.peer, fixed), 2u);
  CHECK(address_in(world, fixed) == fixed);
}

TEST_CASE("netstack-ipv6: on another link the host begins as on its first (RFC 4862 5.4)") {
  lab world;
  settled(world);
  const io::ipv6_address own = world.ll();
  REQUIRE(world.h.net.add_ipv6_address(fixed, 64));
  advance(world.n, seconds(3));
  advertise(world, {{.prefix = prefix2}});
  advance(world.n, seconds(3));
  world.peer.captured.clear();

  world.h.net.ask_routers_again({});
  CHECK(address_in(world, prefix1).is_any());
  CHECK(address_in(world, prefix2).is_any());
  CHECK(world.ll().is_any()); // to be checked again
  CHECK_EQ(routers_of(world), 0u);
  CHECK(!world.h.net.ipv6_router_flags().seen);
  CHECK(!world.h.net.ipv6_on_link(prefix1));
  advance(world.n, seconds(4));
  CHECK(world.ll() == own);
  CHECK(address_in(world, fixed) == fixed);
  CHECK_EQ(dad_solicitations(world.peer, own), 1u);
  CHECK_EQ(dad_solicitations(world.peer, fixed), 1u);
  CHECK(world.peer.count(icmp6::type::router_solicitation) != 0u);
  // The group that the program joined is told of, and none is left that nobody here knew.
  std::size_t told = 0;
  for (const auto& report : world.peer.icmp(icmp6::type::mld_v2_report))
    for (std::size_t at = 8; at + 20 <= report.upper.size(); at += 20) {
      told += v6::read_address(report.upper.data() + at + 4) == mdns_group ? 1 : 0;
      CHECK(report.upper[at] != std::byte{icmp6::mld::change_to_include});
    }
  CHECK(told != 0u);
  advertise(world, {{}});
  advance(world.n, seconds(3));
  CHECK(!address_in(world, prefix1).is_any());
}

TEST_CASE("netstack-ipv6: an address that was another host's is tried again on another link") {
  lab world;
  settled(world);
  REQUIRE(world.h.net.add_ipv6_address(fixed, 64));
  world.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), fixed,
                              io::ipv6_address::all_nodes(), na_msg(fixed, false, true)));
  advance(world.n, seconds(3));
  REQUIRE(address_in(world, fixed).is_any());
  world.h.net.ask_routers_again(seconds(10));
  advance(world.n, seconds(3));
  CHECK(address_in(world, fixed).is_any()); // the same link: it is still the other's
  world.h.net.ask_routers_again({});
  advance(world.n, seconds(3));
  CHECK(address_in(world, fixed) == fixed);
}

TEST_CASE("netstack-ipv6: a stack without IPv6 asks no router") {
  net::testing::sim_network plain(1);
  auto& one = plain.add_host(2);
  one.net.ask_routers_again({});
  CHECK(one.net.ipv6_addresses().empty());
}
