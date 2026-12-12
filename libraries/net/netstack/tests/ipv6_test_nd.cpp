// netstack_ipv6_test: the link-local address and DAD; neighbor discovery; routers, timers
// and resolution (see ipv6_test.hpp).
#include "ipv6_test.hpp"

// --- link-local address and DAD -------------------------------------------------------------

TEST_CASE("netstack-ipv6: the link-local address passes DAD, then the host solicits routers") {
  lab t;
  const auto* a = find_address(t.h, true);
  REQUIRE(a != nullptr);
  CHECK(a->state == net::v6::address_state::tentative);
  const io::ipv6_address addr = a->address;
  CHECK(addr.is_link_local());
  CHECK(t.ll().is_any()); // not usable while tentative
  REQUIRE(t.link_local_up());
  CHECK(t.ll() == addr);
  // DAD: one solicitation from the unspecified address to the solicited-node group, without
  // a source link-layer option (RFC 4862 5.4.2).
  auto ns = t.peer.icmp(icmp6::type::neighbor_solicitation);
  REQUIRE(ns.size() == 1u);
  CHECK(ns[0].h.source.is_any());
  CHECK(ns[0].h.destination == io::ipv6_address::solicited_node(addr));
  CHECK(ns[0].dst_mac == mcast_mac(io::ipv6_address::solicited_node(addr)));
  CHECK_EQ(ns[0].h.hop_limit, 255);
  CHECK_EQ(ns[0].upper.size(), 32u); // with a Nonce option (RFC 7527 4.1)
  CHECK(v6::read_address(ns[0].upper.data() + 8) == addr);
  // The solicited-node group was reported (MLDv2, Router Alert, hop limit 1) before it.
  auto reports = t.peer.icmp(icmp6::type::mld_v2_report);
  REQUIRE(!reports.empty());
  CHECK(reports[0].router_alert);
  CHECK_EQ(reports[0].h.hop_limit, 1);
  CHECK(reports[0].h.destination == mld::all_mldv2_routers);
  // Router solicitation follows, from the link-local address with its link-layer option.
  REQUIRE(t.n.run_until([&] { return t.peer.count(icmp6::type::router_solicitation) > 0; },
                        seconds(3)));
  auto rs = t.peer.icmp(icmp6::type::router_solicitation);
  CHECK(rs[0].h.source == addr);
  CHECK(rs[0].h.destination == io::ipv6_address::all_routers());
  CHECK_EQ(rs[0].upper.size(), 16u);
  // Unanswered: three in all, then silence (RFC 4861 6.3.7).
  advance(t.n, seconds(20));
  CHECK_EQ(t.peer.count(icmp6::type::router_solicitation), 3u);
  CHECK_EQ(t.h.net.ipv6_stats()->router_solicitations_sent, 3u);
}

TEST_CASE("netstack-ipv6: the identifier is stable per secret and differs between hosts") {
  io::ipv6_address a1, a2;
  {
    lab t(5);
    a1 = find_address(t.h, true)->address;
  }
  {
    lab t(5);
    a2 = find_address(t.h, true)->address;
  }
  CHECK(a1 == a2); // the same secret and MAC: the same address (RFC 7217)
  {
    // A restart: a new per-boot secret (ISNs, ports, hashing), the same stable one
    // (ipv6_config): the same address (RFC 7217 5's secret_key is kept, not drawn per boot).
    lab t(5, [](net::stack_config& c) { c.secret = random::key{0x0b00, 0x7ed}; });
    CHECK(find_address(t.h, true)->address == a1);
  }
  network n(5);
  auto& h2 = n.add_host(3);
  const auto* b = find_address(h2, true);
  REQUIRE(b != nullptr);
  CHECK(b->address != a1);
  // Not the EUI-64 of the MAC (RFC 8064): no ff:fe in the middle.
  CHECK(!(a1.bytes[11] == 0xff && a1.bytes[12] == 0xfe));
}

TEST_CASE("netstack-ipv6: an advertisement for the tentative address makes it a duplicate; the "
          "next identifier is tried, IDGEN_RETRIES times (RFC 4862 5.4.4, RFC 7217 6)") {
  lab t;
  std::vector<io::ipv6_address> tried;
  for (int i = 0; i < 4; ++i) { // the first identifier and three retries
    const auto* a = find_address(t.h, true);
    REQUIRE(a != nullptr);
    REQUIRE(a->state == net::v6::address_state::tentative);
    const io::ipv6_address addr = a->address;
    for (const auto& p : tried)
      CHECK(p != addr); // the next DAD_Counter: another identifier
    tried.push_back(addr);
    REQUIRE(t.n.run_until([&] { return dad_solicitations(t.peer, addr) > 0; }, seconds(3)));
    t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                            io::ipv6_address::all_nodes(), na_msg(addr, false, true)));
    advance(t.n, milliseconds(1));
    CHECK(t.h.net.find_ipv6_address(addr) == nullptr || i == 3); // replaced by the next
  }
  advance(t.n, seconds(5));
  // Retries spent (RFC 7217 6: a limit): the last stays a duplicate, never used.
  std::size_t link_local = 0;
  for (const auto& s : t.h.net.ipv6_addresses())
    link_local += s.state != net::v6::address_state::unused && s.address.is_link_local();
  CHECK_EQ(link_local, 1u);
  CHECK(t.h.net.find_ipv6_address(tried[3])->state == net::v6::address_state::duplicate);
  CHECK(t.ll().is_any());
  CHECK_EQ(t.h.net.ipv6_stats()->dad_duplicates, 4u);
  CHECK_EQ(t.peer.count(icmp6::type::router_solicitation), 0u); // no usable address
}

