// netstack_ipv6_test: the stack while its cable is out and after (look_at_link and
// ask_routers_again; see ipv6_test.hpp).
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
// A host with an address from the peer's prefix1, which has nothing more to say. Its cable has been
// looked at since it asked.
net::v6::link_watch settled(lab& world) {
  net::v6::link_watch kept;
  joined(world);
  advertise(world, {{}});
  world.h.net.look_at_link(true, kept);
  advance(world.n, seconds(15));
  REQUIRE(!address_in(world, prefix1).is_any());
  REQUIRE(routers_of(world) == 1u);
  REQUIRE(world.peer.count(icmp6::type::router_solicitation) == kept.asked);
  world.peer.captured.clear();
  return kept;
}

// One who looks at the host's cable four times a second and tells the stack. What the host sends
// while the cable is out still comes to the peer, to be counted.
struct watcher {
  lab& world;
  net::v6::link_watch kept;
  std::vector<instant> asked; // when the routers were
  void pass(duration span, bool in) {
    for (const instant until = world.n.w.now() + span; world.n.w.now() < until;) {
      world.h.net.look_at_link(in, kept);
      for (int part = 0; part < 5; ++part) {
        const std::size_t before = world.peer.count(icmp6::type::router_solicitation);
        advance(world.n, milliseconds(50));
        if (world.peer.count(icmp6::type::router_solicitation) == before)
          continue;
        CHECK(in);
        asked.push_back(world.n.w.now());
      }
    }
  }
  // The cable is out for `span`; then the stack is asked to ask.
  void out_for(duration span, duration known_for = seconds(10)) {
    pass(span, false);
    world.h.net.ask_routers_again(known_for, kept);
  }
  [[nodiscard]] duration least_apart() const {
    duration least = seconds(1000);
    for (std::size_t i = 1; i < asked.size(); ++i)
      least = std::min(least, asked[i] - asked[i - 1]);
    return least;
  }
};
} // namespace

TEST_CASE("netstack-ipv6: after a moment without the cable, what a router repeats stays (RFC 4861 "
          "6.3.7)") {
  lab world;
  net::v6::link_watch kept = settled(world);
  const io::ipv6_address before = address_in(world, prefix1);
  world.h.net.ask_routers_again(seconds(10), kept);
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
    net::v6::link_watch kept = settled(world);
    REQUIRE(world.h.net.add_ipv6_address(fixed, 64));
    advance(world.n, seconds(3));
    world.h.net.look_at_link(false, kept);
    world.h.net.ask_routers_again(seconds(10), kept);
    if (another_answers) {
      advance(world.n, seconds(1));
      advertise(world, {{.prefix = prefix2}});
    }
    advance(world.n, milliseconds(another_answers ? 8900 : 9900));
    CHECK(!address_in(world, prefix1).is_any());
    advance(world.n, milliseconds(200));
    CHECK(address_in(world, prefix1).is_any());
    CHECK(!world.h.net.ipv6_on_link(prefix1));
    CHECK_EQ(address_in(world, prefix2).is_any(), !another_answers);
    CHECK_EQ(routers_of(world), another_answers ? 1u : 0u);
    CHECK(address_in(world, fixed) == fixed); // no router gave it
    CHECK_EQ(world.peer.count(icmp6::type::router_solicitation), another_answers ? 1u : 3u);
  }
}

