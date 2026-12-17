// netstack_ipv6_test: MLD; the MLDv2 listener (see ipv6_test.hpp).
#include "ipv6_test.hpp"

// --- MLD -------------------------------------------------------------------------------------

TEST_CASE("netstack-ipv6: joining a group reports it twice; leaving reports that too") {
  lab t;
  REQUIRE(t.link_local_up());
  const auto group = io::ipv6_address::from_groups(0xff02, 0, 0, 0, 0, 0, 0, 0xfb); // mDNS
  const std::size_t before = t.peer.count(icmp6::type::mld_v2_report);
  REQUIRE(t.h.net.join_group6(group));
  advance(t.n, seconds(3));
  auto reports = t.peer.icmp(icmp6::type::mld_v2_report);
  std::size_t joins = 0;
  for (std::size_t i = before; i < reports.size(); ++i) {
    const auto& r = reports[i].upper;
    REQUIRE(r.size() >= 28u);
    CHECK(reports[i].h.source == t.ll());
    if (std::to_integer<int>(r[8]) == mld::change_to_exclude &&
        v6::read_address(r.data() + 12) == group)
      ++joins;
  }
  CHECK_EQ(joins, 2u); // Robustness Variable
  // Traffic to the group is accepted: an echo request to it is answered.
  t.peer.send(icmp6_frame(mcast_mac(group), peer_ll, group, echo_msg(3, 3), 64));
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), na_msg(peer_ll, false, true)));
  const auto other = io::ipv6_address::from_groups(0xff02, 0, 0, 0, 0, 0, 0, 0x1234);
  t.peer.send(icmp6_frame(mcast_mac(other), peer_ll, other, echo_msg(4, 4), 64));
  advance(t.n, seconds(2));
  std::size_t replies = t.peer.count(icmp6::type::echo_reply);
  CHECK_EQ(replies, 1u);
  CHECK(t.h.net.ipv6_stats()->not_for_us >= 1u);
  // Joins are counted: the second leave reports.
  REQUIRE(t.h.net.join_group6(group));
  const std::size_t mid = t.peer.count(icmp6::type::mld_v2_report);
  t.h.net.leave_group6(group);
  advance(t.n, seconds(3));
  CHECK_EQ(t.peer.count(icmp6::type::mld_v2_report), mid);
  t.h.net.leave_group6(group);
  advance(t.n, seconds(3));
  reports = t.peer.icmp(icmp6::type::mld_v2_report);
  std::size_t leaves = 0;
  for (std::size_t i = mid; i < reports.size(); ++i)
    if (std::to_integer<int>(reports[i].upper[8]) == mld::change_to_include)
      ++leaves;
  CHECK_EQ(leaves, 2u);
  t.peer.send(icmp6_frame(mcast_mac(group), peer_ll, group, echo_msg(5, 5), 64));
  advance(t.n, seconds(1));
  CHECK_EQ(t.peer.count(icmp6::type::echo_reply), replies);
}

