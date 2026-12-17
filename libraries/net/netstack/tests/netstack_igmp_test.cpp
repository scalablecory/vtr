// netstack_ipv4_test: IGMP, the host side of IGMPv3 (RFC 3376) with its IGMPv1 and IGMPv2
// compatibility modes, and multicast reception (RFC 1112) (see ipv4_test.hpp).
#include "ipv4_test.hpp"

namespace {
namespace wire = ip::igmp;

const io::ipv4_address mdns_group = io::ipv4_address::from_octets(224, 0, 0, 251);
const io::ipv4_address other_group = io::ipv4_address::from_octets(239, 1, 1, 1);
const io::ipv4_address source_a = io::ipv4_address::from_octets(10, 0, 0, 51);
const io::ipv4_address source_b = io::ipv4_address::from_octets(10, 0, 0, 52);
const io::ipv4_address source_c = io::ipv4_address::from_octets(10, 0, 0, 53);

// An IGMP message the host sent, as the peer saw it.
struct sent_message {
  ip::header ip_header;
  bool router_alert = false;
  std::vector<std::byte> msg;
  [[nodiscard]] std::uint8_t type() const { return std::to_integer<std::uint8_t>(msg[0]); }
  [[nodiscard]] io::ipv4_address group() const { return {load_be32(msg.data() + 4)}; }
};

std::vector<sent_message> igmp_sent(const raw_peer& p) {
  std::vector<sent_message> out;
  for (const auto& f : p.captured) {
    if (f.size() < 34 || load_be16(f.data() + 12) != ethernet::type_ipv4)
      continue;
    const auto pk = ip::parse(std::span(f).subspan(14), true);
    if (!pk || pk->h.protocol != ip::proto::igmp || pk->payload.size() < wire::size)
      continue;
    out.push_back({pk->h, ip::has_router_alert(pk->options),
                   std::vector<std::byte>(pk->payload.begin(), pk->payload.end())});
  }
  return out;
}

// The IGMP messages of `type` sent (IGMPv1 and IGMPv2 reports, Leave Group).
std::size_t count_type(const raw_peer& p, std::uint8_t type) {
  std::size_t n = 0;
  for (const auto& s : igmp_sent(p))
    n += s.type() == type ? 1 : 0;
  return n;
}

struct record {
  std::uint8_t type = 0;
  io::ipv4_address group{};
  std::vector<io::ipv4_address> sources;
};

// The group records of the IGMPv3 reports sent, in order; `reports`: how many reports.
std::vector<record> records(const raw_peer& p, std::size_t* reports = nullptr) {
  std::vector<record> out;
  std::size_t n_reports = 0;
  for (const auto& s : igmp_sent(p)) {
    if (s.type() != wire::v3_report)
      continue;
    ++n_reports;
    CHECK_EQ(ip::checksum(s.msg), 0);
    const std::size_t n = load_be16(s.msg.data() + 6);
    std::size_t off = 8;
    for (std::size_t i = 0; i < n; ++i) {
      REQUIRE(off + wire::record_size <= s.msg.size());
      record r;
      r.type = std::to_integer<std::uint8_t>(s.msg[off]);
      CHECK_EQ(std::to_integer<int>(s.msg[off + 1]), 0); // no auxiliary data
      const std::size_t sources = load_be16(s.msg.data() + off + 2);
      r.group = {load_be32(s.msg.data() + off + 4)};
      REQUIRE(off + wire::record_size + 4 * sources <= s.msg.size());
      for (std::size_t k = 0; k < sources; ++k)
        r.sources.push_back({load_be32(s.msg.data() + off + wire::record_size + 4 * k)});
      off += wire::record_size + 4 * sources;
      out.push_back(r);
    }
    CHECK_EQ(off, s.msg.size());
  }
  if (reports)
    *reports = n_reports;
  return out;
}

std::size_t count_records(const raw_peer& p, std::uint8_t type, io::ipv4_address group) {
  std::size_t n = 0;
  for (const auto& r : records(p))
    n += r.type == type && r.group == group ? 1 : 0;
  return n;
}

// An IGMPv3 query (RFC 3376 4.1) of Max Resp Code `code`.
std::vector<std::byte> v3_query(io::ipv4_address group, std::uint8_t code,
                                const std::vector<io::ipv4_address>& sources = {},
                                std::uint8_t qrv = 2, std::uint8_t qqic = 125) {
  std::vector<std::byte> m(wire::v3_query_size + 4 * sources.size());
  m[0] = std::byte{wire::membership_query};
  m[1] = std::byte{code};
  store_be32(m.data() + 4, group.value);
  m[8] = std::byte{static_cast<std::uint8_t>(qrv & 7)};
  m[9] = std::byte{qqic};
  store_be16(m.data() + 10, static_cast<std::uint16_t>(sources.size()));
  for (std::size_t i = 0; i < sources.size(); ++i)
    store_be32(m.data() + 12 + 4 * i, sources[i].value);
  store_be16(m.data() + 2, ip::checksum(m));
  return m;
}

// An IGMPv1 (code 0) or IGMPv2 query, or another 8-octet message of `type`.
std::vector<std::byte> old_message(std::uint8_t type, std::uint8_t code, io::ipv4_address group) {
  std::vector<std::byte> m(wire::size);
  m[0] = std::byte{type};
  m[1] = std::byte{code};
  store_be32(m.data() + 4, group.value);
  store_be16(m.data() + 2, ip::checksum(m));
  return m;
}

const std::byte router_alert[4] = {std::byte{148}, std::byte{4}, std::byte{0}, std::byte{0}};

// advance() for a network of any limits.
template <class Net>
void wait_for(Net& n, duration d) {
  const instant until = n.w.now() + d;
  n.w.at(until, [] {});
  n.run_until([&] { return n.w.now() >= until; }, d + seconds(1));
}

template <class Net = sim_network>
struct igmp_lab {
  Net sim{40};
  typename Net::host_type& host = sim.add_host(2);
  raw_peer peer{sim.seg};
  igmp_lab() { sim.ex.spawn(capture(peer)); }
  igmp_lab(const igmp_lab&) = delete;
  ~igmp_lab() {
    peer.stop.request_cancel();
    wait_for(sim, milliseconds(1));
  }
  // Joins `g` and lets its State-Change Reports finish; the capture starts afresh.
  void joined(io::ipv4_address g) {
    REQUIRE(host.net.join_group(g));
    wait_for(sim, seconds(2));
    peer.captured.clear();
  }
  // An IGMP message from the peer to `to` (with Router Alert unless `alert` is false).
  void send(std::span<const std::byte> msg, io::ipv4_address to = wire::all_systems,
            bool alert = true) {
    const io::mac_address mac =
        to.is_multicast() ? io::mac_address::for_ipv4_multicast(to) : host.port.mac();
    peer.send(ipv4_frame(mac, to, ip::proto::igmp, msg, 1, 0, false,
                         alert ? std::span<const std::byte>(router_alert)
                               : std::span<const std::byte>()));
  }
};
using lab = igmp_lab<>;

constexpr net::stack_limits many_groups_limits = [] {
  net::stack_limits limits;
  limits.groups = 40;
  return limits;
}();
} // namespace

