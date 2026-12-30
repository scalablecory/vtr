// netstack_ipv6_test: acceptance and pay-for-use; UDP over IPv6; flow labels and echo
// requests (see ipv6_test.hpp).
#include "ipv6_test.hpp"

#include <vtr/io/testing/datagram_contract.hpp>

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
  // No IPv6 storage in an IPv4-only stack: its object is the IPv6 one's size, and its tables'
  // run has none of IPv6's, whatever the limits' IPv6 counts say.
  static_assert(sizeof(net::protocol_stack<>) ==
                sizeof(net::protocol_stack<net::testing::with_ipv6>));
  using net::stack;
  CHECK_EQ(stack::table_bytes<net::stack_protocols{}>(v6_limits),
           stack::table_bytes<net::stack_protocols{}>({}));
  CHECK(stack::table_bytes<net::stack_protocols{}>(v6_limits) <
        stack::table_bytes<net::testing::with_ipv6>(v6_limits));
}

// --- UDP over IPv6 ---------------------------------------------------------------------------

namespace {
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
} // namespace

TEST_CASE("netstack-ipv6: a udp6 socket takes IPv6 datagrams and answers them") {
  lab t;
  REQUIRE(t.link_local_up());
  fixed_buffer_pool<2048, 4> pool;
  auto sock = t.h.net.udp6_bind(5000);
  CHECK(sock.local_endpoint() == io::ipv6_endpoint(io::ipv6_address{}, 5000));
  received6 got;
  t.n.ex.spawn(receive6(sock, pool, &got));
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
  auto r = send6(sock, pool, {peer_ll, 4000}, 300);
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

TEST_CASE("netstack-ipv6: datagrams that wait past the eighth keep their addresses and bytes") {
  lab t;
  REQUIRE(t.link_local_up());
  fixed_buffer_pool<2048, 4> pool;
  auto sock = t.h.net.udp6_bind(5000);
  REQUIRE(sock.hold_datagrams(100));
  constexpr std::uint16_t crowd = 30;
  const auto from = [](std::uint16_t i) {
    return io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0x99, i);
  };
  for (std::uint16_t i = 0; i < crowd; ++i)
    t.peer.send(ipv6_frame(t.mac(), from(i), t.ll(), v6::next::udp,
                           udp6_msg(from(i), t.ll(), static_cast<std::uint16_t>(4000 + i), 5000,
                                    100u + i, static_cast<std::uint8_t>(i)),
                           64));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.stats().udp_queue_drops, 0u);
  for (std::uint16_t i = 0; i < crowd; ++i) {
    received6 got;
    t.n.ex.spawn(receive6(sock, pool, &got));
    REQUIRE(t.n.run_until([&] { return got.done; }, seconds(1)));
    REQUIRE(got.c.status.has_value());
    CHECK_EQ(got.c.status->size, 100u + i);
    CHECK(got.c.status->source == io::ipv6_endpoint(from(i), static_cast<std::uint16_t>(4000 + i)));
    CHECK(got.c.status->destination == t.ll());
    CHECK_EQ(std::to_integer<int>(got.c.buffer.bytes().front()), int{i});
    CHECK_EQ(std::to_integer<int>(got.c.buffer.bytes().back()), int{i});
  }
}