TEST_CASE("netstack-ipv6: another node's DAD for the tentative address makes it a duplicate") {
  lab t;
  const io::ipv6_address addr = find_address(t.h, true)->address;
  const auto group = io::ipv6_address::solicited_node(addr);
  // Before our own DAD runs (the first waits a random delay): the solicitation reaches us
  // through the solicited-node group we joined.
  t.peer.send(icmp6_frame(mcast_mac(group), io::ipv6_address::any(), group, ns_msg(addr, false)));
  advance(t.n, milliseconds(1));
  CHECK(t.h.net.find_ipv6_address(addr) == nullptr); // the next identifier replaced it
  CHECK_EQ(t.h.net.ipv6_stats()->dad_duplicates, 1u);
  // A solicitation from a real address for a tentative one is not answered (5.4.3).
  CHECK_EQ(t.peer.count(icmp6::type::neighbor_advertisement), 0u);
  // The new address (DAD_Counter 1) passes.
  REQUIRE(t.link_local_up());
  CHECK(t.ll() != addr);
}

TEST_CASE("netstack-ipv6: our own DAD solicitation looped back by the link is not a "
          "duplicate (RFC 7527)") {
  lab t;
  const io::ipv6_address addr = find_address(t.h, true)->address;
  REQUIRE(t.n.run_until([&] { return dad_solicitations(t.peer, addr) > 0; }, seconds(3)));
  // The link reflects it: the same message, nonce and all, back to us.
  std::vector<std::byte> echo;
  for (const auto& s : t.peer.icmp(icmp6::type::neighbor_solicitation))
    if (s.h.source.is_any())
      echo = s.upper;
  REQUIRE(echo.size() == 32u); // a Nonce option after the target (RFC 7527 4.1)
  CHECK_EQ(std::to_integer<int>(echo[24]), nd::option::nonce);
  const auto group = io::ipv6_address::solicited_node(addr);
  t.peer.send(icmp6_frame(mcast_mac(group), io::ipv6_address::any(), group, echo));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_stats()->dad_looped_back, 1u);
  CHECK_EQ(t.h.net.ipv6_stats()->dad_duplicates, 0u);
  REQUIRE(t.link_local_up());
  CHECK(t.ll() == addr);
  // Another node's, with a nonce of its own, still makes the address a duplicate.
  lab u;
  const io::ipv6_address b = find_address(u.h, true)->address;
  std::vector<std::byte> other(32);
  other.resize(nd::write_ns(other, b, nullptr, std::uint64_t{0x123456789abc}));
  const auto gb = io::ipv6_address::solicited_node(b);
  u.peer.send(icmp6_frame(mcast_mac(gb), io::ipv6_address::any(), gb, other));
  advance(u.n, milliseconds(1));
  CHECK_EQ(u.h.net.ipv6_stats()->dad_duplicates, 1u);
}

TEST_CASE("netstack-ipv6: the host defends its address against another node's DAD") {
  lab t;
  REQUIRE(t.link_local_up());
  const auto addr = t.ll();
  const auto group = io::ipv6_address::solicited_node(addr);
  t.peer.send(icmp6_frame(mcast_mac(group), io::ipv6_address::any(), group, ns_msg(addr, false)));
  REQUIRE(t.n.run_until([&] { return t.peer.count(icmp6::type::neighbor_advertisement) > 0; },
                        seconds(1)));
  auto na = t.peer.icmp(icmp6::type::neighbor_advertisement)[0];
  CHECK(na.h.destination == io::ipv6_address::all_nodes()); // 7.2.4: to all-nodes
  CHECK(na.h.source == addr);
  const auto parsed = nd::parse_na(na.h, na.upper);
  REQUIRE(parsed.has_value());
  CHECK(!parsed->solicited);
  CHECK(parsed->override_flag);
  REQUIRE(parsed->opts.target_link_layer.has_value());
  CHECK(*parsed->opts.target_link_layer == t.mac());
  CHECK(find_address(t.h, true)->state == net::v6::address_state::preferred);
}

