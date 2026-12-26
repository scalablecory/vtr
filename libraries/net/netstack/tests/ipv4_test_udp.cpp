// netstack_ipv4_test: UDP demultiplexing; fragments and reassembly (see ipv4_test.hpp).
#include "ipv4_test.hpp"

// --- UDP demultiplexing ----------------------------------------------------------------

TEST_CASE("netstack-ipv4: a connected UDP socket takes its peer's datagrams ahead of an "
          "unconnected one on the port; others go to that one, or draw port unreachable") {
  sim_network n(14);
  auto& host = n.add_host(2);
  const io::mac_address mac = host.port.mac();
  net::stack& st = host.net;
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(mac, addr(2)));
  advance(n, milliseconds(1));
  auto conn = st.udp_connect({addr(99), 4000}, 5000);
  CHECK(conn.remote_endpoint() == io::ipv4_endpoint{addr(99), 4000});
  CHECK(conn.local_endpoint() == io::ipv4_endpoint{addr(2), 5000});
  // Alone on the port, it refuses another source: port unreachable.
  peer.send(ipv4_frame(mac, addr(2), ip::proto::udp, udp_datagram(addr(2), 5000, 10, 1, 4001)));
  advance(n, milliseconds(1));
  CHECK_EQ(st.stats().udp_no_port, 1u);
  CHECK_EQ(peer.count(ethernet::type_ipv4, ip::proto::icmp, ip::icmp::dest_unreachable), 1u);
  // Beside an unconnected socket: each gets its own.
  auto any = st.udp_bind(5000);
  CHECK(any.remote_endpoint() == io::ipv4_endpoint{});
  fixed_buffer_pool<2048, 4> rx;
  std::vector<std::byte> got_conn, got_any;
  n.ex.spawn(receive_one(conn, rx, &got_conn));
  n.ex.spawn(receive_one(any, rx, &got_any));
  peer.send(ipv4_frame(mac, addr(2), ip::proto::udp, udp_datagram(addr(2), 5000, 20, 2, 4001)));
  peer.send(ipv4_frame(mac, addr(2), ip::proto::udp, udp_datagram(addr(2), 5000, 30, 3, 4000)));
  advance(n, milliseconds(1));
  CHECK_EQ(got_conn.size(), 30u);
  CHECK_EQ(got_any.size(), 20u);
  CHECK_EQ(st.stats().udp_no_port, 1u);
  // The same with the unconnected socket bound first, so a lookup meets it first.
  auto any_first = st.udp_bind(5001);
  auto conn_second = st.udp_connect({addr(99), 4000}, 5001);
  std::vector<std::byte> got_second, got_first;
  n.ex.spawn(receive_one(conn_second, rx, &got_second));
  n.ex.spawn(receive_one(any_first, rx, &got_first));
  peer.send(ipv4_frame(mac, addr(2), ip::proto::udp, udp_datagram(addr(2), 5001, 40, 4, 4000)));
  peer.send(ipv4_frame(mac, addr(2), ip::proto::udp, udp_datagram(addr(2), 5001, 50, 5, 4001)));
  advance(n, milliseconds(1));
  CHECK_EQ(got_second.size(), 40u);
  CHECK_EQ(got_first.size(), 50u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: UDP sockets share a port only with different peers; an ephemeral "
          "port for a peer") {
  sim_network n(15);
  auto& h = n.add_host(2);
  auto a = h.net.udp_bind(6000);
  net::udp_socket (net::stack::* volatile connect)(io::ipv4_endpoint, std::uint16_t) =
      &net::stack::udp_connect;
  auto taken = [&](io::ipv4_endpoint peer) {
    try {
      (void)(h.net.*connect)(peer, 6000);
    } catch (const vtr::state_conflict& f) {
      return f.code() == io::error::address_in_use;
    }
    return false;
  };
  CHECK(taken({})); // udp_bind(6000) again
  auto b = h.net.udp_connect({addr(99), 53}, 6000);
  CHECK(taken({addr(99), 53}));
  auto c = h.net.udp_connect({addr(98), 53}, 6000);
  auto d = h.net.udp_connect({addr(99), 53});
  CHECK(d.local_endpoint().port() >= 49152);
  CHECK(d.remote_endpoint() == io::ipv4_endpoint{addr(99), 53});
  // A closed socket's port and peer are free again.
  b.close();
  CHECK(h.net.udp_connect({addr(99), 53}, 6000).local_endpoint().port() == 6000);
  // RFC 6056 algorithm 3: the search starts at a keyed hash of the peer, so ports to
  // different peers are not consecutive, as a counter alone would make them.
  auto e = h.net.udp_connect({addr(97), 123});
  CHECK(e.local_endpoint().port() != d.local_endpoint().port() + 1);
  CHECK(a.local_endpoint().port() == 6000 && c.remote_endpoint().port() == 53);
}

