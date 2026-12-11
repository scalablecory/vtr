// Stack-level tests for the native stack's IPv6 core (decision 0043): the link-local
// address and duplicate address detection, router discovery and SLAAC, address lifetimes,
// neighbor discovery and unreachability detection, MLDv2 reports, ICMPv6 echo, redirects,
// and that a stack without IPv6 limits ignores IPv6 entirely. A raw peer on the simulated
// segment crafts frames and captures what the stack sends.
#include "sim_network.hpp"

#include <cstring>
#include <optional>
#include <vector>
#include <vtr/coro/when_all.hpp>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/io/testing/stream_contract.hpp>
#include <vtr/ip/icmp6.hpp>
#include <vtr/ip/ipv4.hpp>
#include <vtr/ip/ipv6.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/udp/udp.hpp>

using namespace vtr;
using namespace vtr::time;
namespace v6 = vtr::ip::v6;
namespace icmp6 = vtr::ip::icmp6;
namespace nd = vtr::ip::icmp6::nd;
namespace mld = vtr::ip::icmp6::mld;

namespace {
constexpr net::stack_limits v6_limits = [] {
  net::stack_limits l;
  l.ipv6_addresses = 4;
  l.ipv6_neighbors = 4;
  return l;
}();
using network = net::testing::basic_sim_network<256, v6_limits>;
using host = network::host_type;

const io::mac_address peer_mac{{0x02, 0, 0, 0, 0, 0x99}};
const io::ipv6_address peer_ll = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x99);
const io::ipv6_address prefix1 = io::ipv6_address::from_groups(0x2001, 0xdb8, 1, 0, 0, 0, 0, 0);
const io::ipv6_address remote = io::ipv6_address::from_groups(0x2001, 0xdb8, 9, 0, 0, 0, 0, 5);

// What the stack sent: the IPv6 header, the upper-layer message after any extension
// headers, and whether a Router Alert option came with it.
struct sent {
  io::mac_address dst_mac;
  v6::header h;
  std::uint8_t protocol = 0;
  bool router_alert = false;
  std::vector<std::byte> upper;
  [[nodiscard]] int icmp_type() const {
    return protocol == v6::next::icmp6 && !upper.empty() ? std::to_integer<int>(upper[0]) : -1;
  }
};
std::optional<sent> decode(const std::vector<std::byte>& f) {
  auto eh = ethernet::parse(f);
  if (!eh || eh->type != ethernet::type_ipv6)
    return std::nullopt;
  auto pk = v6::parse(std::span(f).subspan(ethernet::header_size));
  if (!pk)
    return std::nullopt;
  auto c = v6::walk(*pk, nullptr);
  if (!c)
    return std::nullopt;
  sent s{eh->destination, pk->h, c->protocol, c->router_alert, {c->upper.begin(), c->upper.end()}};
  return s;
}

struct raw_peer {
  sim::packet_port port;
  fixed_buffer_pool<2048, 64> pool;
  std::vector<std::vector<std::byte>> captured;
  io::cancel_source stop;
  explicit raw_peer(sim::ethernet_segment& seg) : port(seg, peer_mac) {}
  void send(std::span<const std::byte> f) {
    auto l = pool.try_acquire();
    std::memcpy(l.append(static_cast<std::uint32_t>(f.size())).data(), f.data(), f.size());
    (void)port.try_transmit(std::move(l));
  }
  std::vector<sent> icmp(int type) const {
    std::vector<sent> r;
    for (auto& f : captured)
      if (auto s = decode(f); s && s->icmp_type() == type)
        r.push_back(*s);
    return r;
  }
  std::size_t count(int type) const { return icmp(type).size(); }
};

// Runs the network for `d` of virtual time, to its end (run_until alone stops at the last
// event before its limit).
template <class Network>
void advance(Network& n, duration d) {
  const instant until = n.w.now() + d;
  n.w.at(until, [] {});
  n.run_until([&] { return n.w.now() >= until; }, d + seconds(1));
}

task<void> capture(raw_peer& p) {
  while (!p.stop.requested()) {
    auto r = co_await p.port.receive(p.pool.try_acquire(), p.stop.token());
    if (!r.status)
      co_return;
    auto b = r.buffer.bytes();
    p.captured.emplace_back(b.begin(), b.end());
  }
}

// An IPv6 frame from the peer carrying `upper` after a header with `next`.
std::vector<std::byte> ipv6_frame(io::mac_address dst_mac, const io::ipv6_address& src,
                                  const io::ipv6_address& dst, std::uint8_t next,
                                  std::span<const std::byte> upper, std::uint8_t hop = 255) {
  std::vector<std::byte> f(ethernet::header_size + v6::header_size + upper.size());
  ethernet::write(f, {dst_mac, peer_mac, ethernet::type_ipv6});
  v6::header h;
  h.payload_length = static_cast<std::uint16_t>(upper.size());
  h.next_header = next;
  h.hop_limit = hop;
  h.source = src;
  h.destination = dst;
  v6::write(std::span(f).subspan(ethernet::header_size), h);
  std::memcpy(f.data() + ethernet::header_size + v6::header_size, upper.data(), upper.size());
  return f;
}
// An ICMPv6 message (its checksum is computed here).
std::vector<std::byte> icmp6_frame(io::mac_address dst_mac, const io::ipv6_address& src,
                                   const io::ipv6_address& dst, std::vector<std::byte> msg,
                                   std::uint8_t hop = 255) {
  msg[2] = msg[3] = std::byte{0};
  icmp6::seal(src, dst, msg);
  return ipv6_frame(dst_mac, src, dst, v6::next::icmp6, msg, hop);
}
io::mac_address mcast_mac(const io::ipv6_address& g) {
  return io::mac_address::for_ipv6_multicast(g);
}
// An MLD message from the peer's link-local address, behind a hop-by-hop Router Alert
// unless `alert` is false (RFC 3810 5).
std::vector<std::byte> mld_frame(const io::ipv6_address& dst, std::vector<std::byte> msg,
                                 std::uint8_t hop = 1, bool alert = true,
                                 const io::ipv6_address& src = peer_ll) {
  msg[2] = msg[3] = std::byte{0};
  icmp6::seal(src, dst, msg);
  const io::mac_address mac =
      dst.is_multicast() ? mcast_mac(dst) : io::mac_address{{0x02, 0, 0, 0, 0, 2}};
  if (!alert)
    return ipv6_frame(mac, src, dst, v6::next::icmp6, msg, hop);
  std::vector<std::byte> p(v6::router_alert_header_size);
  v6::write_router_alert_header(p, v6::next::icmp6);
  p.insert(p.end(), msg.begin(), msg.end());
  return ipv6_frame(mac, src, dst, v6::next::hop_by_hop, p, hop);
}
// An MLD query: version 2 (28 bytes, `sources` after the header) or version 1 (24 bytes).
std::vector<std::byte> query_msg(const io::ipv6_address& group, std::uint16_t max_response_ms,
                                 bool v1 = false, std::vector<io::ipv6_address> sources = {}) {
  std::vector<std::byte> q(v1 ? 24 : 28 + 16 * sources.size());
  q[0] = std::byte{icmp6::type::mld_query};
  store_be16(q.data() + 4, max_response_ms);
  v6::write_address(q.data() + 8, group);
  if (!v1) {
    store_be16(q.data() + 26, static_cast<std::uint16_t>(sources.size()));
    for (std::size_t i = 0; i < sources.size(); ++i)
      v6::write_address(q.data() + 28 + 16 * i, sources[i]);
  }
  return q;
}

std::vector<std::byte> na_msg(const io::ipv6_address& target, bool solicited, bool override_flag,
                              bool router = false, const io::mac_address& lla = peer_mac) {
  std::vector<std::byte> m(32);
  m.resize(nd::write_na(m, target, solicited, override_flag, lla));
  if (router)
    m[4] |= std::byte{0x80};
  return m;
}
std::vector<std::byte> ns_msg(const io::ipv6_address& target, bool with_slla) {
  std::vector<std::byte> m(32);
  m.resize(nd::write_ns(m, target, with_slla ? &peer_mac : nullptr));
  return m;
}
std::vector<std::byte> echo_msg(std::uint16_t id, std::uint16_t seq, std::size_t data = 8) {
  std::vector<std::byte> m(icmp6::header_size + data, std::byte{0x5a});
  icmp6::write_echo(m, icmp6::type::echo_request, id, seq);
  return m;
}

struct prefix_opt {
  io::ipv6_address prefix = prefix1;
  std::uint8_t length = 64;
  bool on_link = true, autonomous = true;
  std::uint32_t valid = 86400, preferred = 14400;
};
// A router advertisement from the peer: hop limit, router lifetime, reachable time, MTU and
// the given prefixes, with the peer's link-layer address.
std::vector<std::byte> ra_msg(std::vector<prefix_opt> prefixes,
                              std::uint16_t router_lifetime = 1800, std::uint8_t hop_limit = 0,
                              std::uint32_t mtu = 0, std::uint32_t reachable_ms = 0) {
  std::vector<std::byte> m(16);
  m[0] = std::byte{icmp6::type::router_advertisement};
  m[4] = std::byte{hop_limit};
  store_be16(m.data() + 6, router_lifetime);
  store_be32(m.data() + 8, reachable_ms);
  std::byte slla[8];
  nd::write_link_layer_option(slla, nd::option::source_link_layer, peer_mac);
  m.insert(m.end(), slla, slla + 8);
  if (mtu) {
    std::byte o[8]{std::byte{nd::option::mtu}, std::byte{1}};
    store_be32(o + 4, mtu);
    m.insert(m.end(), o, o + 8);
  }
  for (const auto& p : prefixes) {
    std::byte o[32]{std::byte{nd::option::prefix_information}, std::byte{4}};
    o[2] = std::byte{p.length};
    o[3] = std::byte{static_cast<std::uint8_t>((p.on_link ? 0x80 : 0) | (p.autonomous ? 0x40 : 0))};
    store_be32(o + 4, p.valid);
    store_be32(o + 8, p.preferred);
    v6::write_address(o + 16, p.prefix);
    m.insert(m.end(), o, o + 32);
  }
  return m;
}

const net::v6::address_slot* find_address(host& h, bool link_local) {
  for (const auto& a : h.net.ipv6_addresses())
    if (a.state != net::v6::address_state::unused && a.address.is_link_local() == link_local)
      return &a;
  return nullptr;
}
bool preferred(host& h, bool link_local) {
  const auto* a = find_address(h, link_local);
  return a && a->state == net::v6::address_state::preferred;
}

// A host and a capturing peer; runs until the host's link-local address is in use.
template <class Network>
struct basic_lab {
  Network n;
  typename Network::host_type& h;
  raw_peer peer;
  // `configure` changes the host's stack configuration (sim_network.hpp).
  explicit basic_lab(std::uint64_t seed = 1, void (*configure)(net::stack_config&) = nullptr)
      : n(seed), h((n.configure = configure, n.add_host(2))), peer(n.seg) {
    n.ex.spawn(capture(peer));
  }
  ~basic_lab() { // the capture's receive gives its lease back before the pool goes
    peer.stop.request_cancel();
    advance(n, milliseconds(1));
  }
  bool link_local_up() {
    return n.run_until([&] { return !h.net.ipv6_link_local().is_any(); }, seconds(5));
  }
  io::ipv6_address ll() { return h.net.ipv6_link_local(); }
  io::mac_address mac() const { return h.port.mac(); }
};
using lab = basic_lab<network>;
} // namespace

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

namespace {
// DAD solicitations the peer saw for `target`.
std::size_t dad_solicitations(const raw_peer& p, const io::ipv6_address& target) {
  std::size_t n = 0;
  for (const auto& s : p.icmp(icmp6::type::neighbor_solicitation))
    n += s.h.source.is_any() && v6::read_address(s.upper.data() + 8) == target ? 1 : 0;
  return n;
}
} // namespace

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

// --- acceptance and pay-for-use --------------------------------------------------------------

TEST_CASE("netstack-ipv6: packets for other addresses, and malformed ones, are dropped") {
  lab t;
  REQUIRE(t.link_local_up());
  const auto other = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x1);
  t.peer.send(icmp6_frame(t.mac(), peer_ll, other, echo_msg(1, 1), 64));
  // A multicast source.
  t.peer.send(icmp6_frame(t.mac(), io::ipv6_address::all_nodes(), t.ll(), echo_msg(1, 2), 64));
  // A unicast destination in a multicast frame.
  t.peer.send(
      icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll, t.ll(), echo_msg(1, 3), 64));
  // A truncated header.
  auto f = icmp6_frame(t.mac(), peer_ll, t.ll(), echo_msg(1, 4), 64);
  f.resize(ethernet::header_size + 30);
  t.peer.send(f);
  advance(t.n, seconds(1));
  CHECK_EQ(t.peer.count(icmp6::type::echo_reply), 0u);
  CHECK_EQ(t.h.net.ipv6_stats()->not_for_us, 3u);
  CHECK_EQ(t.h.net.ipv6_stats()->bad_packets, 1u);
}

TEST_CASE("netstack-ipv6: a stack without IPv6 limits has none of it") {
  net::testing::sim_network n(1);
  auto& h = n.add_host(2);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  CHECK(!h.net.has_ipv6());
  CHECK(h.net.ipv6_addresses().empty());
  CHECK(h.net.ipv6_stats() == nullptr);
  CHECK(!h.net.join_group6(io::ipv6_address::all_nodes()));
  CHECK(!h.net.add_ipv6_address(prefix1));
  const auto before = h.net.stats().rx_dropped;
  peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                        io::ipv6_address::all_nodes(), echo_msg(1, 1), 64));
  advance(n, seconds(3));
  CHECK_EQ(h.net.stats().rx_dropped, before + 1);
  for (auto& f : peer.captured) // nothing IPv6 from it, not even DAD
    CHECK(!decode(f).has_value());
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
  // No IPv6 storage in the stack: the IPv4-only composition is as large as before.
  static_assert(sizeof(net::sized_stack<>) < sizeof(net::sized_stack<v6_limits>));
}

// --- UDP over IPv6 ---------------------------------------------------------------------------

namespace {
// A UDP datagram from the peer, its checksum over the IPv6 pseudo-header.
std::vector<std::byte> udp6_msg(const io::ipv6_address& src, const io::ipv6_address& dst,
                                std::uint16_t sport, std::uint16_t dport, std::size_t n,
                                std::uint8_t fill = 0x42) {
  std::vector<std::byte> m(udp::header_size + n, std::byte{fill});
  const auto len = static_cast<std::uint16_t>(m.size());
  store_be16(m.data(), sport);
  store_be16(m.data() + 2, dport);
  store_be16(m.data() + 4, len);
  store_be16(m.data() + 6, 0);
  const auto c =
      ip::checksum_fold(ip::checksum_add(v6::pseudo_header_sum(src, dst, v6::next::udp, len), m));
  store_be16(m.data() + 6, c == 0 ? 0xffff : c);
  return m;
}
std::vector<std::byte> ipv4_udp_frame(io::mac_address dst_mac, io::ipv4_address src,
                                      io::ipv4_address dst, std::uint16_t sport,
                                      std::uint16_t dport, std::size_t n) {
  std::vector<std::byte> f(ethernet::header_size + ip::header_size + udp::header_size + n,
                           std::byte{0x24});
  ethernet::write(f, {dst_mac, peer_mac, ethernet::type_ipv4});
  ip::header h;
  h.total_length = static_cast<std::uint16_t>(ip::header_size + udp::header_size + n);
  h.protocol = ip::proto::udp;
  h.source = src;
  h.destination = dst;
  ip::write(std::span(f).subspan(ethernet::header_size), h);
  udp::finish(std::span(f).subspan(ethernet::header_size + ip::header_size), sport, dport, src,
              dst);
  return f;
}

struct received6 {
  bool done = false;
  io::completion<io::datagram_info<io::ipv6_endpoint>> c{std::unexpected(io::error::closed), {}};
};
task<void> receive6(net::udp6_socket& s, buffer_pool& pool, received6* out) {
  out->c = co_await s.receive_from(pool.try_acquire());
  out->done = true;
}
io::completion<std::size_t> send6(net::udp6_socket& s, buffer_pool& pool, io::ipv6_endpoint to,
                                  std::size_t n) {
  auto l = pool.try_acquire();
  std::memset(l.append(static_cast<std::uint32_t>(n)).data(), 0x7e, n);
  return s.send_to(std::move(l), to).await_resume();
}
std::vector<sent> udp_sent(const raw_peer& p) {
  std::vector<sent> r;
  for (auto& f : p.captured)
    if (auto s = decode(f); s && s->protocol == v6::next::udp)
      r.push_back(*s);
  return r;
}
} // namespace

TEST_CASE("netstack-ipv6: a udp6 socket takes IPv6 datagrams and answers them") {
  lab t;
  REQUIRE(t.link_local_up());
  fixed_buffer_pool<2048, 4> pool;
  auto sock = t.h.net.udp6_bind(5000);
  REQUIRE(sock.has_value());
  CHECK(sock->local_endpoint() == io::ipv6_endpoint(io::ipv6_address{}, 5000));
  received6 got;
  t.n.ex.spawn(receive6(*sock, pool, &got));
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::udp,
                         udp6_msg(peer_ll, t.ll(), 4000, 5000, 100), 64));
  REQUIRE(t.n.run_until([&] { return got.done; }, seconds(1)));
  REQUIRE(got.c.status.has_value());
  CHECK_EQ(got.c.status->size, 100u);
  CHECK(got.c.status->source == io::ipv6_endpoint(peer_ll, 4000));
  CHECK(got.c.status->destination == t.ll());
  CHECK(std::to_integer<int>(got.c.buffer.bytes()[99]) == 0x42);
  got.c.buffer.reset();
  // The answer: resolved first, then sent with a valid checksum and the default hop limit.
  auto r = send6(*sock, pool, {peer_ll, 4000}, 300);
  REQUIRE(r.status.has_value());
  CHECK_EQ(*r.status, 300u);
  r.buffer.reset();
  advance(t.n, milliseconds(10));
  CHECK(udp_sent(t.peer).empty());
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), na_msg(peer_ll, true, true)));
  advance(t.n, milliseconds(10));
  auto out = udp_sent(t.peer);
  REQUIRE(out.size() == 1u);
  CHECK(out[0].h.source == t.ll());
  CHECK(out[0].h.destination == peer_ll);
  CHECK_EQ(out[0].h.hop_limit, 64);
  CHECK_EQ(out[0].upper.size(), udp::header_size + 300);
  CHECK_EQ(load_be16(out[0].upper.data()), 5000);
  CHECK_EQ(load_be16(out[0].upper.data() + 2), 4000);
  CHECK_EQ(ip::checksum_fold(ip::checksum_add(
               v6::pseudo_header_sum(t.ll(), peer_ll, v6::next::udp,
                                     static_cast<std::uint32_t>(out[0].upper.size())),
               out[0].upper)),
           0);
  CHECK_EQ(pool.available(), 4u);
}

TEST_CASE("netstack-ipv6: IPv4 datagrams reach a udp6 socket with mapped addresses") {
  lab t;
  REQUIRE(t.link_local_up());
  fixed_buffer_pool<2048, 4> pool;
  auto sock = t.h.net.udp6_bind(5000);
  REQUIRE(sock.has_value());
  received6 got;
  t.n.ex.spawn(receive6(*sock, pool, &got));
  const auto peer4 = io::ipv4_address::from_octets(10, 0, 0, 99);
  t.peer.send(ipv4_udp_frame(t.mac(), peer4, net::testing::addr(2), 4000, 5000, 20));
  REQUIRE(t.n.run_until([&] { return got.done; }, seconds(1)));
  REQUIRE(got.c.status.has_value());
  CHECK(got.c.status->source == io::ipv6_endpoint(io::ipv4_endpoint{peer4, 4000}));
  CHECK(got.c.status->source.is_v4());
  CHECK(got.c.status->destination == io::ipv6_address::mapped(net::testing::addr(2)));
  got.c.buffer.reset();
  // Sending to a mapped address goes over IPv4 (here: an ARP request for the peer first).
  auto r = send6(*sock, pool, got.c.status->source, 10);
  REQUIRE(r.status.has_value());
  r.buffer.reset();
  advance(t.n, milliseconds(10));
  bool arp = false;
  for (auto& f : t.peer.captured)
    arp |= load_be16(f.data() + 12) == ethernet::type_arp;
  CHECK(arp);
  // The port is the socket's in both families: an IPv4 socket cannot take it.
  CHECK(!t.h.net.udp_bind(5000).has_value());
  // Closed with an IPv6 datagram queued, the slot goes to an IPv4 socket: IPv6 datagrams
  // no longer reach it, and its IPv4 ones are not taken for IPv6 ones.
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::udp,
                         udp6_msg(peer_ll, t.ll(), 4000, 5000, 10), 64));
  advance(t.n, milliseconds(1));
  sock->close();
  auto v4 = t.h.net.udp_bind(5000);
  REQUIRE(v4.has_value());
  const auto no_port = t.h.net.ipv6_stats()->udp_no_port;
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::udp,
                         udp6_msg(peer_ll, t.ll(), 4000, 5000, 10), 64));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_stats()->udp_no_port, no_port + 1);
  v4->close();
  auto again = t.h.net.udp6_bind(5000);
  REQUIRE(again.has_value());
  // Two IPv4 datagrams: the second lands where the IPv6 one was queued before the close.
  t.peer.send(ipv4_udp_frame(t.mac(), peer4, net::testing::addr(2), 4001, 5000, 20));
  t.peer.send(ipv4_udp_frame(t.mac(), peer4, net::testing::addr(2), 4002, 5000, 20));
  advance(t.n, milliseconds(1));
  for (std::uint16_t port : {std::uint16_t{4001}, std::uint16_t{4002}}) {
    received6 got2;
    t.n.ex.spawn(receive6(*again, pool, &got2));
    REQUIRE(t.n.run_until([&] { return got2.done; }, seconds(1)));
    REQUIRE(got2.c.status.has_value());
    CHECK(got2.c.status->source == io::ipv6_endpoint(io::ipv4_endpoint{peer4, port}));
    got2.c.buffer.reset();
  }
}