// --- neighbor discovery ----------------------------------------------------------------------

TEST_CASE("netstack-ipv6: a solicitation is answered and its sender cached as stale") {
  lab t;
  REQUIRE(t.link_local_up());
  const auto addr = t.ll();
  const auto group = io::ipv6_address::solicited_node(addr);
  t.peer.send(icmp6_frame(mcast_mac(group), peer_ll, group, ns_msg(addr, true)));
  REQUIRE(t.n.run_until([&] { return t.peer.count(icmp6::type::neighbor_advertisement) > 0; },
                        seconds(1)));
  auto na = t.peer.icmp(icmp6::type::neighbor_advertisement)[0];
  CHECK(na.h.destination == peer_ll);
  CHECK(na.dst_mac == peer_mac); // straight from the cache entry the solicitation made
  const auto parsed = nd::parse_na(na.h, na.upper);
  REQUIRE(parsed.has_value());
  CHECK(parsed->solicited);
  CHECK(!parsed->router);
  bool found = false;
  for (const auto& e : t.h.net.ipv6_neighbors())
    if (e.ip == peer_ll) {
      found = true;
      CHECK(e.mac == peer_mac);
      // Used by the reply, so already past stale.
      CHECK(e.state == net::v6::nud::delay);
    }
  CHECK(found);
}

TEST_CASE("netstack-ipv6: a solicitation from outside our on-link prefixes is answered at the "
          "link-layer address it gives (RFC 4861 7.2.4)") {
  lab t;
  REQUIRE(t.link_local_up());
  const auto addr = t.ll();
  const auto group = io::ipv6_address::solicited_node(addr);
  const auto far = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 9, 0, 0, 0, 7);
  REQUIRE(!t.h.net.ipv6_on_link(far));
  CHECK(t.h.net.ipv6_on_link(peer_ll));
  t.peer.send(icmp6_frame(mcast_mac(group), far, group, ns_msg(addr, true)));
  REQUIRE(t.n.run_until([&] { return t.peer.count(icmp6::type::neighbor_advertisement) > 0; },
                        seconds(1)));
  auto na = t.peer.icmp(icmp6::type::neighbor_advertisement)[0];
  CHECK(na.h.destination == far);
  CHECK(na.dst_mac == peer_mac);
  CHECK_EQ(t.h.net.ipv6_stats()->no_route, 0u);
}

TEST_CASE("netstack-ipv6: invalid neighbor discovery messages are dropped") {
  lab t;
  REQUIRE(t.link_local_up());
  const auto addr = t.ll();
  const auto group = io::ipv6_address::solicited_node(addr);
  // Hop limit below 255: from off the link (RFC 4861 7.1.1).
  t.peer.send(icmp6_frame(mcast_mac(group), peer_ll, group, ns_msg(addr, true), 254));
  // DAD form (unspecified source) with a link-layer option.
  t.peer.send(icmp6_frame(mcast_mac(group), io::ipv6_address::any(), group, ns_msg(addr, true)));
  // A bad checksum.
  auto f = icmp6_frame(mcast_mac(group), peer_ll, group, ns_msg(addr, true));
  f.back() ^= std::byte{1};
  t.peer.send(f);
  advance(t.n, seconds(1));
  CHECK_EQ(t.peer.count(icmp6::type::neighbor_advertisement), 0u);
  CHECK_EQ(t.h.net.ipv6_stats()->nd_invalid, 2u);
  CHECK_EQ(t.h.net.ipv6_stats()->bad_icmp, 1u);
}

TEST_CASE("netstack-ipv6: an echo request is answered after resolving its sender") {
  lab t;
  REQUIRE(t.link_local_up());
  const auto addr = t.ll();
  t.peer.send(icmp6_frame(t.mac(), peer_ll, addr, echo_msg(7, 1, 100), 64));
  // No cache entry: the reply waits while the host solicits the peer.
  REQUIRE(t.n.run_until(
      [&] {
        for (auto& s : t.peer.icmp(icmp6::type::neighbor_solicitation))
          if (v6::read_address(s.upper.data() + 8) == peer_ll)
            return true;
        return false;
      },
      seconds(1)));
  CHECK_EQ(t.peer.count(icmp6::type::echo_reply), 0u);
  t.peer.send(icmp6_frame(t.mac(), peer_ll, addr, na_msg(peer_ll, true, true)));
  REQUIRE(t.n.run_until([&] { return t.peer.count(icmp6::type::echo_reply) > 0; }, seconds(1)));
  auto r = t.peer.icmp(icmp6::type::echo_reply)[0];
  CHECK(r.dst_mac == peer_mac);
  CHECK(r.h.source == addr);
  CHECK(r.h.destination == peer_ll);
  CHECK_EQ(r.upper.size(), icmp6::header_size + 100);
  CHECK_EQ(load_be16(r.upper.data() + 4), 7);
  CHECK_EQ(load_be16(r.upper.data() + 6), 1);
  CHECK_EQ(icmp6::verify(r.h.source, r.h.destination, r.upper), 0);
  for (const auto& e : t.h.net.ipv6_neighbors())
    if (e.ip == peer_ll)
      CHECK(e.state == net::v6::nud::reachable);
}