TEST_CASE("netstack-ipv4: an ICMP error goes to the UDP socket whose datagram it quotes") {
  sim_network n(16);
  auto& h = n.add_host(2);
  raw_peer peer(n.seg);
  auto any = h.net.udp_bind(5353);
  auto conn = h.net.udp_connect({addr(99), 9}, 5353);
  auto unreachable_quoting = [&](std::uint16_t dport) {
    std::vector<std::byte> body(8 + 28);
    body[0] = std::byte{ip::icmp::dest_unreachable};
    body[1] = std::byte{ip::icmp::port_unreachable};
    auto q = std::span(body).subspan(8);
    q[0] = std::byte{0x45};
    store_be16(q.data() + 2, 28);
    q[8] = std::byte{64};
    q[9] = std::byte{ip::proto::udp};
    store_be32(q.data() + 12, addr(2).value);
    store_be32(q.data() + 16, addr(99).value);
    store_be16(q.data() + 20, 5353);
    store_be16(q.data() + 22, dport);
    store_be16(q.data() + 24, 8);
    store_be16(body.data() + 2, ip::checksum(body));
    peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, body));
    advance(n, milliseconds(1));
  };
  unreachable_quoting(9);
  CHECK(conn.take_error().has_value());
  CHECK(!any.take_error().has_value());
  unreachable_quoting(10);
  CHECK(!conn.take_error().has_value());
  auto e = any.take_error();
  REQUIRE(e.has_value());
  CHECK(e->destination == io::ipv4_endpoint{addr(99), 10});
}

namespace {
// What one datagram brought to `s`: its source, or {} for none.
task<void> receive_source(net::udp_socket& s, buffer_pool& pool, io::ipv4_endpoint* out,
                          bool* done) {
  auto r = co_await s.receive_from(pool.try_acquire());
  if (r.status)
    *out = r.status->source;
  *done = true;
}
// The IPv4 source of each UDP datagram host addr(2)'s MAC put on the segment, in order.
std::vector<io::ipv4_address> udp_sources(const raw_peer& p, io::mac_address from) {
  std::vector<io::ipv4_address> out;
  for (const auto& f : p.captured)
    if (f.size() >= 34 && std::memcmp(f.data() + 6, from.bytes.data(), 6) == 0 &&
        load_be16(f.data() + 12) == ethernet::type_ipv4 &&
        std::to_integer<std::uint8_t>(f[23]) == ip::proto::udp)
      out.push_back(io::ipv4_address{load_be32(f.data() + 26)});
  return out;
}
} // namespace