TEST_CASE("netstack-ipv6: ICMPv6 errors share the IPv4 errors' rate limit") {
  lab t;
  REQUIRE(t.link_local_up());
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::solicited_node(t.ll())), peer_ll,
                          io::ipv6_address::solicited_node(t.ll()), ns_msg(t.ll(), true)));
  advance(t.n, milliseconds(1));
  for (int i = 0; i < 50; ++i)
    t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::udp,
                           udp6_msg(peer_ll, t.ll(), 4000, 6000, 10), 64));
  advance(t.n, milliseconds(1));
  const auto sent_errors = t.peer.count(icmp6::type::dest_unreachable);
  CHECK(sent_errors > 0u);
  CHECK(sent_errors < 50u);
  CHECK_EQ(t.h.net.ipv6_stats()->errors_rate_limited, 50u - sent_errors);
}

TEST_CASE("netstack-ipv6: bad UDP datagrams are dropped; one for no socket draws port "
          "unreachable") {
  lab t;
  REQUIRE(t.link_local_up());
  fixed_buffer_pool<2048, 4> pool;
  auto sock = t.h.net.udp6_bind(5000);
  REQUIRE(sock.has_value());
  received6 got;
  t.n.ex.spawn(receive6(*sock, pool, &got));
  // RFC 8200 8.1: not optional in IPv6. The datagram is one whose checksum is 0xffff, so a
  // zero in its place (the same in ones' complement) still verifies: only the rule drops it.
  auto zero = udp6_msg(peer_ll, t.ll(), 4000, 5000, 10);
  for (std::uint32_t w = 0; w < 0x10000 && load_be16(zero.data() + 6) != 0xffff; ++w) {
    store_be16(zero.data() + 8, static_cast<std::uint16_t>(w));
    zero = [&] {
      auto m = zero;
      store_be16(m.data() + 6, 0);
      const auto c = ip::checksum_fold(
          ip::checksum_add(v6::pseudo_header_sum(peer_ll, t.ll(), v6::next::udp,
                                                 static_cast<std::uint32_t>(m.size())),
                           m));
      store_be16(m.data() + 6, c == 0 ? 0xffff : c);
      return m;
    }();
  }
  REQUIRE(load_be16(zero.data() + 6) == 0xffff);
  zero[6] = zero[7] = std::byte{0};
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::udp, zero, 64));
  auto bad = udp6_msg(peer_ll, t.ll(), 4000, 5000, 10);
  bad[10] ^= std::byte{1};
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::udp, bad, 64));
  auto longer = udp6_msg(peer_ll, t.ll(), 4000, 5000, 10);
  store_be16(longer.data() + 4, 40);
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::udp, longer, 64));
  advance(t.n, milliseconds(10));
  CHECK(!got.done);
  CHECK_EQ(t.h.net.ipv6_stats()->bad_udp, 3u);
  // No socket on 6000: an error back to the sender, quoting the datagram.
  const auto lost = udp6_msg(peer_ll, t.ll(), 4000, 6000, 10);
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::udp, lost, 64));
  // To a group: no error (RFC 4443 2.4 (e)).
  const auto group = io::ipv6_address::all_nodes();
  t.peer.send(ipv6_frame(mcast_mac(group), peer_ll, group, v6::next::udp,
                         udp6_msg(peer_ll, group, 4000, 6000, 10), 64));
  advance(t.n, milliseconds(10));
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), na_msg(peer_ll, true, true)));
  advance(t.n, milliseconds(10));
  auto errors = t.peer.icmp(icmp6::type::dest_unreachable);
  REQUIRE(errors.size() == 1u);
  CHECK_EQ(std::to_integer<int>(errors[0].upper[1]), icmp6::unreachable::port);
  CHECK(errors[0].h.destination == peer_ll);
  CHECK_EQ(errors[0].upper.size(), icmp6::header_size + v6::header_size + lost.size());
  const auto info = icmp6::parse_error(errors[0].upper, errors[0].h.source);
  REQUIRE(info.has_value());
  CHECK(info->original_source == peer_ll);
  CHECK_EQ(info->protocol, v6::next::udp);
  CHECK_EQ(load_be16(info->transport.data() + 2), 6000);
  CHECK_EQ(t.h.net.ipv6_stats()->udp_no_port, 2u);
  CHECK_EQ(t.h.net.ipv6_stats()->errors_sent, 1u);
  sock->close();
  advance(t.n, milliseconds(1));
}

// Review P9D-4: as for IPv4 (steering_test), another core's ephemeral port may be open
// there; the core a datagram for it reached sends no port unreachable.
TEST_CASE("netstack-ipv6: a datagram for another share's ephemeral port draws no port "
          "unreachable") {
  lab t(1, [](net::stack_config& c) {
    c.flow_share = 3;
    c.flow_shares = 4;
  });
  REQUIRE(t.link_local_up());
  for (const std::uint16_t port : {std::uint16_t{49152}, std::uint16_t{49155}, std::uint16_t{9}})
    t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::udp,
                           udp6_msg(peer_ll, t.ll(), 4000, port, 10), 64));
  advance(t.n, milliseconds(10));
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), na_msg(peer_ll, true, true)));
  advance(t.n, milliseconds(10));
  CHECK_EQ(t.h.net.ipv6_stats()->udp_no_port, 3u);
  const auto errors = t.peer.icmp(icmp6::type::dest_unreachable);
  REQUIRE(errors.size() == 2u); // 49155 (its own share) and 9, not 49152
  for (const auto& e : errors) {
    const auto info = icmp6::parse_error(e.upper, e.h.source);
    REQUIRE(info.has_value());
    CHECK(load_be16(info->transport.data() + 2) != 49152);
  }
}

TEST_CASE("netstack-ipv6: udp6 sends: multicast with hop limit 1, too long refused, no source "
          "or route") {
  lab t;
  fixed_buffer_pool<2048, 4> pool;
  auto sock = t.h.net.udp6_bind(5353);
  REQUIRE(sock.has_value());
  const auto mdns = io::ipv6_address::from_groups(0xff02, 0, 0, 0, 0, 0, 0, 0xfb);
  // Before DAD passes there is no source address.
  auto early = send6(*sock, pool, {mdns, 5353}, 10);
  CHECK(!early.status.has_value());
  CHECK(early.status.error() == io::error::address_unavailable);
  early.buffer.reset();
  REQUIRE(t.link_local_up());
  auto r = send6(*sock, pool, {mdns, 5353}, 10);
  REQUIRE(r.status.has_value());
  r.buffer.reset();
  advance(t.n, milliseconds(1));
  auto out = udp_sent(t.peer);
  REQUIRE(out.size() == 1u);
  CHECK_EQ(out[0].h.hop_limit, 1);
  CHECK(out[0].dst_mac == mcast_mac(mdns));
  CHECK(out[0].h.source == t.ll());
  // Larger than the link MTU, from a socket that does not fragment.
  sock->set_dont_fragment(true);
  auto big = send6(*sock, pool, {peer_ll, 5353}, 1500 - 40 - 8 + 1);
  CHECK(!big.status.has_value());
  CHECK(big.status.error() == io::error::message_too_long);
  big.buffer.reset();
  sock->set_dont_fragment(false);
  // A global destination with no router: no route; none of it left a lease behind.
  auto lost = send6(*sock, pool, {remote, 53}, 10);
  CHECK(!lost.status.has_value());
  lost.buffer.reset();
  CHECK_EQ(pool.available(), 4u);
  // A stack without IPv6 has no udp6 sockets.
  net::testing::sim_network n4(1);
  auto& h4 = n4.add_host(3);
  auto none = h4.net.udp6_bind(5353);
  CHECK(!none.has_value());
  CHECK(none.error() == io::error::unsupported);
}

// --- TCP over IPv6 ---------------------------------------------------------------------------

namespace {
void print(const io::testing::report& r) {
  if (!r.ok())
    std::fprintf(stderr, "  contract case '%s' failed: %s (line %d)\n",
                 r.suite_case ? r.suite_case : "?", r.expr, r.line);
}

// Two IPv6 hosts whose link-local addresses are up; streams from host 1 to host 2's.
struct stream6_fixture {
  using stream_type = net::tcp6_stream;
  explicit stream6_fixture(std::uint64_t seed = 1, sim::link_config link = {}) : n(seed, link) {
    n.add_host(1);
    n.add_host(2);
    VTR_ASSERT(n.run_until(
        [&] {
          return !n.hosts[0]->net.ipv6_link_local().is_any() &&
                 !n.hosts[1]->net.ipv6_link_local().is_any();
        },
        seconds(10)));
  }
  fixed_buffer_pool<2048, 512> pool; // first: outlives leases the connections still hold
  network n;
  std::uint16_t port = 7000;

  static task<void> do_accept(net::tcp6_listener& l, net::tcp6_stream* out) {
    auto s = co_await l.accept();
    VTR_ASSERT(s.has_value());
    *out = std::move(*s);
  }
  static task<void> do_connect(net::stack& st, io::ipv6_endpoint to, net::tcp6_stream* out) {
    auto s = co_await st.tcp6_connect(to);
    if (!s)
      std::fprintf(stderr, "connect: %s\n", io::to_string(s.error()).data());
    VTR_ASSERT(s.has_value());
    *out = std::move(*s);
  }
  task<std::pair<net::tcp6_stream, net::tcp6_stream>> connect() {
    auto l = n.hosts[1]->net.tcp6_listen(++port);
    VTR_ASSERT(l.has_value());
    net::tcp6_stream a, b;
    co_await when_all(do_accept(*l, &b),
                      do_connect(n.hosts[0]->net, {n.hosts[1]->net.ipv6_link_local(), port}, &a));
    co_return std::pair{std::move(a), std::move(b)};
  }
  lease buffer() {
    auto l = pool.try_acquire();
    VTR_ASSERT(!l.empty());
    return l;
  }
  bool run(task<void> t) { return n.run(std::move(t)); }
};

// A segment with an established connection's ports but another source address belongs to
// no connection: the stack resets it, soliciting the forged address to send the reset.
task<void> forged_source(stream6_fixture& f, raw_peer& peer, net::tcp6_stream* ka,
                         net::tcp6_stream* kb) {
  auto [a, b] = co_await f.connect();
  const auto forged = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x55);
  const auto lb = f.n.hosts[1]->net.ipv6_link_local();
  tcp::segment s;
  s.source_port = a.local_endpoint().port();
  s.destination_port = f.port;
  s.sequence = {1};
  s.acknowledgment = {1};
  s.flags = tcp::flag::ack;
  std::vector<std::byte> seg(tcp::header_length(s));
  tcp::write(seg, s, {}, {}, true);
  store_be16(seg.data() + 16, 0);
  store_be16(seg.data() + 16, ip::checksum_fold(ip::checksum_add(
                                  v6::pseudo_header_sum(forged, lb, v6::next::tcp,
                                                        static_cast<std::uint32_t>(seg.size())),
                                  seg)));
  peer.send(ipv6_frame(f.n.hosts[1]->port.mac(), forged, lb, v6::next::tcp, seg, 64));
  *ka = std::move(a); // kept open while the test looks
  *kb = std::move(b);
}

task<void> endpoints6(stream6_fixture& f, bool* ok) {
  auto [a, b] = co_await f.connect();
  const auto la = f.n.hosts[0]->net.ipv6_link_local(), lb = f.n.hosts[1]->net.ipv6_link_local();
  *ok = a.peer_endpoint() == io::ipv6_endpoint(lb, f.port) && a.local_endpoint().address() == la &&
        b.local_endpoint() == io::ipv6_endpoint(lb, f.port) && b.peer_endpoint().address() == la &&
        b.peer_endpoint().port() == a.local_endpoint().port() && a.local_endpoint().port() != 0 &&
        // The IPv4 view of an IPv6 connection has no addresses.
        a.v4().peer_endpoint().address().is_any();
  a.close();
  b.close();
}

task<void> both(task<void> a, task<void> b) { co_await when_all(std::move(a), std::move(b)); }
task<void> accept_one(net::tcp6_listener& l, io::result<net::tcp6_stream>* out) {
  *out = co_await l.accept();
}
task<void> connect4(net::stack& st, io::ipv4_endpoint to, io::result<net::tcp_stream>* out) {
  *out = co_await st.tcp_connect(to);
}
task<void> connect6(net::stack& st, io::ipv6_endpoint to, io::result<net::tcp6_stream>* out) {
  *out = co_await st.tcp6_connect(to);
}
} // namespace

TEST_CASE("netstack-ipv6: TCP over IPv6 passes the stream contract") {
  stream6_fixture f(21);
  auto r = io::testing::run_stream_contract(f);
  print(r);
  CHECK(r.ok());
  // Every segment went over IPv6: no ARP, no IPv4 TCP.
  CHECK_EQ(f.n.hosts[0]->net.stats().arp_requests, 0u);
  CHECK(f.n.hosts[0]->net.stats().tcp_segments_out > 0u);
}

TEST_CASE("netstack-ipv6: TCP over IPv6 passes the stream contract over a lossy, reordering "
          "link") {
  for (std::uint64_t seed : {31u, 32u}) {
    sim::link_config link;
    link.loss = 0.03;
    link.duplicate = 0.02;
    link.jitter = microseconds(300);
    stream6_fixture f(seed, link);
    auto r = io::testing::run_stream_contract(f);
    print(r);
    CHECK(r.ok());
    CHECK(f.n.hosts[0]->net.stats().tcp_retransmissions +
              f.n.hosts[1]->net.stats().tcp_retransmissions >
          0u);
  }
}

TEST_CASE("netstack-ipv6: IPv6 streams report their endpoints") {
  stream6_fixture f(22);
  bool ok = false;
  REQUIRE(f.run(endpoints6(f, &ok)));
  CHECK(ok);
  // Connections are found by both addresses, not the local one and the ports alone.
  raw_peer peer(f.n.seg);
  f.n.ex.spawn(capture(peer));
  net::tcp6_stream a, b;
  REQUIRE(f.run(forged_source(f, peer, &a, &b)));
  advance(f.n, milliseconds(10));
  const auto forged = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x55);
  bool reset = false;
  for (auto& x : peer.icmp(icmp6::type::neighbor_solicitation))
    reset |= v6::read_address(x.upper.data() + 8) == forged;
  CHECK(reset);
  a.close();
  b.close();
  peer.stop.request_cancel();
  advance(f.n, milliseconds(1));
}

TEST_CASE("netstack-ipv6: an IPv4 client reaches a tcp6 listener and is seen mapped; "
          "tcp6_connect to a mapped address goes over IPv4") {
  stream6_fixture f(23);
  auto l = f.n.hosts[1]->net.tcp6_listen(80);
  REQUIRE(l.has_value());
  CHECK(l->local_endpoint() == io::ipv6_endpoint(io::ipv6_address{}, 80));
  CHECK(!f.n.hosts[1]->net.tcp_listen(80).has_value()); // the port is taken for both
  io::result<net::tcp6_stream> server = std::unexpected(io::error::closed);
  io::result<net::tcp_stream> client = std::unexpected(io::error::closed);
  REQUIRE(f.run(both(accept_one(*l, &server),
                     connect4(f.n.hosts[0]->net, {net::testing::addr(2), 80}, &client))));
  REQUIRE(server.has_value());
  REQUIRE(client.has_value());
  CHECK(server->peer_endpoint() == io::ipv6_endpoint(client->local_endpoint()));
  CHECK(server->peer_endpoint().is_v4());
  CHECK(server->local_endpoint() ==
        io::ipv6_endpoint(io::ipv4_endpoint{net::testing::addr(2), 80}));
  // And the other way: a v6 handle to a mapped address.
  io::result<net::tcp6_stream> server2 = std::unexpected(io::error::closed);
  io::result<net::tcp6_stream> client2 = std::unexpected(io::error::closed);
  const io::ipv6_endpoint mapped(io::ipv4_endpoint{net::testing::addr(2), 80});
  REQUIRE(f.run(both(accept_one(*l, &server2), connect6(f.n.hosts[0]->net, mapped, &client2))));
  REQUIRE(client2.has_value());
  CHECK(client2->peer_endpoint() == mapped);
  CHECK(client2->v4().peer_endpoint() == io::ipv4_endpoint{net::testing::addr(2), 80});
  server->close();
  client->close();
  server2->close();
  client2->close();
}

TEST_CASE("netstack-ipv6: tcp6_connect fails early without IPv6, a source or a valid "
          "destination; a closed port refuses") {
  {
    net::testing::sim_network n4(1);
    auto& h4 = n4.add_host(3);
    io::result<net::tcp6_stream> r = std::unexpected(io::error::closed);
    REQUIRE(n4.run(connect6(h4.net, {peer_ll, 80}, &r)));
    REQUIRE(!r.has_value());
    CHECK(r.error() == io::error::unsupported);
    CHECK(!h4.net.tcp6_listen(80).has_value());
  }
  lab t;
  io::result<net::tcp6_stream> r = std::unexpected(io::error::closed);
  // Before DAD passes there is no source address.
  REQUIRE(t.n.run(connect6(t.h.net, {peer_ll, 80}, &r)));
  CHECK(!r.has_value() && r.error() == io::error::address_unavailable);
  REQUIRE(t.link_local_up());
  REQUIRE(t.n.run(connect6(t.h.net, {io::ipv6_address::all_nodes(), 80}, &r)));
  CHECK(!r.has_value() && r.error() == io::error::invalid_argument);
  REQUIRE(t.n.run(connect6(t.h.net, {peer_ll, 0}, &r)));
  CHECK(!r.has_value() && r.error() == io::error::invalid_argument);
  // No route off the link.
  REQUIRE(t.n.run(connect6(t.h.net, {remote, 80}, &r)));
  CHECK(!r.has_value() && r.error() == io::error::network_unreachable);
}

TEST_CASE("netstack-ipv6: a segment for no connection is reset; a SYN-ACK from a refusing peer "
          "ends the connect") {
  lab t;
  REQUIRE(t.link_local_up());
  // A SYN to a closed port, from a peer the stack already knows (no resolution needed).
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::solicited_node(t.ll())), peer_ll,
                          io::ipv6_address::solicited_node(t.ll()), ns_msg(t.ll(), true)));
  advance(t.n, milliseconds(1));
  tcp::segment syn;
  syn.source_port = 4000;
  syn.destination_port = 81;
  syn.sequence = {1000};
  syn.flags = tcp::flag::syn;
  std::vector<std::byte> seg(tcp::header_length(syn));
  tcp::write(seg, syn, {}, {}, true);
  store_be16(seg.data() + 16, 0);
  store_be16(seg.data() + 16, ip::checksum_fold(ip::checksum_add(
                                  v6::pseudo_header_sum(peer_ll, t.ll(), v6::next::tcp,
                                                        static_cast<std::uint32_t>(seg.size())),
                                  seg)));
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::tcp, seg, 64));
  advance(t.n, milliseconds(1));
  std::vector<sent> rsts;
  for (auto& f : t.peer.captured)
    if (auto s = decode(f); s && s->protocol == v6::next::tcp)
      rsts.push_back(*s);
  REQUIRE(rsts.size() == 1u);
  CHECK(rsts[0].h.source == t.ll());
  CHECK(rsts[0].h.destination == peer_ll);
  CHECK_EQ(ip::checksum_fold(ip::checksum_add(
               v6::pseudo_header_sum(t.ll(), peer_ll, v6::next::tcp,
                                     static_cast<std::uint32_t>(rsts[0].upper.size())),
               rsts[0].upper)),
           0);
  auto r = tcp::parse(rsts[0].upper, {}, {}, false);
  REQUIRE(r.has_value());
  CHECK(r->has(tcp::flag::rst));
  CHECK(r->has(tcp::flag::ack));
  CHECK_EQ(r->acknowledgment.v, 1001u);
  CHECK_EQ(r->destination_port, 4000);
  // A bad checksum is not answered.
  seg[0] ^= std::byte{1};
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::tcp, seg, 64));
  advance(t.n, milliseconds(1));
  std::size_t n = 0;
  for (auto& f : t.peer.captured)
    if (auto s = decode(f); s && s->protocol == v6::next::tcp)
      ++n;
  CHECK_EQ(n, 1u);
  CHECK_EQ(t.h.net.stats().bad_tcp, 1u);
  // An IPv4 listener takes no IPv6 SYN, nor one on a slot a tcp6_listener had before.
  auto l6 = t.h.net.tcp6_listen(81);
  REQUIRE(l6.has_value());
  l6->close();
  auto l4 = t.h.net.tcp_listen(81);
  REQUIRE(l4.has_value());
  seg[0] ^= std::byte{1};
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::tcp, seg, 64));
  advance(t.n, milliseconds(1));
  std::size_t resets = 0;
  for (auto& f : t.peer.captured)
    if (auto s = decode(f); s && s->protocol == v6::next::tcp)
      ++resets;
  CHECK_EQ(resets, 2u);
  CHECK_EQ(t.h.net.connections_in_use(), 0u);
}