// --- State-Change Reports (RFC 3376 5.1) ----------------------------------------------------

TEST_CASE("netstack-ipv4: joining a group sends a State-Change Report at once and one repeat "
          "within the Unsolicited Report Interval (RFC 3376 5.1)") {
  lab t;
  REQUIRE(t.host.net.join_group(mdns_group));
  advance(t.sim, milliseconds(1));
  CHECK_EQ(count_records(t.peer, wire::change_to_exclude, mdns_group), 1u);
  advance(t.sim, seconds(1));
  CHECK_EQ(count_records(t.peer, wire::change_to_exclude, mdns_group), 2u);
  advance(t.sim, seconds(5));
  CHECK_EQ(count_records(t.peer, wire::change_to_exclude, mdns_group), 2u);
  // RFC 3376 4: TTL 1, Router Alert, Internetwork Control; 4.2.13, 4.2.14: from the
  // interface address to 224.0.0.22.
  const auto sent = igmp_sent(t.peer);
  REQUIRE(sent.size() == 2u);
  for (const auto& s : sent) {
    CHECK_EQ(s.ip_header.ttl, 1);
    CHECK(s.router_alert);
    CHECK_EQ(s.ip_header.tos, 0xc0);
    CHECK(s.ip_header.destination == wire::all_v3_routers);
    CHECK(s.ip_header.source == addr(2));
  }
  for (const auto& r : records(t.peer))
    CHECK(r.sources.empty()); // TO_EX {}: every source
  CHECK_EQ(t.host.net.stats().igmp_reports, 2u);
}

