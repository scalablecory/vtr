// Stack-level tests for the IPv4 layer and the TCP slot handling over it: option handling,
// fragment reassembly, ICMP errors, path MTU, IGMP and ARP address defense, SYN eviction,
// cookies, offload, backlogs and configuration (the sections below). A raw peer on the
// simulated segment crafts frames and captures replies.
//
// This header holds what the test files of netstack_ipv4_test share: the raw peer, frame
// builders, the router and the helpers several sections use. The sections (each opens with
// a "// --- " banner) are in:
//   ipv4_test_udp.cpp       UDP demultiplexing; fragments and reassembly
//   ipv4_test_icmp.cpp      ICMP errors to sockets and connections; ICMP replies, broadcast
//                           forms and redirects; echo requests
//   ipv4_test_pmtu.cpp      path MTU
//   ipv4_test_tcp.cpp       SYN eviction, offload, accept backlogs and connection slots
//   netstack_room_test.cpp  who gives way when the table or the memory is full
//   ipv4_test_config.cpp    configuration; RFC 791, 792 and 1122 rows; RFC 9293 3.9 rows
//   netstack_arp_test.cpp   address defence; ARP and address conflicts
//   netstack_igmp_test.cpp  IGMPv3 and its older-querier modes; multicast reception
// `tools/check.py list "netstack-ipv4: <words>"` finds a case by name.
#pragma once

#include <vtr/net/testing/sim_network.hpp>

#include <cstring>
#include <vector>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/net/detail/stack_internal.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/udp/udp.hpp>

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;
using net::testing::sim_network;

namespace {
const io::mac_address peer_mac{{0x02, 0, 0, 0, 0, 0x99}};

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
  // Frames of `ethertype` (and IP protocol `proto`, if nonzero) captured so far.
  std::size_t count(std::uint16_t ethertype, std::uint8_t proto = 0, int type = -1) const {
    std::size_t n = 0;
    for (auto& f : captured) {
      if (f.size() < 14 || load_be16(f.data() + 12) != ethertype)
        continue;
      if (proto && (f.size() < 34 || std::to_integer<std::uint8_t>(f[23]) != proto))
        continue;
      if (type >= 0) {
        const std::size_t ihl = (std::to_integer<std::size_t>(f[14]) & 0xf) * 4;
        if (f.size() <= 14 + ihl || std::to_integer<int>(f[14 + ihl]) != type)
          continue;
      }
      ++n;
    }
    return n;
  }
};

inline task<void> capture(raw_peer& p) {
  while (!p.stop.requested()) {
    auto r = co_await p.port.receive(p.pool.try_acquire(), p.stop.token());
    if (!r.status)
      co_return;
    auto b = r.buffer.bytes();
    p.captured.emplace_back(b.begin(), b.end());
  }
}

// An IPv4 frame from the peer (10.0.0.99) to `dst` carrying `payload`, with the given
// fragment fields and options.
inline std::vector<std::byte> ipv4_frame(io::mac_address dst_mac, io::ipv4_address dst,
                                         std::uint8_t proto, std::span<const std::byte> payload,
                                         std::uint16_t id = 1, std::uint16_t frag_off8 = 0,
                                         bool more = false,
                                         std::span<const std::byte> options = {}) {
  const std::size_t hl = 20 + options.size();
  std::vector<std::byte> f(14 + hl + payload.size());
  ethernet::write(f, {dst_mac, peer_mac, ethernet::type_ipv4});
  auto ipb = std::span(f).subspan(14);
  ipb[0] = std::byte(static_cast<std::uint8_t>(0x40 | (hl / 4)));
  store_be16(ipb.data() + 2, static_cast<std::uint16_t>(hl + payload.size()));
  store_be16(ipb.data() + 4, id);
  store_be16(ipb.data() + 6, static_cast<std::uint16_t>((more ? 0x2000 : 0) | frag_off8));
  ipb[8] = std::byte{64};
  ipb[9] = std::byte{proto};
  store_be32(ipb.data() + 12, addr(99).value);
  store_be32(ipb.data() + 16, dst.value);
  if (!options.empty())
    std::memcpy(ipb.data() + 20, options.data(), options.size());
  store_be16(ipb.data() + 10, ip::checksum(ipb.first(hl)));
  std::memcpy(ipb.data() + hl, payload.data(), payload.size());
  return f;
}

