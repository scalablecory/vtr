// netstack_ipv6_test: routers and SLAAC; the router's flags and addresses with lifetimes
// (for DHCPv6); address autoconfiguration (see ipv6_test.hpp).
#include "ipv6_test.hpp"

// --- routers and SLAAC -----------------------------------------------------------------------

TEST_CASE("netstack-ipv6: a router advertisement's prefix forms an address by SLAAC") {
  lab t;
  REQUIRE(t.link_local_up());
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                          io::ipv6_address::all_nodes(), ra_msg({prefix_opt{}}, 1800, 32, 1400)));
  advance(t.n, milliseconds(10));
  const auto* g = find_address(t.h, false);
  REQUIRE(g != nullptr);
  CHECK(g->state == net::v6::address_state::tentative);
  CHECK(g->autoconfigured);
  CHECK(g->address.matches(prefix1, 64));
  // The identifier differs from the link-local one (RFC 7217: per prefix).
  CHECK(std::memcmp(g->address.bytes.data() + 8, t.ll().bytes.data() + 8, 8) != 0);
  REQUIRE(t.n.run_until([&] { return preferred(t.h, false); }, seconds(3)));
  CHECK_EQ(t.h.net.ipv6_hop_limit(), 32);
  CHECK_EQ(t.h.net.ipv6_link_mtu(), 1400);
  REQUIRE(!t.h.net.ipv6_routers().empty());
  CHECK(t.h.net.ipv6_routers()[0].ip == peer_ll);
  // Source selection: global for a global destination, link-local for a link-local one.
  CHECK(t.h.net.ipv6_source_for(remote) == g->address);
  CHECK(t.h.net.ipv6_source_for(peer_ll) == t.ll());
  // An off-link echo request is answered through the router, whose address came with the
  // advertisement (no resolution).
  const std::size_t ns_before = t.peer.count(icmp6::type::neighbor_solicitation);
  t.peer.send(icmp6_frame(t.mac(), remote, g->address, echo_msg(1, 1), 60));
  REQUIRE(t.n.run_until([&] { return t.peer.count(icmp6::type::echo_reply) > 0; }, seconds(1)));
  auto r = t.peer.icmp(icmp6::type::echo_reply)[0];
  CHECK(r.dst_mac == peer_mac);
  CHECK(r.h.destination == remote);
  CHECK(r.h.source == g->address);
  CHECK_EQ(r.h.hop_limit, 32);
  CHECK_EQ(t.peer.count(icmp6::type::neighbor_solicitation), ns_before);
  // The global address's DAD came from the unspecified address too, though the link-local
  // one was usable by then (RFC 4862 5.4.2).
  bool dad_seen = false;
  for (auto& s : t.peer.icmp(icmp6::type::neighbor_solicitation))
    if (v6::read_address(s.upper.data() + 8) == g->address) {
      dad_seen = true;
      CHECK(s.h.source.is_any());
    }
  CHECK(dad_seen);
  // Soliciting stopped once a router answered (three would go out over 9 s otherwise).
  advance(t.n, seconds(12));
  CHECK(t.h.net.ipv6_stats()->router_solicitations_sent <= 1u);
}