TEST_CASE("netstack-ipv4: leaving a group reports TO_IN twice and stops accepting it at once "
          "(RFC 3376 5.1)") {
  lab t;
  t.joined(mdns_group);
  fixed_buffer_pool<2048, 4> rx;
  auto sock = t.host.net.udp_bind(5353);
  std::vector<std::byte> got;
  t.sim.ex.spawn(receive_one(sock, rx, &got));
  t.host.net.leave_group(mdns_group);
  t.peer.send(ipv4_frame(io::mac_address::for_ipv4_multicast(mdns_group), mdns_group,
                         ip::proto::udp, udp_datagram(mdns_group, 5353, 7, 5)));
  advance(t.sim, milliseconds(1));
  CHECK_EQ(count_records(t.peer, wire::change_to_include, mdns_group), 1u);
  advance(t.sim, seconds(2));
  CHECK_EQ(count_records(t.peer, wire::change_to_include, mdns_group), 2u);
  CHECK_EQ(count_records(t.peer, wire::change_to_exclude, mdns_group), 0u);
  CHECK(got.empty());
  CHECK_EQ(t.host.net.stats().igmp_leaves, 2u);
  sock.close();
  advance(t.sim, milliseconds(1));
}

TEST_CASE("netstack-ipv4: a change while a group's reports repeat is reported at once, its "
          "repeats replacing the earlier ones (RFC 3376 5.1)") {
  lab t;
  REQUIRE(t.host.net.join_group(mdns_group));
  advance(t.sim, milliseconds(1));
  t.host.net.leave_group(mdns_group); // the join's repeat is still pending
  advance(t.sim, milliseconds(1));
  CHECK_EQ(count_records(t.peer, wire::change_to_include, mdns_group), 1u);
  REQUIRE(t.host.net.join_group(mdns_group)); // and the leave's
  advance(t.sim, milliseconds(1));
  CHECK_EQ(count_records(t.peer, wire::change_to_exclude, mdns_group), 2u);
  advance(t.sim, seconds(3));
  // Each change sent once at once; only the last one's repeat follows.
  CHECK_EQ(count_records(t.peer, wire::change_to_include, mdns_group), 1u);
  CHECK_EQ(count_records(t.peer, wire::change_to_exclude, mdns_group), 3u);
}

TEST_CASE("netstack-ipv4: the all-systems group is never reported (RFC 3376 5)") {
  lab t;
  REQUIRE(t.host.net.join_group(wire::all_systems));
  t.joined(mdns_group);
  t.send(v3_query({}, 10));
  advance(t.sim, seconds(12));
  const auto rs = records(t.peer);
  REQUIRE(rs.size() == 1u); // the general answer
  CHECK(rs[0].group == mdns_group);
  t.host.net.leave_group(wire::all_systems);
  advance(t.sim, seconds(2));
  CHECK_EQ(records(t.peer).size(), 1u);
}

TEST_CASE("netstack-ipv4: records that do not fit one report go in as many as needed "
          "(RFC 3376 4.2.16)") {
  igmp_lab<net::testing::limited_sim_network<net::stack_protocols{}, many_groups_limits>> t;
  for (std::uint8_t i = 0; i < 36; ++i)
    REQUIRE(t.host.net.join_group(io::ipv4_address::from_octets(239, 2, 0, i)));
  wait_for(t.sim, milliseconds(1)); // the first of each join's two reports
  std::size_t reports = 0;
  const auto rs = records(t.peer, &reports);
  CHECK_EQ(rs.size(), 36u);
  CHECK_EQ(reports, 2u); // 32 and 4
}