TEST_CASE("netstack-ipv6: a general query is answered with every group's state") {
  lab t;
  REQUIRE(t.link_local_up());
  const auto group = io::ipv6_address::from_groups(0xff02, 0, 0, 0, 0, 0, 0, 0xfb);
  REQUIRE(t.h.net.join_group6(group));
  advance(t.n, seconds(3));
  const std::size_t before = t.peer.count(icmp6::type::mld_v2_report);
  const auto q = query_msg({}, 1000); // respond within 1 s
  // Without Router Alert: dropped (RFC 3810 6.2).
  t.peer.send(mld_frame(io::ipv6_address::all_nodes(), q, 1, false));
  advance(t.n, seconds(2));
  CHECK_EQ(t.peer.count(icmp6::type::mld_v2_report), before);
  CHECK_EQ(t.h.net.ipv6_stats()->mld_queries, 0u);
  t.peer.send(mld_frame(io::ipv6_address::all_nodes(), q));
  REQUIRE(t.n.run_until([&] { return t.peer.count(icmp6::type::mld_v2_report) > before; },
                        milliseconds(1100)));
  auto r = t.peer.icmp(icmp6::type::mld_v2_report).back();
  const std::uint16_t records = load_be16(r.upper.data() + 6);
  CHECK_EQ(records, 2u); // the solicited-node group and ff02::fb
  bool has_group = false, has_solicited = false;
  for (std::uint16_t i = 0; i < records; ++i) {
    const auto* rec = r.upper.data() + 8 + i * mld::record_size;
    CHECK_EQ(std::to_integer<int>(rec[0]), mld::mode_is_exclude);
    const auto a = v6::read_address(rec + 4);
    has_group |= a == group;
    has_solicited |= a == io::ipv6_address::solicited_node(t.ll());
  }
  CHECK(has_group);
  CHECK(has_solicited);
  CHECK_EQ(t.h.net.ipv6_stats()->mld_queries, 1u);
  // A query with hop limit 2 is not from the link: ignored.
  t.peer.send(mld_frame(io::ipv6_address::all_nodes(), q, 2));
  advance(t.n, seconds(2));
  CHECK_EQ(t.h.net.ipv6_stats()->mld_queries, 1u);
}

// --- MLDv2 listener (RFC 3810) ----------------------------------------------------------------

namespace {
struct record {
  int type;
  io::ipv6_address group;
  std::vector<io::ipv6_address> sources;
};
// The records of the MLDv2 reports the peer saw from capture index `from` on, and how many
// reports held them.
std::vector<record> records(const raw_peer& p, std::size_t from = 0,
                            std::size_t* reports = nullptr) {
  std::vector<record> r;
  if (reports)
    *reports = 0;
  for (std::size_t i = from; i < p.captured.size(); ++i) {
    auto s = decode(p.captured[i]);
    if (!s || s->icmp_type() != icmp6::type::mld_v2_report || s->upper.size() < 8)
      continue;
    if (reports)
      ++*reports;
    const std::size_t n = load_be16(s->upper.data() + 6);
    std::size_t at = 8;
    for (std::size_t k = 0; k < n && at + 20 <= s->upper.size(); ++k) {
      record x{std::to_integer<int>(s->upper[at]), v6::read_address(s->upper.data() + at + 4), {}};
      const std::size_t ns = load_be16(s->upper.data() + at + 2);
      for (std::size_t j = 0; j < ns; ++j)
        x.sources.push_back(v6::read_address(s->upper.data() + at + 20 + 16 * j));
      r.push_back(x);
      at += 20 + 16 * ns + 4 * std::to_integer<std::size_t>(s->upper[at + 1]);
    }
  }
  return r;
}
std::size_t count_records(const std::vector<record>& rs, int type, const io::ipv6_address& g) {
  std::size_t n = 0;
  for (const auto& x : rs)
    n += x.type == type && x.group == g ? 1 : 0;
  return n;
}
const io::ipv6_address src_a = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 0xa);
const io::ipv6_address src_b = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 0xb);
constexpr net::stack_limits many_groups_limits = [] {
  net::stack_limits l = v6_limits;
  l.ipv6_groups = 40;
  return l;
}();
} // namespace

TEST_CASE("netstack-ipv6: records that do not fit one report go in as many as needed "
          "(RFC 3810 5.2.15)") {
  basic_lab<net::testing::limited_sim_network<net::testing::with_ipv6, many_groups_limits>> t;
  REQUIRE(t.link_local_up());
  advance(t.n, seconds(3));
  const std::size_t from = t.peer.captured.size();
  for (std::uint16_t i = 0; i < 36; ++i)
    REQUIRE(
        t.h.net.join_group6(io::ipv6_address::from_groups(0xff05, 0, 0, 0, 0, 0, 0, 0x100 + i)));
  advance(t.n, milliseconds(1)); // the first of each join's two reports
  std::size_t reports = 0;
  auto rs = records(t.peer, from, &reports);
  CHECK_EQ(rs.size(), 36u);
  CHECK_EQ(reports, 2u); // 32 and 4
  for (const auto& x : rs)
    CHECK_EQ(x.type, mld::change_to_exclude);
}