inline std::vector<std::byte> udp_datagram(io::ipv4_address dst, std::uint16_t dport, std::size_t n,
                                           int seed, std::uint16_t sport = 4000) {
  std::vector<std::byte> d(udp::header_size + n);
  for (std::size_t i = 0; i < n; ++i)
    d[udp::header_size + i] =
        static_cast<std::byte>((i * 13 + static_cast<std::size_t>(seed)) & 0xff);
  udp::finish(d, sport, dport, addr(99), dst);
  return d;
}

// Answers the stack's ARP requests for 10.0.0.99 so its replies leave.
inline std::vector<std::byte> arp_reply_to(io::mac_address host_mac, io::ipv4_address host_ip) {
  std::vector<std::byte> arp(60);
  ethernet::write(arp, {host_mac, peer_mac, ethernet::type_arp});
  ethernet::write_arp(std::span(arp).subspan(14),
                      {ethernet::arp_op::reply, peer_mac, addr(99), host_mac, host_ip});
  return arp;
}

// Advances virtual time by `d` even when nothing else is scheduled, running everything due.
inline void advance(sim_network& n, duration d) {
  const instant until = n.w.now() + d;
  n.w.at(until, [] {});
  n.run_until([&] { return n.w.now() >= until; }, d + seconds(1));
}

// One datagram's bytes into `out`; nothing for a value, or for a receive the socket's
// close ended (state_conflict: the test's teardown).
inline task<void> receive_one(net::udp_socket& s, buffer_pool& pool, std::vector<std::byte>* out) {
  try {
    auto r = co_await s.receive_from(pool.try_acquire());
    if (r.status) {
      auto b = r.buffer.bytes();
      out->assign(b.begin(), b.end());
    }
  } catch (const vtr::state_conflict&) {
  }
}

// Lowers the host's path MTU to the peer to 576 by an ICMP "fragmentation needed" about a
// UDP datagram from its port 5353 (which must be bound: UDP errors need no window check).
inline void lower_path_to_peer(sim_network& n, raw_peer& peer, net::testing::sim_host& h) {
  std::vector<std::byte> body(8 + 28);
  body[0] = std::byte{ip::icmp::dest_unreachable};
  body[1] = std::byte{ip::icmp::fragmentation_needed};
  store_be16(body.data() + 6, 300);
  auto q = std::span(body).subspan(8);
  q[0] = std::byte{0x45};
  store_be16(q.data() + 2, 1500);
  store_be16(q.data() + 6, 0x4000);
  q[8] = std::byte{64};
  q[9] = std::byte{ip::proto::udp};
  store_be32(q.data() + 12, addr(2).value);
  store_be32(q.data() + 16, addr(99).value);
  store_be16(q.data() + 20, 5353);
  store_be16(q.data() + 22, 9);
  store_be16(body.data() + 2, ip::checksum(body));
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, body));
  advance(n, milliseconds(1));
}

inline task<void> send_to_closed(net::udp_socket& s, buffer_pool& pool, io::ipv4_endpoint to) {
  auto l = pool.try_acquire();
  l.append(4);
  (void)co_await s.send_to(std::move(l), to);
}

// The connect's code: its value (canceled, no_buffer_space), the code it threw (a refused
// or timed-out connect throws connection_failure), or none.
inline task<void> connect_expect(net::stack& st, io::ipv4_endpoint to, io::error* out) {
  io::error code{};
  try {
    auto s = co_await st.tcp_connect(to);
    code = s ? io::error{} : s.error();
  } catch (const vtr::failure& f) {
    code = f.code();
  }
  *out = code;
}