TEST_CASE("netstack-ipv4: join_group refuses a unicast address and a full table") {
  lab t;
  CHECK(!t.host.net.join_group(addr(7)));
  for (std::uint8_t i = 0; i < 4; ++i) // stack_limits::groups
    REQUIRE(t.host.net.join_group(io::ipv4_address::from_octets(239, 3, 0, i)));
  CHECK(!t.host.net.join_group(other_group));
  CHECK(t.host.net.join_group(io::ipv4_address::from_octets(239, 3, 0, 1))); // joined already
  advance(t.sim, seconds(2));
  CHECK_EQ(
      count_records(t.peer, wire::change_to_exclude, io::ipv4_address::from_octets(239, 3, 0, 1)),
      2u);
}

// --- queries (RFC 3376 5.2) -----------------------------------------------------------------

TEST_CASE("netstack-ipv4: a General Query is answered after a random delay with every group's "
          "current state (RFC 3376 5.2)") {
  lab t;
  REQUIRE(t.host.net.join_group(other_group));
  t.joined(mdns_group);
  t.send(v3_query({}, 10)); // Max Resp Time 1 s
  advance(t.sim, milliseconds(5));
  CHECK(records(t.peer).empty()); // never at once (with this seed the delay is over 5 ms)
  advance(t.sim, seconds(1));
  std::size_t reports = 0;
  const auto rs = records(t.peer, &reports);
  CHECK_EQ(reports, 1u);
  REQUIRE(rs.size() == 2u);
  for (const auto& r : rs) {
    CHECK_EQ(r.type, wire::mode_is_exclude);
    CHECK(r.sources.empty());
  }
  CHECK_EQ(t.host.net.igmp_stats().queries, 1u);
}

TEST_CASE("netstack-ipv4: a general answer due sooner covers a later query "
          "(RFC 3376 5.2 rule 1)") {
  lab t;
  t.joined(mdns_group);
  t.send(v3_query({}, 1));                       // within 0.1 s
  t.send(v3_query(mdns_group, 100), mdns_group); // within 10 s: not scheduled
  advance(t.sim, seconds(12));
  std::size_t reports = 0;
  CHECK_EQ(records(t.peer, &reports).size(), 1u);
  CHECK_EQ(reports, 1u);
}

TEST_CASE("netstack-ipv4: a Group-Specific Query is answered with that group's state alone "
          "(RFC 3376 5.2)") {
  lab t;
  REQUIRE(t.host.net.join_group(other_group));
  t.joined(mdns_group);
  t.send(v3_query(mdns_group, 10), mdns_group);
  t.send(v3_query(io::ipv4_address::from_octets(239, 9, 9, 9), 10)); // not joined
  advance(t.sim, seconds(2));
  const auto rs = records(t.peer);
  REQUIRE(rs.size() == 1u);
  CHECK_EQ(rs[0].type, wire::mode_is_exclude);
  CHECK(rs[0].group == mdns_group);
}

TEST_CASE("netstack-ipv4: Group-and-Source-Specific Queries are answered with the queried "
          "sources, merged (RFC 3376 5.2 rules 3, 5)") {
  lab t;
  t.joined(mdns_group);
  t.send(v3_query(mdns_group, 50, {source_a, source_b}), mdns_group);
  t.send(v3_query(mdns_group, 50, {source_b, source_c}), mdns_group);
  advance(t.sim, seconds(6));
  const auto rs = records(t.peer);
  REQUIRE(rs.size() == 1u);
  CHECK_EQ(rs[0].type, wire::mode_is_include);
  REQUIRE(rs[0].sources.size() == 3u);
  CHECK(rs[0].sources[0] == source_a);
  CHECK(rs[0].sources[1] == source_b);
  CHECK(rs[0].sources[2] == source_c);
  // The list was cleared once reported: the next one names only its own.
  t.send(v3_query(mdns_group, 10, {source_c}), mdns_group);
  advance(t.sim, seconds(2));
  const auto again = records(t.peer);
  REQUIRE(again.size() == 2u);
  CHECK_EQ(again[1].sources.size(), 1u);
}

TEST_CASE("netstack-ipv4: a Group-Specific Query while a source-specific answer is pending "
          "answers the group's full state (RFC 3376 5.2 rule 4)") {
  lab t;
  t.joined(mdns_group);
  t.send(v3_query(mdns_group, 50, {source_a}), mdns_group);
  t.send(v3_query(mdns_group, 50), mdns_group);
  t.send(v3_query(mdns_group, 50, {source_b}), mdns_group); // the list stays cleared
  advance(t.sim, seconds(6));
  const auto rs = records(t.peer);
  REQUIRE(rs.size() == 1u);
  CHECK_EQ(rs[0].type, wire::mode_is_exclude);
  CHECK(rs[0].sources.empty());
}