TEST_CASE("netstack-ipv4: send_from sends from 0.0.0.0 to the limited broadcast whatever the "
          "interface holds, or from the interface's address; another source is refused") {
  sim_network n(16);
  auto& server = n.add_host(1);
  auto& client = n.add_host(2);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  const io::ipv4_address link_local = io::ipv4_address::from_octets(169, 254, 1, 2);
  client.net.configure({link_local, 0, {}}); // a link-local address held, no lease yet
  auto listening = server.net.udp_bind(67);
  auto sending = client.net.udp_bind(68);
  fixed_buffer_pool<2048, 8> pool;
  const io::ipv4_endpoint broadcast{io::ipv4_address::broadcast(), 67};
  auto datagram = [&] {
    vtr::lease out = pool.try_acquire();
    std::memset(out.append(300).data(), 0x5a, 300);
    return out;
  };
  // send_to leaves from the interface's address; send_from(0.0.0.0) from none.
  CHECK(sending.send_to(datagram(), broadcast).result.status.has_value());
  io::ipv4_endpoint seen{};
  bool done = false;
  n.ex.spawn(receive_source(listening, pool, &seen, &done));
  advance(n, milliseconds(1));
  CHECK(done);
  CHECK(seen == io::ipv4_endpoint{link_local, 68});
  done = false;
  n.ex.spawn(receive_source(listening, pool, &seen, &done));
  CHECK(sending.send_from(datagram(), io::ipv4_address{}, broadcast).result.status.has_value());
  advance(n, milliseconds(1));
  CHECK(done); // its checksum holds over the pseudo-header with source 0.0.0.0
  CHECK(seen == io::ipv4_endpoint{io::ipv4_address{}, 68});
  CHECK_EQ(server.net.stats().bad_udp, 0u);
  // The interface's own address is a source too.
  CHECK(sending.send_from(datagram(), link_local, broadcast).result.status.has_value());
  advance(n, milliseconds(1));
  // Refused, sending nothing: 0.0.0.0 to a unicast address, and an address not held.
  const auto refused = [](const io::completion<std::size_t>& r) {
    return !r.status && r.status.error() == io::error::invalid_argument && !r.buffer.empty();
  };
  CHECK(refused(sending.send_from(datagram(), io::ipv4_address{}, {addr(1), 67}).result));
  CHECK(refused(sending.send_from(datagram(), addr(9), broadcast).result));
  advance(n, milliseconds(1));
  const std::vector<io::ipv4_address> wanted{link_local, io::ipv4_address{}, link_local};
  CHECK(udp_sources(peer, client.port.mac()) == wanted);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

// --- fragments and reassembly ------------------------------------------------------------

TEST_CASE("netstack-ipv4: fragmented UDP is reassembled in any order") {
  fixed_buffer_pool<4096, 4> reasm; // outlives the stack
  sim_network n(11);
  auto& h = n.add_host(2);
  h.net.enable_reassembly(reasm);
  fixed_buffer_pool<4096, 4> rx;
  auto sock = h.net.udp_bind(5000);
  raw_peer peer(n.seg);
  const auto dgram = udp_datagram(addr(2), 5000, 3000, 1);
  std::vector<std::byte> got;
  n.ex.spawn(receive_one(sock, rx, &got));
  // Three fragments, sent last first.
  const std::span<const std::byte> d(dgram);
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, d.subspan(2960), 7, 370, false));
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, d.subspan(1480, 1480), 7, 185, true));
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, d.first(1480), 7, 0, true));
  REQUIRE(n.run_until([&] { return !got.empty(); }, seconds(2)));
  CHECK_EQ(got.size(), 3000u);
  CHECK(std::memcmp(got.data(), dgram.data() + udp::header_size, 3000) == 0);
  CHECK_EQ(h.net.stats().reassembled, 1u);
  CHECK_EQ(h.net.stats().fragments_received, 3u);
  CHECK_EQ(reasm.available(), 4u); // the lease went back after delivery
}