namespace {
constexpr net::stack_limits one_conn = [] {
  net::stack_limits l = v6_limits;
  l.connections = 1;
  return l;
}();
using small_network = net::testing::basic_sim_network<256, one_conn>;

task<void> serve_bytes(net::stack& st, std::uint16_t port, buffer_pool& pool, std::size_t total) {
  auto l = st.tcp6_listen(port);
  VTR_ASSERT(l.has_value());
  auto s = co_await l->accept();
  VTR_ASSERT(s.has_value());
  for (std::size_t sent = 0; sent < total;) {
    auto b = pool.try_acquire();
    const auto n = static_cast<std::uint32_t>(std::min<std::size_t>(1000, total - sent));
    std::memset(b.append(n).data(), 'z', n);
    auto c = co_await io::write_all(*s, std::move(b));
    if (!c.status)
      co_return;
    sent += n;
  }
  s->close();
}
task<void> read_all6(net::stack& st, io::ipv6_endpoint to, buffer_pool& pool, std::size_t* got) {
  auto s = co_await st.tcp6_connect(to);
  VTR_ASSERT(s.has_value());
  for (;;) {
    auto c = co_await s->read(pool.try_acquire());
    if (!c.status || *c.status == 0)
      break;
    *got += *c.status;
  }
  s->close();
}
task<void> ping4(net::stack& st, io::ipv4_endpoint to, bool* ok) {
  auto s = co_await st.tcp_connect(to);
  *ok = s.has_value();
}
task<void> accept4(net::stack& st, std::uint16_t port, bool* ok) {
  auto l = st.tcp_listen(port);
  VTR_ASSERT(l.has_value());
  auto s = co_await l->accept();
  *ok = s.has_value();
}
} // namespace

TEST_CASE("netstack-ipv6: segments fit a smaller link MTU with the IPv6 header; a slot goes "
          "from an IPv6 connection to an IPv4 one") {
  fixed_buffer_pool<2048, 64> pool;
  small_network n(24);
  auto& a = n.add_host(1);
  auto& b = n.add_host(2);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  REQUIRE(n.run_until(
      [&] { return !a.net.ipv6_link_local().is_any() && !b.net.ipv6_link_local().is_any(); },
      seconds(10)));
  // An advertisement (from no router), to the sender only, lowers its link MTU to the IPv6
  // minimum; the receiver still offers an MSS for 1500 bytes, so only the sender's own
  // header budget keeps its segments within 1280.
  peer.send(icmp6_frame(b.port.mac(), peer_ll, b.net.ipv6_link_local(), ra_msg({}, 0, 0, 1280)));
  advance(n, milliseconds(1));
  REQUIRE(b.net.ipv6_link_mtu() == 1280);
  REQUIRE(a.net.ipv6_link_mtu() == 1500);
  std::size_t got = 0;
  REQUIRE(n.run(both(serve_bytes(b.net, 90, pool, 20000),
                     read_all6(a.net, {b.net.ipv6_link_local(), 90}, pool, &got))));
  CHECK_EQ(got, 20000u);
  std::size_t largest = 0;
  for (auto& f : peer.captured)
    if (auto s = decode(f); s && s->protocol == v6::next::tcp)
      largest = std::max<std::size_t>(largest, v6::header_size + s->h.payload_length);
  CHECK(largest <= 1280u);
  CHECK(largest > 1200u);
  // Each host has one slot: the IPv4 connection takes the one the IPv6 one used.
  bool c4 = false, s4 = false;
  REQUIRE(n.run(both(accept4(b.net, 91, &s4), ping4(a.net, {net::testing::addr(2), 91}, &c4))));
  CHECK(c4);
  CHECK(s4);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

// --- ICMPv6 errors and path MTU ---------------------------------------------------------------

namespace {
// An ICMPv6 error quoting `packet` (from its IPv6 header), checksum left to icmp6_frame.
std::vector<std::byte> error_msg(std::uint8_t type, std::uint8_t code, std::uint32_t word,
                                 std::span<const std::byte> packet) {
  std::vector<std::byte> m(icmp6::header_size + icmp6::max_error_size);
  m.resize(icmp6::write_error(m, type, code, word, packet));
  return m;
}
// The IPv6 packets (from their header) the peer saw with upper protocol `proto`, from
// capture index `from` on.
std::vector<std::vector<std::byte>> packets(const raw_peer& p, std::uint8_t proto,
                                            std::size_t from = 0) {
  std::vector<std::vector<std::byte>> r;
  for (std::size_t i = from; i < p.captured.size(); ++i)
    if (auto s = decode(p.captured[i]); s && s->protocol == proto)
      r.emplace_back(p.captured[i].begin() + ethernet::header_size, p.captured[i].end());
  return r;
}
// The peer introduces itself (a neighbor solicitation with its link-layer address), so the
// host sends to it without resolving.
// A TCP segment from the peer's link-local address to the host's, checksummed.
std::vector<std::byte> tcp6_frame(lab& t, const tcp::segment& s) {
  std::vector<std::byte> seg(tcp::header_length(s));
  tcp::write(seg, s, {}, {}, true);
  store_be16(seg.data() + 16, 0);
  store_be16(seg.data() + 16, ip::checksum_fold(ip::checksum_add(
                                  v6::pseudo_header_sum(peer_ll, t.ll(), v6::next::tcp,
                                                        static_cast<std::uint32_t>(seg.size())),
                                  seg)));
  return ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::tcp, seg, 64);
}
task<void> accept_and_send(net::tcp6_listener& l, buffer_pool& pool, std::size_t n,
                           net::tcp6_stream* keep) {
  auto s = co_await l.accept();
  VTR_ASSERT(s.has_value());
  for (std::size_t sent = 0; sent < n; sent += 1500) {
    auto b = pool.try_acquire();
    std::memset(b.append(1500).data(), 'q', 1500);
    (void)co_await s->write(std::move(b));
  }
  *keep = std::move(*s);
}
// The peer connects from `port` to listener `l` (port 90) by hand, offering an MSS for 1500
// bytes, and never acknowledges data: what the host sends stays in flight. Returns the
// largest data segment the host sent on it (from its IPv6 header), empty if none.
std::vector<std::byte> open_unacked(lab& t, net::tcp6_listener& l, buffer_pool& pool,
                                    std::uint16_t port, net::tcp6_stream* keep) {
  t.n.ex.spawn(accept_and_send(l, pool, 6000, keep));
  const std::size_t mark = t.peer.captured.size();
  tcp::segment syn;
  syn.source_port = port;
  syn.destination_port = 90;
  syn.sequence = {1000};
  syn.flags = tcp::flag::syn;
  syn.window = 65535;
  syn.mss = 1440;
  t.peer.send(tcp6_frame(t, syn));
  advance(t.n, milliseconds(1));
  auto synack = packets(t.peer, v6::next::tcp, mark);
  if (synack.size() != 1u)
    return {};
  auto sa = tcp::parse(std::span(synack[0]).subspan(v6::header_size), {}, {}, false);
  if (!sa)
    return {};
  tcp::segment ack = syn;
  ack.sequence = {1001};
  ack.acknowledgment = sa->sequence + 1;
  ack.flags = tcp::flag::ack;
  ack.mss = 0;
  t.peer.send(tcp6_frame(t, ack));
  advance(t.n, milliseconds(1));
  std::vector<std::byte> seg;
  for (auto& p : packets(t.peer, v6::next::tcp, mark))
    if (p.size() > seg.size())
      seg = p;
  return seg;
}
task<void> connect6_flag(net::stack& st, io::ipv6_endpoint to, io::result<net::tcp6_stream>* out,
                         bool* done) {
  *out = co_await st.tcp6_connect(to);
  *done = true;
}
void introduce(lab& t) {
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::solicited_node(t.ll())), peer_ll,
                          io::ipv6_address::solicited_node(t.ll()), ns_msg(t.ll(), true)));
  advance(t.n, milliseconds(1));
}
} // namespace

TEST_CASE("netstack-ipv6: Packet Too Big lowers the path MTU for UDP, clamped at 1280, never "
          "raised, aged out after ten minutes; the socket hears of it") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  fixed_buffer_pool<2048, 8> pool;
  auto sock = t.h.net.udp6_bind(5000);
  REQUIRE(sock.has_value());
  REQUIRE(t.h.net.ipv6_path_mtu(peer_ll) == 1500);
  auto r = send6(*sock, pool, {peer_ll, 4000}, 1400);
  REQUIRE(r.status.has_value());
  r.buffer.reset();
  advance(t.n, milliseconds(1));
  auto out = packets(t.peer, v6::next::udp);
  REQUIRE(out.size() == 1u);
  // An error about a packet that is not ours is ignored.
  auto forged = out[0];
  forged[8 + 15] ^= std::byte{1}; // the quoted source
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(),
                          error_msg(icmp6::type::packet_too_big, 0, 1300, forged)));
  advance(t.n, milliseconds(1));
  CHECK(t.h.net.ipv6_path_mtu(peer_ll) == 1500);
  CHECK(!sock->take_error().has_value());
  CHECK_EQ(t.h.net.ipv6_stats()->errors_ignored, 1u);
  // Ours: lowered to 1300.
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(),
                          error_msg(icmp6::type::packet_too_big, 0, 1300, out[0])));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_path_mtu(peer_ll), 1300);
  CHECK_EQ(t.h.net.ipv6_path_mtu(remote), 1500); // only for that destination
  auto e = sock->take_error();
  REQUIRE(e.has_value());
  CHECK_EQ(e->type, icmp6::type::packet_too_big);
  CHECK(e->icmp6);
  CHECK(e->destination == io::ipv6_endpoint(peer_ll, 4000));
  CHECK(e->reporter == peer_ll);
  CHECK_EQ(e->mtu, 1300);
  CHECK(!sock->take_error().has_value()); // once
  // A datagram that no longer fits is refused when the socket does not fragment; one that
  // does goes whole.
  sock->set_dont_fragment(true);
  r = send6(*sock, pool, {peer_ll, 4000}, 1300 - 48 + 1);
  CHECK(!r.status.has_value());
  CHECK(r.status.error() == io::error::message_too_long);
  r.buffer.reset();
  r = send6(*sock, pool, {peer_ll, 4000}, 1300 - 48);
  CHECK(r.status.has_value());
  r.buffer.reset();
  sock->set_dont_fragment(false);
  // Never raised by a report, never below the IPv6 minimum.
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(),
                          error_msg(icmp6::type::packet_too_big, 0, 1400, out[0])));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_path_mtu(peer_ll), 1300);
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(),
                          error_msg(icmp6::type::packet_too_big, 0, 600, out[0])));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_path_mtu(peer_ll), 1280);
  CHECK_EQ(t.h.net.ipv6_stats()->path_mtu_clamped, 1u);
  CHECK_EQ(t.h.net.ipv6_stats()->packet_too_big, 3u);
  // The estimate ages out: the link MTU again, ten minutes after it was last lowered.
  advance(t.n, seconds(590));
  CHECK_EQ(t.h.net.ipv6_path_mtu(peer_ll), 1280);
  advance(t.n, seconds(11));
  CHECK_EQ(t.h.net.ipv6_path_mtu(peer_ll), 1500);
  CHECK_EQ(t.h.net.ipv6_stats()->path_mtu_expired, 1u);
  // Port unreachable reaches the socket too.
  (void)sock->take_error();
  t.peer.send(
      icmp6_frame(t.mac(), peer_ll, t.ll(),
                  error_msg(icmp6::type::dest_unreachable, icmp6::unreachable::port, 0, out[0])));
  advance(t.n, milliseconds(1));
  e = sock->take_error();
  REQUIRE(e.has_value());
  CHECK_EQ(e->type, icmp6::type::dest_unreachable);
  CHECK_EQ(e->code, icmp6::unreachable::port);
  CHECK_EQ(e->mtu, 0);
}

TEST_CASE("netstack-ipv6: a UDP datagram over the path MTU goes in fragments") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  fixed_buffer_pool<2048, 8> pool;
  auto sock = t.h.net.udp6_bind(5000);
  REQUIRE(sock.has_value());
  constexpr std::size_t n = 2000;
  auto l = pool.try_acquire();
  auto body = l.append(n);
  for (std::size_t i = 0; i < n; ++i)
    body[i] = std::byte(i * 7);
  auto r = sock->send_to(std::move(l), {peer_ll, 4000}).await_resume();
  REQUIRE(r.status.has_value());
  CHECK_EQ(*r.status, n);
  r.buffer.reset();
  advance(t.n, milliseconds(1));
  auto frags = packets(t.peer, v6::next::fragment);
  REQUIRE(frags.size() == 2u);
  // Reassemble by hand: one identification, offsets in 8-byte units, M set on the first.
  std::vector<std::byte> whole(udp::header_size + n);
  std::uint32_t id = 0;
  std::size_t covered = 0;
  for (std::size_t i = 0; i < frags.size(); ++i) {
    const auto& p = frags[i];
    CHECK(p.size() <= 1500u);
    CHECK_EQ(std::to_integer<int>(p[6]), int{v6::next::fragment});
    const auto* fh = p.data() + v6::header_size;
    CHECK_EQ(std::to_integer<int>(fh[0]), int{v6::next::udp});
    const std::uint16_t word = load_be16(fh + 2);
    const std::size_t off = static_cast<std::size_t>(word >> 3) * 8;
    const bool more = (word & 1) != 0;
    CHECK(more == (i == 0));
    if (i == 0)
      id = load_be32(fh + 4);
    else
      CHECK_EQ(load_be32(fh + 4), id);
    const auto data = std::span(p).subspan(v6::header_size + v6::fragment_header_size);
    if (more)
      CHECK_EQ(data.size() % 8, 0u);
    REQUIRE(off + data.size() <= whole.size());
    std::memcpy(whole.data() + off, data.data(), data.size());
    covered += data.size();
  }
  CHECK_EQ(covered, whole.size());
  CHECK_EQ(load_be16(whole.data() + 2), 4000);
  CHECK_EQ(load_be16(whole.data() + 4), whole.size());
  CHECK_EQ(ip::checksum_fold(
               ip::checksum_add(v6::pseudo_header_sum(t.ll(), peer_ll, v6::next::udp,
                                                      static_cast<std::uint32_t>(whole.size())),
                                whole)),
           0);
  CHECK(std::to_integer<int>(whole[udp::header_size + 1999]) == ((1999 * 7) & 0xff));
  // The next datagram has another identification.
  l = pool.try_acquire();
  std::memset(l.append(n).data(), 1, n);
  r = sock->send_to(std::move(l), {peer_ll, 4000}).await_resume();
  r.buffer.reset();
  advance(t.n, milliseconds(1));
  frags = packets(t.peer, v6::next::fragment);
  REQUIRE(frags.size() == 4u);
  CHECK(load_be32(frags[2].data() + v6::header_size + 4) != id);
  CHECK_EQ(t.h.net.ipv6_stats()->datagrams_fragmented, 2u);
  CHECK_EQ(t.h.net.ipv6_stats()->fragments_sent, 4u);
}

TEST_CASE("netstack-ipv6: a Packet Too Big quoting data in flight resizes a connection's "
          "segments; one quoting no data in flight is ignored") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  fixed_buffer_pool<2048, 16> pool;
  auto l = t.h.net.tcp6_listen(90);
  REQUIRE(l.has_value());
  net::tcp6_stream keep;
  auto seg = open_unacked(t, *l, pool, 4000, &keep);
  REQUIRE(seg.size() > 1400u);
  // A sequence number far outside the window: ignored.
  auto stale = seg;
  stale[v6::header_size + 4] ^= std::byte{0x80};
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(),
                          error_msg(icmp6::type::packet_too_big, 0, 1280, stale)));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_path_mtu(peer_ll), 1500);
  CHECK_EQ(t.h.net.ipv6_stats()->errors_ignored, 1u);
  const std::size_t mark = t.peer.captured.size();
  t.peer.send(
      icmp6_frame(t.mac(), peer_ll, t.ll(), error_msg(icmp6::type::packet_too_big, 0, 1280, seg)));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_path_mtu(peer_ll), 1280);
  // The data in flight is sent again at once, in segments that fit.
  auto again = packets(t.peer, v6::next::tcp, mark);
  REQUIRE(!again.empty());
  std::size_t largest = 0;
  for (auto& p : again)
    largest = std::max(largest, p.size());
  CHECK(largest <= 1280u);
  CHECK(largest > 1200u);
  // A new connection to that destination starts from the estimate (its peer offering an
  // MSS for 1500 bytes).
  net::tcp6_stream keep2;
  auto seg2 = open_unacked(t, *l, pool, 4001, &keep2);
  CHECK(!seg2.empty());
  CHECK(seg2.size() <= 1280u);
  CHECK(seg2.size() > 1200u);
  keep.close();
  keep2.close();
}

TEST_CASE("netstack-ipv6: a router advertisement's smaller link MTU resizes the connections") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  fixed_buffer_pool<2048, 16> pool;
  auto l = t.h.net.tcp6_listen(90);
  REQUIRE(l.has_value());
  net::tcp6_stream keep;
  auto seg = open_unacked(t, *l, pool, 4000, &keep);
  REQUIRE(seg.size() > 1400u);
  const std::size_t mark = t.peer.captured.size();
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), ra_msg({}, 0, 0, 1280)));
  advance(t.n, milliseconds(1));
  REQUIRE(t.h.net.ipv6_link_mtu() == 1280);
  auto again = packets(t.peer, v6::next::tcp, mark);
  REQUIRE(!again.empty());
  for (auto& p : again)
    CHECK(p.size() <= 1280u);
  keep.close();
}

TEST_CASE("netstack-ipv6: port unreachable ends a connect; time exceeded does not") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  io::result<net::tcp6_stream> r = std::unexpected(io::error::closed);
  bool done = false;
  t.n.ex.spawn(connect6_flag(t.h.net, {peer_ll, 80}, &r, &done));
  advance(t.n, milliseconds(1));
  auto syns = packets(t.peer, v6::next::tcp);
  REQUIRE(syns.size() == 1u);
  t.peer.send(
      icmp6_frame(t.mac(), peer_ll, t.ll(),
                  error_msg(icmp6::type::time_exceeded, icmp6::hop_limit_exceeded, 0, syns[0])));
  advance(t.n, milliseconds(10));
  CHECK(!done); // soft: the connect goes on
  t.peer.send(
      icmp6_frame(t.mac(), peer_ll, t.ll(),
                  error_msg(icmp6::type::dest_unreachable, icmp6::unreachable::port, 0, syns[0])));
  advance(t.n, milliseconds(10));
  REQUIRE(done);
  REQUIRE(!r.has_value());
  CHECK(r.error() == io::error::connection_refused);
}

// --- reassembly -------------------------------------------------------------------------------

namespace {
// A fragment from the peer to the host: bytes [offset, offset + data) of a fragmentable part
// whose first header is `next`.
std::vector<std::byte> frag_frame(lab& t, std::uint8_t next, std::size_t offset, bool more,
                                  std::uint32_t id, std::span<const std::byte> data,
                                  const io::ipv6_address& dst = {}) {
  std::vector<std::byte> p(v6::fragment_header_size + data.size());
  v6::write_fragment_header(p, next, static_cast<std::uint16_t>(offset / 8), more, id);
  std::memcpy(p.data() + v6::fragment_header_size, data.data(), data.size());
  return ipv6_frame(t.mac(), peer_ll, dst.is_any() ? t.ll() : dst, v6::next::fragment, p, 64);
}
// An echo request with `n` bytes of data, checksummed, from the peer to the host.
std::vector<std::byte> echo_request(lab& t, std::size_t n) {
  auto m = echo_msg(7, 1, n);
  for (std::size_t i = icmp6::header_size; i < m.size(); ++i)
    m[i] = std::byte(i);
  icmp6::seal(peer_ll, t.ll(), m);
  return m;
}
} // namespace