TEST_CASE("netstack-ipv4: more queried sources than are recorded answer the group's full state "
          "(RFC 3376 9.1)") {
  lab t;
  t.joined(mdns_group);
  std::vector<io::ipv4_address> many;
  for (std::uint8_t i = 0; i < 9; ++i) // one past igmp::query_source_capacity
    many.push_back(io::ipv4_address::from_octets(10, 0, 0, static_cast<std::uint8_t>(100 + i)));
  t.send(v3_query(mdns_group, 10, many), mdns_group);
  advance(t.sim, seconds(2));
  const auto rs = records(t.peer);
  REQUIRE(rs.size() == 1u);
  CHECK_EQ(rs[0].type, wire::mode_is_exclude);
  CHECK_EQ(t.host.net.igmp_stats().query_sources_dropped, 1u);
}

TEST_CASE("netstack-ipv4: an invalid query is ignored: a bad checksum, 9 to 11 octets, sources "
          "past the end (RFC 3376 4.1.2, 4.1.8, 7.1)") {
  lab t;
  t.joined(mdns_group);
  auto bad_sum = v3_query({}, 10);
  bad_sum[2] ^= std::byte{1};
  t.send(bad_sum);
  auto ten = old_message(wire::membership_query, 10, {});
  ten.resize(10);
  store_be16(ten.data() + 2, 0);
  store_be16(ten.data() + 2, ip::checksum(ten));
  t.send(ten);
  auto past = v3_query(mdns_group, 10, {source_a});
  store_be16(past.data() + 10, 2); // two sources, one present
  store_be16(past.data() + 2, 0);
  store_be16(past.data() + 2, ip::checksum(past));
  t.send(past, mdns_group);
  advance(t.sim, seconds(2));
  CHECK(records(t.peer).empty());
  CHECK_EQ(t.host.net.igmp_stats().queries_ignored, 3u);
  t.send(v3_query({}, 10)); // a valid one is answered
  advance(t.sim, seconds(2));
  CHECK_EQ(records(t.peer).size(), 1u);
}

TEST_CASE("netstack-ipv4: octets past an IGMPv3 query's sources are ignored (RFC 3376 4.1.10)") {
  lab t;
  t.joined(mdns_group);
  auto longer = v3_query(mdns_group, 10, {source_a});
  longer.resize(longer.size() + 6, std::byte{0x5a});
  store_be16(longer.data() + 2, 0);
  store_be16(longer.data() + 2, ip::checksum(longer)); // over all of it
  t.send(longer, mdns_group);
  advance(t.sim, seconds(2));
  const auto rs = records(t.peer);
  REQUIRE(rs.size() == 1u);
  CHECK_EQ(rs[0].sources.size(), 1u);
}

TEST_CASE("netstack-ipv4: an IGMPv2 or IGMPv3 query without Router Alert is ignored; an IGMPv1 "
          "query is not (RFC 3376 9.1)") {
  lab t;
  t.joined(mdns_group);
  t.send(v3_query({}, 10), wire::all_systems, false);
  t.send(old_message(wire::membership_query, 10, {}), wire::all_systems, false);
  advance(t.sim, seconds(2));
  CHECK(t.peer.captured.empty());
  CHECK_EQ(t.host.net.igmp_stats().queries_ignored, 2u);
  t.send(old_message(wire::membership_query, 0, {}), wire::all_systems, false);
  advance(t.sim, seconds(11));
  CHECK_EQ(count_type(t.peer, wire::v1_report), 1u);
}

TEST_CASE("netstack-ipv4: a General Query not to 224.0.0.1 is ignored; a query to the host's "
          "address is processed (RFC 3376 9.1, 4.1.12)") {
  lab t;
  t.joined(mdns_group);
  t.send(v3_query({}, 10), mdns_group);
  advance(t.sim, seconds(2));
  CHECK(records(t.peer).empty());
  t.send(v3_query(mdns_group, 10), addr(2));
  advance(t.sim, seconds(2));
  CHECK_EQ(records(t.peer).size(), 1u);
}