TEST_CASE("netstack-ipv4: fragments are dropped and counted while the reassembly pool is empty") {
  fixed_buffer_pool<4096, 1> reasm; // outlives the stack
  sim_network n(13);
  auto& h = n.add_host(2);
  h.net.enable_reassembly(reasm);
  fixed_buffer_pool<4096, 4> rx;
  auto sock = h.net.udp_bind(5000);
  raw_peer peer(n.seg);
  const auto dgram = udp_datagram(addr(2), 5000, 2000, 1);
  const std::span<const std::byte> d(dgram);
  auto send_both = [&](std::uint16_t id) {
    peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, d.first(1480), id, 0, true));
    peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, d.subspan(1480), id, 185, false));
  };
  std::vector<std::byte> got;
  n.ex.spawn(receive_one(sock, rx, &got));
  {
    vtr::lease held = reasm.try_acquire(); // the only reassembly buffer
    REQUIRE(!held.empty());
    send_both(7);
    advance(n, milliseconds(10));
    CHECK(got.empty());
    CHECK_EQ(h.net.stats().fragments_dropped, 2u);
    CHECK_EQ(h.net.stats().reassembled, 0u);
  }
  // With the buffer back, the next datagram is reassembled.
  send_both(8);
  REQUIRE(n.run_until([&] { return !got.empty(); }, seconds(2)));
  CHECK_EQ(got.size(), 2000u);
  CHECK_EQ(h.net.stats().reassembled, 1u);
}

namespace {
task<void> receive_n(net::udp_socket& s, buffer_pool& pool, int n, int* got) {
  for (int i = 0; i < n; ++i) {
    auto r = co_await s.receive_from(pool.try_acquire());
    if (!r.status)
      co_return;
    ++*got;
  }
}
} // namespace

TEST_CASE("netstack-ipv4: a full UDP receive queue drops and counts; it takes datagrams again") {
  sim_network n(14);
  auto& h = n.add_host(2);
  fixed_buffer_pool<2048, 4> rx;
  auto sock = h.net.udp_bind(5000);
  raw_peer peer(n.seg);
  auto send = [&](std::uint16_t i) {
    const auto dgram = udp_datagram(addr(2), 5000, 100, i);
    peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, dgram, i, 0, false));
  };
  // Nobody reads: the queue (net::detail::udp_queue, 8) fills, the rest are dropped.
  for (std::uint16_t i = 0; i < net::detail::udp_queue + 3; ++i)
    send(i);
  advance(n, milliseconds(10));
  CHECK_EQ(h.net.stats().udp_queue_drops, 3u);
  int got = 0;
  n.ex.spawn(receive_n(sock, rx, static_cast<int>(net::detail::udp_queue) + 1, &got));
  advance(n, milliseconds(10));
  CHECK_EQ(got, static_cast<int>(net::detail::udp_queue)); // the queued ones
  send(100);
  advance(n, milliseconds(10));
  CHECK_EQ(got, static_cast<int>(net::detail::udp_queue) + 1); // room again
  CHECK_EQ(h.net.stats().udp_queue_drops, 3u);
}

namespace {
// The IP datagram of `proto` the host sent to the peer in fragments, put back together
// from the captured frames (empty if a piece is missing); checks each fragment's header.
std::vector<std::byte> reassemble_sent(const raw_peer& p, std::uint8_t proto,
                                       std::size_t* fragments = nullptr) {
  std::vector<std::byte> out;
  std::vector<bool> have;
  std::size_t total = 0, n = 0;
  int id = -1;
  for (auto& f : p.captured) {
    if (f.size() < 34 || load_be16(f.data() + 12) != ethernet::type_ipv4 ||
        std::to_integer<std::uint8_t>(f[23]) != proto)
      continue;
    const std::uint16_t flags = load_be16(f.data() + 20);
    CHECK((flags & 0x4000) == 0); // DF clear on a fragment
    if (id < 0)
      id = load_be16(f.data() + 18);
    CHECK_EQ(load_be16(f.data() + 18), static_cast<std::uint16_t>(id));
    const std::size_t off = std::size_t{flags & 0x1fffu} * 8;
    const std::size_t len = load_be16(f.data() + 16) - 20u;
    CHECK(len % 8 == 0 || !(flags & 0x2000)); // only the last is not a multiple of 8
    if (out.size() < off + len) {
      out.resize(off + len);
      have.resize(off + len);
    }
    std::memcpy(out.data() + off, f.data() + 34, len);
    for (std::size_t i = off; i < off + len; ++i)
      have[i] = true;
    if (!(flags & 0x2000))
      total = off + len;
    ++n;
  }
  if (fragments)
    *fragments = n;
  if (total == 0 || out.size() != total || std::find(have.begin(), have.end(), false) != have.end())
    return {};
  return out;
}
} // namespace