TEST_CASE("netstack-ipv6: fragments in any order, duplicated, are reassembled; a reply too big "
          "for the path goes in fragments") {
  fixed_buffer_pool<2048, 8> rpool;
  lab t;
  t.h.net.enable_reassembly(rpool);
  REQUIRE(t.link_local_up());
  introduce(t);
  const auto msg = echo_request(t, 1800);
  // Three fragments of 600 bytes: the last, the first, the last again, then the middle. The
  // packet's next header is the first fragment's: the others say UDP, which RFC 8200 4.5
  // ignores.
  const auto m = std::span(msg);
  t.peer.send(frag_frame(t, v6::next::udp, 1200, false, 0x1234, m.subspan(1200)));
  t.peer.send(frag_frame(t, v6::next::icmp6, 0, true, 0x1234, m.first(600)));
  t.peer.send(frag_frame(t, v6::next::udp, 1200, false, 0x1234, m.subspan(1200)));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_stats()->echo_replies, 0u);
  t.peer.send(frag_frame(t, v6::next::udp, 600, true, 0x1234, m.subspan(600, 600)));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_stats()->reassembled, 1u);
  CHECK_EQ(t.h.net.ipv6_stats()->fragments_received, 4u);
  REQUIRE(t.h.net.ipv6_stats()->echo_replies == 1u);
  // The reply (1808 bytes of ICMPv6) does not fit 1500: two fragments, all the data.
  auto frags = packets(t.peer, v6::next::fragment);
  REQUIRE(frags.size() == 2u);
  std::vector<std::byte> reply(msg.size());
  std::size_t covered = 0;
  for (auto& p : frags) {
    CHECK(p.size() <= 1500u);
    const auto* fh = p.data() + v6::header_size;
    CHECK_EQ(std::to_integer<int>(fh[0]), int{v6::next::icmp6});
    const std::size_t off = static_cast<std::size_t>(load_be16(fh + 2) >> 3) * 8;
    const auto d = std::span(p).subspan(v6::header_size + v6::fragment_header_size);
    REQUIRE(off + d.size() <= reply.size());
    std::memcpy(reply.data() + off, d.data(), d.size());
    covered += d.size();
  }
  CHECK_EQ(covered, reply.size());
  CHECK_EQ(std::to_integer<int>(reply[0]), int{icmp6::type::echo_reply});
  CHECK_EQ(icmp6::verify(t.ll(), peer_ll, reply), 0);
  CHECK(std::equal(reply.begin() + 4, reply.end(), msg.begin() + 4));
  // The slot is free again: nothing left to time out.
  advance(t.n, seconds(61));
  CHECK_EQ(t.h.net.ipv6_stats()->reassembly_timeouts, 0u);
}

TEST_CASE("netstack-ipv6: a UDP datagram in fragments reaches a socket") {
  fixed_buffer_pool<2048, 8> pool;
  network n(26);
  auto& a = n.add_host(1);
  auto& b = n.add_host(2); // reassembles into the pool its constructor took (RFC 8200 5)
  REQUIRE(n.run_until(
      [&] { return !a.net.ipv6_link_local().is_any() && !b.net.ipv6_link_local().is_any(); },
      seconds(10)));
  auto sa = a.net.udp6_bind(1000);
  auto sb = b.net.udp6_bind(2000);
  REQUIRE(sa.has_value());
  REQUIRE(sb.has_value());
  received6 got;
  n.ex.spawn(receive6(*sb, pool, &got));
  auto l = pool.try_acquire();
  auto body = l.append(1900);
  for (std::size_t i = 0; i < body.size(); ++i)
    body[i] = std::byte(i * 3);
  REQUIRE(sa->send_to(std::move(l), {b.net.ipv6_link_local(), 2000}).await_resume().status);
  REQUIRE(n.run_until([&] { return got.done; }, seconds(2)));
  REQUIRE(got.c.status.has_value());
  CHECK_EQ(got.c.status->size, 1900u);
  CHECK(got.c.status->source == io::ipv6_endpoint(a.net.ipv6_link_local(), 1000));
  CHECK(got.c.status->destination == b.net.ipv6_link_local());
  CHECK(std::to_integer<int>(got.c.buffer.bytes()[1899]) == ((1899 * 3) & 0xff));
  got.c.buffer.reset();
  CHECK_EQ(b.net.ipv6_stats()->reassembled, 1u);
}

TEST_CASE("netstack-ipv6: overlapping fragments discard the packet; malformed fragments draw "
          "parameter problems") {
  fixed_buffer_pool<2048, 8> rpool;
  lab t;
  t.h.net.enable_reassembly(rpool);
  REQUIRE(t.link_local_up());
  introduce(t);
  const auto msg = echo_request(t, 1200);
  const auto m = std::span(msg);
  // RFC 5722: [0, 608) then [600, 1208) overlap with other bytes: the packet is gone, and
  // its fragments still to come are dropped as they arrive (4), not started anew.
  auto shifted = std::vector<std::byte>(m.begin() + 600, m.end());
  shifted[0] ^= std::byte{0xff};
  t.peer.send(frag_frame(t, v6::next::icmp6, 0, true, 1, m.first(608)));
  t.peer.send(frag_frame(t, v6::next::icmp6, 600, false, 1, shifted));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_stats()->reassembly_overlaps, 1u);
  CHECK_EQ(t.h.net.ipv6_stats()->echo_replies, 0u);
  const auto dropped = t.h.net.ipv6_stats()->fragments_dropped;
  t.peer.send(frag_frame(t, v6::next::icmp6, 0, true, 1, m.first(608)));
  t.peer.send(frag_frame(t, v6::next::icmp6, 608, false, 1, m.subspan(608)));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_stats()->reassembled, 0u);
  CHECK_EQ(t.h.net.ipv6_stats()->fragments_dropped, dropped + 2);
  // The record ends with the packet's 60 s, quietly (no time exceeded, no timeout counted);
  // the identification is then free.
  advance(t.n, seconds(61));
  CHECK_EQ(t.peer.count(icmp6::type::time_exceeded), 0u);
  CHECK_EQ(t.h.net.ipv6_stats()->reassembly_timeouts, 0u);
  introduce(t);
  t.peer.send(frag_frame(t, v6::next::icmp6, 0, true, 1, m.first(608)));
  t.peer.send(frag_frame(t, v6::next::icmp6, 608, false, 1, m.subspan(608)));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_stats()->reassembled, 1u);
  // M set and a length that is not a multiple of 8: pointer to the payload length.
  t.peer.send(frag_frame(t, v6::next::icmp6, 0, true, 2, m.first(601)));
  // Past 65535 bytes: pointer to the fragment offset.
  t.peer.send(frag_frame(t, v6::next::icmp6, 65000, false, 3, m.first(600)));
  // A first fragment without the whole UDP header: incomplete chain (RFC 7112).
  t.peer.send(frag_frame(t, v6::next::udp, 0, true, 4, m.first(0)));
  advance(t.n, milliseconds(1));
  auto pp = t.peer.icmp(icmp6::type::parameter_problem);
  REQUIRE(pp.size() == 3u);
  CHECK_EQ(std::to_integer<int>(pp[0].upper[1]), int{v6::param::header_field});
  CHECK_EQ(load_be32(pp[0].upper.data() + 4), 4u);
  CHECK_EQ(std::to_integer<int>(pp[1].upper[1]), int{v6::param::header_field});
  CHECK_EQ(load_be32(pp[1].upper.data() + 4), 42u);
  CHECK_EQ(std::to_integer<int>(pp[2].upper[1]), int{v6::param::incomplete_chain});
  // A first fragment with the whole UDP header draws nothing.
  std::vector<std::byte> eight(8, std::byte{0});
  t.peer.send(frag_frame(t, v6::next::udp, 0, true, 5, eight));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.peer.count(icmp6::type::parameter_problem), 3u);
  // Neighbor discovery in fragments is ignored (RFC 6980).
  auto ns = ns_msg(t.ll(), true);
  icmp6::seal(peer_ll, t.ll(), ns);
  const auto na_before = t.peer.count(icmp6::type::neighbor_advertisement);
  t.peer.send(frag_frame(t, v6::next::icmp6, 0, true, 6, std::span(ns).first(16)));
  t.peer.send(frag_frame(t, v6::next::icmp6, 16, false, 6, std::span(ns).subspan(16)));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_stats()->reassembled, 2u);
  CHECK_EQ(t.peer.count(icmp6::type::neighbor_advertisement), na_before);
}

TEST_CASE("netstack-ipv6: an incomplete packet times out after 60 s with time exceeded if its "
          "first fragment came; a third packet evicts the oldest; an empty pool, no reassembly") {
  fixed_buffer_pool<2048, 8> rpool;
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  const auto msg = echo_request(t, 1200);
  const auto m = std::span(msg);
  {
    // With the reassembly pool empty, fragments are dropped.
    std::vector<vtr::lease> held;
    for (auto l = t.h.reasm.try_acquire(); !l.empty(); l = t.h.reasm.try_acquire())
      held.push_back(std::move(l));
    t.peer.send(frag_frame(t, v6::next::icmp6, 0, true, 9, m.first(600)));
    advance(t.n, milliseconds(1));
    CHECK_EQ(t.h.net.ipv6_stats()->fragments_dropped, 1u);
  }
  t.h.net.enable_reassembly(rpool);
  t.peer.send(frag_frame(t, v6::next::icmp6, 0, true, 10, m.first(600)));
  t.peer.send(frag_frame(t, v6::next::icmp6, 600, false, 11, m.subspan(600)));
  advance(t.n, seconds(59));
  CHECK_EQ(t.peer.count(icmp6::type::time_exceeded), 0u);
  introduce(t); // the neighbor entry has aged since: no resolution for the error
  advance(t.n, seconds(2));
  CHECK_EQ(t.h.net.ipv6_stats()->reassembly_timeouts, 2u);
  auto te = t.peer.icmp(icmp6::type::time_exceeded);
  REQUIRE(te.size() == 1u); // only for the packet whose first fragment came
  CHECK_EQ(std::to_integer<int>(te[0].upper[1]), int{icmp6::reassembly_time_exceeded});
  const auto q = std::span(te[0].upper).subspan(icmp6::header_size);
  CHECK_EQ(std::to_integer<int>(q[6]), int{v6::next::fragment});
  CHECK_EQ(load_be32(q.data() + v6::header_size + 4), 10u);
  CHECK(std::equal(m.begin(), m.begin() + 64, q.begin() + 48));
  // Two slots (the default): a third packet evicts the one that started first.
  t.peer.send(frag_frame(t, v6::next::icmp6, 0, true, 20, m.first(600)));
  advance(t.n, milliseconds(1));
  t.peer.send(frag_frame(t, v6::next::icmp6, 0, true, 21, m.first(600)));
  t.peer.send(frag_frame(t, v6::next::icmp6, 0, true, 22, m.first(600)));
  t.peer.send(frag_frame(t, v6::next::icmp6, 600, false, 20, m.subspan(600)));
  t.peer.send(frag_frame(t, v6::next::icmp6, 600, false, 21, m.subspan(600)));
  advance(t.n, milliseconds(1));
  // 22 evicted 20; 20's last fragment then started a packet anew, evicting 22; 21 completed.
  CHECK_EQ(t.h.net.ipv6_stats()->reassembly_evictions, 2u);
  CHECK_EQ(t.h.net.ipv6_stats()->echo_replies, 1u);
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

// --- errors the host sends, and what it does with those it receives (RFC 8200 4, RFC 4443) ----

namespace {
// An 8-byte destination options header before `next`, holding one option of `type` with
// four bytes of data (its type at offset 2 of the header).
std::vector<std::byte> dest_options(std::uint8_t next, std::uint8_t type) {
  return {std::byte{next}, std::byte{0}, std::byte{type}, std::byte{4},
          std::byte{0},    std::byte{0}, std::byte{0},    std::byte{0}};
}
std::vector<std::byte> cat(std::vector<std::byte> a, std::span<const std::byte> b) {
  a.insert(a.end(), b.begin(), b.end());
  return a;
}
// The parameter problems the peer saw from index `from` on: (code, pointer, source).
struct problem {
  int code;
  std::uint32_t pointer;
  io::ipv6_address source;
};
std::vector<problem> problems(const raw_peer& p, std::size_t from = 0) {
  std::vector<problem> r;
  for (std::size_t i = from; i < p.captured.size(); ++i)
    if (auto s = decode(p.captured[i]);
        s && s->icmp_type() == icmp6::type::parameter_problem && s->upper.size() >= 8)
      r.push_back({std::to_integer<int>(s->upper[1]), load_be32(s->upper.data() + 4), s->h.source});
  return r;
}
std::size_t icmp_sent(const raw_peer& p, std::size_t from) {
  std::size_t n = 0;
  for (std::size_t i = from; i < p.captured.size(); ++i)
    if (auto s = decode(p.captured[i]); s && s->protocol == v6::next::icmp6)
      ++n;
  return n;
}
} // namespace

TEST_CASE("netstack-ipv6: an unrecognized option of action 10 draws parameter problem code 2 "
          "even to a group; action 11 to a group, or action 01, draws none (RFC 8200 4.2)") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  const auto all = io::ipv6_address::all_nodes();
  t.peer.send(ipv6_frame(mcast_mac(all), peer_ll, all, v6::next::destination,
                         dest_options(v6::next::none, 0x80)));
  advance(t.n, milliseconds(10));
  auto ps = problems(t.peer);
  REQUIRE(ps.size() == 1u);
  CHECK_EQ(ps[0].code, 2);
  CHECK_EQ(ps[0].pointer, 42u);  // the option's type byte
  CHECK(ps[0].source == t.ll()); // from a unicast address of ours (RFC 4443 2.2)
  t.peer.send(ipv6_frame(mcast_mac(all), peer_ll, all, v6::next::destination,
                         dest_options(v6::next::none, 0xc0)));
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::destination,
                         dest_options(v6::next::none, 0x40)));
  advance(t.n, milliseconds(10));
  CHECK_EQ(problems(t.peer).size(), 1u);
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::destination,
                         dest_options(v6::next::none, 0xc0)));
  advance(t.n, milliseconds(10));
  CHECK_EQ(problems(t.peer).size(), 2u); // action 11 to a unicast address is reported
}

TEST_CASE("netstack-ipv6: a refused header chain is dropped with the parameter problem the "
          "walk names, rate limited (RFC 8200 4, 4.4, RFC 4443 2.4 (f))") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  // A routing header with segments left: code 0 at its Routing Type field.
  const std::vector<std::byte> routing{std::byte{v6::next::none},
                                       std::byte{0},
                                       std::byte{4},
                                       std::byte{1},
                                       std::byte{0},
                                       std::byte{0},
                                       std::byte{0},
                                       std::byte{0}};
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::routing, routing));
  // An unrecognized next header: code 1 at the Next Header field naming it.
  const std::byte junk[8]{};
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), 253, junk));
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::destination, dest_options(253, 0x01)));
  advance(t.n, milliseconds(10));
  auto ps = problems(t.peer);
  REQUIRE(ps.size() == 3u);
  CHECK_EQ(ps[0].code, 0);
  CHECK_EQ(ps[0].pointer, 42u);
  CHECK_EQ(ps[1].code, 1);
  CHECK_EQ(ps[1].pointer, 6u);
  CHECK_EQ(ps[2].code, 1);
  CHECK_EQ(ps[2].pointer, 40u);
  // Twenty more at once: the burst (10) less the three is all that goes.
  for (int i = 0; i < 20; ++i)
    t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), 253, junk));
  advance(t.n, milliseconds(10));
  CHECK_EQ(problems(t.peer).size(), 10u);
  CHECK(t.h.net.ipv6_stats()->errors_rate_limited >= 13u);
}

TEST_CASE("netstack-ipv6: No Next Header ends the packet: what follows is ignored (RFC 8200 4.7)") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  const std::size_t mark = t.peer.captured.size();
  const std::byte junk[16]{std::byte{0xff}, std::byte{0xff}};
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::none, junk));
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::destination,
                         cat(dest_options(v6::next::none, 0x01), junk)));
  advance(t.n, milliseconds(10));
  CHECK_EQ(icmp_sent(t.peer, mark), 0u);
  CHECK_EQ(t.h.net.ipv6_stats()->unknown_next_header, 0u);
}

TEST_CASE("netstack-ipv6: an upper layer the stack does not take (ESP, AH; TCP without "
          "connection slots) draws parameter problem code 1 (RFC 8200 4)") {
  {
    lab t;
    REQUIRE(t.link_local_up());
    introduce(t);
    const std::byte esp[16]{};
    t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::esp, esp));
    t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::destination,
                           cat(dest_options(v6::next::ah, 0x01), esp)));
    advance(t.n, milliseconds(10));
    auto ps = problems(t.peer);
    REQUIRE(ps.size() == 2u);
    CHECK_EQ(ps[0].code, 1);
    CHECK_EQ(ps[0].pointer, 6u);
    CHECK_EQ(ps[1].code, 1);
    CHECK_EQ(ps[1].pointer, 40u);
    CHECK_EQ(t.h.net.ipv6_stats()->unknown_next_header, 2u);
  }
  {
    constexpr net::stack_limits no_tcp = [] {
      net::stack_limits l = v6_limits;
      l.connections = 0;
      return l;
    }();
    net::testing::basic_sim_network<256, no_tcp> n;
    auto& h = n.add_host(2);
    raw_peer peer(n.seg);
    n.ex.spawn(capture(peer));
    REQUIRE(n.run_until([&] { return !h.net.ipv6_link_local().is_any(); }, seconds(5)));
    const auto ll = h.net.ipv6_link_local();
    const auto group = io::ipv6_address::solicited_node(ll);
    peer.send(icmp6_frame(mcast_mac(group), peer_ll, group, ns_msg(ll, true)));
    advance(n, milliseconds(1));
    const std::byte segment[20]{};
    peer.send(ipv6_frame(h.port.mac(), peer_ll, ll, v6::next::tcp, segment));
    advance(n, milliseconds(10));
    auto ps = problems(peer);
    REQUIRE(ps.size() == 1u);
    CHECK_EQ(ps[0].code, 1);
    CHECK_EQ(ps[0].pointer, 6u);
    peer.stop.request_cancel();
    advance(n, milliseconds(1));
  }
}

TEST_CASE("netstack-ipv6: an error of unknown type reaches the socket it is about; an "
          "unknown informational message and a router solicitation are discarded "
          "(RFC 4443 2.4 (a), (b), RFC 4861 6.2.6)") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  fixed_buffer_pool<2048, 8> pool;
  auto sock = t.h.net.udp6_bind(5000);
  REQUIRE(sock.has_value());
  auto r = send6(*sock, pool, {peer_ll, 4000}, 100);
  REQUIRE(r.status.has_value());
  r.buffer.reset();
  advance(t.n, milliseconds(1));
  auto out = packets(t.peer, v6::next::udp);
  REQUIRE(out.size() == 1u);
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), error_msg(5, 7, 0, out[0])));
  advance(t.n, milliseconds(1));
  auto e = sock->take_error();
  REQUIRE(e.has_value());
  CHECK_EQ(e->type, 5);
  CHECK_EQ(e->code, 7);
  // Informational: type 200, and a router solicitation (a host is no router).
  const std::size_t mark = t.peer.captured.size();
  const auto before = *t.h.net.ipv6_stats();
  std::vector<std::byte> info(8);
  info[0] = std::byte{200};
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), info));
  std::vector<std::byte> rs(8);
  rs[0] = std::byte{icmp6::type::router_solicitation};
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_routers()), peer_ll,
                          io::ipv6_address::all_routers(), rs));
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), rs));
  advance(t.n, milliseconds(10));
  CHECK_EQ(icmp_sent(t.peer, mark), 0u);
  const auto after = *t.h.net.ipv6_stats();
  CHECK_EQ(after.errors_received, before.errors_received);
  CHECK_EQ(after.bad_icmp, before.bad_icmp);
  CHECK_EQ(after.errors_sent, before.errors_sent);
  // A host sends no router advertisement or redirect, whatever it heard (RFC 4861 6.2.6, 8.2).
  CHECK_EQ(t.peer.count(icmp6::type::router_advertisement), 0u);
  CHECK_EQ(t.peer.count(icmp6::type::redirect), 0u);
}

TEST_CASE("netstack-ipv6: no error answers an ICMPv6 error or redirect, behind extension "
          "headers or in a first fragment; an echo request there draws one (RFC 4443 2.4 "
          "(e.1), (e.2))") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  std::vector<std::byte> unreachable(48);
  unreachable[0] = std::byte{icmp6::type::dest_unreachable};
  std::vector<std::byte> redirect(40);
  redirect[0] = std::byte{icmp6::type::redirect};
  std::vector<std::byte> echo = echo_msg(1, 1, 40);
  // Behind a destination options header with an option of action 10.
  for (const auto* m : {&unreachable, &redirect})
    t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::destination,
                           cat(dest_options(v6::next::icmp6, 0x80), *m)));
  advance(t.n, milliseconds(10));
  CHECK(problems(t.peer).empty());
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::destination,
                         cat(dest_options(v6::next::icmp6, 0x80), echo)));
  advance(t.n, milliseconds(10));
  CHECK_EQ(problems(t.peer).size(), 1u);
  // A first fragment not a multiple of 8 bytes long (payload length refused, RFC 8200 4.5).
  unreachable.resize(44);
  t.peer.send(frag_frame(t, v6::next::icmp6, 0, true, 1, unreachable));
  advance(t.n, milliseconds(10));
  CHECK_EQ(problems(t.peer).size(), 1u);
  echo.resize(44);
  t.peer.send(frag_frame(t, v6::next::icmp6, 0, true, 2, echo));
  advance(t.n, milliseconds(10));
  auto ps = problems(t.peer);
  REQUIRE(ps.size() == 2u);
  CHECK_EQ(ps[1].pointer, 4u);
}