TEST_CASE("netstack-ipv6: only an advertisement with the override flag replaces a known "
          "link-layer address") {
  lab t;
  REQUIRE(t.link_local_up());
  const auto addr = t.ll();
  t.peer.send(icmp6_frame(t.mac(), peer_ll, addr, echo_msg(7, 1), 64));
  advance(t.n, milliseconds(10));
  t.peer.send(icmp6_frame(t.mac(), peer_ll, addr, na_msg(peer_ll, true, true)));
  advance(t.n, milliseconds(10));
  auto entry = [&]() -> const net::v6::neighbor* {
    for (const auto& e : t.h.net.ipv6_neighbors())
      if (e.ip == peer_ll)
        return &e;
    return nullptr;
  };
  REQUIRE(entry() != nullptr);
  REQUIRE(entry()->state == net::v6::nud::reachable);
  const io::mac_address moved{{0x02, 0, 0, 0, 0, 0x98}};
  // RFC 4861 7.2.5: without O, a different address only marks the entry stale.
  t.peer.send(icmp6_frame(t.mac(), peer_ll, addr, na_msg(peer_ll, false, false, false, moved)));
  advance(t.n, milliseconds(10));
  CHECK(entry()->mac == peer_mac);
  CHECK(entry()->state == net::v6::nud::stale);
  // With O, the address is replaced (and, unsolicited, the entry stays stale).
  t.peer.send(icmp6_frame(t.mac(), peer_ll, addr, na_msg(peer_ll, false, true, false, moved)));
  advance(t.n, milliseconds(10));
  CHECK(entry()->mac == moved);
  CHECK(entry()->state == net::v6::nud::stale);
}

TEST_CASE("netstack-ipv6: an unanswered resolution gives up after three solicitations") {
  lab t;
  REQUIRE(t.link_local_up());
  const auto addr = t.ll();
  t.peer.send(icmp6_frame(t.mac(), peer_ll, addr, echo_msg(7, 1), 64));
  advance(t.n, seconds(10));
  std::size_t to_peer = 0;
  for (auto& s : t.peer.icmp(icmp6::type::neighbor_solicitation))
    if (v6::read_address(s.upper.data() + 8) == peer_ll) {
      ++to_peer;
      CHECK(s.h.destination == io::ipv6_address::solicited_node(peer_ll));
    }
  CHECK_EQ(to_peer, 3u);
  CHECK_EQ(t.peer.count(icmp6::type::echo_reply), 0u);
  CHECK_EQ(t.h.net.ipv6_stats()->resolution_failures, 1u);
  CHECK_EQ(t.h.net.ipv6_stats()->pending_dropped, 1u);
  for (const auto& e : t.h.net.ipv6_neighbors())
    CHECK(e.state == net::v6::nud::unused);
}

TEST_CASE("netstack-ipv6: a stale neighbor is probed by unicast after the delay, then dropped") {
  lab t;
  REQUIRE(t.link_local_up());
  const auto addr = t.ll();
  // An unsolicited advertisement does not create an entry (7.2.5); a solicitation does.
  const auto group = io::ipv6_address::solicited_node(addr);
  t.peer.send(icmp6_frame(t.mac(), peer_ll, addr, na_msg(peer_ll, false, true)));
  advance(t.n, milliseconds(10));
  for (const auto& e : t.h.net.ipv6_neighbors())
    CHECK(e.state == net::v6::nud::unused);
  t.peer.send(icmp6_frame(mcast_mac(group), peer_ll, group, ns_msg(addr, true)));
  advance(t.n, milliseconds(10));
  const std::size_t before = t.peer.count(icmp6::type::neighbor_solicitation);
  // The answer used the entry: delay, then probe after DELAY_FIRST_PROBE_TIME (5 s).
  advance(t.n, seconds(4));
  CHECK_EQ(t.peer.count(icmp6::type::neighbor_solicitation), before);
  advance(t.n, seconds(5));
  auto all = t.peer.icmp(icmp6::type::neighbor_solicitation);
  std::size_t probes = 0;
  for (std::size_t i = before; i < all.size(); ++i) {
    CHECK(all[i].h.destination == peer_ll); // unicast
    CHECK(all[i].dst_mac == peer_mac);
    ++probes;
  }
  CHECK_EQ(probes, 3u); // MAX_UNICAST_SOLICIT
  for (const auto& e : t.h.net.ipv6_neighbors())
    CHECK(e.state == net::v6::nud::unused);
}