TEST_CASE("netstack-ipv6: a change to a group while its reports repeat is reported at once "
          "and repeated, in the same entry (RFC 3810 6.1)") {
  lab t;
  REQUIRE(t.link_local_up());
  advance(t.n, seconds(3));
  const std::size_t from = t.peer.captured.size();
  REQUIRE(t.h.net.join_group6(mdns_group));
  advance(t.n, milliseconds(1));
  t.h.net.leave_group6(mdns_group); // before the join's repeat
  advance(t.n, milliseconds(1));
  auto rs = records(t.peer, from);
  CHECK_EQ(count_records(rs, mld::change_to_exclude, mdns_group), 1u);
  CHECK_EQ(count_records(rs, mld::change_to_include, mdns_group), 1u);
  REQUIRE(t.h.net.join_group6(mdns_group)); // before the leave's repeat
  advance(t.n, seconds(3));
  rs = records(t.peer, from);
  CHECK_EQ(count_records(rs, mld::change_to_exclude, mdns_group), 3u); // 1, then 2 more
  CHECK_EQ(count_records(rs, mld::change_to_include, mdns_group), 1u); // its repeat gone
  // One entry: a general query lists the group once.
  const std::size_t mid = t.peer.captured.size();
  t.peer.send(mld_frame(io::ipv6_address::all_nodes(), query_msg({}, 100)));
  advance(t.n, milliseconds(200));
  CHECK_EQ(count_records(records(t.peer, mid), mld::mode_is_exclude, mdns_group), 1u);
  // Another group joined while this one's leave repeats takes another entry: the leave is
  // still repeated.
  const std::size_t late = t.peer.captured.size();
  t.h.net.leave_group6(mdns_group);
  const auto g2 = io::ipv6_address::from_groups(0xff02, 0, 0, 0, 0, 0, 0, 0x2b);
  REQUIRE(t.h.net.join_group6(g2));
  advance(t.n, seconds(3));
  rs = records(t.peer, late);
  CHECK_EQ(count_records(rs, mld::change_to_include, mdns_group), 2u);
  CHECK_EQ(count_records(rs, mld::change_to_exclude, g2), 2u);
}

TEST_CASE("netstack-ipv6: queries to the host's unicast address or to the group itself are "
          "processed (RFC 3810 5.1.15)") {
  lab t;
  joined(t);
  std::size_t from = t.peer.captured.size();
  t.peer.send(mld_frame(t.ll(), query_msg({}, 100)));
  advance(t.n, milliseconds(200));
  CHECK_EQ(t.h.net.ipv6_stats()->mld_queries, 1u);
  CHECK_EQ(count_records(records(t.peer, from), mld::mode_is_exclude, mdns_group), 1u);
  from = t.peer.captured.size();
  t.peer.send(mld_frame(mdns_group, query_msg(mdns_group, 100)));
  advance(t.n, milliseconds(200));
  CHECK_EQ(t.h.net.ipv6_stats()->mld_queries, 2u);
  CHECK_EQ(count_records(records(t.peer, from), mld::mode_is_exclude, mdns_group), 1u);
}