TEST_CASE("netstack-ipv6: no error answers a packet from the unspecified address or a "
          "multicast source (RFC 4443 2.4 (e.6))") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  const std::byte junk[8]{};
  t.peer.send(ipv6_frame(t.mac(), io::ipv6_address::any(), t.ll(), 253, junk));
  t.peer.send(ipv6_frame(t.mac(), io::ipv6_address::all_nodes(), t.ll(), 253, junk));
  advance(t.n, milliseconds(10));
  CHECK(problems(t.peer).empty());
  CHECK_EQ(t.h.net.ipv6_stats()->errors_sent, 0u); // not even attempted
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), 253, junk));
  advance(t.n, milliseconds(10));
  CHECK_EQ(problems(t.peer).size(), 1u); // the control: a unicast source is answered
}

TEST_CASE("netstack-ipv6: the error rate and burst are configurable; a burst of 0 sends no "
          "errors at all, Destination Unreachable included (RFC 4443 2.4 (f), 3.1)") {
  {
    lab t(1, [](net::stack_config& c) {
      c.icmp_errors_per_second = 1;
      c.icmp_error_burst = 2;
    });
    REQUIRE(t.link_local_up());
    introduce(t);
    const std::byte junk[8]{};
    for (int i = 0; i < 5; ++i)
      t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), 253, junk));
    advance(t.n, milliseconds(10));
    CHECK_EQ(problems(t.peer).size(), 2u);
    advance(t.n, milliseconds(1100)); // one token back
    for (int i = 0; i < 3; ++i)
      t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), 253, junk));
    advance(t.n, milliseconds(10));
    CHECK_EQ(problems(t.peer).size(), 3u);
  }
  {
    lab t(1, [](net::stack_config& c) { c.icmp_error_burst = 0; });
    REQUIRE(t.link_local_up());
    introduce(t);
    const std::size_t mark = t.peer.captured.size();
    std::vector<std::byte> udp(8);
    store_be16(udp.data() + 2, 4444); // no socket: port unreachable, were errors on
    store_be16(udp.data() + 4, 8);
    t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::udp, udp));
    const std::byte junk[8]{};
    t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), 253, junk));
    advance(t.n, seconds(2));
    CHECK_EQ(t.peer.count(icmp6::type::dest_unreachable), 0u);
    CHECK(problems(t.peer, mark).empty());
    CHECK(t.h.net.ipv6_stats()->errors_rate_limited >= 1u);
  }
}

TEST_CASE("netstack-ipv6: a parameter problem about a segment is a hard error for TCP when "
          "it names an unrecognized next header, a soft one otherwise (RFC 4443 3.4)") {
  for (const std::uint8_t code : {std::uint8_t{0}, std::uint8_t{1}}) {
    lab t;
    REQUIRE(t.link_local_up());
    introduce(t);
    io::result<net::tcp6_stream> r = std::unexpected(io::error::closed);
    bool done = false;
    t.n.ex.spawn(connect6_flag(t.h.net, {peer_ll, 80}, &r, &done));
    advance(t.n, milliseconds(1));
    auto syns = packets(t.peer, v6::next::tcp);
    REQUIRE(syns.size() == 1u);
    t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(),
                            error_msg(icmp6::type::parameter_problem, code, 6, syns[0])));
    advance(t.n, milliseconds(10));
    if (code == 0) {
      CHECK(!done); // soft: the connect goes on; port unreachable then ends it
      t.peer.send(icmp6_frame(
          t.mac(), peer_ll, t.ll(),
          error_msg(icmp6::type::dest_unreachable, icmp6::unreachable::port, 0, syns[0])));
      advance(t.n, milliseconds(10));
      CHECK(done);
    } else {
      REQUIRE(done);
      REQUIRE(!r.has_value());
      CHECK(r.error() == io::error::connection_refused);
    }
  }
}

TEST_CASE("netstack-ipv6: an echo request to a group is answered from a unicast address of "
          "ours; one from the unspecified address is not answered (RFC 4443 4.2)") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  const auto all = io::ipv6_address::all_nodes();
  t.peer.send(icmp6_frame(mcast_mac(all), peer_ll, all, echo_msg(3, 1)));
  advance(t.n, milliseconds(10));
  auto replies = t.peer.icmp(icmp6::type::echo_reply);
  REQUIRE(replies.size() == 1u);
  CHECK(replies[0].h.source == t.ll());
  CHECK(replies[0].h.destination == peer_ll);
  t.peer.send(icmp6_frame(t.mac(), io::ipv6_address::any(), t.ll(), echo_msg(3, 2)));
  t.peer.send(icmp6_frame(mcast_mac(all), io::ipv6_address::any(), all, echo_msg(3, 3)));
  advance(t.n, milliseconds(10));
  CHECK_EQ(t.peer.count(icmp6::type::echo_reply), 1u);
  CHECK_EQ(t.h.net.ipv6_stats()->echo_replies, 1u); // not even attempted
}

namespace {
// A packet as the host would have sent it, from its link-local address to `dst`: an echo
// reply, or a UDP datagram from `sport`. What an error from the path quotes.
std::vector<std::byte> ours(lab& t, const io::ipv6_address& dst, std::uint8_t proto,
                            std::uint16_t sport = 6000) {
  std::vector<std::byte> p(v6::header_size + 8);
  v6::header h;
  h.payload_length = 8;
  h.next_header = proto;
  h.source = t.ll();
  h.destination = dst;
  v6::write(p, h);
  if (proto == v6::next::icmp6)
    p[v6::header_size] = std::byte{icmp6::type::echo_reply};
  else
    store_be16(p.data() + v6::header_size, sport);
  return p;
}
} // namespace

TEST_CASE("netstack-ipv6: Packet Too Big about an echo reply, or a datagram from a closed "
          "port, lowers the estimate too (RFC 8201 4)") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), echo_msg(3, 1, 1200)));
  advance(t.n, milliseconds(1));
  auto replies = packets(t.peer, v6::next::icmp6);
  REQUIRE(!replies.empty());
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(),
                          error_msg(icmp6::type::packet_too_big, 0, 1300, replies.back())));
  t.peer.send(
      icmp6_frame(t.mac(), peer_ll, t.ll(),
                  error_msg(icmp6::type::packet_too_big, 0, 1400, ours(t, remote, v6::next::udp))));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_path_mtu(peer_ll), 1300);
  CHECK_EQ(t.h.net.ipv6_path_mtu(remote), 1400);
  CHECK_EQ(t.h.net.ipv6_stats()->errors_ignored, 0u);
  // Other errors about them change nothing.
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(),
                          error_msg(icmp6::type::dest_unreachable, 0, 0, replies.back())));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_stats()->errors_ignored, 1u);
}

TEST_CASE("netstack-ipv6: the destination table holds eight estimates; a ninth evicts the "
          "oldest, whose destination goes back to the link MTU (RFC 8201 5.2)") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  std::vector<io::ipv6_address> dsts;
  for (std::uint16_t i = 1; i <= 9; ++i)
    dsts.push_back(io::ipv6_address::from_groups(0x2001, 0xdb8, 7, 0, 0, 0, 0, i));
  for (std::size_t i = 0; i < 8; ++i) {
    t.peer.send(icmp6_frame(
        t.mac(), peer_ll, t.ll(),
        error_msg(icmp6::type::packet_too_big, 0, 1300, ours(t, dsts[i], v6::next::icmp6))));
    advance(t.n, milliseconds(10)); // each lowered later than the one before
  }
  for (std::size_t i = 0; i < 8; ++i)
    CHECK_EQ(t.h.net.ipv6_path_mtu(dsts[i]), 1300);
  t.peer.send(icmp6_frame(
      t.mac(), peer_ll, t.ll(),
      error_msg(icmp6::type::packet_too_big, 0, 1300, ours(t, dsts[8], v6::next::icmp6))));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_path_mtu(dsts[8]), 1300);
  CHECK_EQ(t.h.net.ipv6_path_mtu(dsts[0]), 1500); // the oldest went
  for (std::size_t i = 1; i < 8; ++i)
    CHECK_EQ(t.h.net.ipv6_path_mtu(dsts[i]), 1300);
}

TEST_CASE("netstack-ipv6: every packet the host sends but TCP's has traffic class 0 "
          "(RFC 8200 7)") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  fixed_buffer_pool<2048, 8> pool;
  auto sock = t.h.net.udp6_bind(5000);
  REQUIRE(sock.has_value());
  auto r = send6(*sock, pool, {peer_ll, 4000}, 100);
  r.buffer.reset();
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), echo_msg(3, 1)));
  const std::byte junk[8]{};
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), 253, junk));
  REQUIRE(t.h.net.join_group6(io::ipv6_address::from_groups(0xff02, 0, 0, 0, 0, 0, 0, 0xfb)));
  advance(t.n, seconds(3));
  std::size_t seen = 0;
  for (auto& f : t.peer.captured)
    if (auto s = decode(f); s && s->protocol != v6::next::tcp) {
      ++seen;
      CHECK_EQ(s->h.traffic_class, 0);
      // Flows (UDP, the echo reply) carry their label; the rest, which is no flow, 0.
      const bool flow = s->protocol == v6::next::udp ||
                        (s->protocol == v6::next::icmp6 &&
                         std::to_integer<std::uint8_t>(s->upper[0]) == icmp6::type::echo_reply);
      CHECK_EQ(s->h.flow_label != 0u, flow);
    }
  CHECK(seen >= 8u); // MLD reports, DAD, router solicitations, UDP, echo reply, the error
}

// --- routers, timers, resolution (RFC 4861) ---------------------------------------------------

namespace {
io::ipv6_address router_ip(std::uint16_t n) {
  return io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0xa0 + n);
}
// A router advertisement with only the header fields and, if asked, the peer's link-layer
// address.
std::vector<std::byte> ra_bare(std::uint16_t lifetime, std::uint32_t reachable_ms = 0,
                               std::uint32_t retrans_ms = 0, bool slla = false) {
  std::vector<std::byte> m(16);
  m[0] = std::byte{icmp6::type::router_advertisement};
  store_be16(m.data() + 6, lifetime);
  store_be32(m.data() + 8, reachable_ms);
  store_be32(m.data() + 12, retrans_ms);
  if (slla) {
    std::byte o[8];
    nd::write_link_layer_option(o, nd::option::source_link_layer, peer_mac);
    m.insert(m.end(), o, o + 8);
  }
  return m;
}
void advertise(lab& t, const io::ipv6_address& from, std::vector<std::byte> m) {
  const auto all = io::ipv6_address::all_nodes();
  t.peer.send(icmp6_frame(mcast_mac(all), from, all, std::move(m)));
  advance(t.n, milliseconds(1));
}
// Neighbor solicitations the peer saw for `target`, from capture index `from` on.
std::vector<sent> solicitations(const raw_peer& p, const io::ipv6_address& target,
                                std::size_t from = 0) {
  std::vector<sent> r;
  for (std::size_t i = from; i < p.captured.size(); ++i)
    if (auto s = decode(p.captured[i]); s && s->icmp_type() == icmp6::type::neighbor_solicitation &&
                                        s->upper.size() >= 24 &&
                                        v6::read_address(s->upper.data() + 8) == target)
      r.push_back(*s);
  return r;
}
// A different stack secret per lab, so its random draws differ (the host's own seed is its
// MAC address).
std::uint64_t secret_salt = 0;
void salted(net::stack_config& c) { c.secret.k1 ^= secret_salt; }
std::size_t routers(lab& t) {
  std::size_t n = 0;
  for (const auto& r : t.h.net.ipv6_routers())
    n += r.ip.is_any() ? 0 : 1;
  return n;
}
} // namespace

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

namespace {
// A global address (2001:db8:1::2/64) in use, so packets beyond a router have a source
// (a link-local one does not leave the link, RFC 4291 2.5.6).
bool global_up(lab& t) {
  const auto a = io::ipv6_address::from_groups(0x2001, 0xdb8, 1, 0, 0, 0, 0, 2);
  return t.h.net.add_ipv6_address(a, 64) &&
         t.n.run_until([&] { return t.h.net.find_ipv6_address(a)->usable(); }, seconds(3));
}
} // namespace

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
const io::ipv6_address mdns_group = io::ipv6_address::from_groups(0xff02, 0, 0, 0, 0, 0, 0, 0xfb);
const io::ipv6_address src_a = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 0xa);
const io::ipv6_address src_b = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 0xb);
// A lab whose host is in ff02::fb, its join reports done.
void joined(lab& t) {
  REQUIRE(t.link_local_up());
  REQUIRE(t.h.net.join_group6(mdns_group));
  advance(t.n, seconds(3));
}
constexpr net::stack_limits many_groups_limits = [] {
  net::stack_limits l = v6_limits;
  l.ipv6_groups = 40;
  return l;
}();
} // namespace

TEST_CASE("netstack-ipv6: records that do not fit one report go in as many as needed "
          "(RFC 3810 5.2.15)") {
  basic_lab<net::testing::basic_sim_network<256, many_groups_limits>> t;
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

// --- SYN cookies and the connection index over IPv6 --------------------------------------------

namespace {
// A TCP segment from the peer's link-local address to the host's.
void send_tcp6(lab& t, tcp::segment s, std::span<const std::byte> payload = {}) {
  std::vector<std::byte> seg(tcp::header_length(s) + payload.size());
  tcp::write(seg, s, {}, {}, true);
  if (!payload.empty())
    std::memcpy(seg.data() + tcp::header_length(s), payload.data(), payload.size());
  store_be16(seg.data() + 16, 0);
  store_be16(seg.data() + 16, ip::checksum_fold(ip::checksum_add(
                                  v6::pseudo_header_sum(peer_ll, t.ll(), v6::next::tcp,
                                                        static_cast<std::uint32_t>(seg.size())),
                                  seg)));
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::tcp, seg, 64));
  advance(t.n, milliseconds(1));
}
// The TCP segments the host sent to port `dport`, from capture index `from` on.
std::vector<tcp::segment> tcp6_to(const raw_peer& p, std::uint16_t dport, std::size_t from = 0) {
  std::vector<tcp::segment> r;
  for (std::size_t i = from; i < p.captured.size(); ++i)
    if (auto s = decode(p.captured[i]); s && s->protocol == v6::next::tcp)
      if (auto seg = tcp::parse(s->upper, {}, {}, false); seg && seg->destination_port == dport)
        r.push_back(*seg);
  return r;
}
tcp::segment syn6(std::uint16_t sport) {
  tcp::segment s;
  s.source_port = sport;
  s.destination_port = 80;
  s.sequence = tcp::seq{7000};
  s.flags = tcp::flag::syn;
  s.window = 65535;
  s.mss = 1400;
  return s;
}
tcp::segment ack6(std::uint16_t sport, tcp::seq seq, tcp::seq ack) {
  tcp::segment a;
  a.source_port = sport;
  a.destination_port = 80;
  a.sequence = seq;
  a.acknowledgment = ack;
  a.flags = tcp::flag::ack;
  a.window = 8192;
  return a;
}
// A lab with a tcp6 listener on port 80, the peer known to the host, and its connection
// slots full of half-open connections, so further SYNs are answered with cookies.
void flood6(lab& t) {
  REQUIRE(t.link_local_up());
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), ns_msg(t.ll(), true)));
  advance(t.n, milliseconds(1));
  for (std::uint16_t p = 30000; p < 30200 && t.h.net.stats().tcp_syn_cookies_sent == 0; ++p)
    send_tcp6(t, syn6(p));
  REQUIRE(t.h.net.stats().tcp_syn_cookies_sent == 1u);
}
task<void> read6(net::tcp6_stream& s, buffer_pool& pool, std::vector<std::byte>* out) {
  auto r = co_await s.read(pool.try_acquire());
  if (r.status) {
    auto b = r.buffer.bytes();
    out->assign(b.begin(), b.end());
  }
}
} // namespace

TEST_CASE("netstack-ipv6: with SYN cookies a flood over IPv6 evicts nothing, and a client "
          "completing a cookie handshake gets a connection (RFC 4987 3.6)") {
  lab t;
  auto l = t.h.net.tcp6_listen(80);
  REQUIRE(l.has_value());
  flood6(t);
  const std::size_t full = t.h.net.connections_in_use();
  CHECK_EQ(t.h.net.stats().tcp_syn_evicted, 0u);
  CHECK_EQ(t.h.net.stats().tcp_syn_dropped, 0u);
  // A client's SYN: a SYN-ACK whose sequence is the cookie, from no slot.
  std::size_t from = t.peer.captured.size();
  send_tcp6(t, syn6(41000));
  auto out = tcp6_to(t.peer, 41000, from);
  REQUIRE(out.size() == 1u);
  REQUIRE(out[0].has(tcp::flag::syn) && out[0].has(tcp::flag::ack));
  CHECK(out[0].acknowledgment == tcp::seq{7001});
  CHECK_EQ(out[0].mss, 1440); // the link MTU less IPv6's 60 bytes of headers
  CHECK_EQ(t.h.net.connections_in_use(), full);
  // The flow's label, on the cookie SYN-ACK as on the connection's segments later (RFC 6437).
  const std::uint32_t label = t.h.net.ipv6_flow_label(t.ll(), peer_ll, v6::next::tcp, 80, 41000);
  const auto labels_to_41000 = [&](std::size_t first) {
    std::size_t n = 0;
    for (std::size_t i = first; i < t.peer.captured.size(); ++i)
      if (auto s = decode(t.peer.captured[i]);
          s && s->protocol == v6::next::tcp && load_be16(s->upper.data() + 2) == 41000) {
        ++n;
        CHECK_EQ(s->h.flow_label, label);
      }
    return n;
  };
  CHECK_EQ(labels_to_41000(from), 1u);
  // Its ACK with data: a connection the listener accepts.
  const std::byte hello[5] = {std::byte{'h'}, std::byte{'e'}, std::byte{'l'}, std::byte{'l'},
                              std::byte{'o'}};
  auto a = ack6(41000, tcp::seq{7001}, out[0].sequence + 1);
  a.flags = tcp::flag::ack | tcp::flag::psh;
  send_tcp6(t, a, hello);
  CHECK_EQ(t.h.net.stats().tcp_syn_cookies_accepted, 1u);
  CHECK_EQ(t.h.net.stats().tcp_resets_sent, 0u);
  io::result<net::tcp6_stream> r = std::unexpected(io::error::io_failure);
  REQUIRE(t.n.run(accept_one(*l, &r), seconds(1)));
  REQUIRE(r.has_value());
  CHECK(r->peer_endpoint() == io::ipv6_endpoint(peer_ll, 41000));
  fixed_buffer_pool<2048, 4> pool;
  std::vector<std::byte> got;
  REQUIRE(t.n.run(read6(*r, pool, &got), seconds(1)));
  CHECK(got == std::vector<std::byte>(hello, hello + 5));
  // The connection's ACK of the data.
  from = t.peer.captured.size();
  advance(t.n, milliseconds(300));
  out = tcp6_to(t.peer, 41000, from);
  REQUIRE(!out.empty());
  CHECK(out.back().acknowledgment == tcp::seq{7006});
  CHECK(labels_to_41000(from) >= 1u);
}

TEST_CASE("netstack-ipv6: a forged, altered or stale SYN cookie over IPv6 is reset, not "
          "accepted") {
  lab t;
  auto l = t.h.net.tcp6_listen(80);
  REQUIRE(l.has_value());
  flood6(t);
  std::size_t from = t.peer.captured.size();
  send_tcp6(t, syn6(41001));
  auto out = tcp6_to(t.peer, 41001, from);
  REQUIRE(out.size() == 1u);
  const tcp::seq cookie = out[0].sequence;
  const auto resets = t.h.net.stats().tcp_resets_sent;
  send_tcp6(t, ack6(41001, tcp::seq{7001}, cookie + 2));                // not the cookie
  send_tcp6(t, ack6(41001, tcp::seq{7001}, cookie + (1 + (1u << 16)))); // a far MAC bit
  send_tcp6(t, ack6(41001, tcp::seq{7001}, cookie + (1 + (1u << 24)))); // another MSS index
  send_tcp6(t, ack6(41001, tcp::seq{7002}, cookie + 1));                // another client ISN
  send_tcp6(t, ack6(41002, tcp::seq{7001}, cookie + 1));                // another port
  CHECK_EQ(t.h.net.stats().tcp_resets_sent, resets + 5);
  CHECK_EQ(t.h.net.stats().tcp_syn_cookies_accepted, 0u);
  // Two periods later (at least 128 s): stale.
  advance(t.n, seconds(130));
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), ns_msg(t.ll(), true)));
  advance(t.n, milliseconds(1));
  send_tcp6(t, ack6(41001, tcp::seq{7001}, cookie + 1));
  CHECK_EQ(t.h.net.stats().tcp_resets_sent, resets + 6);
  CHECK_EQ(t.h.net.stats().tcp_syn_cookies_accepted, 0u);
  // A fresh one is accepted.
  from = t.peer.captured.size();
  send_tcp6(t, syn6(41003));
  out = tcp6_to(t.peer, 41003, from);
  REQUIRE(out.size() == 1u);
  send_tcp6(t, ack6(41003, tcp::seq{7001}, out[0].sequence + 1));
  CHECK_EQ(t.h.net.stats().tcp_syn_cookies_accepted, 1u);
}