TEST_CASE("netstack-ipv6: IPv4 datagrams reach a udp6 socket with mapped addresses") {
  lab t;
  REQUIRE(t.link_local_up());
  fixed_buffer_pool<2048, 4> pool;
  auto sock = t.h.net.udp6_bind(5000);
  received6 got;
  t.n.ex.spawn(receive6(sock, pool, &got));
  const auto peer4 = io::ipv4_address::from_octets(10, 0, 0, 99);
  t.peer.send(ipv4_udp_frame(t.mac(), peer4, net::testing::addr(2), 4000, 5000, 20));
  REQUIRE(t.n.run_until([&] { return got.done; }, seconds(1)));
  REQUIRE(got.c.status.has_value());
  CHECK(got.c.status->source == io::ipv6_endpoint(io::ipv4_endpoint{peer4, 4000}));
  CHECK(got.c.status->source.is_v4());
  CHECK(got.c.status->destination == io::ipv6_address::mapped(net::testing::addr(2)));
  got.c.buffer.reset();
  // Sending to a mapped address goes over IPv4 (here: an ARP request for the peer first).
  auto r = send6(sock, pool, got.c.status->source, 10);
  REQUIRE(r.status.has_value());
  r.buffer.reset();
  advance(t.n, milliseconds(10));
  bool arp = false;
  for (auto& f : t.peer.captured)
    arp |= load_be16(f.data() + 12) == ethernet::type_arp;
  CHECK(arp);
  // The port is the socket's in both families: an IPv4 socket cannot take it.
  bool taken = false;
  net::udp_socket (net::stack::* volatile bind4)(std::uint16_t) = &net::stack::udp_bind;
  try {
    (void)(t.h.net.*bind4)(5000);
  } catch (const vtr::state_conflict& f) {
    taken = f.code() == io::error::address_in_use;
  }
  CHECK(taken);
  // Closed with an IPv6 datagram queued, the slot goes to an IPv4 socket: IPv6 datagrams
  // no longer reach it, and its IPv4 ones are not taken for IPv6 ones.
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::udp,
                         udp6_msg(peer_ll, t.ll(), 4000, 5000, 10), 64));
  advance(t.n, milliseconds(1));
  sock.close();
  auto v4 = t.h.net.udp_bind(5000);
  const auto no_port = t.h.net.ipv6_stats()->udp_no_port;
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::udp,
                         udp6_msg(peer_ll, t.ll(), 4000, 5000, 10), 64));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_stats()->udp_no_port, no_port + 1);
  v4.close();
  auto again = t.h.net.udp6_bind(5000);
  // Two IPv4 datagrams: the second lands where the IPv6 one was queued before the close.
  t.peer.send(ipv4_udp_frame(t.mac(), peer4, net::testing::addr(2), 4001, 5000, 20));
  t.peer.send(ipv4_udp_frame(t.mac(), peer4, net::testing::addr(2), 4002, 5000, 20));
  advance(t.n, milliseconds(1));
  for (std::uint16_t port : {std::uint16_t{4001}, std::uint16_t{4002}}) {
    received6 got2;
    t.n.ex.spawn(receive6(again, pool, &got2));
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

namespace {
// The datagram contract (io::testing) over udp6_socket. The contract sends to the peer's
// local_endpoint(), and a udp6 socket's is the unspecified address (it takes every
// address of the interface), so the adapter reports its host's link-local address with
// the socket's port; everything else is the socket's own.
struct udp6_contract_socket {
  using endpoint_type = io::ipv6_endpoint;
  net::udp6_socket s;
  io::ipv6_address address;
  auto receive_from(lease l, io::cancel_token t = {}) { return s.receive_from(std::move(l), t); }
  auto send_to(lease l, io::ipv6_endpoint to, io::cancel_token t = {}) {
    return s.send_to(std::move(l), to, t);
  }
  [[nodiscard]] io::ipv6_endpoint local_endpoint() const {
    return {address, s.local_endpoint().port()};
  }
  void close() noexcept { s.close(); }
};
static_assert(io::datagram_socket<udp6_contract_socket>);

// Two IPv6 hosts whose link-local addresses are up.
struct datagram6_fixture {
  using socket_type = udp6_contract_socket;
  datagram6_fixture() : n(27) {
    n.add_host(1);
    n.add_host(2);
    VTR_ASSERT(n.run_until(
        [&] {
          return !n.hosts[0]->net.ipv6_link_local().is_any() &&
                 !n.hosts[1]->net.ipv6_link_local().is_any();
        },
        seconds(10)));
  }
  fixed_buffer_pool<2048, 64> pool; // first: outlives leases the sockets still hold
  network n;
  task<std::pair<udp6_contract_socket, udp6_contract_socket>> open_pair() {
    auto& a = n.hosts[0]->net;
    auto& b = n.hosts[1]->net;
    co_return std::pair{udp6_contract_socket{a.udp6_bind(0), a.ipv6_link_local()},
                        udp6_contract_socket{b.udp6_bind(0), b.ipv6_link_local()}};
  }
  // The same port again, on the host whose link-local address `s` reports.
  udp6_contract_socket bind_same(const udp6_contract_socket& s) {
    auto& st = s.address == n.hosts[0]->net.ipv6_link_local() ? n.hosts[0]->net : n.hosts[1]->net;
    return {st.udp6_bind(s.s.local_endpoint().port()), s.address};
  }
  std::size_t buffers_free() const noexcept { return pool.available(); }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return n.run(std::move(t)); }
};

bool udp6_case(const char* name) {
  datagram6_fixture f;
  auto r = io::testing::run_datagram_case(f, name);
  if (!r.ok())
    std::fprintf(stderr, "  contract case '%s' failed: %s (line %d)\n",
                 r.suite_case ? r.suite_case : "?", r.expr, r.line);
  // Every datagram went over IPv6: no ARP.
  return r.ok() && f.n.hosts[0]->net.stats().arp_requests == 0;
}
} // namespace