TEST_CASE("netstack-ipv4: an echo request larger than the path gets its whole reply, in "
          "fragments (RFC 1122 3.2.2.6)") {
  fixed_buffer_pool<4096, 4> reasm;
  sim_network n(12);
  auto& h = n.add_host(2);
  h.net.enable_reassembly(reasm);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  std::vector<std::byte> echo(8 + 3000);
  echo[0] = std::byte{ip::icmp::echo_request};
  store_be16(echo.data() + 4, 0x1234); // identifier
  store_be16(echo.data() + 6, 7);      // sequence
  for (std::size_t i = 8; i < echo.size(); ++i)
    echo[i] = static_cast<std::byte>(i * 7);
  store_be16(echo.data() + 2, ip::checksum(echo));
  const std::span<const std::byte> d(echo);
  peer.captured.clear();
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, d.first(1480), 9, 0, true));
  peer.send(
      ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, d.subspan(1480, 1480), 9, 185, true));
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, d.subspan(2960), 9, 370, false));
  advance(n, milliseconds(5));
  std::size_t frags = 0;
  auto reply = reassemble_sent(peer, ip::proto::icmp, &frags);
  CHECK_EQ(frags, 3u); // 1480 + 1480 + 48
  CHECK(reply == [&] {
    auto r = echo;
    r[0] = std::byte{ip::icmp::echo_reply};
    store_be16(r.data() + 2, 0);
    store_be16(r.data() + 2, ip::checksum(r));
    return r;
  }());
  // Over a path learned at 576: 552-byte pieces.
  auto u = h.net.udp_bind(5353);
  lower_path_to_peer(n, peer, h);
  REQUIRE(h.net.path_mtu(addr(99)) == 576);
  peer.captured.clear();
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, d.first(1480), 10, 0, true));
  peer.send(
      ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, d.subspan(1480, 1480), 10, 185, true));
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, d.subspan(2960), 10, 370, false));
  advance(n, milliseconds(5));
  // A request that came whole (1000 bytes) but does not fit the path back: in pieces too.
  {
    std::vector<std::byte> small(echo.begin(), echo.begin() + 1000);
    store_be16(small.data() + 2, 0);
    store_be16(small.data() + 2, ip::checksum(small));
    peer.captured.clear();
    peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, small, 11));
    advance(n, milliseconds(5));
    std::size_t k = 0;
    CHECK_EQ(reassemble_sent(peer, ip::proto::icmp, &k).size(), 1000u);
    CHECK_EQ(k, 2u);
  }
  peer.captured.clear();
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, d.first(1480), 12, 0, true));
  peer.send(
      ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, d.subspan(1480, 1480), 12, 185, true));
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, d.subspan(2960), 12, 370, false));
  advance(n, milliseconds(5));
  reply = reassemble_sent(peer, ip::proto::icmp, &frags);
  CHECK_EQ(frags, 6u); // 5 x 552 + 248
  REQUIRE(reply.size() == echo.size());
  CHECK(reply[0] == std::byte{ip::icmp::echo_reply});
  CHECK_EQ(ip::checksum(reply), 0u);
  CHECK_EQ(load_be16(reply.data() + 4), 0x1234u);
  CHECK_EQ(load_be16(reply.data() + 6), 7u);
  CHECK(std::memcmp(reply.data() + 8, echo.data() + 8, echo.size() - 8) == 0);
  CHECK_EQ(h.net.stats().datagrams_fragmented, 4u); // 3008 at 1500; 3008, 1000, 3008 at 576
  CHECK_EQ(h.net.stats().fragments_sent, 17u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: overlapping fragments discard the datagram") {
  fixed_buffer_pool<4096, 2> reasm; // outlives the stack
  sim_network n(12);
  auto& h = n.add_host(2);
  h.net.enable_reassembly(reasm);
  auto sock = h.net.udp_bind(5000);
  raw_peer peer(n.seg);
  const auto dgram = udp_datagram(addr(2), 5000, 2000, 2);
  const std::span<const std::byte> d(dgram);
  // Overlap: the second fragment rewrites bytes of the first.
  auto evil = dgram;
  evil[1000] = std::byte{0xee};
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, d.first(1008), 8, 0, true));
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, std::span(evil).subspan(1000), 8, 125,
                       false));
  advance(n, milliseconds(10));
  CHECK_EQ(h.net.stats().reassembly_overlaps, 1u);
  CHECK_EQ(h.net.stats().reassembled, 0u);
  CHECK_EQ(reasm.available(), 2u); // its buffer is free at once, not at the timeout
}