TEST_CASE("netstack-ipv6: what routers told holds for the time given from each return of the "
          "cable, and not longer than they said") {
  for (const std::uint32_t valid : {86400u, 30u}) {
    lab world;
    joined(world);
    advertise(world, {{.valid = valid, .preferred = 20}});
    const instant told = world.n.w.now();
    advance(world.n, seconds(3));
    watcher cable{world, {}, {}};
    // 9 s without the cable, twice, 1.5 s apart: the time did not run meanwhile.
    for (int time = 0; time < 2; ++time) {
      cable.out_for(seconds(9));
      cable.pass(milliseconds(1500), true);
      CHECK(!address_in(world, prefix1).is_any());
      CHECK(world.h.net.ipv6_on_link(prefix1));
      CHECK_EQ(routers_of(world), 1u);
    }
    cable.pass(seconds(8), true); // 9.5 s after the last return
    CHECK_EQ(address_in(world, prefix1).is_any(), valid == 30u);
    if (valid == 30u) {
      REQUIRE(world.n.w.now() - told >= seconds(30));
      CHECK(!world.h.net.ipv6_on_link(prefix1));
    }
    cable.pass(seconds(2), true);
    CHECK(address_in(world, prefix1).is_any());
    CHECK_EQ(routers_of(world), 0u);
  }
}

TEST_CASE("netstack-ipv6: a check that the cable interrupted begins again") {
  lab world;
  watcher cable{world, settled(world), {}};
  REQUIRE(world.h.net.add_ipv6_address(fixed, 64));
  advance(world.n, milliseconds(500)); // asked once, not yet its own
  REQUIRE(dad_solicitations(world.peer, fixed) == 1u);
  cable.pass(seconds(5), false);
  CHECK(address_in(world, fixed).is_any());
  CHECK_EQ(dad_solicitations(world.peer, fixed), 1u);
  world.peer.captured.clear();
  world.h.net.ask_routers_again(seconds(10), cable.kept);
  cable.pass(seconds(3), true);
  CHECK_EQ(dad_solicitations(world.peer, fixed), 1u);
  CHECK(address_in(world, fixed) == fixed);
  // A switch that forwards by the groups' reports hears this one before the question (RFC 4862
  // 5.4.2).
  const auto reports = world.peer.icmp(icmp6::type::mld_v2_report);
  CHECK(std::ranges::any_of(reports, [](const sent& each) {
    return v6::read_address(each.upper.data() + 12) == io::ipv6_address::solicited_node(fixed);
  }));
}

TEST_CASE("netstack-ipv6: no address passes its check while the cable is out, whatever time a "
          "router gave for it") {
  for (const bool hurried : {false, true}) {
    lab world;
    watcher cable{world, settled(world), {}};
    if (hurried) {
      auto message = ra_msg({{}});
      store_be32(message.data() + 12, 50); // RetransTimer: 50 ms
      world.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                                  io::ipv6_address::all_nodes(), std::move(message)));
      advance(world.n, seconds(1));
    }
    cable.pass(seconds(1), false);
    REQUIRE(world.h.net.add_ipv6_address(fixed, 64));
    advance(world.n, milliseconds(200)); // before the next look
    CHECK(address_in(world, fixed).is_any());
    for (int part = 0; part < 20; ++part) {
      cable.pass(milliseconds(250), false);
      CHECK(address_in(world, fixed).is_any());
    }
    world.h.net.ask_routers_again(seconds(10), cable.kept);
    cable.pass(seconds(3), true);
    CHECK(address_in(world, fixed) == fixed);
  }
}

TEST_CASE("netstack-ipv6: a host without a link-local address yet checks it when the cable is in, "
          "and then asks the routers") {
  lab world;
  watcher cable{world, {}, {}};
  cable.pass(seconds(5), false);
  CHECK(world.ll().is_any());
  CHECK_EQ(world.peer.count(icmp6::type::router_solicitation), 0u);
  world.peer.captured.clear();
  world.h.net.ask_routers_again({}, cable.kept);
  cable.pass(seconds(12), true);
  CHECK(!world.ll().is_any());
  CHECK_EQ(dad_solicitations(world.peer, world.ll()), 1u);
  CHECK_EQ(cable.asked.size(), 3u);
  for (const sent& each : world.peer.icmp(icmp6::type::router_solicitation))
    CHECK(each.h.source == world.ll());
}