TEST_CASE("netstack-ipv6: a group-specific query is answered with that group's current "
          "state, at the earlier of the pending and the new delay; a general answer due sooner "
          "covers it (RFC 3810 6.2, 6.3)") {
  lab t;
  joined(t);
  // The answer: one MODE_IS_EXCLUDE record for ff02::fb alone, within the delay.
  std::size_t from = t.peer.captured.size();
  t.peer.send(mld_frame(mdns_group, query_msg(mdns_group, 100)));
  REQUIRE(t.n.run_until([&] { return !records(t.peer, from).empty(); }, milliseconds(101)));
  auto rs = records(t.peer, from);
  REQUIRE(rs.size() == 1u);
  CHECK_EQ(rs[0].type, mld::mode_is_exclude);
  CHECK(rs[0].group == mdns_group);
  CHECK(rs[0].sources.empty());
  // A group not listened to: no answer.
  from = t.peer.captured.size();
  const auto other = io::ipv6_address::from_groups(0xff02, 0, 0, 0, 0, 0, 0, 0x1234);
  t.peer.send(mld_frame(other, query_msg(other, 100)));
  advance(t.n, milliseconds(200));
  CHECK(records(t.peer, from).empty());
  // A short query, then a long one: answered once, within the first's delay.
  from = t.peer.captured.size();
  t.peer.send(mld_frame(mdns_group, query_msg(mdns_group, 50)));
  t.peer.send(mld_frame(mdns_group, query_msg(mdns_group, 10000)));
  advance(t.n, milliseconds(60));
  CHECK_EQ(records(t.peer, from).size(), 1u);
  advance(t.n, seconds(11));
  CHECK_EQ(records(t.peer, from).size(), 1u);
  // A general answer due within 1 ms covers a group query with a longer delay: one report.
  from = t.peer.captured.size();
  t.peer.send(mld_frame(io::ipv6_address::all_nodes(), query_msg({}, 1)));
  t.peer.send(mld_frame(mdns_group, query_msg(mdns_group, 10000)));
  advance(t.n, seconds(11));
  std::size_t reports = 0;
  rs = records(t.peer, from, &reports);
  CHECK_EQ(reports, 1u);
  CHECK_EQ(count_records(rs, mld::mode_is_exclude, mdns_group), 1u);
}

TEST_CASE("netstack-ipv6: a source-specific query is answered with IS_IN of the queried "
          "sources, merged across queries; a group query or no room makes it the full state "
          "(RFC 3810 6.2 rules 3-5, 6.3 rule 3)") {
  lab t;
  joined(t);
  std::size_t from = t.peer.captured.size();
  t.peer.send(mld_frame(mdns_group, query_msg(mdns_group, 1000, false, {src_a})));
  t.peer.send(mld_frame(mdns_group, query_msg(mdns_group, 1000, false, {src_b, src_a})));
  advance(t.n, milliseconds(1100));
  auto rs = records(t.peer, from);
  REQUIRE(rs.size() == 1u);
  CHECK_EQ(rs[0].type, mld::mode_is_include);
  CHECK(rs[0].group == mdns_group);
  CHECK(rs[0].sources == std::vector<io::ipv6_address>{src_a, src_b});
  // Then a group-specific query: the full state, no sources.
  from = t.peer.captured.size();
  t.peer.send(mld_frame(mdns_group, query_msg(mdns_group, 1000, false, {src_a})));
  t.peer.send(mld_frame(mdns_group, query_msg(mdns_group, 1000)));
  advance(t.n, milliseconds(1100));
  rs = records(t.peer, from);
  REQUIRE(rs.size() == 1u);
  CHECK_EQ(rs[0].type, mld::mode_is_exclude);
  CHECK(rs[0].sources.empty());
  // A group-specific answer pending: a source query keeps it full (rule 4).
  from = t.peer.captured.size();
  t.peer.send(mld_frame(mdns_group, query_msg(mdns_group, 1000)));
  t.peer.send(mld_frame(mdns_group, query_msg(mdns_group, 1000, false, {src_a})));
  advance(t.n, milliseconds(1100));
  rs = records(t.peer, from);
  REQUIRE(rs.size() == 1u);
  CHECK_EQ(rs[0].type, mld::mode_is_exclude);
  // Nine sources: more than the list holds, so the full state.
  std::vector<io::ipv6_address> nine;
  for (std::uint16_t i = 0; i < 9; ++i)
    nine.push_back(io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 1, i));
  from = t.peer.captured.size();
  t.peer.send(mld_frame(mdns_group, query_msg(mdns_group, 1000, false, nine)));
  advance(t.n, milliseconds(1100));
  rs = records(t.peer, from);
  REQUIRE(rs.size() == 1u);
  CHECK_EQ(rs[0].type, mld::mode_is_exclude);
  CHECK_EQ(t.h.net.ipv6_stats()->mld_query_sources_dropped, 1u);
  // Two groups' source queries at once: the second has no list, so its full state.
  const auto g2 = io::ipv6_address::from_groups(0xff02, 0, 0, 0, 0, 0, 0, 0x2b);
  REQUIRE(t.h.net.join_group6(g2));
  advance(t.n, seconds(3));
  from = t.peer.captured.size();
  t.peer.send(mld_frame(mdns_group, query_msg(mdns_group, 1000, false, {src_a})));
  t.peer.send(mld_frame(g2, query_msg(g2, 1000, false, {src_b})));
  advance(t.n, milliseconds(1100));
  rs = records(t.peer, from);
  CHECK_EQ(count_records(rs, mld::mode_is_include, mdns_group), 1u);
  CHECK_EQ(count_records(rs, mld::mode_is_exclude, g2), 1u);
  CHECK_EQ(t.h.net.ipv6_stats()->mld_query_sources_dropped, 2u);
  // Then the list is free again.
  from = t.peer.captured.size();
  t.peer.send(mld_frame(g2, query_msg(g2, 1000, false, {src_b})));
  advance(t.n, milliseconds(1100));
  CHECK_EQ(count_records(records(t.peer, from), mld::mode_is_include, g2), 1u);
}