TEST_CASE("netstack-ipv4: an IGMPv3 query's QRV sets how many State-Change Reports go; zero "
          "keeps it (RFC 3376 4.1.6, 8.1)") {
  lab t;
  t.joined(other_group);
  t.send(v3_query({}, 10, {}, 3));
  t.send(v3_query({}, 10, {}, 0));
  advance(t.sim, seconds(2));
  REQUIRE(t.host.net.join_group(mdns_group));
  advance(t.sim, seconds(3));
  CHECK_EQ(count_records(t.peer, wire::change_to_exclude, mdns_group), 3u);
}

// --- older version queriers (RFC 3376 7.2.1) ------------------------------------------------

TEST_CASE("netstack-ipv4: an IGMPv2 General Query switches to IGMPv2 until the Older Version "
          "Querier Present Timeout (RFC 3376 7.2.1, 8.12)") {
  lab t;
  t.joined(mdns_group);
  t.send(old_message(wire::membership_query, 100, {})); // Max Resp Time 10 s, at 0
  advance(t.sim, seconds(11));
  CHECK_EQ(count_type(t.peer, wire::v2_report), 1u);
  const auto sent = igmp_sent(t.peer);
  REQUIRE(!sent.empty());
  CHECK(sent.back().ip_header.destination == mdns_group); // to the group (4.2.14)
  REQUIRE(t.host.net.join_group(other_group));
  advance(t.sim, seconds(1)); // the repeat waits up to 10 s; with this seed, past 1 s
  CHECK_EQ(count_type(t.peer, wire::v2_report), 2u);
  advance(t.sim, seconds(10));
  CHECK_EQ(count_type(t.peer, wire::v2_report), 3u); // the join's report and its repeat
  t.host.net.leave_group(other_group);
  advance(t.sim, milliseconds(1));
  CHECK_EQ(count_type(t.peer, wire::leave), 1u);
  CHECK(igmp_sent(t.peer).back().ip_header.destination == wire::all_routers);
  CHECK(records(t.peer).empty());
  // 2 x 125 s + 10 s from the query: still IGMPv2 at 255 s, IGMPv3 after 260 s.
  advance(t.sim, seconds(233));
  REQUIRE(t.host.net.join_group(other_group));
  advance(t.sim, milliseconds(1));
  CHECK_EQ(count_type(t.peer, wire::v2_report), 4u);
  t.host.net.leave_group(other_group);
  advance(t.sim, seconds(6));
  REQUIRE(t.host.net.join_group(other_group));
  advance(t.sim, milliseconds(1));
  CHECK_EQ(count_records(t.peer, wire::change_to_exclude, other_group), 1u);
}

TEST_CASE("netstack-ipv4: an IGMPv1 query switches to IGMPv1, which has no Leave and outranks "
          "IGMPv2 (RFC 3376 7.2.1)") {
  lab t;
  t.joined(mdns_group);
  t.send(old_message(wire::membership_query, 0, {}), wire::all_systems, false); // at 0
  advance(t.sim, seconds(100));
  t.send(old_message(wire::membership_query, 10, {})); // IGMPv2, at 100 s: until 351 s
  advance(t.sim, seconds(2));
  CHECK_EQ(count_type(t.peer, wire::v1_report), 2u); // both answered with IGMPv1 reports
  CHECK_EQ(count_type(t.peer, wire::v2_report), 0u);
  REQUIRE(t.host.net.join_group(other_group));
  advance(t.sim, milliseconds(1));
  t.host.net.leave_group(other_group);
  advance(t.sim, seconds(1));
  CHECK_EQ(count_type(t.peer, wire::leave), 0u);
  // The IGMPv1 timer (260 s) runs out first: IGMPv2 then, until its own does.
  advance(t.sim, seconds(160));
  REQUIRE(t.host.net.join_group(other_group));
  advance(t.sim, milliseconds(1));
  CHECK_EQ(count_type(t.peer, wire::v2_report), 1u);
  advance(t.sim, seconds(90));
  t.host.net.leave_group(other_group);
  advance(t.sim, milliseconds(1));
  CHECK_EQ(count_type(t.peer, wire::leave), 0u); // IGMPv3: TO_IN
  CHECK_EQ(count_records(t.peer, wire::change_to_include, other_group), 1u);
  CHECK_EQ(t.host.net.igmp_stats().mode_changes, 3u);
}