TEST_CASE("netstack-ipv4: the rest of an overlapped datagram is dropped until the reassembly "
          "timeout") {
  fixed_buffer_pool<4096, 2> reasm; // outlives the stack
  sim_network n(12);
  auto& host = n.add_host(2);
  host.net.enable_reassembly(reasm);
  auto sock = host.net.udp_bind(5000);
  const io::mac_address mac = host.port.mac();
  const net::stack& st = host.net;
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(mac, addr(2)));
  const auto dgram = udp_datagram(addr(2), 5000, 2000, 2);
  const std::span<const std::byte> d(dgram);
  REQUIRE(d.size() > 1008u);
  auto evil = dgram;
  evil[1000] = std::byte{0xee};
  const auto whole = [&] { // fragment zero, then the rest: a datagram by itself
    peer.send(ipv4_frame(mac, addr(2), ip::proto::udp, d.first(1008), 8, 0, true));
    peer.send(ipv4_frame(mac, addr(2), ip::proto::udp, d.subspan(1008), 8, 126, false));
  };
  peer.send(ipv4_frame(mac, addr(2), ip::proto::udp, d.first(1008), 8, 0, true));
  peer.send(ipv4_frame(mac, addr(2), ip::proto::udp, std::span(evil).subspan(1000), 8, 125, false));
  advance(n, milliseconds(10));
  REQUIRE(st.stats().reassembly_overlaps == 1u);
  const auto dropped = st.stats().fragments_dropped;
  // Another datagram starts meanwhile: it takes a free slot, not the discarded key's.
  peer.send(ipv4_frame(mac, addr(2), ip::proto::udp, d.first(1008), 9, 0, true));
  whole(); // RFC 5722's policy (decision 0022): the key is kept as discarded
  advance(n, milliseconds(10));
  CHECK_EQ(st.stats().reassembled, 0u);
  CHECK_EQ(st.stats().fragments_dropped, dropped + 2);
  CHECK_EQ(reasm.available(), 1u); // the other's; a discarded key holds no buffer
  advance(n, seconds(31));         // its deadline: the key ends silently; the other times out
  CHECK_EQ(st.stats().reassembly_timeouts, 1u);
  CHECK_EQ(peer.count(ethernet::type_ipv4, ip::proto::icmp, ip::icmp::time_exceeded), 1u);
  CHECK_EQ(reasm.available(), 2u);
  whole(); // the identification is free again
  advance(n, milliseconds(10));
  CHECK_EQ(st.stats().reassembled, 1u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: a reassembly timeout sends time exceeded only if fragment zero came") {
  fixed_buffer_pool<4096, 2> reasm; // outlives the stack
  sim_network n(12);
  auto& h = n.add_host(2);
  h.net.enable_reassembly(reasm);
  auto sock = h.net.udp_bind(5000);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  const auto dgram = udp_datagram(addr(2), 5000, 2000, 2);
  const std::span<const std::byte> d(dgram);
  // Fragment zero only: after the timeout the datagram is dropped and the source told
  // (ICMP time exceeded, code 1).
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, d.first(1008), 9, 0, true));
  advance(n, seconds(29));
  CHECK_EQ(h.net.stats().reassembly_timeouts, 0u); // 30 s
  advance(n, seconds(2));
  CHECK_EQ(h.net.stats().reassembly_timeouts, 1u);
  CHECK_EQ(peer.count(ethernet::type_ipv4, ip::proto::icmp, ip::icmp::time_exceeded), 1u);
  CHECK_EQ(reasm.available(), 2u);
  // Only a later fragment: timeout without ICMP.
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, d.subspan(1000), 10, 125, false));
  advance(n, seconds(31));
  CHECK_EQ(h.net.stats().reassembly_timeouts, 2u);
  CHECK_EQ(peer.count(ethernet::type_ipv4, ip::proto::icmp, ip::icmp::time_exceeded), 1u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: no ICMP error is sent about an ICMP error (RFC 1122 3.2.2)") {
  // The one path where the stack could: a fragmented ICMP message whose reassembly times
  // out. For an echo request it sends time exceeded; for an ICMP error, nothing.
  fixed_buffer_pool<4096, 2> reasm; // outlives the stack
  sim_network n(46);
  auto& h = n.add_host(2);
  h.net.enable_reassembly(reasm);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  for (std::uint8_t type : {ip::icmp::echo_request, ip::icmp::dest_unreachable}) {
    std::vector<std::byte> body(1008);
    body[0] = std::byte{type};
    peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, body,
                         static_cast<std::uint16_t>(20 + type), 0, true));
    advance(n, seconds(31));
  }
  CHECK_EQ(h.net.stats().reassembly_timeouts, 2u);
  CHECK_EQ(peer.count(ethernet::type_ipv4, ip::proto::icmp, ip::icmp::time_exceeded), 1u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: more datagrams in progress than slots evicts the oldest") {
  fixed_buffer_pool<4096, 8> reasm; // outlives the stack
  sim_network n(13);
  auto& h = n.add_host(2);
  h.net.enable_reassembly(reasm);
  raw_peer peer(n.seg);
  const auto dgram = udp_datagram(addr(2), 5000, 2000, 3);
  for (std::uint16_t id = 1; id <= 6; ++id) {
    peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, std::span(dgram).first(1008), id, 0,
                         true));
    advance(n, milliseconds(1));
  }
  CHECK_EQ(h.net.stats().reassembly_evictions, 2u); // 4 slots
  CHECK_EQ(reasm.available(), 4u);
}