TEST_CASE("netstack-ipv6: prefixes that cannot form an address are ignored") {
  lab t;
  REQUIRE(t.link_local_up());
  prefix_opt short_prefix;
  short_prefix.length = 48;
  prefix_opt link_local;
  link_local.prefix = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0);
  prefix_opt backwards; // preferred above valid
  backwards.prefix = io::ipv6_address::from_groups(0x2001, 0xdb8, 2, 0, 0, 0, 0, 0);
  backwards.valid = 100;
  backwards.preferred = 200;
  prefix_opt not_autonomous;
  not_autonomous.prefix = io::ipv6_address::from_groups(0x2001, 0xdb8, 3, 0, 0, 0, 0, 0);
  not_autonomous.autonomous = false;
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                          io::ipv6_address::all_nodes(),
                          ra_msg({short_prefix, link_local, backwards, not_autonomous})));
  advance(t.n, seconds(3));
  CHECK(find_address(t.h, false) == nullptr);
  CHECK_EQ(t.h.net.ipv6_stats()->prefixes_ignored, 3u);
  // The on-link one (not autonomous) still says where its addresses are: a destination in
  // it is resolved directly, not sent to the router. (The static address is in another
  // prefix, so only the advertised one makes the destination on-link.)
  const auto on_link = io::ipv6_address::from_groups(0x2001, 0xdb8, 3, 0, 0, 0, 0, 7);
  const auto mine = io::ipv6_address::from_groups(0x2001, 0xdb8, 4, 0, 0, 0, 0, 2);
  t.h.net.add_ipv6_address(mine);
  REQUIRE(t.n.run_until([&] { return preferred(t.h, false); }, seconds(3)));
  t.peer.send(icmp6_frame(t.mac(), on_link, mine, echo_msg(1, 1), 64));
  REQUIRE(t.n.run_until(
      [&] {
        for (auto& s : t.peer.icmp(icmp6::type::neighbor_solicitation))
          if (v6::read_address(s.upper.data() + 8) == on_link)
            return true;
        return false;
      },
      seconds(1)));
}

TEST_CASE("netstack-ipv6: address lifetimes deprecate and remove; a short valid lifetime "
          "does not cut a longer one") {
  lab t;
  REQUIRE(t.link_local_up());
  prefix_opt p;
  p.preferred = 10;
  p.valid = 20;
  auto ra = [&](const prefix_opt& o) {
    t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                            io::ipv6_address::all_nodes(), ra_msg({o})));
  };
  ra(p);
  REQUIRE(t.n.run_until([&] { return preferred(t.h, false); }, seconds(3)));
  // RFC 4862 5.5.3 (e): 5 s is below both two hours and the 18 s or so remaining: ignored.
  prefix_opt shorter = p;
  shorter.valid = 5;
  shorter.preferred = 5;
  ra(shorter);
  advance(t.n, seconds(9));
  CHECK(find_address(t.h, false) != nullptr); // the valid lifetime still holds
  REQUIRE(t.n.run_until(
      [&] {
        const auto* a = find_address(t.h, false);
        return a && a->state == net::v6::address_state::deprecated;
      },
      seconds(5)));
  // Deprecated addresses are a source only when nothing better exists.
  CHECK(t.h.net.ipv6_source_for(remote) == find_address(t.h, false)->address);
  REQUIRE(t.n.run_until([&] { return find_address(t.h, false) == nullptr; }, seconds(20)));
  // A valid lifetime of zero for a new prefix forms nothing.
  prefix_opt dead;
  dead.valid = 0;
  dead.preferred = 0;
  ra(dead);
  advance(t.n, seconds(3));
  CHECK(find_address(t.h, false) == nullptr);
}

TEST_CASE("netstack-ipv6: a router lifetime of zero removes the router; without one, off-link "
          "traffic has no route") {
  lab t;
  REQUIRE(t.link_local_up());
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                          io::ipv6_address::all_nodes(), ra_msg({prefix_opt{}})));
  REQUIRE(t.n.run_until([&] { return preferred(t.h, false); }, seconds(3)));
  REQUIRE(!t.h.net.ipv6_routers()[0].ip.is_any());
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                          io::ipv6_address::all_nodes(), ra_msg({}, 0)));
  advance(t.n, milliseconds(10));
  for (const auto& r : t.h.net.ipv6_routers())
    CHECK(r.ip.is_any());
  const auto g = find_address(t.h, false)->address;
  t.peer.send(icmp6_frame(t.mac(), remote, g, echo_msg(1, 1), 60));
  advance(t.n, seconds(1));
  CHECK_EQ(t.peer.count(icmp6::type::echo_reply), 0u);
  CHECK_EQ(t.h.net.ipv6_stats()->no_route, 1u);
}