TEST_CASE(
    "netstack-ipv6: a probe answered by a solicited advertisement makes the entry reachable") {
  lab t;
  REQUIRE(t.link_local_up());
  const auto addr = t.ll();
  const auto group = io::ipv6_address::solicited_node(addr);
  t.peer.send(icmp6_frame(mcast_mac(group), peer_ll, group, ns_msg(addr, true)));
  const std::size_t before = [&] {
    advance(t.n, milliseconds(10));
    return t.peer.count(icmp6::type::neighbor_solicitation);
  }();
  REQUIRE(t.n.run_until([&] { return t.peer.count(icmp6::type::neighbor_solicitation) > before; },
                        seconds(6)));
  t.peer.send(icmp6_frame(t.mac(), peer_ll, addr, na_msg(peer_ll, true, false)));
  advance(t.n, seconds(3));
  bool reachable = false;
  for (const auto& e : t.h.net.ipv6_neighbors())
    reachable |= e.ip == peer_ll && e.state == net::v6::nud::reachable;
  CHECK(reachable);
  CHECK_EQ(t.peer.count(icmp6::type::neighbor_solicitation), before + 1);
  // ReachableTime later (15 to 45 s) it is stale again, with no traffic.
  advance(t.n, seconds(50));
  bool stale = false;
  for (const auto& e : t.h.net.ipv6_neighbors())
    stale |= e.ip == peer_ll && e.state == net::v6::nud::stale;
  CHECK(stale);
}

// --- routers, timers, resolution (RFC 4861) ---------------------------------------------------

TEST_CASE("netstack-ipv6: the first router solicitation waits a random 0-1 s after the "
          "link-local address is usable (RFC 4861 6.3.7)") {
  std::vector<std::int64_t> delays;
  for (std::uint64_t seed = 1; seed <= 6; ++seed) {
    secret_salt = seed;
    lab t(seed, salted);
    REQUIRE(t.link_local_up());
    const instant usable = t.n.w.now();
    REQUIRE(t.n.run_until([&] { return t.peer.count(icmp6::type::router_solicitation) > 0; },
                          seconds(3)));
    const duration d = t.n.w.now() - usable;
    CHECK(d >= duration::zero());
    CHECK(d <= seconds(1));
    delays.push_back(d.ns);
  }
  std::sort(delays.begin(), delays.end());
  CHECK(std::unique(delays.begin(), delays.end()) - delays.begin() >= 4);
}

TEST_CASE("netstack-ipv6: one solicitation is sent even when an advertisement came first; "
          "none after one answered (RFC 4861 6.3.7)") {
  {
    lab t;
    REQUIRE(t.n.run_until([&] { return t.peer.count(icmp6::type::neighbor_solicitation) > 0; },
                          seconds(3))); // DAD under way
    advertise(t, router_ip(1), ra_bare(1800));
    REQUIRE(t.link_local_up());
    advance(t.n, seconds(20));
    CHECK_EQ(t.peer.count(icmp6::type::router_solicitation), 1u);
  }
  {
    lab t; // the advertisement comes during the random delay: the one still goes
    REQUIRE(t.link_local_up());
    REQUIRE(t.peer.count(icmp6::type::router_solicitation) == 0u);
    advertise(t, router_ip(1), ra_bare(1800));
    advance(t.n, seconds(20));
    CHECK_EQ(t.peer.count(icmp6::type::router_solicitation), 1u);
  }
  {
    lab t;
    REQUIRE(t.n.run_until([&] { return t.peer.count(icmp6::type::router_solicitation) > 0; },
                          seconds(5)));
    advertise(t, router_ip(1), ra_bare(1800));
    advance(t.n, seconds(20));
    CHECK_EQ(t.peer.count(icmp6::type::router_solicitation), 1u);
  }
}

TEST_CASE("netstack-ipv6: two routers are kept; a third is stored once one leaves "
          "(RFC 4861 6.3.4)") {
  lab t;
  REQUIRE(t.link_local_up());
  for (std::uint16_t i = 1; i <= 3; ++i)
    advertise(t, router_ip(i), ra_bare(1800));
  CHECK_EQ(routers(t), 2u);
  advertise(t, router_ip(1), ra_bare(0));
  CHECK_EQ(routers(t), 1u);
  advertise(t, router_ip(3), ra_bare(1800));
  CHECK_EQ(routers(t), 2u);
  bool third = false;
  for (const auto& r : t.h.net.ipv6_routers())
    third |= r.ip == router_ip(3);
  CHECK(third);
}