TEST_CASE("netstack-ipv4: without reassembly, fragments are dropped and counted") {
  sim_network n(14);
  auto& h = n.add_host(2);
  raw_peer peer(n.seg);
  const auto dgram = udp_datagram(addr(2), 5000, 100, 4);
  peer.send(
      ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, std::span(dgram).first(64), 1, 0, true));
  advance(n, milliseconds(1));
  CHECK_EQ(h.net.stats().fragments_dropped, 1u);
}

TEST_CASE("netstack-ipv4: source-routed and malformed options are dropped; others ignored") {
  sim_network n(15);
  auto& h = n.add_host(2);
  fixed_buffer_pool<2048, 4> rx;
  auto sock = h.net.udp_bind(5000);
  raw_peer peer(n.seg);
  const auto dgram = udp_datagram(addr(2), 5000, 10, 5);
  const std::byte lsrr[8] = {std::byte{131}, std::byte{7}, std::byte{4}, std::byte{10},
                             std::byte{0},   std::byte{0}, std::byte{9}, std::byte{0}};
  const std::byte bad[4] = {std::byte{0x99}, std::byte{9}, std::byte{0}, std::byte{0}};
  const std::byte rr[8] = {std::byte{7}, std::byte{7}, std::byte{4}, std::byte{0},
                           std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0}};
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, dgram, 1, 0, false, lsrr));
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, dgram, 2, 0, false, bad));
  std::vector<std::byte> got;
  n.ex.spawn(receive_one(sock, rx, &got));
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, dgram, 3, 0, false, rr));
  REQUIRE(n.run_until([&] { return !got.empty(); }, seconds(1)));
  CHECK_EQ(got.size(), 10u);
  CHECK_EQ(h.net.stats().source_routed_dropped, 1u);
  CHECK_EQ(h.net.stats().bad_options, 1u);
}