TEST_CASE("netstack-ipv6: a redirect sends later packets to its target") {
  lab t;
  REQUIRE(t.link_local_up());
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                          io::ipv6_address::all_nodes(), ra_msg({prefix_opt{}})));
  REQUIRE(t.n.run_until([&] { return preferred(t.h, false); }, seconds(3)));
  const auto g = find_address(t.h, false)->address;
  // From the router: `remote` is better reached through fe80::77 at 02:...:77.
  const auto better = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x77);
  const io::mac_address better_mac{{0x02, 0, 0, 0, 0, 0x77}};
  std::vector<std::byte> m(40);
  m[0] = std::byte{icmp6::type::redirect};
  v6::write_address(m.data() + 8, better);
  v6::write_address(m.data() + 24, remote);
  std::byte tlla[8];
  nd::write_link_layer_option(tlla, nd::option::target_link_layer, better_mac);
  m.insert(m.end(), tlla, tlla + 8);
  // A redirect from someone other than the current first hop is ignored.
  const auto impostor = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x55);
  t.peer.send(icmp6_frame(t.mac(), impostor, t.ll(), m));
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), m));
  advance(t.n, milliseconds(10));
  CHECK_EQ(t.h.net.ipv6_stats()->redirects, 1u);
  CHECK_EQ(t.h.net.ipv6_stats()->nd_invalid, 1u);
  t.peer.send(icmp6_frame(t.mac(), remote, g, echo_msg(1, 1), 60));
  REQUIRE(t.n.run_until([&] { return t.peer.count(icmp6::type::echo_reply) > 0; }, seconds(1)));
  CHECK(t.peer.icmp(icmp6::type::echo_reply)[0].dst_mac == better_mac);
}

// --- for DHCPv6: the router's flags, addresses with lifetimes ----------------------------------

TEST_CASE("netstack-ipv6: the last router advertisement's Managed and Other flags are kept") {
  lab t;
  REQUIRE(t.link_local_up());
  CHECK(!t.h.net.ipv6_router_flags().seen);
  auto ra = ra_msg({}, 0);
  ra[5] = std::byte{0xc0}; // M and O
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), ra));
  advance(t.n, milliseconds(1));
  auto f = t.h.net.ipv6_router_flags();
  CHECK(f.seen);
  CHECK(f.managed);
  CHECK(f.other);
  ra[5] = std::byte{0x40}; // O only
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), ra));
  advance(t.n, milliseconds(1));
  f = t.h.net.ipv6_router_flags();
  CHECK(!f.managed);
  CHECK(f.other);
}

TEST_CASE("netstack-ipv6: an address with lifetimes passes DAD, has its lifetimes renewed, "
          "deprecates, expires, and can be removed") {
  lab t;
  REQUIRE(t.link_local_up());
  const auto a = io::ipv6_address::from_groups(0x2001, 0xdb8, 1, 0, 0, 0, 0, 0x100);
  const instant now = t.n.w.now();
  CHECK(!t.h.net.set_ipv6_address(t.ll(), 128, now, now)); // not the link-local
  CHECK(!t.h.net.set_ipv6_address(a, 128, now + seconds(20), now + seconds(10))); // P > V
  REQUIRE(t.h.net.set_ipv6_address(a, 128, now + seconds(30), now + seconds(60)));
  REQUIRE(t.h.net.find_ipv6_address(a) != nullptr);
  CHECK(t.h.net.find_ipv6_address(a)->state == net::v6::address_state::tentative);
  advance(t.n, seconds(2));
  CHECK(t.h.net.find_ipv6_address(a)->state == net::v6::address_state::preferred);
  // A renewal moves the lifetimes on; no new DAD.
  const auto ns_before = t.peer.count(icmp6::type::neighbor_solicitation);
  REQUIRE(t.h.net.set_ipv6_address(a, 128, now + seconds(40), now + seconds(80)));
  advance(t.n, seconds(33));
  CHECK(t.h.net.find_ipv6_address(a)->state == net::v6::address_state::preferred);
  CHECK_EQ(t.peer.count(icmp6::type::neighbor_solicitation), ns_before);
  advance(t.n, seconds(10)); // 45 s: past the preferred lifetime
  CHECK(t.h.net.find_ipv6_address(a)->state == net::v6::address_state::deprecated);
  // Renewed while deprecated: preferred again.
  REQUIRE(t.h.net.set_ipv6_address(a, 128, t.n.w.now() + seconds(10), now + seconds(80)));
  CHECK(t.h.net.find_ipv6_address(a)->state == net::v6::address_state::preferred);
  advance(t.n, seconds(40)); // 85 s: past the valid lifetime
  CHECK(t.h.net.find_ipv6_address(a) == nullptr);
  // Removed by hand.
  REQUIRE(t.h.net.set_ipv6_address(a, 128, t.n.w.now() + seconds(30), t.n.w.now() + seconds(60)));
  CHECK(t.h.net.remove_ipv6_address(a));
  CHECK(t.h.net.find_ipv6_address(a) == nullptr);
  CHECK(!t.h.net.remove_ipv6_address(a));
  CHECK(!t.h.net.remove_ipv6_address(t.ll()));
}