TEST_CASE("netstack-ipv6: connections from SYN cookies wait for room in the accept backlog") {
  lab t;
  auto l = t.h.net.tcp6_listen(80);
  REQUIRE(l.has_value());
  flood6(t);
  tcp::seq cookies[9];
  for (std::uint16_t i = 0; i < 9; ++i) {
    const std::size_t from = t.peer.captured.size();
    send_tcp6(t, syn6(static_cast<std::uint16_t>(42000 + i)));
    auto out = tcp6_to(t.peer, static_cast<std::uint16_t>(42000 + i), from);
    REQUIRE(out.size() == 1u);
    cookies[i] = out[0].sequence;
  }
  for (std::uint16_t i = 0; i < 9; ++i)
    send_tcp6(t, ack6(static_cast<std::uint16_t>(42000 + i), tcp::seq{7001}, cookies[i] + 1));
  CHECK_EQ(t.h.net.stats().tcp_syn_cookies_accepted, 8u); // the backlog holds eight
  CHECK_EQ(t.h.net.stats().tcp_resets_sent, 0u);          // the ninth is dropped, not reset
  io::result<net::tcp6_stream> r = std::unexpected(io::error::io_failure);
  REQUIRE(t.n.run(accept_one(*l, &r), seconds(1)));
  REQUIRE(r.has_value());
  send_tcp6(t, ack6(42008, tcp::seq{7001}, cookies[8] + 1)); // its retransmission: room now
  CHECK_EQ(t.h.net.stats().tcp_syn_cookies_accepted, 9u);
}

namespace {
struct both_families {
  std::vector<net::tcp6_stream> c6, s6;
  std::vector<net::tcp_stream> c4, s4;
};
task<void> accept_v4(net::tcp_listener& l, io::result<net::tcp_stream>* out) {
  *out = co_await l.accept();
}
// Opens `count` connections of each family from host 0 to host 1, alternating.
task<void> open_both(stream6_fixture& f, std::size_t count, both_families* out) {
  auto& a = f.n.hosts[0]->net;
  auto& b = f.n.hosts[1]->net;
  auto l6 = b.tcp6_listen(9000);
  auto l4 = b.tcp_listen(9001);
  VTR_ASSERT(l6.has_value() && l4.has_value());
  for (std::size_t i = 0; i < count; ++i) {
    io::result<net::tcp6_stream> x = std::unexpected(io::error::closed);
    io::result<net::tcp6_stream> y = std::unexpected(io::error::closed);
    co_await when_all(accept_one(*l6, &y), connect6(a, {b.ipv6_link_local(), 9000}, &x));
    io::result<net::tcp_stream> p = std::unexpected(io::error::closed);
    io::result<net::tcp_stream> q = std::unexpected(io::error::closed);
    co_await when_all(accept_v4(*l4, &q), connect4(a, {net::testing::addr(2), 9001}, &p));
    VTR_ASSERT(x && y && p && q);
    out->c6.push_back(std::move(*x));
    out->s6.push_back(std::move(*y));
    out->c4.push_back(std::move(*p));
    out->s4.push_back(std::move(*q));
  }
}
// One byte from `c` reaches `s`.
template <class Stream>
task<void> one_byte(Stream& c, Stream& s, buffer_pool& pool, std::size_t* delivered) {
  vtr::lease l = pool.try_acquire();
  l.append(1)[0] = std::byte{'x'};
  (void)co_await io::write_all(c, std::move(l));
  auto r = co_await s.read(pool.try_acquire());
  if (r.status && r.buffer.size() == 1)
    ++*delivered;
}
} // namespace

TEST_CASE("netstack-ipv6: IPv4 and IPv6 connections share the 4-tuple index; closing some "
          "leaves the rest found") {
  stream6_fixture f(24);
  both_families b;
  constexpr std::size_t count = 16; // 32 connections a host: every slot, the index half full
  REQUIRE(f.run(open_both(f, count, &b)));
  // Close half of each family: the even IPv6 ones in rising order, the odd IPv4 ones in
  // falling order, so removals from the index interleave.
  for (std::size_t i = 0; i < count; i += 2) {
    b.c6[i].close();
    b.s6[i].close();
    b.c4[count - 1 - i].close();
    b.s4[count - 1 - i].close();
  }
  advance(f.n, seconds(61)); // past TIME-WAIT: the slots leave the index
  CHECK_EQ(f.n.hosts[0]->net.connections_in_use(), count);
  CHECK_EQ(f.n.hosts[1]->net.connections_in_use(), count);
  std::size_t delivered = 0;
  for (std::size_t i = 0; i < count; i += 2) {
    REQUIRE(f.run(one_byte(b.c6[i + 1], b.s6[i + 1], f.pool, &delivered)));
    REQUIRE(f.run(one_byte(b.c4[i], b.s4[i], f.pool, &delivered)));
  }
  CHECK_EQ(delivered, count);
}

TEST_CASE("netstack-ipv6: TCP over IPv6 sends multi-segment frames a segmenting device "
          "cuts, with valid checksums") {
  stream6_fixture f(26);
  fixed_buffer_pool<65536, 8> large;
  auto& tx = *f.n.hosts[0];
  tx.enable_offload(65536, large);
  fixed_buffer_pool<2048, 64> wp, rp;
  std::size_t got = 0;
  REQUIRE(f.run(both(serve_bytes(tx.net, 7100, wp, 500'000),
                     read_all6(f.n.hosts[1]->net, {tx.net.ipv6_link_local(), 7100}, rp, &got))));
  CHECK_EQ(got, 500'000u);
  CHECK(tx.net.stats().tso_frames > 0u);
  CHECK_EQ(tx.nic->frames_segmented, tx.net.stats().tso_frames);
  CHECK(tx.nic->largest_frame > 1514u);
  CHECK(tx.nic->largest_piece <= 1514u);
  CHECK_EQ(tx.nic->bad_frames, 0u);
  // Every piece's checksum was good: nothing was dropped and sent again.
  CHECK_EQ(f.n.hosts[1]->net.stats().bad_tcp, 0u);
  CHECK_EQ(tx.net.stats().tcp_retransmissions, 0u);
  CHECK_EQ(tx.net.stats().tcp_segments_refused, 0u);
}

namespace {
// Sends 200 KB.
task<void> send_200k(net::stack& st, buffer_pool& pool) {
  auto l = st.tcp6_listen(7200);
  VTR_ASSERT(l.has_value());
  auto s = co_await l->accept();
  VTR_ASSERT(s.has_value());
  for (int i = 0; i < 200; ++i) {
    auto b = pool.try_acquire();
    VTR_ASSERT(!b.empty());
    std::memset(b.append(1000).data(), 'q', 1000);
    if (!(co_await io::write_all(*s, std::move(b))).status)
      co_return;
  }
  s->close();
}
// Reads everything, but stops after 100 KB (setting *paused) until *resume: the sender's
// window closes and its data waits.
task<void> read_with_pause(net::stack& st, io::ipv6_endpoint to, buffer_pool& pool, network& n,
                           std::size_t* got, bool* paused, bool* resume) {
  auto s = co_await st.tcp6_connect(to);
  VTR_ASSERT(s.has_value());
  for (;;) {
    if (*got >= 100'000 && !*resume) {
      *paused = true;
      while (!*resume)
        co_await n.ex.sleep_for(milliseconds(1));
    }
    auto c = co_await s->read(pool.try_acquire());
    if (!c.status || *c.status == 0)
      break;
    *got += *c.status;
  }
  s->close();
}
} // namespace

TEST_CASE("netstack-ipv6: a frame for the device to cut never waits for neighbor "
          "resolution") {
  stream6_fixture f(27);
  fixed_buffer_pool<65536, 8> large;
  auto& tx = *f.n.hosts[0];
  tx.enable_offload(65536, large);
  raw_peer peer(f.n.seg);
  f.n.ex.spawn(capture(peer));
  fixed_buffer_pool<2048, 64> wp, rp;
  std::size_t got = 0;
  bool paused = false, resume = false;
  struct evictor {
    static task<void> run(stream6_fixture& f, raw_peer& peer, bool* paused, bool* resume,
                          bool* evicted) {
      while (!*paused)
        co_await f.n.ex.sleep_for(milliseconds(10));
      co_await f.n.ex.sleep_for(milliseconds(200)); // the first half acknowledged
      // Solicitations from eight other addresses, each making a neighbor entry: the
      // receiver's is evicted from the four-entry cache.
      auto& h = *f.n.hosts[0];
      for (std::uint16_t i = 1; i <= 8; ++i) {
        const auto src = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0x77, i);
        peer.send(icmp6_frame(h.port.mac(), src, h.net.ipv6_link_local(),
                              ns_msg(h.net.ipv6_link_local(), true)));
        co_await f.n.ex.sleep_for(milliseconds(1));
      }
      const auto rx = f.n.hosts[1]->net.ipv6_link_local();
      for (const auto& e : h.net.ipv6_neighbors())
        *evicted = *evicted && e.ip != rx;
      *resume = true;
    }
  };
  bool evicted = true;
  REQUIRE(f.run(both(both(send_200k(tx.net, wp),
                          read_with_pause(f.n.hosts[1]->net, {tx.net.ipv6_link_local(), 7200}, rp,
                                          f.n, &got, &paused, &resume)),
                     evictor::run(f, peer, &paused, &resume, &evicted))));
  CHECK(evicted); // the precondition: the receiver had to be resolved again
  CHECK_EQ(got, 200'000u);
  CHECK(tx.net.stats().tso_frames > 0u);
  CHECK_EQ(tx.net.stats().tcp_segments_refused, 0u);
  peer.stop.request_cancel();
  advance(f.n, milliseconds(1));
}

// --- group table, address lifetimes and sources (phase 9 review) -------------------------------

namespace {
io::ipv6_address app_group(std::uint16_t i) {
  return io::ipv6_address::from_groups(0xff05, 0, 0, 0, 0, 0, 0, 0x500 + i);
}
// Whether the host answers an echo request sent to group `g` (it listens to it).
bool listens(lab& t, const io::ipv6_address& g, std::uint16_t id) {
  const auto before = t.h.net.ipv6_stats()->echo_replies;
  t.peer.send(icmp6_frame(mcast_mac(g), peer_ll, g, echo_msg(id, 1), 64));
  advance(t.n, milliseconds(1));
  return t.h.net.ipv6_stats()->echo_replies > before;
}
io::ipv6_address static_addr(std::uint16_t i) {
  return io::ipv6_address::from_groups(0x2001, 0xdb8, 1, 0, 0, 0, 0, 0xa0 + i);
}
} // namespace

TEST_CASE("netstack-ipv6: a join that finds only a leaving entry free fails and is counted; "
          "once the leave's reports are sent it succeeds") {
  lab t;
  REQUIRE(t.link_local_up());
  // Eight entries: four solicited-node groups (the link-local and three static addresses)
  // and the four the application may join (ipv6_groups).
  for (std::uint16_t i = 0; i < 3; ++i)
    REQUIRE(t.h.net.add_ipv6_address(static_addr(i), 64));
  for (std::uint16_t i = 0; i < 4; ++i)
    REQUIRE(t.h.net.join_group6(app_group(i)));
  advance(t.n, seconds(3));
  t.h.net.leave_group6(app_group(0)); // its entry stays, leaving, for the leave's reports
  const auto g = app_group(100);
  CHECK(!t.h.net.join_group6(g));
  CHECK(!listens(t, g, 1));
  CHECK_EQ(t.h.net.ipv6_stats()->groups_full, 1u);
  advance(t.n, seconds(5)); // the leave's reports done: the entry is free
  CHECK(t.h.net.join_group6(g));
  CHECK(listens(t, g, 2));
}

TEST_CASE("netstack-ipv6: the application joins at most ipv6_groups groups; a new address "
          "still gets its solicited-node group and DAD") {
  lab t;
  REQUIRE(t.link_local_up());
  for (std::uint16_t i = 0; i < 4; ++i)
    REQUIRE(t.h.net.join_group6(app_group(i)));
  CHECK(!t.h.net.join_group6(app_group(4)));
  CHECK(!listens(t, app_group(4), 1));
  CHECK(t.h.net.join_group6(app_group(0))); // a group already joined: counted, no entry
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                          io::ipv6_address::all_nodes(), ra_msg({prefix_opt{}})));
  advance(t.n, milliseconds(1));
  const auto* g = find_address(t.h, false);
  REQUIRE(g != nullptr);
  REQUIRE(g->state == net::v6::address_state::tentative);
  const io::ipv6_address addr = g->address;
  // Another node's DAD for the same address reaches us through its solicited-node group.
  const auto sn = io::ipv6_address::solicited_node(addr);
  t.peer.send(icmp6_frame(mcast_mac(sn), io::ipv6_address::any(), sn, ns_msg(addr, false)));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_stats()->dad_duplicates, 1u);
  CHECK(t.h.net.find_ipv6_address(addr) == nullptr); // the next identifier tried instead
}

TEST_CASE("netstack-ipv6: joins are counted: a group stays joined until its last leave") {
  lab t;
  REQUIRE(t.link_local_up());
  const auto g = app_group(7);
  for (int i = 0; i < 3; ++i)
    REQUIRE(t.h.net.join_group6(g));
  t.h.net.leave_group6(g);
  t.h.net.leave_group6(g);
  CHECK(listens(t, g, 1));
  t.h.net.leave_group6(g);
  CHECK(!listens(t, g, 2));
}

TEST_CASE("netstack-ipv6: a SLAAC address whose every identifier is a duplicate is removed "
          "with its valid lifetime; the prefix forms an address again later "
          "(RFC 4862 5.4.5, 5.5.4)") {
  lab t;
  REQUIRE(t.link_local_up());
  prefix_opt p;
  p.valid = 60;
  p.preferred = 30;
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                          io::ipv6_address::all_nodes(), ra_msg({p})));
  advance(t.n, milliseconds(1));
  io::ipv6_address last;
  for (int i = 0; i < 4; ++i) {
    REQUIRE(t.n.run_until(
        [&] {
          const auto* g = find_address(t.h, false);
          return g && g->state == net::v6::address_state::tentative &&
                 dad_solicitations(t.peer, g->address) > 0;
        },
        seconds(5)));
    last = find_address(t.h, false)->address;
    t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                            io::ipv6_address::all_nodes(), na_msg(last, false, true)));
    advance(t.n, milliseconds(1));
  }
  advance(t.n, seconds(2));
  REQUIRE(t.h.net.find_ipv6_address(last) != nullptr);
  CHECK(t.h.net.find_ipv6_address(last)->state == net::v6::address_state::duplicate);
  CHECK_EQ(t.h.net.ipv6_stats()->dad_duplicates, 4u);
  advance(t.n, seconds(60)); // past the valid lifetime
  CHECK(t.h.net.find_ipv6_address(last) == nullptr);
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                          io::ipv6_address::all_nodes(), ra_msg({p})));
  advance(t.n, milliseconds(1));
  CHECK(find_address(t.h, false) != nullptr);
}

TEST_CASE("netstack-ipv6: a datagram fragmented towards a neighbor being resolved is refused "
          "whole when its fragments do not fit the queue, queued whole when they do") {
  lab t;
  REQUIRE(t.link_local_up());
  fixed_buffer_pool<16384, 2> pool;
  auto sock = t.h.net.udp6_bind(5000);
  REQUIRE(sock.has_value());
  // Seven fragments; the resolution queue holds four: refused, resolution started.
  auto r = send6(*sock, pool, {peer_ll, 4000}, 9000);
  r.buffer.reset();
  REQUIRE(!r.status.has_value());
  CHECK(r.status.error() == io::error::no_buffer_space);
  CHECK_EQ(t.h.net.ipv6_stats()->fragments_unqueued, 1u);
  advance(t.n, milliseconds(1));
  CHECK(!solicitations(t.peer, peer_ll).empty());
  CHECK(packets(t.peer, v6::next::fragment).empty()); // no part of it went out
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), na_msg(peer_ll, true, true)));
  advance(t.n, milliseconds(1));
  r = send6(*sock, pool, {peer_ll, 4000}, 9000); // resolved: all of it
  r.buffer.reset();
  REQUIRE(r.status.has_value());
  advance(t.n, milliseconds(5));
  CHECK_EQ(packets(t.peer, v6::next::fragment).size(), 7u);
  // Another neighbor, three fragments: they fit, and all go once it answers.
  const auto other = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x98);
  r = send6(*sock, pool, {other, 4000}, 3500);
  r.buffer.reset();
  REQUIRE(r.status.has_value());
  advance(t.n, milliseconds(1));
  t.peer.send(icmp6_frame(t.mac(), other, t.ll(), na_msg(other, true, true)));
  advance(t.n, milliseconds(5));
  CHECK_EQ(packets(t.peer, v6::next::fragment).size(), 10u);
  CHECK_EQ(t.h.net.ipv6_stats()->pending_dropped, 0u);
}

TEST_CASE("netstack-ipv6: an IPv6 connection's black hole lowers its own estimate to 1280, no "
          "IPv4 one") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  fixed_buffer_pool<2048, 16> pool;
  auto l = t.h.net.tcp6_listen(90);
  REQUIRE(l.has_value());
  net::tcp6_stream keep;
  auto seg = open_unacked(t, *l, pool, 4000, &keep); // the peer never acknowledges data
  REQUIRE(seg.size() > 1400u);
  REQUIRE(t.h.net.path_mtu(io::ipv4_address{}) == 1500);
  const std::size_t mark = t.peer.captured.size();
  advance(t.n, seconds(30));
  REQUIRE(t.h.net.stats().path_mtu_black_holes >= 1u);
  CHECK_EQ(t.h.net.path_mtu(io::ipv4_address{}), 1500);
  CHECK_EQ(t.h.net.stats().path_mtu_lowered, 0u);
  CHECK_EQ(t.h.net.ipv6_path_mtu(peer_ll), 1280);
  // The segments resent after it fit the IPv6 minimum (TCP itself drops to 536 bytes).
  std::size_t smaller = 0;
  for (const auto& p : packets(t.peer, v6::next::tcp, mark))
    smaller += p.size() > v6::header_size + 20u && p.size() <= 1280u ? 1 : 0;
  CHECK(smaller > 0u);
  keep.close();
}

TEST_CASE("netstack-ipv6: losing the IPv4 address to a conflict leaves IPv6 connections up") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  fixed_buffer_pool<2048, 16> pool;
  auto l = t.h.net.tcp6_listen(90);
  REQUIRE(l.has_value());
  net::tcp6_stream keep;
  auto seg = open_unacked(t, *l, pool, 4000, &keep);
  REQUIRE(!seg.empty());
  const auto own4 = io::ipv4_address::from_octets(10, 0, 0, 2);
  auto claim = [&] { // another host claims our IPv4 address (RFC 5227 2.4)
    std::vector<std::byte> arp(60);
    ethernet::write(arp, {io::mac_address::broadcast(), peer_mac, ethernet::type_arp});
    ethernet::write_arp(std::span(arp).subspan(14),
                        {ethernet::arp_op::request, peer_mac, own4, {}, own4});
    t.peer.send(arp);
  };
  const std::size_t mark = t.peer.captured.size();
  claim();
  advance(t.n, seconds(1));
  claim();
  advance(t.n, milliseconds(10));
  REQUIRE(t.h.net.address_lost());
  std::size_t resets = 0;
  for (auto& p : packets(t.peer, v6::next::tcp, mark))
    resets += (std::to_integer<int>(p[v6::header_size + 13]) & tcp::flag::rst) ? 1 : 0;
  CHECK_EQ(resets, 0u);
  keep.close();
}