TEST_CASE("netstack-ipv6: other listeners' reports change nothing (RFC 3810 6)") {
  lab t;
  joined(t);
  const std::size_t from = t.peer.captured.size();
  t.peer.send(mld_frame(mdns_group, query_msg(mdns_group, 500)));
  // Another listener's MLDv1 and MLDv2 reports for the group.
  std::vector<std::byte> v1(24);
  v1[0] = std::byte{icmp6::type::mld_v1_report};
  v6::write_address(v1.data() + 8, mdns_group);
  const auto other = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x55);
  t.peer.send(mld_frame(mdns_group, v1, 1, true, other));
  std::vector<std::byte> v2(8 + mld::record_size);
  mld::write_report_header(v2, 1);
  mld::write_record(v2.data() + 8, mld::mode_is_exclude, mdns_group);
  t.peer.send(mld_frame(mld::all_mldv2_routers, v2, 1, true, other));
  advance(t.n, milliseconds(600));
  CHECK_EQ(count_records(records(t.peer, from), mld::mode_is_exclude, mdns_group), 1u);
  CHECK_EQ(t.h.net.ipv6_stats()->bad_icmp, 0u);
}

TEST_CASE("netstack-ipv6: an MLDv1 query switches to MLDv1 until the Older Version Querier "
          "Present Timeout; each change of mode cancels pending reports (RFC 3810 8.2.1, 9.12)") {
  lab t;
  REQUIRE(t.link_local_up());
  advance(t.n, seconds(3));
  // The last MLDv2 query sets Robustness 3 and Query Interval 60 s.
  auto q2 = query_msg({}, 10000);
  q2[24] = std::byte{3};
  q2[25] = std::byte{60};
  t.peer.send(mld_frame(io::ipv6_address::all_nodes(), q2));
  advance(t.n, milliseconds(1));
  // A join, its repeat pending, then an MLDv1 query: the repeat and the general answer are
  // cancelled.
  REQUIRE(t.h.net.join_group6(mdns_group));
  advance(t.n, milliseconds(1));
  std::size_t from = t.peer.captured.size();
  t.peer.send(mld_frame(io::ipv6_address::all_nodes(), query_msg({}, 10000, true)));
  advance(t.n, seconds(9));             // within the v1 query's 10 s answer delay
  CHECK(records(t.peer, from).empty()); // no MLDv2 report
  advance(t.n, seconds(2));
  // The v1 query's own answer: MLDv1 reports, to each group, from the link-local address;
  // ff02::fb once (the join's repeat and the MLDv2 answer were cancelled).
  auto v1r = t.peer.icmp(icmp6::type::mld_v1_report);
  REQUIRE(!v1r.empty());
  std::size_t fb = 0;
  for (const auto& r : v1r)
    fb += v6::read_address(r.upper.data() + 8) == mdns_group ? 1 : 0;
  CHECK_EQ(fb, 1u);
  for (const auto& r : v1r) {
    CHECK(r.h.source == t.ll());
    CHECK(r.h.destination == v6::read_address(r.upper.data() + 8));
    CHECK(r.router_alert);
  }
  // A leave in MLDv1 mode: Done to all-routers; a join: a v1 report to the group.
  t.h.net.leave_group6(mdns_group);
  advance(t.n, seconds(3));
  auto done = t.peer.icmp(icmp6::type::mld_v1_done);
  REQUIRE(!done.empty());
  CHECK(done[0].h.destination == io::ipv6_address::all_routers());
  CHECK(v6::read_address(done[0].upper.data() + 8) == mdns_group);
  // Timeout: 3 x 60 s + 10 s = 190 s from the v1 query. At 185 s still MLDv1.
  advance(t.n, seconds(185 - 14));
  from = t.peer.captured.size();
  REQUIRE(t.h.net.join_group6(mdns_group));
  advance(t.n, milliseconds(1));
  CHECK(records(t.peer, from).empty());
  CHECK(t.peer.icmp(icmp6::type::mld_v1_report).size() > v1r.size());
  t.h.net.leave_group6(mdns_group);
  // Just before the timeout, a general MLDv2 query (it does not restart the timer): its
  // answer, up to 20 s later, is cancelled by the change back to MLDv2.
  advance(t.n, seconds(4) + milliseconds(990));
  const std::size_t v1_reports = t.peer.icmp(icmp6::type::mld_v1_report).size();
  from = t.peer.captured.size();
  t.peer.send(mld_frame(io::ipv6_address::all_nodes(), query_msg({}, 20000)));
  advance(t.n, milliseconds(20)); // past 190 s: MLDv2 again
  REQUIRE(t.h.net.join_group6(mdns_group));
  advance(t.n, milliseconds(1));
  CHECK_EQ(count_records(records(t.peer, from), mld::change_to_exclude, mdns_group), 1u);
  advance(t.n, seconds(21));
  CHECK_EQ(count_records(records(t.peer, from), mld::mode_is_exclude, mdns_group), 0u);
  CHECK_EQ(t.peer.icmp(icmp6::type::mld_v1_report).size(), v1_reports);
}

TEST_CASE("netstack-ipv6: MLDv1 mode sends no report from the unspecified address "
          "(RFC 3810 8.2.1)") {
  lab t;
  // At once, while the link-local address is tentative.
  t.peer.send(mld_frame(io::ipv6_address::all_nodes(), query_msg({}, 10, true)));
  advance(t.n, milliseconds(50));
  REQUIRE(t.ll().is_any());
  CHECK(t.peer.icmp(icmp6::type::mld_v1_report).empty());
  REQUIRE(t.link_local_up());
  t.peer.send(mld_frame(io::ipv6_address::all_nodes(), query_msg({}, 10, true)));
  advance(t.n, milliseconds(50));
  auto r = t.peer.icmp(icmp6::type::mld_v1_report);
  REQUIRE(!r.empty());
  CHECK(r[0].h.source == t.ll());
}