TEST_CASE("netstack-ipv6: an address with lifetimes another node holds is a duplicate and "
          "cannot be set again") {
  lab t;
  REQUIRE(t.link_local_up());
  const auto a = io::ipv6_address::from_groups(0x2001, 0xdb8, 1, 0, 0, 0, 0, 0x101);
  const instant now = t.n.w.now();
  REQUIRE(t.h.net.set_ipv6_address(a, 128, now + seconds(30), now + seconds(60)));
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                          io::ipv6_address::all_nodes(), na_msg(a, false, true)));
  advance(t.n, seconds(2));
  REQUIRE(t.h.net.find_ipv6_address(a) != nullptr);
  CHECK(t.h.net.find_ipv6_address(a)->state == net::v6::address_state::duplicate);
  CHECK(!t.h.net.set_ipv6_address(a, 128, now + seconds(30), now + seconds(60)));
  CHECK(t.h.net.remove_ipv6_address(a));
}

// --- address autoconfiguration (RFC 4862) -----------------------------------------------------

namespace {
// Capture indices of MLDv2 reports naming `group`, and of DAD solicitations for `target`.
std::vector<std::size_t> reports_of(const raw_peer& p, const io::ipv6_address& group) {
  std::vector<std::size_t> r;
  for (std::size_t i = 0; i < p.captured.size(); ++i) {
    auto s = decode(p.captured[i]);
    if (!s || s->icmp_type() != icmp6::type::mld_v2_report || s->upper.size() < 8)
      continue;
    const std::size_t n = load_be16(s->upper.data() + 6);
    std::size_t at = 8;
    for (std::size_t k = 0; k < n && at + 20 <= s->upper.size(); ++k) {
      if (v6::read_address(s->upper.data() + at + 4) == group)
        r.push_back(i);
      at += 20 + 16 * load_be16(s->upper.data() + at + 2) +
            4 * std::to_integer<std::size_t>(s->upper[at + 1]);
    }
  }
  return r;
}
std::vector<std::size_t> dad_of(const raw_peer& p, const io::ipv6_address& target) {
  std::vector<std::size_t> r;
  for (std::size_t i = 0; i < p.captured.size(); ++i)
    if (auto s = decode(p.captured[i]); s && s->icmp_type() == icmp6::type::neighbor_solicitation &&
                                        s->h.source.is_any() && s->upper.size() >= 24 &&
                                        v6::read_address(s->upper.data() + 8) == target)
      r.push_back(i);
  return r;
}
const net::v6::address_slot* slot_of(host& h, const io::ipv6_address& a) {
  for (const auto& s : h.net.ipv6_addresses())
    if (s.state != net::v6::address_state::unused && s.address == a)
      return &s;
  return nullptr;
}
const io::ipv6_address prefix2 = io::ipv6_address::from_groups(0x2001, 0xdb8, 2, 0, 0, 0, 0, 0);
} // namespace

