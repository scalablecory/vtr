// Stack-level tests for the native stack's IPv6 core (decision 0043): the link-local
// address and duplicate address detection, router discovery and SLAAC, address lifetimes,
// neighbor discovery and unreachability detection, MLDv2 reports, ICMPv6 echo, redirects,
// and that a stack without IPv6 limits ignores IPv6 entirely. A raw peer on the simulated
// segment crafts frames and captures what the stack sends.
//
// This header holds what the test files of netstack_ipv6_test share: the raw peer, frame
// and message builders, the lab and the helpers several sections use. The sections (each
// opens with a "// --- " banner) are in:
//   ipv6_test_nd.cpp      link-local address and DAD; neighbor discovery; routers, timers,
//                         resolution (RFC 4861)
//   ipv6_test_slaac.cpp   routers and SLAAC; DHCPv6 flags; address autoconfiguration
//                         (RFC 4862)
//   ipv6_test_mld.cpp     MLD; MLDv2 listener (RFC 3810)
//   ipv6_test_udp.cpp     acceptance and pay-for-use; UDP over IPv6; flow labels and echo
//                         requests
//   ipv6_test_tcp.cpp     TCP over IPv6; SYN cookies and the connection index
//   netstack_ipv6_room_test.cpp  who gives way when the table or the memory is full
//   ipv6_test_icmp.cpp    ICMPv6 errors and path MTU; reassembly; errors the host sends
//   ipv6_test_groups.cpp  group table, address lifetimes and sources (phase 9 review)
// `tools/check.py list "netstack-ipv6: <words>"` finds a case by name.
#pragma once