TEST_CASE("netstack-ipv6: Reachable Time and Retrans Timer come from advertisements; zero "
          "fields keep the values, a reachable time over an hour is ignored, ReachableTime is "
          "drawn from 0.5-1.5 times its base and again every two hours (RFC 4861 6.3.2, 6.3.4)") {
  std::vector<std::uint32_t> draws;
  for (std::uint64_t seed = 1; seed <= 4; ++seed) {
    secret_salt = seed;
    lab t(seed, salted);
    const auto nd0 = t.h.net.ipv6_nd_times();
    CHECK_EQ(nd0.base_reachable_ms, 30000u);
    CHECK_EQ(nd0.retrans_ms, 1000u);
    CHECK(nd0.reachable_ms >= 15000u);
    CHECK(nd0.reachable_ms <= 45000u);
    draws.push_back(nd0.reachable_ms);
  }
  std::sort(draws.begin(), draws.end());
  CHECK(std::unique(draws.begin(), draws.end()) - draws.begin() >= 3);

  lab t;
  REQUIRE(t.link_local_up());
  advertise(t, router_ip(1), ra_bare(1800, 10000, 2500));
  auto nd = t.h.net.ipv6_nd_times();
  CHECK_EQ(nd.base_reachable_ms, 10000u);
  CHECK(nd.reachable_ms >= 5000u);
  CHECK(nd.reachable_ms <= 15000u);
  CHECK_EQ(nd.retrans_ms, 2500u);
  advertise(t, router_ip(1), ra_bare(1800, 0, 0));
  const auto kept = t.h.net.ipv6_nd_times();
  CHECK_EQ(kept.base_reachable_ms, 10000u);
  CHECK_EQ(kept.reachable_ms, nd.reachable_ms);
  CHECK_EQ(kept.retrans_ms, 2500u);
  advertise(t, router_ip(1), ra_bare(1800, 3600001, 0));
  CHECK_EQ(t.h.net.ipv6_nd_times().base_reachable_ms, 10000u);
  // RetransTimer paces resolution: solicitations 2.5 s apart.
  t.peer.send(icmp6_frame(t.mac(), router_ip(5), t.ll(), echo_msg(1, 1)));
  REQUIRE(t.n.run_until([&] { return !solicitations(t.peer, router_ip(5)).empty(); }, seconds(1)));
  const instant first = t.n.w.now();
  REQUIRE(
      t.n.run_until([&] { return solicitations(t.peer, router_ip(5)).size() >= 2; }, seconds(5)));
  CHECK(t.n.w.now() - first >= milliseconds(2490));
  CHECK(t.n.w.now() - first <= milliseconds(2510));
  // Drawn again after two hours with the same base.
  std::uint32_t before = t.h.net.ipv6_nd_times().reachable_ms;
  bool redrawn = false;
  for (int i = 0; i < 3 && !redrawn; ++i) { // a draw may repeat its value; three will not
    advance(t.n, seconds(2 * 3600 + 1));
    redrawn = t.h.net.ipv6_nd_times().reachable_ms != before;
    CHECK_EQ(t.h.net.ipv6_nd_times().base_reachable_ms, 10000u);
  }
  CHECK(redrawn);
}

TEST_CASE("netstack-ipv6: routers and on-link prefixes expire with their lifetimes "
          "(RFC 4861 6.3.5)") {
  lab t;
  REQUIRE(t.link_local_up());
  advertise(t, peer_ll,
            ra_msg({prefix_opt{.autonomous = false, .valid = 20, .preferred = 10}}, 10));
  const auto on = io::ipv6_address::from_groups(0x2001, 0xdb8, 1, 0, 0, 0, 0, 7);
  CHECK_EQ(routers(t), 1u);
  CHECK(t.h.net.ipv6_on_link(on));
  advance(t.n, seconds(11));
  CHECK_EQ(routers(t), 0u);
  CHECK(t.h.net.ipv6_on_link(on));
  advance(t.n, seconds(10));
  CHECK(!t.h.net.ipv6_on_link(on));
}