TEST_CASE("netstack-ipv6: DupAddrDetectTransmits is configurable; zero turns detection off "
          "(RFC 4862 5.1)") {
  {
    lab t(1, [](net::stack_config& c) { c.ipv6_dad_transmits = 0; });
    advance(t.n, milliseconds(1));
    CHECK(preferred(t.h, true)); // at once, without the random delay
    advance(t.n, seconds(3));
    CHECK(dad_of(t.peer, find_address(t.h, true)->address).empty());
  }
  {
    lab t(1, [](net::stack_config& c) { c.ipv6_dad_transmits = 3; });
    const auto a = find_address(t.h, true)->address;
    REQUIRE(t.n.run_until([&] { return !dad_of(t.peer, a).empty(); }, seconds(2)));
    const instant first = t.n.w.now();
    REQUIRE(t.link_local_up());
    CHECK_EQ(dad_of(t.peer, a).size(), 3u);
    // Three RetransTimers from the first solicitation (seen after the link's delay).
    CHECK(t.n.w.now() - first >= seconds(3) - milliseconds(10));
    CHECK(t.n.w.now() - first <= seconds(3) + milliseconds(10));
  }
}

TEST_CASE("netstack-ipv6: the first DAD and its solicited-node report wait the same random "
          "delay, the report first (RFC 4862 5.4.2)") {
  std::vector<std::int64_t> delays;
  for (std::uint64_t seed = 1; seed <= 5; ++seed) {
    secret_salt = seed;
    lab t(seed, salted);
    const auto a = find_address(t.h, true)->address;
    const auto g = io::ipv6_address::solicited_node(a);
    const instant start = t.n.w.now();
    REQUIRE(t.n.run_until([&] { return !reports_of(t.peer, g).empty(); }, seconds(2)));
    delays.push_back((t.n.w.now() - start).ns);
    CHECK(t.n.w.now() - start <= seconds(1));
    advance(t.n, milliseconds(1));
    const auto ns = dad_of(t.peer, a);
    REQUIRE(ns.size() == 1u);
    CHECK(reports_of(t.peer, g)[0] < ns[0]);
  }
  std::sort(delays.begin(), delays.end());
  CHECK(std::unique(delays.begin(), delays.end()) - delays.begin() >= 4);
}

TEST_CASE("netstack-ipv6: an address from a multicast advertisement waits a random delay "
          "before its report and DAD; from a unicast one it does not (RFC 4862 5.4.2)") {
  std::vector<std::int64_t> delays;
  for (std::uint64_t seed = 1; seed <= 5; ++seed) {
    secret_salt = seed;
    lab t(seed, salted);
    REQUIRE(t.link_local_up());
    advertise(t, peer_ll, ra_msg({prefix_opt{}}));
    const instant sent = t.n.w.now() - milliseconds(1);
    const auto* s = find_address(t.h, false);
    REQUIRE(s != nullptr);
    const auto a = s->address;
    REQUIRE(t.n.run_until([&] { return !dad_of(t.peer, a).empty(); }, seconds(2)));
    delays.push_back((t.n.w.now() - sent).ns);
    CHECK(t.n.w.now() - sent <= seconds(1) + milliseconds(1));
    const auto r = reports_of(t.peer, io::ipv6_address::solicited_node(a));
    REQUIRE(!r.empty());
    CHECK(r[0] < dad_of(t.peer, a)[0]);
  }
  std::sort(delays.begin(), delays.end());
  CHECK(std::unique(delays.begin(), delays.end()) - delays.begin() >= 4);
  // Unicast to the link-local address: detection starts at once.
  lab t;
  REQUIRE(t.link_local_up());
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), ra_msg({prefix_opt{}})));
  advance(t.n, milliseconds(1));
  const auto* s = find_address(t.h, false);
  REQUIRE(s != nullptr);
  CHECK_EQ(dad_of(t.peer, s->address).size(), 1u);
}