TEST_CASE("netstack-ipv6: UDP datagram contract: a datagram and its reply to the reported "
          "source") {
  CHECK(udp6_case("roundtrip"));
}
TEST_CASE("netstack-ipv6: UDP datagram contract: message boundaries are kept") {
  CHECK(udp6_case("boundaries"));
}
TEST_CASE("netstack-ipv6: UDP datagram contract: a datagram larger than the buffer is "
          "truncated") {
  CHECK(udp6_case("truncation"));
}
TEST_CASE("netstack-ipv6: UDP datagram contract: a canceled receive returns its buffer") {
  CHECK(udp6_case("cancel_receive"));
}
TEST_CASE("netstack-ipv6: UDP datagram contract: binding a port in use throws state_conflict") {
  CHECK(udp6_case("bind_in_use"));
}
TEST_CASE("netstack-ipv6: UDP datagram contract: a closed socket's receive and send throw "
          "state_conflict") {
  CHECK(udp6_case("closed_socket_throws"));
}

TEST_CASE("netstack-ipv6: bad UDP datagrams are dropped; one for no socket draws port "
          "unreachable") {
  lab t;
  REQUIRE(t.link_local_up());
  fixed_buffer_pool<2048, 4> pool;
  auto sock = t.h.net.udp6_bind(5000);
  received6 got;
  t.n.ex.spawn(receive6(sock, pool, &got));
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
  sock.close();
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
  const auto mdns = io::ipv6_address::from_groups(0xff02, 0, 0, 0, 0, 0, 0, 0xfb);
  // Before DAD passes there is no source address: invalid_argument, as tcp6_connect's.
  const char* kind = "";
  auto early = send6(sock, pool, {mdns, 5353}, 10, &kind);
  CHECK(!early.status.has_value());
  CHECK(early.status.error() == io::error::address_unavailable);
  CHECK_EQ(std::string_view(kind), std::string_view("invalid_argument"));
  REQUIRE(t.link_local_up());
  auto r = send6(sock, pool, {mdns, 5353}, 10);
  REQUIRE(r.status.has_value());
  r.buffer.reset();
  advance(t.n, milliseconds(1));
  auto out = udp_sent(t.peer);
  REQUIRE(out.size() == 1u);
  CHECK_EQ(out[0].h.hop_limit, 1);
  CHECK(out[0].dst_mac == mcast_mac(mdns));
  CHECK(out[0].h.source == t.ll());
  // Larger than the link MTU, from a socket that does not fragment.
  sock.set_dont_fragment(true);
  auto big = send6(sock, pool, {peer_ll, 5353}, 1500 - 40 - 8 + 1, &kind);
  CHECK(!big.status.has_value());
  CHECK(big.status.error() == io::error::message_too_long);
  CHECK_EQ(std::string_view(kind), std::string_view("invalid_argument"));
  sock.set_dont_fragment(false);
  // A global destination with no router: no route, a value; none of it left a lease behind.
  auto lost = send6(sock, pool, {remote, 53}, 10, &kind);
  CHECK(!lost.status.has_value());
  CHECK(lost.status.error() == io::error::network_unreachable);
  CHECK_EQ(std::string_view(kind), std::string_view(""));
  lost.buffer.reset();
  CHECK_EQ(pool.available(), 4u);
  // A stack without IPv6 has no udp6 sockets.
  net::testing::sim_network n4(1);
  auto& h4 = n4.add_host(3);
  bool unsupported = false;
  net::udp6_socket (net::stack::* volatile bind6)(std::uint16_t) = &net::stack::udp6_bind;
  try {
    (void)(h4.net.*bind6)(5353);
  } catch (const vtr::invalid_argument& f) {
    unsupported = f.code() == io::error::unsupported;
  }
  CHECK(unsupported);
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
  for (const std::uint16_t port : {std::uint16_t{7}, std::uint16_t{7}, std::uint16_t{9}}) {
    auto r = send6(sock, pool, {peer_ll, port}, 40);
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
  for (std::uint32_t label : {0u, 0x1u, 0xfffffu, 0x5a5a5u}) {
    received6 got;
    t.n.ex.spawn(receive6(sock, pool, &got));
    t.peer.send(labelled(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::udp,
                                    udp6_msg(peer_ll, t.ll(), 4000, 5000, 10), 64),
                         label));
    REQUIRE(t.n.run_until([&] { return got.done; }, seconds(1)));
    CHECK(got.c.status.has_value());
  }
  // A SYN with a label is answered by a SYN-ACK with ours.
  auto l = t.h.net.tcp6_listen(80);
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
      CHECK_EQ(s->h.flow_label, t.h.net.ipv6_flow_label(t.ll(), peer_ll, v6::next::tcp, 80, 4444));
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
  // Nobody there: no reply, until the token (here before neighbor discovery gives up).
  const auto nobody = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x77);
  io::cancel_source stop;
  pinged p;
  n.ex.spawn(ping_into(a.net, nobody, 1, 1, filled(pool, 8, 0), stop.token(), &p));
  advance(n, seconds(2));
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