#include <vtr/net/testing/sim_network.hpp>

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
using network = net::testing::limited_sim_network<net::testing::with_ipv6, v6_limits>;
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
inline std::optional<sent> decode(const std::vector<std::byte>& f) {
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

inline task<void> capture(raw_peer& p) {
  while (!p.stop.requested()) {
    auto r = co_await p.port.receive(p.pool.try_acquire(), p.stop.token());
    if (!r.status)
      co_return;
    auto b = r.buffer.bytes();
    p.captured.emplace_back(b.begin(), b.end());
  }
}

// An IPv6 frame from the peer carrying `upper` after a header with `next`.
inline std::vector<std::byte> ipv6_frame(io::mac_address dst_mac, const io::ipv6_address& src,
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
inline std::vector<std::byte> icmp6_frame(io::mac_address dst_mac, const io::ipv6_address& src,
                                          const io::ipv6_address& dst, std::vector<std::byte> msg,
                                          std::uint8_t hop = 255) {
  msg[2] = msg[3] = std::byte{0};
  icmp6::seal(src, dst, msg);
  return ipv6_frame(dst_mac, src, dst, v6::next::icmp6, msg, hop);
}
inline io::mac_address mcast_mac(const io::ipv6_address& g) {
  return io::mac_address::for_ipv6_multicast(g);
}
// An MLD message from the peer's link-local address, behind a hop-by-hop Router Alert
// unless `alert` is false (RFC 3810 5).
inline std::vector<std::byte> mld_frame(const io::ipv6_address& dst, std::vector<std::byte> msg,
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
inline std::vector<std::byte> query_msg(const io::ipv6_address& group,
                                        std::uint16_t max_response_ms, bool v1 = false,
                                        std::vector<io::ipv6_address> sources = {}) {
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

inline std::vector<std::byte> na_msg(const io::ipv6_address& target, bool solicited,
                                     bool override_flag, bool router = false,
                                     const io::mac_address& lla = peer_mac) {
  std::vector<std::byte> m(32);
  m.resize(nd::write_na(m, target, solicited, override_flag, lla));
  if (router)
    m[4] |= std::byte{0x80};
  return m;
}
inline std::vector<std::byte> ns_msg(const io::ipv6_address& target, bool with_slla) {
  std::vector<std::byte> m(32);
  m.resize(nd::write_ns(m, target, with_slla ? &peer_mac : nullptr));
  return m;
}
inline std::vector<std::byte> echo_msg(std::uint16_t id, std::uint16_t seq, std::size_t data = 8) {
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
inline std::vector<std::byte> ra_msg(std::vector<prefix_opt> prefixes,
                                     std::uint16_t router_lifetime = 1800,
                                     std::uint8_t hop_limit = 0, std::uint32_t mtu = 0,
                                     std::uint32_t reachable_ms = 0) {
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

inline const net::v6::address_slot* find_address(host& h, bool link_local) {
  for (const auto& a : h.net.ipv6_addresses())
    if (a.state != net::v6::address_state::unused && a.address.is_link_local() == link_local)
      return &a;
  return nullptr;
}
inline bool preferred(host& h, bool link_local) {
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

// DAD solicitations the peer saw for `target`.
inline std::size_t dad_solicitations(const raw_peer& p, const io::ipv6_address& target) {
  std::size_t n = 0;
  for (const auto& s : p.icmp(icmp6::type::neighbor_solicitation))
    n += s.h.source.is_any() && v6::read_address(s.upper.data() + 8) == target ? 1 : 0;
  return n;
}

// A UDP datagram from the peer, its checksum over the IPv6 pseudo-header.
inline std::vector<std::byte> udp6_msg(const io::ipv6_address& src, const io::ipv6_address& dst,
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

// A receive's completion; the code a thrown failure carried (a close: state_conflict), with
// an empty lease.
struct received6 {
  bool done = false;
  io::completion<io::datagram_info<io::ipv6_endpoint>> c{std::unexpected(io::error::closed), {}};
};
inline task<void> receive6(net::udp6_socket& s, buffer_pool& pool, received6* out) {
  try {
    out->c = co_await s.receive_from(pool.try_acquire());
  } catch (const vtr::failure& f) {
    out->c = {std::unexpected(f.code()), {}};
  }
  out->done = true;
}
// The kind a failure names, for the cases that check one ("other" for the rest).
inline const char* thrown_kind(const vtr::failure& f) noexcept;
// A send of `n` bytes (it completes at once): its completion, or the code it threw with an
// empty lease; `kind`, when given, gets the thrown kind's name ("" for none).
inline io::completion<std::size_t> send6(net::udp6_socket& s, buffer_pool& pool,
                                         io::ipv6_endpoint to, std::size_t n,
                                         const char** kind = nullptr) {
  auto l = pool.try_acquire();
  std::memset(l.append(static_cast<std::uint32_t>(n)).data(), 0x7e, n);
  const char* thrown = "";
  io::completion<std::size_t> r{std::unexpected(io::error::closed), {}};
  try {
    r = s.send_to(std::move(l), to).await_resume();
  } catch (const vtr::failure& f) {
    r = {std::unexpected(f.code()), {}};
    thrown = thrown_kind(f);
  }
  if (kind != nullptr)
    *kind = thrown;
  return r;
}
inline std::vector<sent> udp_sent(const raw_peer& p) {
  std::vector<sent> r;
  for (auto& f : p.captured)
    if (auto s = decode(f); s && s->protocol == v6::next::udp)
      r.push_back(*s);
  return r;
}

inline task<void> both(task<void> a, task<void> b) {
  co_await when_all(std::move(a), std::move(b));
}
// The connect's stream, its value (canceled, no_buffer_space) or the code it threw; `kind`,
// when given, gets the thrown kind's name ("" for none).
inline const char* thrown_kind(const vtr::failure& f) noexcept {
  if (dynamic_cast<const vtr::connection_failure*>(&f) != nullptr)
    return "connection_failure";
  if (dynamic_cast<const vtr::invalid_argument*>(&f) != nullptr)
    return "invalid_argument";
  if (dynamic_cast<const vtr::state_conflict*>(&f) != nullptr)
    return "state_conflict";
  return "other";
}
inline task<void> connect6(net::stack& st, io::ipv6_endpoint to, io::result<net::tcp6_stream>* out,
                           const char** kind = nullptr) {
  const char* thrown = "";
  try {
    *out = co_await st.tcp6_connect(to);
  } catch (const vtr::failure& f) {
    *out = std::unexpected(f.code());
    thrown = thrown_kind(f);
  }
  if (kind != nullptr)
    *kind = thrown;
}

// An ICMPv6 error quoting `packet` (from its IPv6 header), checksum left to icmp6_frame.
inline std::vector<std::byte> error_msg(std::uint8_t type, std::uint8_t code, std::uint32_t word,
                                        std::span<const std::byte> packet) {
  std::vector<std::byte> m(icmp6::header_size + icmp6::max_error_size);
  m.resize(icmp6::write_error(m, type, code, word, packet));
  return m;
}
// The IPv6 packets (from their header) the peer saw with upper protocol `proto`, from
// capture index `from` on.
inline std::vector<std::vector<std::byte>> packets(const raw_peer& p, std::uint8_t proto,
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
inline std::vector<std::byte> tcp6_frame(lab& t, const tcp::segment& s) {
  std::vector<std::byte> seg(tcp::header_length(s));
  tcp::write(seg, s, {}, {}, true);
  store_be16(seg.data() + 16, 0);
  store_be16(seg.data() + 16, ip::checksum_fold(ip::checksum_add(
                                  v6::pseudo_header_sum(peer_ll, t.ll(), v6::next::tcp,
                                                        static_cast<std::uint32_t>(seg.size())),
                                  seg)));
  return ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::tcp, seg, 64);
}
inline task<void> accept_and_send(net::tcp6_listener& l, buffer_pool& pool, std::size_t n,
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
inline std::vector<std::byte> open_unacked(lab& t, net::tcp6_listener& l, buffer_pool& pool,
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
inline void introduce(lab& t) {
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::solicited_node(t.ll())), peer_ll,
                          io::ipv6_address::solicited_node(t.ll()), ns_msg(t.ll(), true)));
  advance(t.n, milliseconds(1));
}

// A fragment from the peer to the host: bytes [offset, offset + data) of a fragmentable part
// whose first header is `next`.
inline std::vector<std::byte> frag_frame(lab& t, std::uint8_t next, std::size_t offset, bool more,
                                         std::uint32_t id, std::span<const std::byte> data,
                                         const io::ipv6_address& dst = {}) {
  std::vector<std::byte> p(v6::fragment_header_size + data.size());
  v6::write_fragment_header(p, next, static_cast<std::uint16_t>(offset / 8), more, id);
  std::memcpy(p.data() + v6::fragment_header_size, data.data(), data.size());
  return ipv6_frame(t.mac(), peer_ll, dst.is_any() ? t.ll() : dst, v6::next::fragment, p, 64);
}
// An echo request with `n` bytes of data, checksummed, from the peer to the host.
inline std::vector<std::byte> echo_request(lab& t, std::size_t n) {
  auto m = echo_msg(7, 1, n);
  for (std::size_t i = icmp6::header_size; i < m.size(); ++i)
    m[i] = std::byte(i);
  icmp6::seal(peer_ll, t.ll(), m);
  return m;
}

// A packet as the host would have sent it, from its link-local address to `dst`: an echo
// reply, or a UDP datagram from `sport`. What an error from the path quotes.
inline std::vector<std::byte> ours(lab& t, const io::ipv6_address& dst, std::uint8_t proto,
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

inline io::ipv6_address router_ip(std::uint16_t n) {
  return io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0xa0 + n);
}
// A router advertisement with only the header fields and, if asked, the peer's link-layer
// address.
inline std::vector<std::byte> ra_bare(std::uint16_t lifetime, std::uint32_t reachable_ms = 0,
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
inline void advertise(lab& t, const io::ipv6_address& from, std::vector<std::byte> m) {
  const auto all = io::ipv6_address::all_nodes();
  t.peer.send(icmp6_frame(mcast_mac(all), from, all, std::move(m)));
  advance(t.n, milliseconds(1));
}
// Neighbor solicitations the peer saw for `target`, from capture index `from` on.
inline std::vector<sent> solicitations(const raw_peer& p, const io::ipv6_address& target,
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
inline std::uint64_t secret_salt = 0;
inline void salted(net::stack_config& c) { c.secret.k1 ^= secret_salt; }
inline std::size_t routers(lab& t) {
  std::size_t n = 0;
  for (const auto& r : t.h.net.ipv6_routers())
    n += r.ip.is_any() ? 0 : 1;
  return n;
}

// A global address (2001:db8:1::2/64) in use, so packets beyond a router have a source
// (a link-local one does not leave the link, RFC 4291 2.5.6).
inline bool global_up(lab& t) {
  const auto a = io::ipv6_address::from_groups(0x2001, 0xdb8, 1, 0, 0, 0, 0, 2);
  return t.h.net.add_ipv6_address(a, 64) &&
         t.n.run_until([&] { return t.h.net.find_ipv6_address(a)->usable(); }, seconds(3));
}

const io::ipv6_address mdns_group = io::ipv6_address::from_groups(0xff02, 0, 0, 0, 0, 0, 0, 0xfb);
// A lab whose host is in ff02::fb, its join reports done.
inline void joined(lab& t) {
  REQUIRE(t.link_local_up());
  REQUIRE(t.h.net.join_group6(mdns_group));
  advance(t.n, seconds(3));
}

// A TCP segment from the peer's link-local address to the host's.
inline void send_tcp6(lab& t, tcp::segment s, std::span<const std::byte> payload = {}) {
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
inline std::vector<tcp::segment> tcp6_to(const raw_peer& p, std::uint16_t dport,
                                         std::size_t from = 0) {
  std::vector<tcp::segment> r;
  for (std::size_t i = from; i < p.captured.size(); ++i)
    if (auto s = decode(p.captured[i]); s && s->protocol == v6::next::tcp)
      if (auto seg = tcp::parse(s->upper, {}, {}, false); seg && seg->destination_port == dport)
        r.push_back(*seg);
  return r;
}
inline tcp::segment syn6(std::uint16_t sport) {
  tcp::segment s;
  s.source_port = sport;
  s.destination_port = 80;
  s.sequence = tcp::seq{7000};
  s.flags = tcp::flag::syn;
  s.window = 65535;
  s.mss = 1400;
  return s;
}
inline tcp::segment ack6(std::uint16_t sport, tcp::seq seq, tcp::seq ack) {
  tcp::segment a;
  a.source_port = sport;
  a.destination_port = 80;
  a.sequence = seq;
  a.acknowledgment = ack;
  a.flags = tcp::flag::ack;
  a.window = 8192;
  return a;
}
} // namespace