TEST_CASE("netstack-ipv6: a tentative address takes only neighbor discovery: an echo request "
          "to it is dropped, a resolution solicitation for it ignored (RFC 4862 5.4, 5.4.3)") {
  lab t;
  const auto a = find_address(t.h, true)->address;
  t.peer.send(icmp6_frame(t.mac(), peer_ll, a, echo_msg(1, 1)));
  // A solicitation from a unicast source (address resolution) for the tentative address.
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::solicited_node(a)), peer_ll,
                          io::ipv6_address::solicited_node(a), ns_msg(a, true)));
  advance(t.n, milliseconds(5));
  CHECK_EQ(t.peer.count(icmp6::type::echo_reply), 0u);
  CHECK_EQ(t.peer.count(icmp6::type::neighbor_advertisement), 0u);
  CHECK(t.h.net.ipv6_stats()->not_for_us >= 1u);
  REQUIRE(t.link_local_up()); // not a duplicate
  CHECK_EQ(t.h.net.ipv6_stats()->dad_duplicates, 0u);
  CHECK_EQ(t.h.net.ipv6_stats()->echo_replies, 0u);
  // Usable now: answered (the reply waits on resolving the peer, which stays silent).
  t.peer.send(icmp6_frame(t.mac(), peer_ll, a, echo_msg(1, 2)));
  REQUIRE(t.n.run_until([&] { return t.h.net.ipv6_stats()->echo_replies == 1; }, seconds(1)));
}

TEST_CASE("netstack-ipv6: an advertisement claiming an address in use is counted and the "
          "address kept (RFC 4862 5.4.4)") {
  lab t;
  REQUIRE(t.link_local_up());
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                          io::ipv6_address::all_nodes(), na_msg(t.ll(), false, true)));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_stats()->address_conflicts, 1u);
  CHECK(preferred(t.h, true));
}

TEST_CASE("netstack-ipv6: an advertisement for a prefix in use resets the preferred lifetime "
          "and limits a shorter valid lifetime to two hours (RFC 4862 5.5.3 (e))") {
  lab t;
  REQUIRE(t.link_local_up());
  advertise(t, peer_ll, ra_msg({prefix_opt{.valid = 86400, .preferred = 10}}));
  REQUIRE(t.n.run_until([&] { return preferred(t.h, false); }, seconds(3)));
  const auto a = find_address(t.h, false)->address;
  advance(t.n, seconds(11));
  REQUIRE(slot_of(t.h, a)->state == net::v6::address_state::deprecated);
  // Preferred again; valid 60 s with a day remaining: two hours.
  advertise(t, peer_ll, ra_msg({prefix_opt{.valid = 60, .preferred = 30}}));
  const instant now = t.n.w.now();
  CHECK(slot_of(t.h, a)->state == net::v6::address_state::preferred);
  CHECK(slot_of(t.h, a)->preferred_until >= now + seconds(29));
  CHECK(slot_of(t.h, a)->preferred_until <= now + seconds(30));
  CHECK(slot_of(t.h, a)->valid_until >= now + seconds(7199));
  CHECK(slot_of(t.h, a)->valid_until <= now + seconds(7200));
  // Two hours remaining: a shorter one is ignored; a longer one is taken.
  advertise(t, peer_ll, ra_msg({prefix_opt{.valid = 60, .preferred = 30}}));
  CHECK(slot_of(t.h, a)->valid_until >= now + seconds(7199));
  advertise(t, peer_ll, ra_msg({prefix_opt{.valid = 3 * 3600, .preferred = 30}}));
  CHECK(slot_of(t.h, a)->valid_until >= t.n.w.now() + seconds(3 * 3600 - 1));
}

TEST_CASE("netstack-ipv6: a prefix that finds the address table full forms nothing and is "
          "counted (RFC 4862 5.5.3)") {
  lab t; // four addresses: the link-local one and three more
  REQUIRE(t.link_local_up());
  std::vector<prefix_opt> ps;
  for (std::uint16_t i = 1; i <= 4; ++i)
    ps.push_back({.prefix = io::ipv6_address::from_groups(0x2001, 0xdb8, 0x10 + i, 0, 0, 0, 0, 0)});
  advertise(t, peer_ll, ra_msg(ps));
  std::size_t used = 0;
  for (const auto& s : t.h.net.ipv6_addresses())
    used += s.state != net::v6::address_state::unused ? 1 : 0;
  CHECK_EQ(used, 4u);
  CHECK_EQ(t.h.net.ipv6_stats()->prefixes_ignored, 1u);
}