TEST_CASE("netstack-ipv6: a router known reachable is preferred; others are tried in turn as "
          "their resolution fails, the waiting packets drawing address unreachable "
          "(RFC 4861 6.3.6, 7.2.2)") {
  {
    lab t;
    REQUIRE(t.link_local_up());
    REQUIRE(global_up(t));
    advertise(t, router_ip(1), ra_bare(1800));             // no link-layer address: unknown
    advertise(t, router_ip(2), ra_bare(1800, 0, 0, true)); // known (stale)
    fixed_buffer_pool<2048, 8> pool;
    auto sock = t.h.net.udp6_bind(5000);
    REQUIRE(sock.has_value());
    send6(*sock, pool, {remote, 7}, 10).buffer.reset();
    advance(t.n, milliseconds(10));
    auto out = udp_sent(t.peer);
    REQUIRE(out.size() == 1u);
    CHECK(out[0].dst_mac == peer_mac); // through the second, known one
    CHECK(solicitations(t.peer, router_ip(1)).empty());
  }
  {
    lab t;
    REQUIRE(t.link_local_up());
    REQUIRE(global_up(t));
    advertise(t, router_ip(1), ra_bare(1800));
    advertise(t, router_ip(2), ra_bare(1800));
    fixed_buffer_pool<2048, 8> pool;
    auto sock = t.h.net.udp6_bind(5000);
    REQUIRE(sock.has_value());
    send6(*sock, pool, {remote, 7}, 10).buffer.reset();
    advance(t.n, milliseconds(10));
    CHECK_EQ(solicitations(t.peer, router_ip(1)).size(), 1u);
    CHECK(solicitations(t.peer, router_ip(2)).empty());
    advance(t.n, seconds(4)); // three solicitations unanswered
    auto e = sock->take_error();
    REQUIRE(e.has_value());
    CHECK_EQ(e->type, icmp6::type::dest_unreachable);
    CHECK_EQ(e->code, icmp6::unreachable::address);
    CHECK(e->destination == io::ipv6_endpoint(remote, 7));
    CHECK_EQ(t.h.net.ipv6_stats()->address_unreachable, 1u);
    // The next packet goes to the other router.
    send6(*sock, pool, {remote, 7}, 10).buffer.reset();
    advance(t.n, milliseconds(10));
    CHECK_EQ(solicitations(t.peer, router_ip(2)).size(), 1u);
    CHECK_EQ(solicitations(t.peer, router_ip(1)).size(), 3u);
    advance(t.n, seconds(4));
    send6(*sock, pool, {remote, 7}, 10).buffer.reset(); // and back to the first
    advance(t.n, milliseconds(10));
    CHECK_EQ(solicitations(t.peer, router_ip(1)).size(), 4u);
    advance(t.n, seconds(4));
  }
}

TEST_CASE("netstack-ipv6: a solicitation takes the source of the packet that prompted it "
          "(RFC 4861 7.2.2)") {
  lab t;
  REQUIRE(t.link_local_up());
  advertise(t, peer_ll, ra_msg({prefix_opt{}}));
  REQUIRE(t.n.run_until([&] { return preferred(t.h, false); }, seconds(3)));
  const auto x = io::ipv6_address::from_groups(0x2001, 0xdb8, 1, 0, 0, 0, 0, 0x99);
  // An echo request from x's global address to our link-local one: the reply's source is
  // the link-local address, where source selection for x would pick the global one.
  t.peer.send(icmp6_frame(t.mac(), x, t.ll(), echo_msg(1, 1)));
  advance(t.n, milliseconds(10));
  auto ns = solicitations(t.peer, x);
  REQUIRE(ns.size() == 1u);
  CHECK(ns[0].h.source == t.ll());
  CHECK(t.h.net.ipv6_source_for(x) != t.ll());
}

TEST_CASE("netstack-ipv6: the resolution queue keeps the newest packets of a neighbor and at "
          "least one for each neighbor resolving (RFC 4861 7.2.2)") {
  lab t;
  REQUIRE(t.link_local_up());
  fixed_buffer_pool<2048, 16> pool;
  auto sock = t.h.net.udp6_bind(5000);
  REQUIRE(sock.has_value());
  const auto a = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0xb1);
  const auto b = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0xb2);
  for (std::size_t i = 0; i < 5; ++i) // five for a: the first gives way to the fifth
    send6(*sock, pool, {a, 7}, 100 + i).buffer.reset();
  send6(*sock, pool, {b, 7}, 200).buffer.reset(); // b takes a's oldest left
  send6(*sock, pool, {b, 7}, 201).buffer.reset(); // b's own oldest gives way, not a's
  CHECK_EQ(t.h.net.ipv6_stats()->pending_dropped, 3u);
  advance(t.n, milliseconds(10));
  t.peer.send(icmp6_frame(t.mac(), a, t.ll(), na_msg(a, true, true)));
  t.peer.send(icmp6_frame(t.mac(), b, t.ll(), na_msg(b, true, true)));
  advance(t.n, milliseconds(10));
  std::vector<std::size_t> sizes;
  for (auto& s : udp_sent(t.peer))
    sizes.push_back(s.upper.size() - 8);
  std::sort(sizes.begin(), sizes.end());
  CHECK(sizes == std::vector<std::size_t>{102, 103, 104, 201});
}

