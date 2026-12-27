// netstack_unpinged_test's IPv6 half: in a program that never pings, ICMPv6 errors still
// reach its UDP sockets and TCP connections (RFC 4443 3.1, RFC 1122 4.2.3.9).
#include "ipv6_test.hpp"

namespace {
task<void> connect6_into(net::stack& st, io::ipv6_endpoint to, io::result<net::tcp6_stream>* out,
                         bool* done) {
  co_await connect6(st, to, out);
  *done = true;
}
} // namespace

TEST_CASE("netstack-unpinged: an ICMPv6 port unreachable reaches the UDP socket whose datagram "
          "it quotes in a program that never pings") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  fixed_buffer_pool<2048, 4> pool;
  auto sock = t.h.net.udp6_bind(5000);
  auto r = send6(sock, pool, {peer_ll, 4000}, 100);
  REQUIRE(r.status.has_value());
  r.buffer.reset();
  advance(t.n, milliseconds(1));
  const auto out = packets(t.peer, v6::next::udp);
  REQUIRE(out.size() == 1u);
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(),
                          error_msg(icmp6::type::dest_unreachable, icmp6::unreachable::port, 0,
                                    out[0])));
  advance(t.n, milliseconds(1));
  const auto e = sock.take_error();
  REQUIRE(e.has_value());
  CHECK_EQ(e->type, icmp6::type::dest_unreachable);
  CHECK(e->icmp6);
  CHECK(e->destination == io::ipv6_endpoint(peer_ll, 4000));
  CHECK_EQ(t.h.net.ipv6_stats()->errors_ignored, 0u);
}

TEST_CASE("netstack-unpinged: an ICMPv6 port unreachable ends a TCP connect as refused in a "
          "program that never pings") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  io::result<net::tcp6_stream> r = std::unexpected(io::error::closed);
  bool done = false;
  t.n.ex.spawn(connect6_into(t.h.net, {peer_ll, 80}, &r, &done));
  advance(t.n, milliseconds(1));
  const auto syns = packets(t.peer, v6::next::tcp);
  REQUIRE(syns.size() == 1u);
  t.peer.send(
      icmp6_frame(t.mac(), peer_ll, t.ll(),
                  error_msg(icmp6::type::dest_unreachable, icmp6::unreachable::port, 0, syns[0])));
  advance(t.n, milliseconds(10));
  REQUIRE(done);
  REQUIRE(!r.has_value());
  CHECK(r.error() == io::error::connection_refused);
}

TEST_CASE("netstack-unpinged: an ICMPv6 error quoting an echo request is ignored in a program "
          "that never pings") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  // An echo request of ours as the error quotes it: its IPv6 header, then the message.
  std::vector<std::byte> quoted(v6::header_size + 8);
  quoted[0] = std::byte{0x60};
  store_be16(quoted.data() + 4, 8);
  quoted[6] = std::byte{v6::next::icmp6};
  quoted[7] = std::byte{64};
  std::memcpy(quoted.data() + 8, t.ll().bytes.data(), 16);
  std::memcpy(quoted.data() + 24, peer_ll.bytes.data(), 16);
  quoted[v6::header_size] = std::byte{icmp6::type::echo_request};
  const std::uint64_t before = t.h.net.ipv6_stats()->errors_ignored;
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(),
                          error_msg(icmp6::type::dest_unreachable, icmp6::unreachable::address, 0,
                                    quoted)));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_stats()->errors_ignored, before + 1);
}