TEST_CASE("netstack-ipv6: a deprecated address is not chosen as a source while a preferred one "
          "exists, is chosen when none does, and still receives (RFC 4862 5.5.4)") {
  lab t;
  REQUIRE(t.link_local_up());
  advertise(t, peer_ll, ra_msg({prefix_opt{.preferred = 0}, prefix_opt{.prefix = prefix2}}));
  advance(t.n, seconds(3)); // DAD done for both
  io::ipv6_address dep{}, pref{};
  for (const auto& s : t.h.net.ipv6_addresses()) {
    if (s.address.matches(prefix1, 64))
      dep = s.address;
    if (s.address.matches(prefix2, 64))
      pref = s.address;
  }
  REQUIRE(slot_of(t.h, dep)->state == net::v6::address_state::deprecated);
  REQUIRE(slot_of(t.h, pref)->state == net::v6::address_state::preferred);
  CHECK(t.h.net.ipv6_source_for(remote) == pref);
  // Packets to the deprecated address are answered.
  t.peer.send(icmp6_frame(t.mac(), remote, dep, echo_msg(1, 1), 60));
  REQUIRE(t.n.run_until([&] { return t.peer.count(icmp6::type::echo_reply) == 1; }, seconds(1)));
  CHECK(t.peer.icmp(icmp6::type::echo_reply)[0].h.source == dep);
  // Without the preferred one, the deprecated one serves.
  advertise(t, peer_ll, ra_msg({prefix_opt{.prefix = prefix2, .valid = 0, .preferred = 0}}));
  REQUIRE(t.h.net.remove_ipv6_address(pref));
  CHECK(t.h.net.ipv6_source_for(remote) == dep);
}

// --- who is told of the addresses and of routers' name servers -------------------------------

namespace {
struct told {
  int changes = 0;
  int servers = 0;
  io::ipv6_address router{}, first{}, last{};
  std::size_t count = 0;
  std::uint32_t seconds = 0;
};
constexpr net::ipv6_events tell{
    .addresses_changed = [](void* ctx) noexcept { ++static_cast<told*>(ctx)->changes; },
    .name_servers =
        [](void* ctx, const io::ipv6_address& router, std::span<const io::ipv6_address> servers,
           std::uint32_t seconds) noexcept {
          auto& t = *static_cast<told*>(ctx);
          ++t.servers;
          t.router = router;
          t.first = servers.front();
          t.last = servers.back();
          t.count = servers.size();
          t.seconds = seconds;
        }};
// The advertisement `m` with a Recursive DNS Server option (RFC 8106 5.1).
std::vector<std::byte> with_servers(std::vector<std::byte> m, std::uint32_t lifetime,
                                    const std::vector<io::ipv6_address>& servers) {
  std::byte head[8]{std::byte{nd::option::rdns_servers},
                    std::byte{static_cast<std::uint8_t>(1 + 2 * servers.size())}};
  store_be32(head + 4, lifetime);
  m.insert(m.end(), head, head + 8);
  for (const auto& s : servers) {
    std::byte raw[16];
    v6::write_address(raw, s);
    m.insert(m.end(), raw, raw + 16);
  }
  return m;
}
} // namespace