// A router joining 10.0.0.0/24 and 10.0.1.0/24 (gateway .254 on each) on the shared segment.
// Datagrams longer than `mtu` are not forwarded: with `icmp`, the source gets "fragmentation
// needed" with next-hop MTU `reported` (0 is a router older than RFC 1191); without it the
// path is a black hole. Hosts' MACs are 02:00:00:00:00:<last octet>.
const io::mac_address router_mac{{0x02, 0, 0, 0, 0, 0xfe}};
inline io::ipv4_address far(std::uint8_t d) { return io::ipv4_address::from_octets(10, 0, 1, d); }

struct router {
  sim::packet_port port;
  fixed_buffer_pool<2048, 64> pool;
  std::uint16_t mtu, reported;
  bool icmp;
  std::uint64_t forwarded = 0, dropped = 0, icmp_sent = 0;
  std::uint16_t largest_forwarded = 0; // since reset_largest()
  // An AQM that marks every `mark_every`th ECN-capable packet CE (RFC 3168 5); 0: never.
  std::uint32_t mark_every = 0;
  std::uint64_t ect_seen = 0, not_ect_tcp = 0, marked = 0;
  io::cancel_source stop;
  sim_network* n;
  router(sim_network& net, std::uint16_t m, bool i)
      : port(net.seg, router_mac), mtu(m), reported(m), icmp(i), n(&net) {
    net.ex.spawn(route(*this));
  }
  router(const router&) = delete;
  router& operator=(const router&) = delete;
  ~router() {
    stop.request_cancel();
    advance(*n, milliseconds(1));
  }
  static task<void> route(router& r) {
    while (!r.stop.requested()) {
      auto f = co_await r.port.receive(r.pool.try_acquire(), r.stop.token());
      if (!f.status)
        co_return;
      r.on_frame(f.buffer.bytes());
    }
  }