TEST_CASE("netstack-ipv6: a connection on a removed address ends; nothing is sent from the "
          "address again (RFC 4862 5.5.4)") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  const auto a = io::ipv6_address::from_groups(0x2001, 0xdb8, 1, 0, 0, 0, 0, 7);
  REQUIRE(t.h.net.add_ipv6_address(a, 64));
  advance(t.n, seconds(3)); // DAD passes
  REQUIRE(t.h.net.find_ipv6_address(a)->usable());
  fixed_buffer_pool<2048, 16> pool;
  auto l = t.h.net.tcp6_listen(90);
  REQUIRE(l.has_value());
  net::tcp6_stream keep;
  t.n.ex.spawn(accept_and_send(*l, pool, 6000, &keep));
  auto frame_to = [&](const tcp::segment& s) {
    std::vector<std::byte> seg(tcp::header_length(s));
    tcp::write(seg, s, {}, {}, true);
    store_be16(seg.data() + 16, 0);
    store_be16(seg.data() + 16, ip::checksum_fold(ip::checksum_add(
                                    v6::pseudo_header_sum(peer_ll, a, v6::next::tcp,
                                                          static_cast<std::uint32_t>(seg.size())),
                                    seg)));
    return ipv6_frame(t.mac(), peer_ll, a, v6::next::tcp, seg, 64);
  };
  const std::size_t mark = t.peer.captured.size();
  tcp::segment syn;
  syn.source_port = 4000;
  syn.destination_port = 90;
  syn.sequence = {1000};
  syn.flags = tcp::flag::syn;
  syn.window = 65535;
  syn.mss = 1440;
  t.peer.send(frame_to(syn));
  advance(t.n, milliseconds(1));
  auto synack = packets(t.peer, v6::next::tcp, mark);
  REQUIRE(synack.size() == 1u);
  auto sa = tcp::parse(std::span(synack[0]).subspan(v6::header_size), {}, {}, false);
  REQUIRE(sa.has_value());
  tcp::segment ack = syn;
  ack.sequence = {1001};
  ack.acknowledgment = sa->sequence + 1;
  ack.flags = tcp::flag::ack;
  ack.mss = 0;
  t.peer.send(frame_to(ack));
  advance(t.n, milliseconds(5));
  REQUIRE(t.h.net.remove_ipv6_address(a));
  const std::size_t after = t.peer.captured.size();
  advance(t.n, seconds(5)); // where retransmissions would go
  std::size_t from_removed = 0;
  for (auto& p : packets(t.peer, v6::next::tcp, after))
    from_removed += v6::read_address(p.data() + 8) == a ? 1 : 0;
  CHECK_EQ(from_removed, 0u);
  keep.close();
}

TEST_CASE("netstack-ipv6: a reset, unaccepted connection's 4-tuple answers a stray segment "
          "with a reset and a new SYN with a SYN-ACK (RFC 9293 3.10.7.1)") {
  lab t;
  auto l = t.h.net.tcp6_listen(80);
  REQUIRE(l.has_value());
  REQUIRE(t.link_local_up());
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), ns_msg(t.ll(), true)));
  advance(t.n, milliseconds(1));
  std::size_t from = t.peer.captured.size();
  send_tcp6(t, syn6(41001));
  auto out = tcp6_to(t.peer, 41001, from);
  REQUIRE(out.size() == 1u);
  send_tcp6(t, ack6(41001, tcp::seq{7001}, out[0].sequence + 1)); // established, queued
  tcp::segment rst = ack6(41001, tcp::seq{7001}, out[0].sequence + 1);
  rst.flags = tcp::flag::rst;
  send_tcp6(t, rst); // closed; it stays in the backlog until accepted
  from = t.peer.captured.size();
  send_tcp6(t, ack6(41001, tcp::seq{7001}, out[0].sequence + 1)); // a stray segment
  auto reset = tcp6_to(t.peer, 41001, from);
  REQUIRE(reset.size() == 1u);
  CHECK(reset[0].has(tcp::flag::rst));
  from = t.peer.captured.size();
  tcp::segment syn = syn6(41001);
  syn.sequence = tcp::seq{900000};
  send_tcp6(t, syn); // the client's next connection from the same port
  auto again = tcp6_to(t.peer, 41001, from);
  REQUIRE(again.size() == 1u);
  CHECK(again[0].has(tcp::flag::syn));
}

TEST_CASE("netstack-ipv6: a first fragment's chain error draws the walk's own parameter "
          "problem, or none for an option to discard silently (RFC 8200 4, 4.2, 4.5)") {
  fixed_buffer_pool<2048, 8> rpool;
  lab t;
  t.h.net.enable_reassembly(rpool);
  REQUIRE(t.link_local_up());
  introduce(t);
  std::vector<std::byte> data(16, std::byte{0});
  // An unrecognized next header in the fragment header: code 1, pointing at that field.
  t.peer.send(frag_frame(t, 253, 0, true, 11, data));
  // A hop-by-hop header after the fragment header: code 1, pointing at the same field.
  t.peer.send(frag_frame(t, v6::next::hop_by_hop, 0, true, 12, data));
  advance(t.n, milliseconds(1));
  auto pp = t.peer.icmp(icmp6::type::parameter_problem);
  REQUIRE(pp.size() == 2u);
  for (const auto& p : pp) {
    CHECK_EQ(std::to_integer<int>(p.upper[1]), int{v6::param::unrecognized_next_header});
    CHECK_EQ(load_be32(p.upper.data() + 4), 40u); // the fragment header's first byte
  }
  // Destination options with an unknown option of action 01: discarded silently.
  std::vector<std::byte> opts(16, std::byte{0});
  opts[0] = std::byte{v6::next::icmp6};
  opts[2] = std::byte{0x47}; // action 01
  opts[3] = std::byte{4};
  opts[8] = std::byte{icmp6::type::echo_request}; // not an error: errors are not answered
  t.peer.send(frag_frame(t, v6::next::destination, 0, true, 13, opts));
  // Behind it an option of action 10 draws code 2, its pointer past the fragment header.
  opts[2] = std::byte{0x87};
  t.peer.send(frag_frame(t, v6::next::destination, 0, true, 14, opts));
  advance(t.n, milliseconds(1));
  pp = t.peer.icmp(icmp6::type::parameter_problem);
  CHECK_EQ(t.h.net.ipv6_stats()->parameter_problems, 4u);
  REQUIRE(pp.size() == 3u);
  CHECK_EQ(std::to_integer<int>(pp[2].upper[1]), int{v6::param::unrecognized_option});
  CHECK_EQ(load_be32(pp[2].upper.data() + 4), 40u + 8u + 2u);
}

TEST_CASE("netstack-ipv6: a fragment header inside a reassembled packet drops it without an "
          "error") {
  fixed_buffer_pool<2048, 8> rpool;
  lab t;
  t.h.net.enable_reassembly(rpool);
  REQUIRE(t.link_local_up());
  introduce(t);
  // The reassembled payload starts with another fragment header (a first fragment; an
  // atomic one would be taken as no fragmentation, RFC 6946).
  std::vector<std::byte> inner(8 + 1200);
  v6::write_fragment_header(inner, v6::next::icmp6, 0, true, 99);
  const auto echo = echo_request(t, 1192);
  std::memcpy(inner.data() + 8, echo.data(), echo.size());
  const auto m = std::span(inner);
  t.peer.send(frag_frame(t, v6::next::fragment, 0, true, 21, m.first(608)));
  t.peer.send(frag_frame(t, v6::next::fragment, 608, false, 21, m.subspan(608)));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_stats()->reassembled, 1u);
  CHECK_EQ(t.h.net.ipv6_stats()->echo_replies, 0u);
  CHECK_EQ(t.peer.count(icmp6::type::parameter_problem), 0u);
  // Nor does it start a reassembly of its own, to time out.
  advance(t.n, seconds(61));
  CHECK_EQ(t.peer.count(icmp6::type::time_exceeded), 0u);
  CHECK_EQ(t.h.net.ipv6_stats()->reassembly_timeouts, 0u);
}

TEST_CASE("netstack-ipv6: an error about a later fragment is sent whatever its data looks "
          "like (RFC 4443 2.4 (e): only the first fragment shows the ICMPv6 type)") {
  fixed_buffer_pool<2048, 8> rpool;
  lab t;
  t.h.net.enable_reassembly(rpool);
  REQUIRE(t.link_local_up());
  introduce(t);
  // A later fragment of an ICMPv6 packet, M set and a length not a multiple of 8, whose
  // data happens to start with an error type (1, Destination Unreachable).
  std::vector<std::byte> data(601, std::byte{0});
  data[0] = std::byte{icmp6::type::dest_unreachable};
  t.peer.send(frag_frame(t, v6::next::icmp6, 600, true, 31, data));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.peer.count(icmp6::type::parameter_problem), 1u);
}

TEST_CASE("netstack-ipv6: packets from the unspecified or loopback address reach no socket "
          "(RFC 4291 2.5.2, 2.5.3)") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  auto l = t.h.net.tcp6_listen(80);
  REQUIRE(l.has_value());
  const std::size_t from = t.peer.captured.size();
  tcp::segment s = syn6(41002);
  std::vector<std::byte> seg(tcp::header_length(s));
  tcp::write(seg, s, {}, {}, true);
  store_be16(seg.data() + 16, 0);
  store_be16(seg.data() + 16,
             ip::checksum_fold(ip::checksum_add(
                 v6::pseudo_header_sum(io::ipv6_address::any(), t.ll(), v6::next::tcp,
                                       static_cast<std::uint32_t>(seg.size())),
                 seg)));
  t.peer.send(ipv6_frame(t.mac(), io::ipv6_address::any(), t.ll(), v6::next::tcp, seg, 64));
  advance(t.n, milliseconds(1));
  CHECK(packets(t.peer, v6::next::tcp, from).empty());
  auto sock = t.h.net.udp6_bind(2000);
  REQUIRE(sock.has_value());
  fixed_buffer_pool<2048, 4> pool;
  received6 got;
  t.n.ex.spawn(receive6(*sock, pool, &got));
  const auto u = udp6_msg(io::ipv6_address::any(), t.ll(), 1000, 2000, 10);
  t.peer.send(ipv6_frame(t.mac(), io::ipv6_address::any(), t.ll(), v6::next::udp, u, 64));
  const auto loop = io::ipv6_address::from_groups(0, 0, 0, 0, 0, 0, 0, 1);
  const auto u2 = udp6_msg(loop, t.ll(), 1000, 2000, 10);
  t.peer.send(ipv6_frame(t.mac(), loop, t.ll(), v6::next::udp, u2, 64));
  t.peer.send(icmp6_frame(t.mac(), peer_ll, loop, echo_msg(3, 3), 64));
  advance(t.n, milliseconds(1));
  CHECK(!got.done);
  CHECK_EQ(t.h.net.ipv6_stats()->bad_source, 4u);
  CHECK_EQ(t.peer.count(icmp6::type::echo_reply), 0u);
  sock->close();
  advance(t.n, milliseconds(1));
}

TEST_CASE("netstack-ipv6: a destination beyond a router with only a link-local address usable "
          "has no source (RFC 4291 2.5.6)") {
  lab t;
  REQUIRE(t.link_local_up());
  advertise(t, router_ip(1), ra_bare(1800, 0, 0, true));
  REQUIRE(!t.h.net.ipv6_routers()[0].ip.is_any());
  CHECK(t.h.net.ipv6_source_for(remote).is_any());
  CHECK(t.h.net.ipv6_source_for(router_ip(1)) == t.ll()); // the link itself: fine
  fixed_buffer_pool<2048, 4> pool;
  auto sock = t.h.net.udp6_bind(5000);
  REQUIRE(sock.has_value());
  auto r = send6(*sock, pool, {remote, 4000}, 10);
  r.buffer.reset();
  REQUIRE(!r.status.has_value());
  CHECK(r.status.error() == io::error::address_unavailable);
  io::result<net::tcp6_stream> c = std::unexpected(io::error::closed);
  REQUIRE(t.n.run(connect6(t.h.net, {remote, 80}, &c)));
  CHECK(!c.has_value() && c.error() == io::error::address_unavailable);
  REQUIRE(global_up(t)); // with a global address: that one
  CHECK(t.h.net.ipv6_source_for(remote) ==
        io::ipv6_address::from_groups(0x2001, 0xdb8, 1, 0, 0, 0, 0, 2));
}

TEST_CASE("netstack-ipv6: in MLDv1 mode another listener's report cancels ours "
          "(RFC 2710 4, RFC 3810 8.2.1)") {
  lab t;
  joined(t);
  const std::size_t from = t.peer.captured.size();
  t.peer.send(mld_frame(io::ipv6_address::all_nodes(), query_msg({}, 10000, true)));
  advance(t.n, milliseconds(1));
  std::vector<std::byte> v1(24);
  v1[0] = std::byte{icmp6::type::mld_v1_report};
  v6::write_address(v1.data() + 8, mdns_group);
  const auto other = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x55);
  t.peer.send(mld_frame(mdns_group, v1, 1, true, other));
  advance(t.n, seconds(11));
  std::size_t ours = 0, sn = 0;
  for (std::size_t i = from; i < t.peer.captured.size(); ++i)
    if (auto s = decode(t.peer.captured[i]);
        s && s->icmp_type() == icmp6::type::mld_v1_report && s->h.source == t.ll()) {
      const auto g = v6::read_address(s->upper.data() + 8);
      ours += g == mdns_group ? 1 : 0;
      sn += g == io::ipv6_address::solicited_node(t.ll()) ? 1 : 0;
    }
  CHECK_EQ(ours, 0u);
  CHECK_EQ(sn, 1u); // the others are still answered
  CHECK_EQ(t.h.net.ipv6_stats()->bad_icmp, 0u);
}

TEST_CASE("netstack-ipv6: a router's redirects go with it (RFC 4861 6.3.5, 7.2.5)") {
  const auto better = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x77);
  const io::mac_address better_mac{{0x02, 0, 0, 0, 0, 0x77}};
  auto redirect = [&] {
    std::vector<std::byte> m(40);
    m[0] = std::byte{icmp6::type::redirect};
    v6::write_address(m.data() + 8, better);
    v6::write_address(m.data() + 24, remote);
    std::byte tlla[8];
    nd::write_link_layer_option(tlla, nd::option::target_link_layer, better_mac);
    m.insert(m.end(), tlla, tlla + 8);
    return m;
  };
  auto reply_macs = [](lab& t, std::size_t from) {
    std::vector<io::mac_address> r;
    for (std::size_t i = from; i < t.peer.captured.size(); ++i)
      if (auto s = decode(t.peer.captured[i]); s && s->icmp_type() == icmp6::type::echo_reply)
        r.push_back(s->dst_mac);
    return r;
  };
  for (const bool by_lifetime : {true, false}) {
    lab t;
    REQUIRE(t.link_local_up());
    t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                            io::ipv6_address::all_nodes(), ra_msg({prefix_opt{}})));
    REQUIRE(t.n.run_until([&] { return preferred(t.h, false); }, seconds(3)));
    const auto g = find_address(t.h, false)->address;
    t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), redirect()));
    advance(t.n, milliseconds(10));
    REQUIRE(t.h.net.ipv6_stats()->redirects == 1u);
    std::size_t from = t.peer.captured.size();
    t.peer.send(icmp6_frame(t.mac(), remote, g, echo_msg(1, 1), 60));
    advance(t.n, milliseconds(10));
    REQUIRE(reply_macs(t, from).size() == 1u);
    REQUIRE(reply_macs(t, from)[0] == better_mac);
    if (by_lifetime) {
      // The router leaves: nothing goes to the target it named.
      t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                              io::ipv6_address::all_nodes(), ra_msg({}, 0)));
      advance(t.n, milliseconds(10));
      from = t.peer.captured.size();
      t.peer.send(icmp6_frame(t.mac(), remote, g, echo_msg(1, 2), 60));
      advance(t.n, seconds(1));
      CHECK(reply_macs(t, from).empty());
      CHECK_EQ(t.h.net.ipv6_stats()->no_route, 1u);
    } else {
      // The target never answers its probes: NUD drops it, and the router is used again.
      advance(t.n, seconds(10));
      from = t.peer.captured.size();
      t.peer.send(icmp6_frame(t.mac(), remote, g, echo_msg(1, 2), 60));
      advance(t.n, milliseconds(10));
      const auto r = reply_macs(t, from);
      REQUIRE(r.size() == 1u);
      CHECK(r[0] == peer_mac);
    }
  }
}

namespace {
constexpr net::stack_limits wide_limits = [] {
  net::stack_limits l = v6_limits;
  l.ipv6_addresses = 8;
  l.ipv6_routers = 3;
  l.ipv6_prefixes = 6;
  return l;
}();
using wide_network = net::testing::basic_sim_network<256, wide_limits>;
} // namespace

TEST_CASE("netstack-ipv6: routers and on-link prefixes are counted by stack_limits; every "
          "prefix of an advertisement is taken") {
  basic_lab<wide_network> t;
  REQUIRE(t.link_local_up());
  for (std::uint16_t i = 1; i <= 3; ++i) {
    t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), router_ip(i),
                            io::ipv6_address::all_nodes(), ra_bare(1800)));
    advance(t.n, milliseconds(1));
  }
  std::size_t routers = 0;
  for (const auto& r : t.h.net.ipv6_routers())
    routers += r.ip.is_any() ? 0 : 1;
  CHECK_EQ(routers, 3u);
  std::vector<prefix_opt> ps;
  for (std::uint16_t i = 0; i < 6; ++i) {
    prefix_opt p;
    p.prefix = io::ipv6_address::from_groups(0x2001, 0xdb8, 0x10 + i, 0, 0, 0, 0, 0);
    ps.push_back(p);
  }
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                          io::ipv6_address::all_nodes(), ra_msg(ps)));
  advance(t.n, seconds(3));
  std::size_t global = 0;
  for (const auto& a : t.h.net.ipv6_addresses())
    global += a.state == net::v6::address_state::preferred && !a.address.is_link_local();
  CHECK_EQ(global, 6u);
  for (std::uint16_t i = 0; i < 6; ++i)
    CHECK(t.h.net.ipv6_on_link(
        io::ipv6_address::from_groups(0x2001, 0xdb8, 0x10 + i, 0, 0, 0, 0, 9)));
}

TEST_CASE("netstack-ipv6: an autonomous multicast prefix forms no address") {
  lab t;
  REQUIRE(t.link_local_up());
  prefix_opt p;
  p.prefix = io::ipv6_address::from_groups(0xff00, 0, 0, 0, 0, 0, 0, 0);
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                          io::ipv6_address::all_nodes(), ra_msg({p})));
  advance(t.n, seconds(3));
  CHECK(find_address(t.h, false) == nullptr);
  CHECK_EQ(t.h.net.ipv6_stats()->prefixes_ignored, 1u);
}

TEST_CASE("netstack-ipv6: a SYN to a group the host joined makes no connection "
          "(RFC 9293 MUST-57)") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  auto l = t.h.net.tcp6_listen(80);
  REQUIRE(l.has_value());
  REQUIRE(t.h.net.join_group6(mdns_group));
  const std::size_t from = t.peer.captured.size();
  tcp::segment s = syn6(41003);
  std::vector<std::byte> seg(tcp::header_length(s));
  tcp::write(seg, s, {}, {}, true);
  store_be16(seg.data() + 16, 0);
  store_be16(seg.data() + 16, ip::checksum_fold(ip::checksum_add(
                                  v6::pseudo_header_sum(peer_ll, mdns_group, v6::next::tcp,
                                                        static_cast<std::uint32_t>(seg.size())),
                                  seg)));
  t.peer.send(ipv6_frame(mcast_mac(mdns_group), peer_ll, mdns_group, v6::next::tcp, seg, 64));
  advance(t.n, milliseconds(1));
  CHECK(packets(t.peer, v6::next::tcp, from).empty());
}

TEST_CASE("netstack-ipv6: an ICMPv6 error quoting a packet to a group is ignored "
          "(RFC 4443 2.4 (d), RFC 5927)") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  auto sock = t.h.net.udp6_bind(5000);
  REQUIRE(sock.has_value());
  // What looks like our datagram from port 5000 to ff05::500.
  const auto g = app_group(0);
  const auto u = udp6_msg(t.ll(), g, 5000, 4000, 1300);
  std::vector<std::byte> quoted(v6::header_size + u.size());
  v6::header h;
  h.payload_length = static_cast<std::uint16_t>(u.size());
  h.next_header = v6::next::udp;
  h.hop_limit = 64;
  h.source = t.ll();
  h.destination = g;
  v6::write(quoted, h);
  std::memcpy(quoted.data() + v6::header_size, u.data(), u.size());
  const auto before = t.h.net.ipv6_stats()->errors_ignored;
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(),
                          error_msg(icmp6::type::packet_too_big, 0, 1280, quoted), 64));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_stats()->errors_ignored, before + 1);
  CHECK_EQ(t.h.net.ipv6_path_mtu(g), 1500);
  sock->close();
  advance(t.n, milliseconds(1));
}

TEST_CASE("netstack-ipv6: an advertisement's MTU outside 1280 to the link's MTU is ignored; "
          "one inside is taken (RFC 4861 6.3.4)") {
  lab t;
  REQUIRE(t.link_local_up());
  REQUIRE(t.h.net.ipv6_link_mtu() == 1500);
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                          io::ipv6_address::all_nodes(), ra_msg({}, 1800, 64, 1279)));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_link_mtu(), 1500);
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                          io::ipv6_address::all_nodes(), ra_msg({}, 1800, 64, 1501)));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_link_mtu(), 1500);
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                          io::ipv6_address::all_nodes(), ra_msg({}, 1800, 64, 1280)));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_link_mtu(), 1280);
}

TEST_CASE("netstack-ipv6: a router advertisement marks its sender a router (RFC 4861 6.3.4)") {
  lab t;
  REQUIRE(t.link_local_up());
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                          io::ipv6_address::all_nodes(), ra_msg({}, 1800)));
  advance(t.n, milliseconds(1));
  bool router = false;
  for (const auto& n : t.h.net.ipv6_neighbors())
    router = router || (n.ip == peer_ll && n.router);
  CHECK(router);
}