TEST_CASE("netstack-ipv6: routers are asked three times at most for each return of the cable, 4 s "
          "apart (RFC 4861 6.3.7)") {
  { // It comes and goes.
    lab world;
    watcher cable{world, settled(world), {}};
    for (int time = 0; time < 12; ++time) {
      cable.out_for(milliseconds(500));
      cable.pass(milliseconds(1250), true);
    }
    cable.pass(seconds(20), true);
    CHECK(cable.asked.size() >= 5u);
    CHECK(cable.least_apart() >= seconds(4));
  }
  // The network turns out to be another one, at some moment after the return.
  for (const int after_ms : {0, 750, 1000, 2000, 5000, 6000, 10000})
    for (const bool answered : {false, true}) {
      lab world;
      watcher cable{world, settled(world), {}};
      cable.out_for(seconds(2));
      cable.pass(milliseconds(after_ms), true);
      world.h.net.ask_routers_again({}, cable.kept);
      if (answered) {
        cable.pass(seconds(20), true);
        advertise(world, {{}});
      }
      cable.pass(seconds(40), true);
      CHECK_EQ(cable.asked.size(), 3u);
      CHECK(cable.least_apart() >= seconds(4));
      CHECK(!world.ll().is_any());
    }
}

TEST_CASE("netstack-ipv6: on another link the host begins as on its first (RFC 4862 5.4)") {
  lab world;
  net::v6::link_watch kept = settled(world);
  const io::ipv6_address own = world.ll();
  REQUIRE(world.h.net.add_ipv6_address(fixed, 64));
  advance(world.n, seconds(3));
  advertise(world, {{.prefix = prefix2}});
  advance(world.n, seconds(3));
  world.peer.captured.clear();
  const auto knows_peer = [&] {
    return std::ranges::any_of(world.h.net.ipv6_neighbors(),
                               [](const net::v6::neighbor& each) { return each.ip == peer_ll; });
  };
  REQUIRE(knows_peer());

  world.h.net.look_at_link(false, kept);
  world.h.net.ask_routers_again({}, kept);
  CHECK(!knows_peer());
  CHECK(address_in(world, prefix1).is_any());
  CHECK(address_in(world, prefix2).is_any());
  CHECK(world.ll().is_any()); // to be checked again
  CHECK_EQ(routers_of(world), 0u);
  CHECK(!world.h.net.ipv6_router_flags().seen);
  CHECK(!world.h.net.ipv6_on_link(prefix1));
  advance(world.n, seconds(4));
  CHECK(world.ll() == own);
  CHECK(address_in(world, fixed) == fixed);
  CHECK(address_in(world, prefix1).is_any()); // no router has told of these here
  CHECK(address_in(world, prefix2).is_any());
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
  net::v6::link_watch kept = settled(world);
  REQUIRE(world.h.net.add_ipv6_address(fixed, 64));
  world.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), fixed,
                              io::ipv6_address::all_nodes(), na_msg(fixed, false, true)));
  advance(world.n, seconds(3));
  REQUIRE(address_in(world, fixed).is_any());
  world.h.net.ask_routers_again(seconds(10), kept);
  advance(world.n, seconds(3));
  CHECK(address_in(world, fixed).is_any()); // the same link: it is still the other's
  world.h.net.ask_routers_again({}, kept);
  advance(world.n, seconds(3));
  CHECK(address_in(world, fixed) == fixed);
  // It is in the group again in which its neighbors ask for it.
  world.peer.captured.clear();
  const auto group = io::ipv6_address::solicited_node(fixed);
  world.peer.send(icmp6_frame(mcast_mac(group), peer_ll, group, ns_msg(fixed, true)));
  advance(world.n, seconds(1));
  CHECK_EQ(world.peer.count(icmp6::type::neighbor_advertisement), 1u);
}

TEST_CASE("netstack-ipv6: a stack without IPv6 asks no router") {
  net::testing::sim_network plain(1);
  auto& one = plain.add_host(2);
  net::v6::link_watch kept;
  one.net.look_at_link(false, kept);
  one.net.ask_routers_again({}, kept);
  CHECK(one.net.ipv6_addresses().empty());
}