  static io::mac_address mac_of(io::ipv4_address a) {
    return {{0x02, 0, 0, 0, 0, static_cast<std::uint8_t>(a.value & 0xff)}};
  }
  static io::ipv4_address gateway_for(io::ipv4_address a) { return {(a.value & ~0xffu) | 254}; }
  void send(std::span<const std::byte> f) {
    auto l = pool.try_acquire();
    std::memcpy(l.append(static_cast<std::uint32_t>(f.size())).data(), f.data(), f.size());
    (void)port.try_transmit(std::move(l));
  }
  void on_frame(std::span<const std::byte> f) {
    auto eh = ethernet::parse(f);
    if (!eh || eh->source == router_mac)
      return;
    if (eh->type == ethernet::type_arp) {
      auto a = ethernet::parse_arp(f.subspan(ethernet::header_size));
      if (!a || a->op != ethernet::arp_op::request || (a->target_ip.value & 0xff) != 254)
        return;
      std::vector<std::byte> r(60);
      ethernet::write(r, {a->sender_mac, router_mac, ethernet::type_arp});
      ethernet::write_arp(
          std::span(r).subspan(ethernet::header_size),
          {ethernet::arp_op::reply, router_mac, a->target_ip, a->sender_mac, a->sender_ip});
      send(r);
      return;
    }
    if (eh->type != ethernet::type_ipv4 || eh->destination != router_mac || f.size() < 34)
      return;
    auto ipb = f.subspan(ethernet::header_size);
    const std::size_t ihl = (std::to_integer<std::size_t>(ipb[0]) & 0xf) * 4;
    const std::uint16_t len = load_be16(ipb.data() + 2);
    const io::ipv4_address src{load_be32(ipb.data() + 12)}, dst{load_be32(ipb.data() + 16)};
    if (len > mtu) {
      ++dropped;
      if (icmp && (load_be16(ipb.data() + 6) & 0x4000) != 0) { // DF
        std::vector<std::byte> body(8 + ihl + 8);
        body[0] = std::byte{ip::icmp::dest_unreachable};
        body[1] = std::byte{ip::icmp::fragmentation_needed};
        store_be16(body.data() + 6, reported);
        std::memcpy(body.data() + 8, ipb.data(), ihl + 8);
        store_be16(body.data() + 2, ip::checksum(body));
        send(icmp_frame(src, body));
        ++icmp_sent;
      }
      return;
    }
    std::vector<std::byte> out(f.begin(), f.begin() + ethernet::header_size + len);
    ethernet::write(out, {mac_of(dst), router_mac, ethernet::type_ipv4});
    auto h = std::span(out).subspan(ethernet::header_size, ihl);
    h[8] = std::byte(std::to_integer<std::uint8_t>(h[8]) - 1); // TTL
    const auto tos = std::to_integer<std::uint8_t>(h[1]);
    if ((tos & 3) == 1 || (tos & 3) == 2) {
      if (mark_every && ++ect_seen % mark_every == 0) {
        h[1] = std::byte(static_cast<std::uint8_t>(tos | 3)); // CE
        ++marked;
      }
    } else if (std::to_integer<std::uint8_t>(h[9]) == ip::proto::tcp) {
      ++not_ect_tcp;
    }
    store_be16(h.data() + 10, 0);
    store_be16(h.data() + 10, ip::checksum(h));
    send(out);
    ++forwarded;
    largest_forwarded = std::max(largest_forwarded, len);
  }
  // An ICMP message from the gateway on `to`'s side.
  std::vector<std::byte> icmp_frame(io::ipv4_address to, std::span<const std::byte> body) const {
    std::vector<std::byte> f(14 + 20 + body.size());
    ethernet::write(f, {mac_of(to), router_mac, ethernet::type_ipv4});
    auto ipb = std::span(f).subspan(14);
    ipb[0] = std::byte{0x45};
    store_be16(ipb.data() + 2, static_cast<std::uint16_t>(20 + body.size()));
    ipb[8] = std::byte{64};
    ipb[9] = std::byte{ip::proto::icmp};
    store_be32(ipb.data() + 12, gateway_for(to).value);
    store_be32(ipb.data() + 16, to.value);
    store_be16(ipb.data() + 10, ip::checksum(ipb.first(20)));
    std::memcpy(ipb.data() + 20, body.data(), body.size());
    return f;
  }
};

// Host 10.0.0.1 (index 0) and host 10.0.1.2 (index 1), each behind the router.
inline void add_routed_hosts(sim_network& n) {
  n.add_host(1, ip::interface_config{addr(1), 24, addr(254)});
  n.add_host(2, ip::interface_config{far(2), 24, far(254)});
}

inline task<void> accept_into(net::tcp_listener& l, net::tcp_stream* out) {
  auto s = co_await l.accept();
  if (s)
    *out = std::move(*s);
}
// Connects, leaving `out` invalid when the connect failed (thrown or a value).
inline task<void> connect_into(net::stack& st, io::ipv4_endpoint to, net::tcp_stream* out) {
  try {
    auto s = co_await st.tcp_connect(to);
    if (s)
      *out = std::move(*s);
  } catch (const vtr::connection_failure&) { // the caller checks out->valid()
  }
}
inline task<void> write_bytes(net::tcp_stream& s, std::size_t total) {
  fixed_buffer_pool<2048, 16> pool;
  for (std::size_t sent = 0; sent < total;) {
    auto buf = pool.try_acquire();
    buf.append(static_cast<std::uint32_t>(std::min<std::size_t>(1400, total - sent)));
    auto w = co_await io::write_all(s, std::move(buf));
    if (!w.status)
      co_return;
    sent += *w.status;
  }
}
inline task<void> read_bytes(net::tcp_stream& s, std::size_t total, std::size_t* got) {
  fixed_buffer_pool<2048, 16> pool;
  while (*got < total) {
    auto r = co_await s.read(pool.try_acquire());
    if (!r.status || *r.status == 0)
      co_return;
    *got += *r.status;
  }
}
// Connects host 0 to host 1 port 80 through the router.
inline task<void> open_pair(sim_network& n, net::tcp_stream* client, net::tcp_stream* server) {
  auto l = n.hosts[1]->net.tcp_listen(80);
  co_await when_all(accept_into(l, server), connect_into(n.hosts[0]->net, {far(2), 80}, client));
}
// Sends `total` bytes from client to server; `got` counts what arrived.
inline task<void> push(net::tcp_stream& client, net::tcp_stream& server, std::size_t total,
                       std::size_t* got) {
  co_await when_all(write_bytes(client, total), read_bytes(server, total, got));
}