TEST_CASE("netstack-ipv6: a resolution started while the cache is full of resolutions queues "
          "its packet; the evicted one's packet draws address unreachable (RFC 4861 7.2.2)") {
  lab t; // four neighbor entries, four queued frames
  REQUIRE(t.link_local_up());
  fixed_buffer_pool<2048, 16> pool;
  auto sock = t.h.net.udp6_bind(5000);
  REQUIRE(sock.has_value());
  auto nb = [](std::uint16_t n) {
    return io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0xd0 + n);
  };
  for (std::uint16_t i = 1; i <= 5; ++i) {
    send6(*sock, pool, {nb(i), 7}, 100 + i).buffer.reset();
    advance(t.n, milliseconds(1));
  }
  CHECK_EQ(t.h.net.ipv6_stats()->neighbors_evicted, 1u);
  auto e = sock->take_error();
  REQUIRE(e.has_value());
  CHECK_EQ(e->code, icmp6::unreachable::address);
  CHECK(e->destination == io::ipv6_endpoint(nb(1), 7));
  for (std::uint16_t i = 2; i <= 5; ++i)
    t.peer.send(icmp6_frame(t.mac(), nb(i), t.ll(), na_msg(nb(i), true, true)));
  advance(t.n, milliseconds(10));
  std::vector<std::size_t> sizes;
  for (auto& s : udp_sent(t.peer))
    sizes.push_back(s.upper.size() - 8);
  std::sort(sizes.begin(), sizes.end());
  CHECK(sizes == std::vector<std::size_t>{102, 103, 104, 105});
}

TEST_CASE("netstack-ipv6: a neighbor that stops claiming to be a router leaves the router "
          "list (RFC 4861 7.2.5)") {
  lab t;
  REQUIRE(t.link_local_up());
  advertise(t, peer_ll, ra_bare(1800, 0, 0, true));
  REQUIRE(routers(t) == 1u);
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), na_msg(peer_ll, false, true, false)));
  advance(t.n, milliseconds(1));
  CHECK_EQ(routers(t), 0u);
}

TEST_CASE("netstack-ipv6: a full neighbor cache evicts the least recently used entry, one "
          "still resolving last (RFC 4861 5.3)") {
  lab t; // four entries
  REQUIRE(t.link_local_up());
  auto nb = [](std::uint16_t n) {
    return io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0xc0 + n);
  };
  fixed_buffer_pool<2048, 8> pool;
  auto sock = t.h.net.udp6_bind(5000);
  REQUIRE(sock.has_value());
  send6(*sock, pool, {nb(0), 7}, 10).buffer.reset(); // resolving, never answered soon
  advance(t.n, milliseconds(1));
  for (std::uint16_t i = 1; i <= 3; ++i) { // three known, used in order
    t.peer.send(icmp6_frame(t.mac(), nb(i), t.ll(), ns_msg(t.ll(), true)));
    advance(t.n, milliseconds(100));
  }
  send6(*sock, pool, {nb(2), 7}, 10).buffer.reset(); // 1 is now the least recently used
  advance(t.n, milliseconds(1));
  t.peer.send(icmp6_frame(t.mac(), nb(4), t.ll(), ns_msg(t.ll(), true)));
  advance(t.n, milliseconds(1));
  std::vector<io::ipv6_address> in;
  for (const auto& n : t.h.net.ipv6_neighbors())
    if (n.state != net::v6::nud::unused)
      in.push_back(n.ip);
  auto has = [&](const io::ipv6_address& a) {
    return std::find(in.begin(), in.end(), a) != in.end();
  };
  CHECK(has(nb(0))); // resolving: kept
  CHECK(!has(nb(1)));
  CHECK(has(nb(2)));
  CHECK(has(nb(3)));
  CHECK(has(nb(4)));
  CHECK_EQ(t.h.net.ipv6_stats()->neighbors_evicted, 1u);
}

TEST_CASE("netstack-ipv6: a redirect to another node marks it a router; one whose target is "
          "the destination marks the destination on-link (RFC 4861 8.3)") {
  lab t;
  REQUIRE(t.link_local_up());
  advertise(t, peer_ll, ra_msg({prefix_opt{.on_link = false}}));
  REQUIRE(t.n.run_until([&] { return preferred(t.h, false); }, seconds(3)));
  const io::mac_address other{{0x02, 0, 0, 0, 0, 0x77}};
  auto redirect = [&](const io::ipv6_address& target, const io::ipv6_address& dst) {
    std::vector<std::byte> m(40);
    m[0] = std::byte{icmp6::type::redirect};
    v6::write_address(m.data() + 8, target);
    v6::write_address(m.data() + 24, dst);
    std::byte tlla[8];
    nd::write_link_layer_option(tlla, nd::option::target_link_layer, other);
    m.insert(m.end(), tlla, tlla + 8);
    t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), m));
    advance(t.n, milliseconds(1));
  };
  const auto better = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x77);
  const auto near = io::ipv6_address::from_groups(0x2001, 0xdb8, 1, 0, 0, 0, 0, 0x42);
  CHECK(!t.h.net.ipv6_on_link(near));
  redirect(better, remote);
  redirect(near, near);
  bool router = false;
  for (const auto& n : t.h.net.ipv6_neighbors())
    if (n.ip == better)
      router = n.router;
  CHECK(router);
  CHECK(t.h.net.ipv6_on_link(near));
  for (const auto& n : t.h.net.ipv6_neighbors())
    if (n.ip == near)
      CHECK(!n.router);
}