TEST_CASE("netstack-ipv6: a taker is told when an address becomes usable, is another host's, "
          "and goes") {
  lab t;
  told heard;
  REQUIRE(t.h.net.set_ipv6_events(&tell, &heard));
  REQUIRE(t.link_local_up());
  CHECK_EQ(heard.changes, 1);
  // Not while it is only tentative; once when it may be used.
  advertise(t, peer_ll, ra_msg({prefix_opt{}}));
  advance(t.n, milliseconds(10));
  CHECK_EQ(heard.changes, 1);
  REQUIRE(t.n.run_until([&] { return preferred(t.h, false); }, seconds(3)));
  CHECK_EQ(heard.changes, 2);
  // Another node holds it.
  const auto a = io::ipv6_address::from_groups(0x2001, 0xdb8, 1, 0, 0, 0, 0, 0x101);
  const instant now = t.n.w.now();
  REQUIRE(t.h.net.set_ipv6_address(a, 128, now + seconds(30), now + seconds(60)));
  advertise(t, peer_ll, na_msg(a, false, true));
  advance(t.n, milliseconds(10));
  REQUIRE(slot_of(t.h, a) != nullptr);
  REQUIRE(slot_of(t.h, a)->state == net::v6::address_state::duplicate);
  CHECK_EQ(heard.changes, 3);
  // Taken away by hand, and at the end of its lifetime.
  CHECK(t.h.net.remove_ipv6_address(a));
  CHECK_EQ(heard.changes, 4);
  const auto b = io::ipv6_address::from_groups(0x2001, 0xdb8, 1, 0, 0, 0, 0, 0x102);
  const instant then = t.n.w.now();
  REQUIRE(t.h.net.set_ipv6_address(b, 128, then + seconds(5), then + seconds(10)));
  advance(t.n, seconds(3));
  CHECK_EQ(heard.changes, 5);
  advance(t.n, seconds(8));
  CHECK(slot_of(t.h, b) == nullptr);
  CHECK_EQ(heard.changes, 6);
  CHECK_EQ(heard.servers, 0); // no advertisement named one
}

TEST_CASE("netstack-ipv6: one taker is told at a time, and none after it ends") {
  lab t;
  told first, second;
  REQUIRE(t.h.net.set_ipv6_events(&tell, &first));
  CHECK(!t.h.net.set_ipv6_events(&tell, &second));
  REQUIRE(t.link_local_up());
  CHECK_EQ(first.changes, 1);
  CHECK_EQ(second.changes, 0);
  REQUIRE(t.h.net.set_ipv6_events(nullptr, nullptr));
  advertise(t, peer_ll, with_servers(ra_msg({prefix_opt{}}), 600, {peer_ll}));
  REQUIRE(t.n.run_until([&] { return preferred(t.h, false); }, seconds(3)));
  CHECK_EQ(first.changes, 1);
  CHECK_EQ(first.servers, 0);
  CHECK(t.h.net.set_ipv6_events(&tell, &second)); // the place is free again
  CHECK(t.h.net.set_ipv6_events(nullptr, nullptr));
}

TEST_CASE("netstack-ipv6: a taker is told of a router's name servers and for how long "
          "(RFC 8106 5.1)") {
  lab t;
  told heard;
  REQUIRE(t.h.net.set_ipv6_events(&tell, &heard));
  REQUIRE(t.link_local_up());
  const auto one = io::ipv6_address::from_groups(0x2001, 0xdb8, 1, 0, 0, 0, 0, 0x53);
  const auto two = io::ipv6_address::from_groups(0x2001, 0xdb8, 1, 0, 0, 0, 0, 0x54);
  advertise(t, peer_ll, with_servers(ra_msg({}), 600, {one, two}));
  advance(t.n, milliseconds(10));
  CHECK_EQ(heard.servers, 1);
  CHECK(heard.router == peer_ll);
  CHECK_EQ(heard.count, 2u);
  CHECK(heard.first == one);
  CHECK(heard.last == two);
  CHECK_EQ(heard.seconds, 600u);
  // A lifetime of 0 takes one back, and is told too; an advertisement without any is not.
  advertise(t, peer_ll, with_servers(ra_msg({}), 0, {one}));
  advance(t.n, milliseconds(10));
  CHECK_EQ(heard.servers, 2);
  CHECK_EQ(heard.seconds, 0u);
  advertise(t, peer_ll, ra_msg({}));
  advance(t.n, milliseconds(10));
  CHECK_EQ(heard.servers, 2);
}