TEST_CASE("netstack-ipv4: a change of compatibility mode cancels pending reports and answers "
          "(RFC 3376 7.2.1)") {
  lab t;
  t.joined(mdns_group);
  t.send(v3_query(mdns_group, 100), mdns_group); // an answer within 10 s
  REQUIRE(t.host.net.join_group(other_group));   // and a repeat within 1 s
  advance(t.sim, milliseconds(1));
  REQUIRE(records(t.peer).size() == 1u);
  t.send(old_message(wire::membership_query, 0, {}), wire::all_systems, false);
  advance(t.sim, seconds(12));
  CHECK_EQ(records(t.peer).size(), 1u);              // neither the repeat nor the answer went
  CHECK_EQ(count_type(t.peer, wire::v1_report), 2u); // the IGMPv1 query's answers
  CHECK_EQ(t.host.net.igmp_stats().mode_changes, 1u);
}

TEST_CASE("netstack-ipv4: an older mode that runs out cancels its pending reports and answers "
          "(RFC 3376 7.2.1)") {
  lab t;
  t.joined(mdns_group);
  t.send(old_message(wire::membership_query, 0, {}), wire::all_systems, false); // until 260 s
  advance(t.sim, seconds(11));
  REQUIRE(count_type(t.peer, wire::v1_report) == 1u);
  advance(t.sim, milliseconds(248'900)); // 259.9 s
  // An IGMPv2 query (answers within 25 s) and a join (its repeat within 10 s), both still
  // pending when IGMPv1 mode ends at 260 s and IGMPv2 mode begins.
  t.send(old_message(wire::membership_query, 250, {}));
  REQUIRE(t.host.net.join_group(other_group));
  advance(t.sim, milliseconds(1));
  CHECK_EQ(count_type(t.peer, wire::v1_report), 2u); // the join's report
  advance(t.sim, seconds(60));
  CHECK_EQ(count_type(t.peer, wire::v1_report), 2u);
  CHECK_EQ(count_type(t.peer, wire::v2_report), 0u); // neither the answers nor the repeat
  CHECK(records(t.peer).empty());
  CHECK_EQ(t.host.net.igmp_stats().mode_changes, 2u);
}

TEST_CASE("netstack-ipv4: a Group-Specific IGMPv2 query does not start IGMPv2 mode "
          "(RFC 3376 7.2.1)") {
  lab t;
  t.joined(mdns_group);
  t.send(old_message(wire::membership_query, 10, mdns_group), mdns_group);
  advance(t.sim, seconds(2));
  CHECK_EQ(count_type(t.peer, wire::v2_report), 0u);
  CHECK_EQ(records(t.peer).size(), 1u);
}

TEST_CASE("netstack-ipv4: in IGMPv2 mode another member's report suppresses ours; in IGMPv3 mode "
          "it does not (RFC 2236 3, RFC 3376 7.2.2)") {
  lab t;
  t.joined(mdns_group);
  t.send(v3_query(mdns_group, 100), mdns_group); // a Group-Specific Query
  advance(t.sim, microseconds(10));
  t.send(old_message(wire::v2_report, 0, mdns_group), mdns_group);
  advance(t.sim, seconds(11));
  CHECK_EQ(records(t.peer).size(), 1u); // answered all the same
  t.send(old_message(wire::membership_query, 100, {}));
  advance(t.sim, microseconds(10));
  t.send(old_message(wire::v1_report, 0, mdns_group), mdns_group);
  advance(t.sim, seconds(11));
  CHECK_EQ(count_type(t.peer, wire::v2_report), 0u);
}

TEST_CASE("netstack-ipv4: in IGMPv2 mode a query with a shorter Max Resp Time replaces a pending "
          "delay (RFC 2236 3)") {
  lab t;
  t.joined(mdns_group);
  t.send(old_message(wire::membership_query, 100, {})); // a delay of up to 10 s
  advance(t.sim, microseconds(10));
  REQUIRE(count_type(t.peer, wire::v2_report) == 0u);
  t.send(old_message(wire::membership_query, 5, {})); // up to 0.5 s now
  advance(t.sim, milliseconds(510));
  CHECK_EQ(count_type(t.peer, wire::v2_report), 1u);
  advance(t.sim, seconds(11));
  CHECK_EQ(count_type(t.peer, wire::v2_report), 1u); // replaced, not sent twice
  // A longer one keeps the sooner delay.
  t.send(old_message(wire::membership_query, 5, {}));
  advance(t.sim, microseconds(10));
  t.send(old_message(wire::membership_query, 100, {}));
  advance(t.sim, milliseconds(510));
  CHECK_EQ(count_type(t.peer, wire::v2_report), 2u);
}

TEST_CASE("netstack-ipv4: in IGMPv2 mode a Leave goes only when ours was the last report "
          "(RFC 2236 3)") {
  lab t;
  t.joined(mdns_group);
  t.send(old_message(wire::membership_query, 10, {}));
  advance(t.sim, seconds(2));
  REQUIRE(count_type(t.peer, wire::v2_report) == 1u); // ours, the last for now
  t.send(old_message(wire::membership_query, 100, {}));
  advance(t.sim, microseconds(10));
  t.send(old_message(wire::v2_report, 0, mdns_group), mdns_group); // the other member's
  advance(t.sim, seconds(11));
  REQUIRE(count_type(t.peer, wire::v2_report) == 1u);
  t.host.net.leave_group(mdns_group);
  advance(t.sim, milliseconds(1));
  CHECK_EQ(count_type(t.peer, wire::leave), 0u);
  REQUIRE(t.host.net.join_group(mdns_group)); // we report, so ours is the last
  advance(t.sim, milliseconds(1));
  t.host.net.leave_group(mdns_group);
  advance(t.sim, milliseconds(1));
  CHECK_EQ(count_type(t.peer, wire::leave), 1u);
  CHECK_EQ(t.host.net.stats().igmp_leaves, 1u);
}

// --- reception (RFC 1112) -------------------------------------------------------------------

TEST_CASE("netstack-ipv4: multicast for groups not joined is dropped (RFC 1112 7.2)") {
  sim_network n(41);
  auto& h = n.add_host(2);
  h.net.join_group(mdns_group);
  fixed_buffer_pool<2048, 4> rx;
  auto sock = h.net.udp_bind(5000);
  std::vector<std::byte> got;
  n.ex.spawn(receive_one(sock, rx, &got));
  raw_peer peer(n.seg);
  peer.send(ipv4_frame(io::mac_address::for_ipv4_multicast(other_group), other_group,
                       ip::proto::udp, udp_datagram(other_group, 5000, 7, 5)));
  advance(n, milliseconds(10));
  CHECK(got.empty());
  peer.send(ipv4_frame(io::mac_address::for_ipv4_multicast(mdns_group), mdns_group, ip::proto::udp,
                       udp_datagram(mdns_group, 5000, 9, 6)));
  REQUIRE(n.run_until([&] { return !got.empty(); }, seconds(1)));
  CHECK_EQ(got.size(), 9u); // the joined group's datagram, not the other's
}

TEST_CASE("netstack-ipv4: a new address reports the joined groups again (RFC 1112 7.2)") {
  lab t;
  t.joined(mdns_group);
  t.host.net.configure({io::ipv4_address::from_octets(10, 0, 0, 7), 24, {}});
  advance(t.sim, seconds(2));
  CHECK_EQ(count_records(t.peer, wire::change_to_exclude, mdns_group), 2u);
  for (const auto& s : igmp_sent(t.peer))
    CHECK(s.ip_header.source == io::ipv4_address::from_octets(10, 0, 0, 7));
}

TEST_CASE("netstack-ipv4: before the first join an IGMP query draws neither an answer nor an "
          "ICMP error") {
  lab t;
  t.send(v3_query({}, 10), addr(2));
  advance(t.sim, seconds(2));
  // An ICMP error would first resolve the peer's address.
  CHECK_EQ(t.peer.count(ethernet::type_arp), 0u);
  CHECK_EQ(t.peer.count(ethernet::type_ipv4), 0u);
  CHECK_EQ(t.host.net.stats().unknown_protocol, 0u);
}