TEST_CASE("netstack-ipv6: the reports sent during DAD come from the unspecified address; once "
          "the link-local address is usable every group is reported again from it "
          "(RFC 3810 5.2.13)") {
  lab t;
  REQUIRE(t.link_local_up());
  advance(t.n, seconds(3));
  const auto sn = io::ipv6_address::solicited_node(t.ll());
  std::size_t during = 0, after = 0;
  for (const auto& f : t.peer.captured)
    if (auto s = decode(f); s && s->icmp_type() == icmp6::type::mld_v2_report)
      for (std::size_t at = 8; at + mld::record_size <= s->upper.size(); at += mld::record_size)
        if (v6::read_address(s->upper.data() + at + 4) == sn) {
          during += s->h.source.is_any() ? 1 : 0;
          after += s->h.source == t.ll() ? 1 : 0;
        }
  CHECK(during >= 1u);
  CHECK(after >= 1u);
}

namespace {
task<void> trickle(net::stack& st, buffer_pool& pool, network& n, int count) {
  auto l = st.tcp6_listen(7300);
  VTR_ASSERT(l.has_value());
  auto s = co_await l->accept();
  VTR_ASSERT(s.has_value());
  for (int i = 0; i < count; ++i) {
    auto b = pool.try_acquire();
    VTR_ASSERT(!b.empty());
    std::memset(b.append(100).data(), 't', 100);
    if (!(co_await io::write_all(*s, std::move(b))).status)
      co_return;
    co_await n.ex.sleep_for(seconds(1));
  }
  s->close();
}
task<void> drain(net::stack& st, io::ipv6_endpoint to, buffer_pool& pool, std::size_t* got) {
  auto s = co_await st.tcp6_connect(to);
  VTR_ASSERT(s.has_value());
  for (;;) {
    auto c = co_await s->read(pool.try_acquire());
    if (!c.status || *c.status == 0)
      break;
    *got += *c.status;
  }
  s->close();
}
} // namespace

TEST_CASE("netstack-ipv6: TCP's forward progress confirms its peer's reachability: no probes "
          "while data is acknowledged (RFC 4861 7.3.1)") {
  fixed_buffer_pool<2048, 32> wp, rp;
  network n(41);
  auto& a = n.add_host(1);
  auto& b = n.add_host(2);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  REQUIRE(n.run_until(
      [&] { return !a.net.ipv6_link_local().is_any() && !b.net.ipv6_link_local().is_any(); },
      seconds(10)));
  std::size_t got = 0;
  REQUIRE(n.run(
      both(trickle(a.net, wp, n, 120), drain(b.net, {a.net.ipv6_link_local(), 7300}, rp, &got))));
  CHECK_EQ(got, 12'000u);
  std::size_t probes = 0;
  for (const auto& s : peer.icmp(icmp6::type::neighbor_solicitation))
    probes += s.h.source == a.net.ipv6_link_local() && s.h.destination == b.net.ipv6_link_local();
  CHECK_EQ(probes, 0u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

// --- flow labels (RFC 6437, RFC 8200 3) and echo requests (RFC 4443 4.1) ----------------------

namespace {
struct pinged {
  bool done = false;
  io::completion<net::echo_reply> c{std::unexpected(io::error::closed), {}};
};
task<void> ping_into(net::stack& st, io::ipv6_address to, std::uint16_t id, std::uint16_t seq,
                     lease data, io::cancel_token t, pinged* out) {
  out->c = co_await st.ping(to, id, seq, std::move(data), t);
  out->done = true;
}
lease filled(buffer_pool& pool, std::size_t n, std::uint8_t seed) {
  auto l = pool.try_acquire();
  auto d = l.append(static_cast<std::uint32_t>(n));
  for (std::size_t i = 0; i < n; ++i)
    d[i] = static_cast<std::byte>((i * 7 + seed) & 0xff);
  return l;
}
std::vector<std::byte> echo_reply_msg(std::uint16_t id, std::uint16_t seq,
                                      std::span<const std::byte> data) {
  std::vector<std::byte> m(icmp6::header_size);
  icmp6::write_echo(m, icmp6::type::echo_reply, id, seq);
  m.insert(m.end(), data.begin(), data.end());
  return m;
}
// The frame with its IPv6 flow label set to `label`.
std::vector<std::byte> labelled(std::vector<std::byte> f, std::uint32_t label) {
  auto h = std::span(f).subspan(ethernet::header_size);
  h[1] = (h[1] & std::byte{0xf0}) | std::byte{static_cast<std::uint8_t>(label >> 16 & 0x0f)};
  h[2] = std::byte{static_cast<std::uint8_t>(label >> 8)};
  h[3] = std::byte{static_cast<std::uint8_t>(label)};
  return f;
}
task<void> connect6_quiet(net::stack& st, io::ipv6_endpoint to, io::cancel_token t) {
  (void)co_await st.tcp6_connect(to, t);
}
} // namespace

TEST_CASE("netstack-ipv6: TCP, UDP and echo flows carry a nonzero label, the keyed hash of "
          "their 5-tuple, the same on every packet (RFC 6437 3)") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  const auto me = t.ll();
  fixed_buffer_pool<2048, 8> pool;
  // UDP: two datagrams from one socket to one port share a label; another port has another.
  auto sock = t.h.net.udp6_bind(5000);
  REQUIRE(sock.has_value());
  for (const std::uint16_t port : {std::uint16_t{7}, std::uint16_t{7}, std::uint16_t{9}}) {
    auto r = send6(*sock, pool, {peer_ll, port}, 40);
    REQUIRE(r.status.has_value());
  }
  advance(t.n, milliseconds(5));
  auto u = udp_sent(t.peer);
  REQUIRE(u.size() == 3u);
  const std::uint32_t l7 = t.h.net.ipv6_flow_label(me, peer_ll, v6::next::udp, 5000, 7);
  CHECK(l7 != 0u);
  CHECK_EQ(u[0].h.flow_label, l7);
  CHECK_EQ(u[1].h.flow_label, l7);
  CHECK_EQ(u[2].h.flow_label, t.h.net.ipv6_flow_label(me, peer_ll, v6::next::udp, 5000, 9));
  CHECK(u[2].h.flow_label != l7);
  // TCP: the SYN and its retransmissions carry the connection's label.
  io::cancel_source stop;
  t.n.ex.spawn(connect6_quiet(t.h.net, {peer_ll, 80}, stop.token()));
  advance(t.n, seconds(4));
  std::vector<sent> syns;
  for (auto& f : t.peer.captured)
    if (auto s = decode(f); s && s->protocol == v6::next::tcp)
      syns.push_back(*s);
  REQUIRE(syns.size() >= 2u);
  const std::uint16_t sport = load_be16(syns[0].upper.data());
  const std::uint32_t lt = t.h.net.ipv6_flow_label(me, peer_ll, v6::next::tcp, sport, 80);
  CHECK(lt != 0u);
  for (const auto& s : syns)
    CHECK_EQ(s.h.flow_label, lt);
  stop.request_cancel();
  advance(t.n, milliseconds(1));
  // A reset for a segment to a closed port: the label of that flow.
  tcp::segment ack;
  ack.source_port = 4444;
  ack.destination_port = 81;
  ack.sequence = tcp::seq{1};
  ack.acknowledgment = tcp::seq{2};
  ack.flags = tcp::flag::ack;
  t.peer.captured.clear();
  t.peer.send(tcp6_frame(t, ack));
  advance(t.n, milliseconds(5));
  bool reset = false;
  for (auto& f : t.peer.captured)
    if (auto s = decode(f); s && s->protocol == v6::next::tcp) {
      reset = true;
      CHECK_EQ(s->h.flow_label, t.h.net.ipv6_flow_label(me, peer_ll, v6::next::tcp, 81, 4444));
    }
  CHECK(reset);
  // Echo: a reply is labelled by its identifier's flow, not with the request's label.
  t.peer.captured.clear();
  t.peer.send(labelled(icmp6_frame(t.mac(), peer_ll, me, echo_msg(7, 1, 16), 64), 0xabcde));
  t.peer.send(labelled(icmp6_frame(t.mac(), peer_ll, me, echo_msg(7, 2, 16), 64), 0x12345));
  advance(t.n, milliseconds(5));
  auto replies = t.peer.icmp(icmp6::type::echo_reply);
  REQUIRE(replies.size() == 2u);
  const std::uint32_t le = t.h.net.ipv6_flow_label(me, peer_ll, v6::next::icmp6, 7, 0);
  CHECK_EQ(replies[0].h.flow_label, le);
  CHECK_EQ(replies[1].h.flow_label, le);
  CHECK(le != 0xabcdeu);
}

TEST_CASE("netstack-ipv6: flow labels are uniform over 20 bits, never 0, and keyed by the "
          "stack's secret") {
  network n(7);
  auto& a = n.add_host(1);
  auto& b = n.add_host(2);
  const auto src = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 1);
  const auto dst = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 2);
  constexpr int samples = 4096;
  int ones[20]{};
  int same = 0, zero = 0;
  for (int i = 0; i < samples; ++i) {
    const auto sport = static_cast<std::uint16_t>(40000 + i);
    const std::uint32_t la = a.net.ipv6_flow_label(src, dst, v6::next::tcp, sport, 443);
    zero += la == 0;
    CHECK(la < (1u << 20));
    for (int bit = 0; bit < 20; ++bit)
      ones[bit] += (la >> bit) & 1;
    // Another secret, another label for the same flow (all but by chance, 1 in 2^20).
    same += la == b.net.ipv6_flow_label(src, dst, v6::next::tcp, sport, 443);
  }
  CHECK_EQ(zero, 0);
  CHECK(same <= 1);
  // Each bit set in about half: within 6 standard deviations (32) of 2048.
  for (int bit = 0; bit < 20; ++bit) {
    CHECK(ones[bit] > samples / 2 - 200);
    CHECK(ones[bit] < samples / 2 + 200);
  }
}

TEST_CASE("netstack-ipv6: received flow labels are ignored: UDP and TCP take any label") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  fixed_buffer_pool<2048, 4> pool;
  auto sock = t.h.net.udp6_bind(5000);
  REQUIRE(sock.has_value());
  for (std::uint32_t label : {0u, 0x1u, 0xfffffu, 0x5a5a5u}) {
    received6 got;
    t.n.ex.spawn(receive6(*sock, pool, &got));
    t.peer.send(labelled(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::udp,
                                    udp6_msg(peer_ll, t.ll(), 4000, 5000, 10), 64),
                         label));
    REQUIRE(t.n.run_until([&] { return got.done; }, seconds(1)));
    CHECK(got.c.status.has_value());
  }
  // A SYN with a label is answered by a SYN-ACK with ours.
  auto l = t.h.net.tcp6_listen(80);
  REQUIRE(l.has_value());
  tcp::segment syn;
  syn.source_port = 4444;
  syn.destination_port = 80;
  syn.sequence = tcp::seq{100};
  syn.flags = tcp::flag::syn;
  syn.window = 65535;
  t.peer.captured.clear();
  t.peer.send(labelled(tcp6_frame(t, syn), 0x77777));
  advance(t.n, milliseconds(5));
  bool syn_ack = false;
  for (auto& f : t.peer.captured)
    if (auto s = decode(f); s && s->protocol == v6::next::tcp) {
      syn_ack = true;
      CHECK_EQ(s->h.flow_label,
               t.h.net.ipv6_flow_label(t.ll(), peer_ll, v6::next::tcp, 80, 4444));
    }
  CHECK(syn_ack);
}

TEST_CASE("netstack-ipv6: a ping gets its reply: identifier, sequence, data and RTT; several "
          "wait at once (RFC 4443 4.1)") {
  network n(51);
  auto& a = n.add_host(1);
  auto& b = n.add_host(2);
  REQUIRE(n.run_until(
      [&] { return !a.net.ipv6_link_local().is_any() && !b.net.ipv6_link_local().is_any(); },
      seconds(10)));
  fixed_buffer_pool<2048, 4> pool;
  pinged p1, p2;
  n.ex.spawn(ping_into(a.net, b.net.ipv6_link_local(), 0x1234, 1, filled(pool, 100, 1), {}, &p1));
  n.ex.spawn(ping_into(a.net, b.net.ipv6_link_local(), 0x1234, 2, filled(pool, 30, 2), {}, &p2));
  REQUIRE(n.run_until([&] { return p1.done && p2.done; }, seconds(2)));
  for (auto* p : {&p1, &p2}) {
    REQUIRE(p->c.status.has_value());
    CHECK(p->c.status->source == b.net.ipv6_link_local());
    CHECK_EQ(p->c.status->identifier, 0x1234);
    CHECK(!p->c.status->truncated);
    CHECK(p->c.status->rtt > duration{});
    CHECK(p->c.status->rtt < milliseconds(10));
  }
  CHECK_EQ(p1.c.status->sequence, 1);
  CHECK_EQ(p2.c.status->sequence, 2);
  REQUIRE(p1.c.status->size == 100u);
  REQUIRE(p2.c.status->size == 30u);
  const auto want1 = filled(pool, 100, 1);
  CHECK(std::memcmp(p1.c.buffer.bytes().data(), want1.bytes().data(), 100) == 0);
  CHECK_EQ(b.net.ipv6_stats()->echo_replies, 2u);
}

TEST_CASE("netstack-ipv6: a ping takes only the reply from its destination with its "
          "identifier and sequence; to a group, any member's") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  fixed_buffer_pool<2048, 4> pool;
  pinged p;
  t.n.ex.spawn(ping_into(t.h.net, peer_ll, 9, 3, filled(pool, 20, 3), {}, &p));
  advance(t.n, milliseconds(5));
  auto req = t.peer.icmp(icmp6::type::echo_request);
  REQUIRE(req.size() == 1u);
  CHECK(req[0].h.source == t.ll());
  CHECK_EQ(req[0].h.hop_limit, 64);
  CHECK_EQ(req[0].h.flow_label, t.h.net.ipv6_flow_label(t.ll(), peer_ll, v6::next::icmp6, 9, 0));
  CHECK_EQ(load_be16(req[0].upper.data() + 4), 9);
  CHECK_EQ(load_be16(req[0].upper.data() + 6), 3);
  CHECK_EQ(icmp6::verify(t.ll(), peer_ll, req[0].upper), 0);
  const auto data = std::span(req[0].upper).subspan(icmp6::header_size);
  CHECK_EQ(data.size(), 20u);
  const auto other = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x98);
  // Another identifier, another sequence, another source: none is taken.
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), echo_reply_msg(10, 3, data), 64));
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), echo_reply_msg(9, 4, data), 64));
  t.peer.send(icmp6_frame(t.mac(), other, t.ll(), echo_reply_msg(9, 3, data), 64));
  advance(t.n, milliseconds(20));
  CHECK(!p.done);
  CHECK_EQ(t.h.net.pings_waiting(), 1u);
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), echo_reply_msg(9, 3, data), 64));
  REQUIRE(t.n.run_until([&] { return p.done; }, seconds(1)));
  CHECK_EQ(t.h.net.pings_waiting(), 0u);
  REQUIRE(p.c.status.has_value());
  CHECK(p.c.status->source == peer_ll);
  CHECK(p.c.status->rtt >= milliseconds(20));
  // To all nodes: the request goes with hop limit 1, and the first member's reply is taken.
  pinged g;
  t.peer.captured.clear();
  t.n.ex.spawn(ping_into(t.h.net, io::ipv6_address::all_nodes(), 9, 5, filled(pool, 8, 4), {}, &g));
  advance(t.n, milliseconds(5));
  req = t.peer.icmp(icmp6::type::echo_request);
  REQUIRE(req.size() == 1u);
  CHECK_EQ(req[0].h.hop_limit, 1);
  const auto gdata = std::span(req[0].upper).subspan(icmp6::header_size);
  t.peer.send(icmp6_frame(t.mac(), other, t.ll(), echo_reply_msg(9, 5, gdata), 64));
  REQUIRE(t.n.run_until([&] { return g.done; }, seconds(1)));
  REQUIRE(g.c.status.has_value());
  CHECK(g.c.status->source == other);
  CHECK_EQ(g.c.status->size, 8u);
  // A reply with more data than the lease holds: what fits, marked truncated.
  std::array<std::byte, 8> small{};
  auto sl = lease::borrow(small);
  sl.append(8);
  pinged tr;
  t.n.ex.spawn(ping_into(t.h.net, peer_ll, 9, 6, std::move(sl), {}, &tr));
  advance(t.n, milliseconds(5));
  const std::vector<std::byte> more(40, std::byte{0x33});
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), echo_reply_msg(9, 6, more), 64));
  REQUIRE(t.n.run_until([&] { return tr.done; }, seconds(1)));
  REQUIRE(tr.c.status.has_value());
  CHECK(tr.c.status->truncated);
  CHECK_EQ(tr.c.status->size, 8u);
  CHECK(tr.c.buffer.bytes()[7] == std::byte{0x33});
}

TEST_CASE("netstack-ipv6: a ping without an answer ends with its token; a large one goes in "
          "fragments") {
  network n(52);
  auto& a = n.add_host(1);
  auto& b = n.add_host(2);
  REQUIRE(n.run_until(
      [&] { return !a.net.ipv6_link_local().is_any() && !b.net.ipv6_link_local().is_any(); },
      seconds(10)));
  fixed_buffer_pool<4096, 4> pool;
  // Nobody there: no reply, until the token.
  const auto nobody = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x77);
  io::cancel_source stop;
  pinged p;
  n.ex.spawn(ping_into(a.net, nobody, 1, 1, filled(pool, 8, 0), stop.token(), &p));
  advance(n, seconds(5));
  CHECK(!p.done);
  stop.request_cancel();
  REQUIRE(n.run_until([&] { return p.done; }, seconds(1)));
  REQUIRE(!p.c.status.has_value());
  CHECK(p.c.status.error() == io::error::canceled);
  CHECK(!p.c.buffer.empty()); // the lease comes back
  CHECK_EQ(a.net.pings_waiting(), 0u);
  // 1800 bytes: past the link MTU each way (within what the hosts reassemble), sent and
  // answered in fragments, each with its flow's label.
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  pinged big;
  n.ex.spawn(ping_into(a.net, b.net.ipv6_link_local(), 2, 1, filled(pool, 1800, 5), {}, &big));
  REQUIRE(n.run_until([&] { return big.done; }, seconds(2)));
  REQUIRE(big.c.status.has_value());
  CHECK_EQ(big.c.status->size, 1800u);
  const auto want = filled(pool, 1800, 5);
  CHECK(std::memcmp(big.c.buffer.bytes().data(), want.bytes().data(), 1800) == 0);
  CHECK(a.net.ipv6_stats()->fragments_sent >= 2u);
  CHECK(b.net.ipv6_stats()->fragments_sent >= 2u);
  const auto al = a.net.ipv6_link_local(), bl = b.net.ipv6_link_local();
  const std::uint32_t la = a.net.ipv6_flow_label(al, bl, v6::next::icmp6, 2, 0);
  const std::uint32_t lb = b.net.ipv6_flow_label(bl, al, v6::next::icmp6, 2, 0);
  std::size_t fragments = 0;
  for (auto& f : peer.captured)
    if (auto s = decode(f); s && s->h.next_header == v6::next::fragment) {
      ++fragments;
      CHECK_EQ(s->h.flow_label, s->h.source == al ? la : lb);
    }
  CHECK(fragments >= 4u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv6: ping fails early without IPv6 or a source; a canceled token sends "
          "nothing") {
  net::testing::sim_network n4(53); // no IPv6 limits
  auto& h4 = n4.add_host(1);
  fixed_buffer_pool<2048, 2> pool;
  pinged p;
  n4.ex.spawn(ping_into(h4.net, peer_ll, 1, 1, filled(pool, 8, 0), {}, &p));
  REQUIRE(n4.run_until([&] { return p.done; }, seconds(1)));
  REQUIRE(!p.c.status.has_value());
  CHECK(p.c.status.error() == io::error::unsupported);
  p.c.buffer.reset();
  // Before the link-local address passes DAD there is no source.
  lab t;
  pinged early;
  t.n.ex.spawn(ping_into(t.h.net, peer_ll, 1, 1, filled(pool, 8, 0), {}, &early));
  REQUIRE(t.n.run_until([&] { return early.done; }, milliseconds(1)));
  REQUIRE(!early.c.status.has_value());
  CHECK(early.c.status.error() == io::error::address_unavailable);
  early.c.buffer.reset();
  REQUIRE(t.link_local_up());
  introduce(t); // the peer's address resolved: a request would leave at once
  io::cancel_source stop;
  stop.request_cancel();
  pinged c;
  t.peer.captured.clear();
  t.n.ex.spawn(ping_into(t.h.net, peer_ll, 1, 1, filled(pool, 8, 0), stop.token(), &c));
  advance(t.n, milliseconds(5));
  REQUIRE(c.done);
  CHECK(c.c.status.error() == io::error::canceled);
  CHECK_EQ(t.peer.count(icmp6::type::echo_request), 0u);
}