TEST_CASE("netstack-ipv6: a ping to an on-link address nobody has ends with host_unreachable "
          "once neighbor discovery gives up") {
  network n(54);
  auto& a = n.add_host(1);
  REQUIRE(n.run_until([&] { return !a.net.ipv6_link_local().is_any(); }, seconds(10)));
  fixed_buffer_pool<2048, 2> pool;
  const auto nobody = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x77);
  // RFC 4861 7.2.2: MAX_MULTICAST_SOLICIT solicitations, RetransTimer apart.
  const duration bound = milliseconds(1000) * 3;
  pinged p;
  const auto began = n.ex.now();
  n.ex.spawn(ping_into(a.net, nobody, 1, 1, filled(pool, 8, 0), {}, &p));
  advance(n, bound - milliseconds(100));
  CHECK(!p.done);
  REQUIRE(n.run_until([&] { return p.done; }, bound));
  CHECK(n.ex.now() - began <= bound + milliseconds(100));
  REQUIRE(!p.c.status.has_value());
  CHECK(p.c.status.error() == io::error::host_unreachable);
  CHECK(!p.c.buffer.empty());
  CHECK_EQ(a.net.pings_waiting(), 0u);
  CHECK(a.net.ipv6_stats()->address_unreachable >= 1u);
}

TEST_CASE("netstack-ipv6: a destination unreachable quoting a ping ends it: no route as "
          "network_unreachable, any other code as host_unreachable") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  fixed_buffer_pool<2048, 2> pool;
  pinged far, near;
  const std::size_t mark = t.peer.captured.size();
  t.n.ex.spawn(ping_into(t.h.net, peer_ll, 4, 1, filled(pool, 8, 0), {}, &far));
  t.n.ex.spawn(ping_into(t.h.net, peer_ll, 4, 2, filled(pool, 8, 0), {}, &near));
  advance(t.n, milliseconds(2));
  const auto requests = packets(t.peer, v6::next::icmp6, mark);
  REQUIRE(requests.size() == 2u);
  t.peer.send(icmp6_frame(
      t.mac(), peer_ll, t.ll(),
      error_msg(icmp6::type::dest_unreachable, icmp6::unreachable::no_route, 0, requests[0])));
  t.peer.send(icmp6_frame(
      t.mac(), peer_ll, t.ll(),
      error_msg(icmp6::type::dest_unreachable, icmp6::unreachable::address, 0, requests[1])));
  REQUIRE(t.n.run_until([&] { return far.done && near.done; }, seconds(1)));
  REQUIRE(!far.c.status.has_value());
  CHECK(far.c.status.error() == io::error::network_unreachable);
  REQUIRE(!near.c.status.has_value());
  CHECK(near.c.status.error() == io::error::host_unreachable);
  CHECK_EQ(t.h.net.pings_waiting(), 0u);
  CHECK_EQ(t.h.net.ipv6_stats()->errors_ignored, 0u);
}

TEST_CASE("netstack-ipv6: a Packet Too Big quoting a ping, and an error quoting another "
          "protocol's packet with its identifier and sequence, leave the ping waiting") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  fixed_buffer_pool<2048, 1> pool;
  io::cancel_source stop;
  pinged p;
  const std::size_t mark = t.peer.captured.size();
  t.n.ex.spawn(ping_into(t.h.net, peer_ll, 4, 1, filled(pool, 8, 0), stop.token(), &p));
  advance(t.n, milliseconds(2));
  const auto requests = packets(t.peer, v6::next::icmp6, mark);
  REQUIRE(requests.size() == 1u);
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(),
                          error_msg(icmp6::type::packet_too_big, 0, 1280, requests[0])));
  std::vector<std::byte> other = requests[0];
  other[6] = std::byte{v6::next::esp}; // an upper layer the quote's walk names; bytes kept
  t.peer.send(
      icmp6_frame(t.mac(), peer_ll, t.ll(),
                  error_msg(icmp6::type::dest_unreachable, icmp6::unreachable::address, 0, other)));
  std::vector<std::byte> reply = requests[0];
  reply[40] = std::byte{icmp6::type::echo_reply}; // an ICMPv6 message, but no request
  t.peer.send(
      icmp6_frame(t.mac(), peer_ll, t.ll(),
                  error_msg(icmp6::type::dest_unreachable, icmp6::unreachable::address, 0, reply)));
  advance(t.n, milliseconds(5));
  CHECK(!p.done);
  CHECK_EQ(t.h.net.pings_waiting(), 1u);
  stop.request_cancel();
  REQUIRE(t.n.run_until([&] { return p.done; }, seconds(1)));
  CHECK(p.c.status.error() == io::error::canceled);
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