inline std::vector<std::byte> syn_frame(io::mac_address to_mac, io::ipv4_address to,
                                        std::uint16_t sport, std::uint32_t seq,
                                        std::uint16_t dport = 80) {
  tcp::segment s;
  s.source_port = sport;
  s.destination_port = dport;
  s.sequence = tcp::seq{seq};
  s.flags = tcp::flag::syn;
  s.window = 8192;
  s.mss = 1460;
  std::vector<std::byte> seg(tcp::header_length(s));
  tcp::write(seg, s, addr(99), to);
  return ipv4_frame(to_mac, to, ip::proto::tcp, seg, sport);
}

struct capture_sink {
  std::vector<std::vector<std::byte>> frames;
  static io::result<void> transmit(void* ctx, vtr::lease f, std::uint32_t) noexcept {
    auto b = f.bytes();
    static_cast<capture_sink*>(ctx)->frames.emplace_back(b.begin(), b.end());
    return {};
  }
};
struct fixed_clock {
  instant now() const noexcept { return instant{1'000'000'000}; }
};

inline std::vector<std::byte> tcp_frame(io::mac_address to_mac, io::ipv4_address to,
                                        std::uint16_t sport, std::uint32_t seq, std::uint32_t ack,
                                        std::uint8_t flags, std::uint16_t window = 8192,
                                        std::uint16_t dport = 80,
                                        std::span<const std::byte> data = {}) {
  tcp::segment s;
  s.source_port = sport;
  s.destination_port = dport;
  s.sequence = tcp::seq{seq};
  s.acknowledgment = tcp::seq{ack};
  s.flags = flags;
  s.window = window;
  s.payload = data;
  std::vector<std::byte> seg(tcp::header_length(s) + data.size());
  tcp::write(seg, s, addr(99), to);
  return ipv4_frame(to_mac, to, ip::proto::tcp, seg, sport);
}
// Completes a handshake from port `sport`; returns the server's ISN + 1.
inline std::uint32_t handshake(sim_network& n, raw_peer& peer, net::testing::sim_host& h,
                               std::uint16_t sport, std::uint16_t dport = 80) {
  peer.captured.clear();
  peer.send(syn_frame(h.port.mac(), addr(2), sport, 1000, dport));
  advance(n, milliseconds(1));
  for (auto& f : peer.captured)
    if (f.size() >= 54 && std::to_integer<std::uint8_t>(f[23]) == ip::proto::tcp &&
        load_be16(f.data() + 36) == sport) {
      const std::uint32_t isn = load_be32(f.data() + 38);
      peer.send(
          tcp_frame(h.port.mac(), addr(2), sport, 1001, isn + 1, tcp::flag::ack, 8192, dport));
      advance(n, milliseconds(1));
      return isn + 1;
    }
  return 0;
}

inline task<void> send_one(net::udp_socket& s, io::ipv4_endpoint to) {
  fixed_buffer_pool<2048, 1> pool;
  auto b = pool.try_acquire();
  b.append(10);
  (void)co_await s.send_to(std::move(b), to);
}
} // namespace
