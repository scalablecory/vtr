// netstack_ipv4_test: SYN eviction, offload, accept backlogs and connection slots (see
// ipv4_test.hpp).
#include "ipv4_test.hpp"

#include <memory>

// --- SYN eviction, offload, accept backlogs and connection slots -------------------------

TEST_CASE("netstack-ipv4: a SYN flood evicts the oldest half-open connection") {
  sim_network n(21);
  n.syn_cookies = false; // eviction alone (decision 0022)
  auto& h = n.add_host(2);
  auto l = h.net.tcp_listen(80);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  // Nobody completes these handshakes. They fill every free slot (32); each SYN beyond
  // that replaces the oldest.
  for (std::uint16_t i = 0; i < 40; ++i) {
    peer.send(syn_frame(h.port.mac(), addr(2), static_cast<std::uint16_t>(30000 + i), 1000u * i));
    advance(n, milliseconds(1));
  }
  CHECK_EQ(h.net.stats().tcp_syn_evicted, 8u);
  CHECK_EQ(h.net.connections_in_use(), 32u);
  CHECK_EQ(h.net.stats().tcp_syn_dropped, 0u);
  // Every SYN was answered, so a legitimate client arriving now is never refused.
  std::size_t synacks = 0;
  for (auto& f : peer.captured)
    if (f.size() >= 54 && load_be16(f.data() + 12) == ethernet::type_ipv4 &&
        std::to_integer<std::uint8_t>(f[23]) == ip::proto::tcp &&
        (std::to_integer<std::uint8_t>(f[34 + 13]) & (tcp::flag::syn | tcp::flag::ack)) ==
            (tcp::flag::syn | tcp::flag::ack))
      ++synacks;
  CHECK(synacks >= 40u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: checksum offload in both directions") {
  fixed_clock clock;
  fixed_buffer_pool<2048, 8> tx, rx;
  net::stack_config cfg{.secret = random::key{3, 4}};
  cfg.mac = io::mac_address{{0x02, 0, 0, 0, 0, 0x02}};
  cfg.ip = {addr(2), 24, {}};
  paged_buffer_pool<> tcp_rx(cfg.tcp_rx_buffer), tcp_tx(cfg.tcp_tx_buffer);
  net::protocol_stack<> st(cfg, {}, time::clock_ref(clock), tx, {tcp_rx, tcp_tx});
  capture_sink out;
  io::packet_capabilities caps;
  caps.tx_checksum_offload = true;
  st.attach(&capture_sink::transmit, &out, caps);
  auto feed = [&](const std::vector<std::byte>& f, bool ok) {
    auto l = rx.try_acquire();
    std::memcpy(l.append(static_cast<std::uint32_t>(f.size())).data(), f.data(), f.size());
    st.input(std::move(l), ok);
  };
  feed(arp_reply_to(cfg.mac, addr(2)), false);
  // A segment to a closed port with a wrong checksum: dropped unless the device vouched.
  auto syn = syn_frame(cfg.mac, addr(2), 4000, 1);
  syn[14 + 20 + 16] ^= std::byte{0xff};
  feed(syn, false);
  CHECK_EQ(st.stats().bad_tcp, 1u);
  CHECK(out.frames.empty() || load_be16(out.frames.back().data() + 12) != ethernet::type_ipv4);
  feed(syn, true);
  CHECK_EQ(st.stats().bad_tcp, 1u);
  REQUIRE(!out.frames.empty());
  // The RST carries only the pseudo-header sum, for the device to complete.
  const auto& rst = out.frames.back();
  REQUIRE(std::to_integer<int>(rst[23]) == ip::proto::tcp);
  CHECK_EQ(load_be16(rst.data() + 34 + 16),
           ip::partial_checksum(addr(2), addr(99), ip::proto::tcp, 20));
  // Completing it as a device would gives a valid segment.
  auto done = rst;
  std::uint32_t sum = 0;
  for (std::size_t i = 34; i < done.size(); i += 2)
    sum += load_be16(done.data() + i);
  while (sum >> 16)
    sum = (sum & 0xffff) + (sum >> 16);
  store_be16(done.data() + 34 + 16, static_cast<std::uint16_t>(~sum));
  CHECK(tcp::parse(std::span(done).subspan(34), addr(2), addr(99), true).has_value());
}

namespace {
struct holding_sink { // keeps the frames, so the transmit pool runs dry
  std::vector<vtr::lease> frames;
  int refuse_after = -1; // the device refuses frames past this many (-1: never)
  static io::result<void> transmit(void* ctx, vtr::lease f, std::uint32_t) noexcept {
    auto* s = static_cast<holding_sink*>(ctx);
    if (s->refuse_after >= 0 && static_cast<int>(s->frames.size()) >= s->refuse_after)
      return std::unexpected(io::error::no_buffer_space);
    s->frames.push_back(std::move(f));
    return {};
  }
};
} // namespace

TEST_CASE("netstack-ipv4: a fragmented datagram short of frames fails whole; fragments carry "
          "the full UDP checksum even with offload") {
  fixed_clock clock;
  fixed_buffer_pool<2048, 3> tx;
  fixed_buffer_pool<4096, 2> app;
  net::stack_config cfg{.secret = random::key{3, 4}};
  cfg.mac = io::mac_address{{0x02, 0, 0, 0, 0, 0x02}};
  cfg.ip = {addr(2), 24, {}};
  cfg.tos = 0x20;
  paged_buffer_pool<> tcp_rx(cfg.tcp_rx_buffer), tcp_tx(cfg.tcp_tx_buffer);
  net::protocol_stack<> st(cfg, {}, time::clock_ref(clock), tx, {tcp_rx, tcp_tx});
  holding_sink out;
  io::packet_capabilities caps;
  caps.tx_checksum_offload = true; // a device cannot complete a fragmented datagram's sum
  caps.mtu = 9000;                 // jumbo: more than a frame holds, so 1500 is used
  st.attach(&holding_sink::transmit, &out, caps);
  CHECK_EQ(st.path_mtu(addr(99)), 1500);
  {
    fixed_buffer_pool<2048, 1> rx;
    auto l = rx.try_acquire();
    const auto arp = arp_reply_to(cfg.mac, addr(2));
    std::memcpy(l.append(static_cast<std::uint32_t>(arp.size())).data(), arp.data(), arp.size());
    st.input(std::move(l), false);
  }
  auto s = st.udp_bind(7000);
  s.set_ttl(9);
  auto send = [&](std::uint32_t n) {
    auto l = app.try_acquire();
    auto w = l.append(n);
    for (std::size_t i = 0; i < n; ++i)
      w[i] = static_cast<std::byte>(i * 5 + 1);
    return s.send_to(std::move(l), {addr(99), 9}).result.status;
  };
  // 2000 bytes: two fragments, three frames free.
  REQUIRE(send(2000).has_value());
  REQUIRE(out.frames.size() == 2u);
  {
    std::vector<std::byte> d(2008);
    for (auto& f : out.frames) {
      const auto b = f.bytes();
      CHECK_EQ(std::to_integer<int>(b[14 + 1]), 0x20); // the configured TOS
      CHECK_EQ(std::to_integer<int>(b[14 + 8]), 9);    // the socket's TTL
      const std::size_t off = std::size_t{load_be16(b.data() + 20) & 0x1fffu} * 8;
      const std::size_t len = load_be16(b.data() + 16) - 20u;
      std::memcpy(d.data() + off, b.data() + 34, len);
    }
    CHECK(udp::parse(d, addr(2), addr(99), true).has_value()); // the whole sum, verified
  }
  // 3000 bytes: three fragments, one frame left: refused, counted.
  auto r = send(3000);
  CHECK(!r.has_value() && r.error() == io::error::no_buffer_space);
  CHECK_EQ(st.stats().fragmentation_failures, 1u);
  CHECK_EQ(st.stats().datagrams_fragmented, 2u);
  // Frames free, but the device refuses the second fragment: refused too.
  out.frames.clear();
  out.refuse_after = 1;
  r = send(2000);
  CHECK(!r.has_value() && r.error() == io::error::no_buffer_space);
  CHECK_EQ(st.stats().fragmentation_failures, 2u);
  out.refuse_after = -1;
  out.frames.clear();
  // Past the IPv4 limit (65507 bytes of data): refused before any frame is taken.
  auto big_pool = std::make_unique<fixed_buffer_pool<65536, 1>>();
  auto big = big_pool->try_acquire();
  big.append(65508);
  r = s.send_to(std::move(big), {addr(99), 9}).result.status; // the code await_resume throws
  CHECK(!r.has_value() && r.error() == io::error::message_too_long);
  CHECK_EQ(st.stats().datagrams_fragmented, 3u);
}

namespace {
task<void> accept_one(net::tcp_listener& l, io::result<net::tcp_stream>* out) {
  *out = co_await l.accept();
}
} // namespace

TEST_CASE("netstack-ipv4: a connection that its peer resets before anybody accepts it gives its "
          "memory back, and accept takes the next") {
  sim_network n(23);
  auto& h = n.add_host(2);
  auto listener = h.net.tcp_listen(80);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  // More of them than the stack has connections, one after the other.
  for (std::uint16_t i = 0; i < 40; ++i) {
    const auto port = static_cast<std::uint16_t>(40100 + i);
    const std::uint32_t snd = handshake(n, peer, h, port);
    REQUIRE(snd != 0);
    CHECK_EQ(h.net.connections_in_use(), 1u);
    peer.send(tcp_frame(h.port.mac(), addr(2), port, 1001, snd, tcp::flag::rst));
    advance(n, milliseconds(1));
    CHECK_EQ(h.net.connections_in_use(), 0u);
  }
  REQUIRE(handshake(n, peer, h, 40001) != 0);
  io::result<net::tcp_stream> r = std::unexpected(io::error::io_failure);
  REQUIRE(n.run(accept_one(listener, &r), seconds(1)));
  REQUIRE(r.has_value());
  CHECK_EQ(r->peer_endpoint().port(), 40001u);
  r->close();
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

namespace {
// So many SYNs to port 80 from ports 43000 on, all before the first handshake completes, then
// the handshakes in order; the peers send nothing more. False if a SYN-ACK is missing.
bool completed(sim_network& n, raw_peer& peer, net::testing::sim_host& h, std::uint16_t count) {
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  peer.captured.clear();
  for (std::uint16_t i = 0; i < count; ++i) {
    peer.send(syn_frame(h.port.mac(), addr(2), static_cast<std::uint16_t>(43000 + i), 1000));
    advance(n, microseconds(100));
  }
  advance(n, milliseconds(1));
  std::vector<std::uint32_t> next(count);
  for (auto& f : peer.captured)
    if (f.size() >= 54 && std::to_integer<std::uint8_t>(f[23]) == ip::proto::tcp &&
        load_be16(f.data() + 36) - 43000u < count)
      next[load_be16(f.data() + 36) - 43000u] = load_be32(f.data() + 38) + 1;
  for (std::uint16_t i = 0; i < count; ++i) {
    if (next[i] == 0)
      return false;
    peer.send(tcp_frame(h.port.mac(), addr(2), static_cast<std::uint16_t>(43000 + i), 1001, next[i],
                        tcp::flag::ack));
    advance(n, milliseconds(1));
  }
  return true;
}
} // namespace

TEST_CASE("netstack-ipv4: as many connections as the stack has wait to be accepted, none is "
          "refused, and accept takes them in order") {
  sim_network n(25);
  auto& h = n.add_host(2);
  auto listener = h.net.tcp_listen(80);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  // Twelve wait already when the others' SYNs come.
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  for (std::uint16_t i = 0; i < 12; ++i)
    REQUIRE(handshake(n, peer, h, static_cast<std::uint16_t>(42988 + i)) != 0);
  REQUIRE(completed(n, peer, h, 20));
  CHECK_EQ(h.net.connections_in_use(), 32u);
  CHECK_EQ(h.net.stats().tcp_syn_dropped, 0u);
  CHECK_EQ(h.net.stats().tcp_syn_cookies_sent, 0u);
  for (std::uint16_t i = 0; i < 32; ++i) {
    io::result<net::tcp_stream> r = std::unexpected(io::error::io_failure);
    REQUIRE(n.run(accept_one(listener, &r), seconds(1)));
    REQUIRE(r.has_value());
    CHECK_EQ(r->peer_endpoint().port(), 42988u + i);
    r->close();
  }
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: closing a listener resets the connections that wait to be accepted, and "
          "their slots serve new connections") {
  sim_network n(26);
  auto& h = n.add_host(2);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  {
    auto listener = h.net.tcp_listen(80);
    REQUIRE(completed(n, peer, h, 10));
    CHECK_EQ(h.net.connections_in_use(), 10u);
  }
  advance(n, milliseconds(1));
  CHECK_EQ(h.net.connections_in_use(), 0u);
  // A listener on the same port starts with an empty waiting list.
  auto again = h.net.tcp_listen(80);
  REQUIRE(handshake(n, peer, h, 44000) != 0);
  io::result<net::tcp_stream> r = std::unexpected(io::error::io_failure);
  REQUIRE(n.run(accept_one(again, &r), seconds(1)));
  REQUIRE(r.has_value());
  CHECK_EQ(r->peer_endpoint().port(), 44000u);
  r->close();
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: closing a listener resets its half-open connections") {
  sim_network n(24);
  auto& h = n.add_host(2);
  auto l = h.net.tcp_listen(80);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  peer.captured.clear();
  peer.send(syn_frame(h.port.mac(), addr(2), 41000, 1000));
  advance(n, milliseconds(1));
  std::uint32_t isn = 0;
  for (auto& f : peer.captured)
    if (f.size() >= 54 && std::to_integer<std::uint8_t>(f[23]) == ip::proto::tcp &&
        load_be16(f.data() + 36) == 41000)
      isn = load_be32(f.data() + 38);
  REQUIRE(isn != 0);
  REQUIRE(h.net.connections_in_use() == 1u);
  peer.captured.clear();
  l.close();
  advance(n, milliseconds(1));
  CHECK_EQ(h.net.connections_in_use(), 0u);
  bool reset = false;
  for (auto& f : peer.captured)
    if (f.size() >= 54 && std::to_integer<std::uint8_t>(f[23]) == ip::proto::tcp &&
        load_be16(f.data() + 36) == 41000 &&
        (std::to_integer<std::uint8_t>(f[34 + 13]) & tcp::flag::rst))
      reset = true;
  CHECK(reset);
  // The peer's ACK arrives late: no connection takes it, none is left behind.
  peer.send(tcp_frame(h.port.mac(), addr(2), 41000, 1001, isn + 1, tcp::flag::ack));
  advance(n, seconds(1));
  CHECK_EQ(h.net.connections_in_use(), 0u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: closing a listener resets its own half-open connections, not "
          "another's, and a SYN to its port is then reset") {
  sim_network n(24);
  auto& host = n.add_host(2);
  const io::mac_address mac = host.port.mac();
  net::stack& st = host.net;
  auto web = st.tcp_listen(80);
  auto other = st.tcp_listen(81);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(mac, addr(2)));
  advance(n, milliseconds(1));
  // Interleaved, so neither listener's connections are together in the half-open list.
  for (std::uint16_t i = 0; i < 3; ++i) {
    peer.send(syn_frame(mac, addr(2), static_cast<std::uint16_t>(41000 + i), 1000));
    peer.send(syn_frame(mac, addr(2), static_cast<std::uint16_t>(42000 + i), 1000, 81));
  }
  advance(n, milliseconds(1));
  REQUIRE(st.connections_in_use() == 6u);
  peer.captured.clear();
  web.close();
  advance(n, milliseconds(1));
  CHECK_EQ(st.connections_in_use(), 3u); // port 81's stay
  // The reset each closed one sent, by the peer's port.
  const auto resets_to = [&](std::uint16_t first) {
    std::size_t resets = 0;
    for (auto& f : peer.captured)
      if (f.size() >= 54 && std::to_integer<std::uint8_t>(f[23]) == ip::proto::tcp &&
          load_be16(f.data() + 36) >= first && load_be16(f.data() + 36) < first + 3 &&
          (std::to_integer<std::uint8_t>(f[34 + 13]) & tcp::flag::rst))
        ++resets;
    return resets;
  };
  CHECK_EQ(resets_to(41000), 3u);
  CHECK_EQ(resets_to(42000), 0u);
  // The port is no longer listened on: a new SYN to it takes no slot and is reset.
  peer.captured.clear();
  peer.send(syn_frame(mac, addr(2), 41005, 5000));
  advance(n, milliseconds(1));
  CHECK_EQ(st.connections_in_use(), 3u);
  CHECK_EQ(resets_to(41004), 1u);
  other.close();
  advance(n, milliseconds(1));
  CHECK_EQ(st.connections_in_use(), 0u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

namespace {
// Writes 1500-byte leases until one fails, or `last` is set when a write completes;
// records every result.
task<void> write_until_stopped(net::tcp_stream& s, buffer_pool& pool, const bool* last,
                               std::vector<io::result<std::size_t>>* out) {
  for (;;) {
    auto b = pool.try_acquire();
    b.append(1500);
    auto w = co_await s.write(std::move(b));
    out->push_back(w.status);
    if (!w.status || *last)
      co_return;
  }
}
// Reads once, then at once writes a 1500-byte lease (barging past a woken writer).
task<void> read_then_write(net::tcp_stream& s, buffer_pool& pool, io::cancel_token t,
                           io::result<std::size_t>* read, io::result<std::size_t>* wrote) {
  auto r = co_await s.read(pool.try_acquire(), t);
  *read = r.status;
  auto b = pool.try_acquire();
  b.append(1500);
  auto w = co_await s.write(std::move(b), t);
  *wrote = w.status;
}
} // namespace

TEST_CASE("netstack-ipv4: a writer woken for room keeps it against a barging write") {
  sim_network n(25);
  auto& h = n.add_host(2);
  auto l = h.net.tcp_listen(80);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  const std::uint32_t snd = handshake(n, peer, h, 42000);
  REQUIRE(snd != 0);
  io::result<net::tcp_stream> acc = std::unexpected(io::error::io_failure);
  REQUIRE(n.run(accept_one(l, &acc), seconds(1)));
  REQUIRE(acc.has_value());
  fixed_buffer_pool<2048, 8> pool;
  io::cancel_source stop;
  bool last = false;
  std::vector<io::result<std::size_t>> writes;
  io::result<std::size_t> read = std::unexpected(io::error::io_failure);
  io::result<std::size_t> barged = std::unexpected(io::error::io_failure);
  // The writer fills the send ring (the peer acknowledges nothing) and waits.
  n.ex.spawn(write_until_stopped(*acc, pool, &last, &writes));
  n.ex.spawn(read_then_write(*acc, pool, stop.token(), &read, &barged));
  advance(n, milliseconds(10));
  const tcp::connection* k = h.net.connection_for(*acc);
  REQUIRE(k != nullptr);
  REQUIRE(k->writable_bytes() == 0u); // the writer waits for room
  // One segment acknowledges 1000 bytes and carries data: the reader and the writer are
  // both woken, the reader first, and its write would take the 1000 bytes of room.
  std::byte data[10]{};
  tcp::segment s;
  s.source_port = 42000;
  s.destination_port = 80;
  s.sequence = tcp::seq{1001};
  s.acknowledgment = tcp::seq{snd + 1000};
  s.flags = tcp::flag::ack | tcp::flag::psh;
  s.window = 8192;
  s.payload = data;
  std::vector<std::byte> seg(tcp::header_length(s) + sizeof data);
  std::memcpy(seg.data() + tcp::header_length(s), data, sizeof data);
  tcp::write(seg, s, addr(99), addr(2));
  const std::size_t before = writes.size();
  last = true; // one suspended writer at a time: the first stops after this write
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::tcp, seg, 42000));
  advance(n, milliseconds(1));
  REQUIRE(read.has_value());
  CHECK_EQ(*read, 10u);
  REQUIRE(writes.size() == before + 1);
  CHECK(writes[before].has_value()); // not canceled: the room was the writer's
  CHECK_EQ(writes[before].value_or(0), 1000u);
  for (auto& w : writes)
    CHECK(w.has_value());
  // The barging write found no room and waits; cancel it.
  stop.request_cancel();
  advance(n, milliseconds(1));
  CHECK(!barged && barged.error() == io::error::canceled);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

namespace {
task<void> accept_all(net::tcp_listener& l, std::vector<net::tcp_stream>* out, io::cancel_token t) {
  for (;;) {
    auto r = co_await l.accept(t);
    if (r)
      out->push_back(std::move(*r));
    else if (r.error() != io::error::connection_aborted)
      co_return;
  }
}
} // namespace

TEST_CASE("netstack-ipv4: as many clients as slots connecting at once are all admitted") {
  sim_network n(24);
  auto& h = n.add_host(2);
  auto l = h.net.tcp_listen(80);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  std::vector<net::tcp_stream> accepted;
  io::cancel_source stop;
  n.ex.spawn(accept_all(l, &accepted, stop.token()));
  // All SYNs first (a wave of reconnecting clients), then all the handshakes complete.
  peer.captured.clear();
  for (std::uint16_t i = 0; i < 32; ++i)
    peer.send(syn_frame(h.port.mac(), addr(2), static_cast<std::uint16_t>(41000 + i), 1000));
  advance(n, milliseconds(1));
  std::size_t acked = 0;
  std::vector<std::pair<std::uint16_t, std::uint32_t>> peers; // port, server's next sequence
  for (auto& f : std::vector(peer.captured))
    if (f.size() >= 54 && std::to_integer<std::uint8_t>(f[23]) == ip::proto::tcp) {
      const std::uint16_t port = load_be16(f.data() + 36);
      peers.emplace_back(port, load_be32(f.data() + 38) + 1);
      peer.send(tcp_frame(h.port.mac(), addr(2), port, 1001, peers.back().second, tcp::flag::ack));
      ++acked;
    }
  advance(n, milliseconds(5));
  CHECK_EQ(acked, 32u);
  CHECK_EQ(accepted.size(), 32u);
  CHECK_EQ(h.net.stats().tcp_syn_evicted, 0u);
  CHECK_EQ(h.net.stats().tcp_resets_sent, 0u);

  // They all close and reconnect at once (an HTTP server's per-connection request limit
  // does this): each client's FIN, the server's close (LAST-ACK, its FIN not yet
  // acknowledged), then the new SYNs. Every slot is taken by a connection waiting only on
  // a FIN; each is reclaimed for a new client, and no handshake is evicted.
  for (auto [port, next] : peers)
    peer.send(tcp_frame(h.port.mac(), addr(2), port, 1001, next, tcp::flag::fin | tcp::flag::ack));
  advance(n, milliseconds(1));
  for (auto& s : accepted)
    s.close();
  advance(n, milliseconds(1));
  peer.captured.clear();
  for (std::uint16_t i = 0; i < 32; ++i)
    peer.send(syn_frame(h.port.mac(), addr(2), static_cast<std::uint16_t>(42000 + i), 5000));
  advance(n, milliseconds(1));
  std::size_t synacks = 0;
  for (auto& f : peer.captured)
    if (f.size() >= 54 && std::to_integer<std::uint8_t>(f[23]) == ip::proto::tcp &&
        load_be16(f.data() + 36) >= 42000 &&
        (std::to_integer<std::uint8_t>(f[34 + 13]) & (tcp::flag::syn | tcp::flag::ack)) ==
            (tcp::flag::syn | tcp::flag::ack))
      ++synacks;
  CHECK_EQ(synacks, 32u);
  CHECK_EQ(h.net.stats().tcp_syn_evicted, 0u);
  CHECK_EQ(h.net.connections_in_use(), 32u);
  stop.request_cancel();
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: a SYN waits for a draining connection instead of evicting") {
  sim_network n(25);
  n.syn_cookies = false; // eviction alone
  auto& h = n.add_host(2);
  auto l = h.net.tcp_listen(80);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  // One connection the application has shut down, and whose FIN the peer has answered
  // with its own: TIME-WAIT, but the application has yet to close its stream.
  const std::uint32_t next = handshake(n, peer, h, 43000);
  REQUIRE(next != 0);
  io::result<net::tcp_stream> r = std::unexpected(io::error::io_failure);
  REQUIRE(n.run(accept_one(l, &r), seconds(1)));
  REQUIRE(r.has_value());
  r->shutdown_write();
  advance(n, milliseconds(1));
  peer.send(
      tcp_frame(h.port.mac(), addr(2), 43000, 1001, next + 1, tcp::flag::fin | tcp::flag::ack));
  advance(n, milliseconds(1));
  // Half-open connections fill the other slots; one more SYN finds no slot.
  for (std::uint16_t i = 0; i < 32; ++i)
    peer.send(syn_frame(h.port.mac(), addr(2), static_cast<std::uint16_t>(44000 + i), 1000));
  advance(n, milliseconds(1));
  CHECK_EQ(h.net.connections_in_use(), 32u);
  CHECK_EQ(h.net.stats().tcp_syn_dropped, 1u); // dropped, to be retransmitted
  CHECK_EQ(h.net.stats().tcp_syn_evicted, 0u); // no handshake was reset for it
  // Once the application closes, the slot goes to the next SYN.
  r->close();
  advance(n, milliseconds(1));
  peer.captured.clear();
  peer.send(syn_frame(h.port.mac(), addr(2), 44031, 1000)); // the retransmission
  advance(n, milliseconds(1));
  CHECK_EQ(h.net.stats().tcp_syn_dropped, 1u);
  CHECK_EQ(h.net.stats().tcp_syn_evicted, 0u);
  bool answered = false;
  for (auto& f : peer.captured)
    answered |= f.size() >= 54 && std::to_integer<std::uint8_t>(f[23]) == ip::proto::tcp &&
                load_be16(f.data() + 36) == 44031;
  CHECK(answered);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

namespace {
task<void> write_n(net::tcp_stream& s, buffer_pool& pool, std::uint32_t n) {
  vtr::lease l = pool.try_acquire();
  std::memset(l.append(n).data(), 'r', n);
  (void)co_await io::write_all(s, std::move(l));
}
} // namespace

TEST_CASE("netstack-ipv4: a closed connection held by a zero window does not stop SYN eviction") {
  // Before: any FIN-WAIT-1 connection made a SYN wait for it to drain, but one whose peer
  // closed its window and went silent never drains (it probes for minutes), so a SYN flood
  // then refused every new client.
  sim_network n(26);
  n.syn_cookies = false; // eviction alone
  auto& h = n.add_host(2);
  auto l = h.net.tcp_listen(80);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  const std::uint32_t next = handshake(n, peer, h, 43000);
  REQUIRE(next != 0);
  io::result<net::tcp_stream> r = std::unexpected(io::error::io_failure);
  REQUIRE(n.run(accept_one(l, &r), seconds(1)));
  REQUIRE(r.has_value());
  // The peer takes 100 bytes, then closes its window; 100 more wait for it to open.
  fixed_buffer_pool<2048, 4> pool;
  n.ex.spawn(write_n(*r, pool, 100));
  advance(n, milliseconds(1));
  peer.send(tcp_frame(h.port.mac(), addr(2), 43000, 1001, next + 100, tcp::flag::ack, 0));
  advance(n, milliseconds(1));
  n.ex.spawn(write_n(*r, pool, 100));
  advance(n, milliseconds(1));
  r->close(); // orphaned in FIN-WAIT-1 with data held
  advance(n, milliseconds(1));
  // A flood: the 32nd SYN on finds no free slot and evicts the oldest half-open one.
  for (std::uint16_t i = 0; i < 40; ++i) {
    peer.send(syn_frame(h.port.mac(), addr(2), static_cast<std::uint16_t>(44000 + i), 1000));
    advance(n, milliseconds(1));
  }
  CHECK_EQ(h.net.stats().tcp_syn_dropped, 0u);
  CHECK(h.net.stats().tcp_syn_evicted >= 8u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: a closed connection whose peer stopped acknowledging is reset for a "
          "new one on a full table (decision 0064)") {
  // Review M4R-1: peers that complete the handshake and then vanish leave every connection
  // the application closes in FIN-WAIT-1 for the minutes of its FIN's retransmissions.
  // Those connections must not keep new clients out of a full table, with or without SYN
  // cookies; a fresh one (no timeout yet) is still waited for, as a draining connection.
  for (const bool cookies : {false, true}) {
    sim_network n(28);
    n.syn_cookies = cookies;
    auto& h = n.add_host(2);
    auto l = h.net.tcp_listen(80);
    raw_peer peer(n.seg);
    n.ex.spawn(capture(peer));
    peer.send(arp_reply_to(h.port.mac(), addr(2)));
    advance(n, milliseconds(1));
    std::vector<net::tcp_stream> accepted;
    io::cancel_source stop;
    n.ex.spawn(accept_all(l, &accepted, stop.token()));
    for (std::uint16_t i = 0; i < 32; ++i)
      REQUIRE(handshake(n, peer, h, static_cast<std::uint16_t>(43000 + i)) != 0);
    advance(n, milliseconds(1));
    REQUIRE(accepted.size() == 32u);
    // The application closes them all; the peer acknowledges nothing from now on.
    for (auto& s : accepted)
      s.close();
    advance(n, milliseconds(1));
    CHECK_EQ(h.net.connections_in_use(), 32u);
    // Within the first retransmission timeout they count as draining: a SYN waits
    // (dropped, or answered with a cookie), nothing is reset.
    peer.captured.clear();
    peer.send(syn_frame(h.port.mac(), addr(2), 44000, 1000));
    advance(n, milliseconds(1));
    CHECK_EQ(h.net.stats().tcp_orphans_reset, 0u);
    CHECK_EQ(h.net.stats().tcp_syn_evicted, 0u);
    CHECK_EQ(h.net.connections_in_use(), 32u);
    // After it, a new client gets the slot of the one that timed out first, which is reset.
    advance(n, seconds(2));
    // (Three timeouts made the neighbor entry stale, RFC 9293 MUST-20: answer its ARP.)
    peer.send(arp_reply_to(h.port.mac(), addr(2)));
    advance(n, milliseconds(1));
    peer.captured.clear();
    const std::uint32_t next = handshake(n, peer, h, 44001);
    CHECK(next != 0);
    advance(n, milliseconds(1));
    CHECK_EQ(h.net.stats().tcp_orphans_reset, 1u);
    CHECK_EQ(h.net.stats().tcp_syn_evicted, 0u);
    CHECK_EQ(accepted.size(), 33u);
    CHECK_EQ(h.net.connections_in_use(), 32u);
    std::size_t resets = 0;
    for (auto& f : peer.captured)
      if (f.size() >= 54 && std::to_integer<std::uint8_t>(f[23]) == ip::proto::tcp &&
          load_be16(f.data() + 36) >= 43000 && load_be16(f.data() + 36) < 43032 &&
          (std::to_integer<std::uint8_t>(f[34 + 13]) & tcp::flag::rst) != 0)
        ++resets;
    CHECK_EQ(resets, 1u);
    stop.request_cancel();
    peer.stop.request_cancel();
    advance(n, milliseconds(1));
  }
}

namespace {
struct manual_clock {
  instant t{1'000'000'000};
  instant now() const noexcept { return t; }
};
} // namespace

namespace {
// A frame of segment `s` from the peer to the host at 10.0.0.2 (port fields included).
std::vector<std::byte> segment_frame(io::mac_address to_mac, const tcp::segment& s,
                                     std::span<const std::byte> payload = {}) {
  std::vector<std::byte> seg(tcp::header_length(s) + payload.size());
  if (!payload.empty())
    std::memcpy(seg.data() + tcp::header_length(s), payload.data(), payload.size());
  tcp::segment t = s;
  t.payload = std::span<const std::byte>(seg).subspan(tcp::header_length(s));
  tcp::write(seg, t, addr(99), addr(2));
  return ipv4_frame(to_mac, addr(2), ip::proto::tcp, seg, s.source_port);
}
// The TCP segments the host sent to peer port `dport`, parsed.
std::vector<tcp::segment> segments_to(const raw_peer& p, std::uint16_t dport) {
  std::vector<tcp::segment> v;
  for (auto& f : p.captured) {
    if (f.size() < 54 || load_be16(f.data() + 12) != ethernet::type_ipv4 ||
        std::to_integer<std::uint8_t>(f[23]) != ip::proto::tcp)
      continue;
    const std::size_t total = load_be16(f.data() + 16);
    auto s =
        tcp::parse(std::span<const std::byte>(f).subspan(34, total - 20), addr(2), addr(99), true);
    if (s && s->destination_port == dport)
      v.push_back(*s);
  }
  return v;
}
// Fills every free connection slot (32) with half-open connections, then sends `extra`
// more SYNs.
void syn_flood(sim_network& n, raw_peer& peer, net::testing::sim_host& h, int extra) {
  for (int i = 0; i < 32 + extra; ++i) {
    peer.send(syn_frame(h.port.mac(), addr(2), static_cast<std::uint16_t>(30000 + i),
                        1000u * static_cast<std::uint32_t>(i)));
    advance(n, milliseconds(1));
  }
}
task<void> read_into(net::tcp_stream& s, buffer_pool& pool, std::vector<std::byte>* out) {
  auto r = co_await s.read(pool.try_acquire());
  if (r.status) {
    auto b = r.buffer.bytes();
    out->assign(b.begin(), b.end());
  }
}
tcp::segment client_syn(std::uint16_t sport, bool options) {
  tcp::segment s;
  s.source_port = sport;
  s.destination_port = 80;
  s.sequence = tcp::seq{7000};
  s.flags = tcp::flag::syn;
  s.window = 65535;
  s.mss = 1400;
  if (options) {
    s.wscale = 7;
#if VTR_TCP_TIMESTAMPS
    s.has_ts = true;
    s.tsval = 555;
#endif
#if VTR_TCP_SACK
    s.sack_permitted = true;
#endif
  }
  return s;
}
} // namespace

TEST_CASE("netstack-ipv4: with SYN cookies a flood evicts nothing, and a client completing a "
          "cookie handshake gets a connection with its options (RFC 4987 3.6)") {
  for (const bool options : {true, false}) {
    sim_network n(27);
    auto& h = n.add_host(2);
    auto l = h.net.tcp_listen(80);
    raw_peer peer(n.seg);
    n.ex.spawn(capture(peer));
    peer.send(arp_reply_to(h.port.mac(), addr(2)));
    advance(n, milliseconds(1));
    syn_flood(n, peer, h, 8);
    CHECK_EQ(h.net.connections_in_use(), 32u);
    CHECK_EQ(h.net.stats().tcp_syn_evicted, 0u);
    CHECK_EQ(h.net.stats().tcp_syn_cookies_sent, 8u);
    CHECK_EQ(h.net.stats().tcp_syn_dropped, 0u);
    // A client's SYN: answered with a cookie.
    peer.captured.clear();
    const tcp::segment syn = client_syn(41000, options);
    peer.send(segment_frame(h.port.mac(), syn));
    advance(n, milliseconds(1));
    CHECK_EQ(h.net.stats().tcp_syn_cookies_sent, 9u);
    auto out = segments_to(peer, 41000);
    REQUIRE(out.size() == 1u);
    const tcp::segment sa = out[0];
    REQUIRE(sa.has(tcp::flag::syn) && sa.has(tcp::flag::ack));
    CHECK(sa.acknowledgment == tcp::seq{7001});
    CHECK_EQ(sa.mss, 1460);
    {
      // The cookie's MAC is keyed by its own subkey of the secret, not the ISN key, which
      // also gives timestamp offsets (P9R-17).
      namespace in = net::internal;
      const auto secret = sim_network::host_type::config(h.port.mac(), {}, 2).secret;
      const std::uint32_t period = sa.sequence.v >> in::cookie_period_shift;
      const auto idx = static_cast<std::uint8_t>((sa.sequence.v >> in::cookie_mss_shift) & 7);
      const std::uint64_t w[3] = {std::uint64_t{addr(2).value} << 32 | addr(99).value,
                                  std::uint64_t{80} << 16 | 41000,
                                  in::cookie_word(period, idx, 7000)};
      CHECK_EQ(sa.sequence.v, in::cookie_value(period, idx,
                                               random::siphash24_words(
                                                   random::derive(secret, in::purpose_cookie), w)));
      CHECK(sa.sequence.v !=
            in::cookie_value(period, idx,
                             random::siphash24_words(random::derive(secret, in::purpose_isn), w)));
    }
#if VTR_TCP_TIMESTAMPS
    CHECK_EQ(sa.wscale, options ? 0 : -1); // 8 KiB buffers: shift 0, offered as asked
    CHECK_EQ(sa.has_ts, options);
    if (options)
      CHECK_EQ(sa.tsecr, 555u);
#endif
#if VTR_TCP_SACK
    CHECK_EQ(sa.sack_permitted, options);
#endif
    // Its ACK, with data: a connection, which the listener accepts.
    tcp::segment ack;
    ack.source_port = 41000;
    ack.destination_port = 80;
    ack.sequence = tcp::seq{7001};
    ack.acknowledgment = sa.sequence + 1;
    ack.flags = tcp::flag::ack | tcp::flag::psh;
    ack.window = 512; // scaled by 7 when negotiated
#if VTR_TCP_TIMESTAMPS
    if (options) {
      ack.has_ts = true;
      ack.tsval = 556;
      ack.tsecr = sa.tsval;
    }
#endif
    const std::byte hello[5] = {std::byte{'h'}, std::byte{'e'}, std::byte{'l'}, std::byte{'l'},
                                std::byte{'o'}};
    peer.captured.clear();
    peer.send(segment_frame(h.port.mac(), ack, hello));
    advance(n, milliseconds(1));
    CHECK_EQ(h.net.stats().tcp_syn_cookies_accepted, 1u);
    CHECK_EQ(h.net.stats().tcp_syn_evicted, 1u); // its slot: the oldest half-open one
    CHECK_EQ(h.net.stats().tcp_resets_sent, 0u);
    io::result<net::tcp_stream> r = std::unexpected(io::error::io_failure);
    REQUIRE(n.run(accept_one(l, &r), seconds(1)));
    REQUIRE(r.has_value());
    fixed_buffer_pool<2048, 4> pool;
    std::vector<std::byte> got;
    REQUIRE(n.run(read_into(*r, pool, &got), seconds(1)));
    CHECK(got == std::vector<std::byte>(hello, hello + 5));
    // The connection's ACK of the data, with the negotiated options.
    advance(n, milliseconds(300));
    out = segments_to(peer, 41000);
    REQUIRE(!out.empty());
    CHECK(out.back().acknowledgment == tcp::seq{7006});
#if VTR_TCP_TIMESTAMPS
    CHECK_EQ(out.back().has_ts, options);
    if (options)
      CHECK_EQ(out.back().tsecr, 556u);
#endif
    peer.stop.request_cancel();
    advance(n, milliseconds(1));
  }
}

namespace {
task<void> write_some(net::tcp_stream& s, buffer_pool& pool, std::uint32_t n) {
  vtr::lease l = pool.try_acquire();
  std::memset(l.append(n).data(), 'c', n);
  (void)co_await io::write_all(s, std::move(l));
}
// A cookie for a SYN from `sport` (the host must be flooded), or nothing.
std::optional<tcp::seq> get_cookie(sim_network& n, raw_peer& peer, net::testing::sim_host& h,
                                   std::uint16_t sport) {
  peer.captured.clear();
  peer.send(segment_frame(h.port.mac(), client_syn(sport, false)));
  advance(n, milliseconds(1));
  auto out = segments_to(peer, sport);
  if (out.size() != 1)
    return std::nullopt;
  return out[0].sequence;
}
// Returns it: the handshake's ACK.
void return_cookie(sim_network& n, raw_peer& peer, net::testing::sim_host& h, std::uint16_t sport,
                   tcp::seq cookie) {
  tcp::segment a;
  a.source_port = sport;
  a.destination_port = 80;
  a.sequence = tcp::seq{7001};
  a.acknowledgment = cookie + 1;
  a.flags = tcp::flag::ack;
  a.window = 65535;
  peer.send(segment_frame(h.port.mac(), a));
  advance(n, milliseconds(1));
}
} // namespace

TEST_CASE("netstack-ipv4: a connection from a SYN cookie starts from the path MTU estimate and "
          "waits only for a free connection") {
  sim_network n(29);
  auto& h = n.add_host(2);
  auto l = h.net.tcp_listen(80);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  // The path to the peer learned at 576 (from an error about a UDP datagram).
  auto u = h.net.udp_bind(5353);
  lower_path_to_peer(n, peer, h);
  REQUIRE(h.net.path_mtu(addr(99)) == 576);
  syn_flood(n, peer, h, 0);
  // 32 cookie connections, each in the place of a flood's, are all that the stack has; nobody
  // accepts them, and a 33rd has to wait.
  tcp::seq cookies[33];
  for (std::uint16_t i = 0; i < 33; ++i) {
    auto c = get_cookie(n, peer, h, static_cast<std::uint16_t>(42000 + i));
    REQUIRE(c.has_value());
    cookies[i] = *c;
  }
  const std::uint64_t dropped = h.net.stats().tcp_syn_dropped;
  for (std::uint16_t i = 0; i < 32; ++i)
    return_cookie(n, peer, h, static_cast<std::uint16_t>(42000 + i), cookies[i]);
  CHECK_EQ(h.net.stats().tcp_syn_cookies_accepted, 32u);
  CHECK_EQ(h.net.stats().tcp_syn_dropped, dropped);
  return_cookie(n, peer, h, 42032, cookies[32]);
  CHECK_EQ(h.net.stats().tcp_syn_cookies_accepted, 32u);
  CHECK_EQ(h.net.stats().tcp_resets_sent, 0u);          // the last is dropped, not reset
  CHECK_EQ(h.net.stats().tcp_syn_dropped, dropped + 1); // and counted
  io::result<net::tcp_stream> r = std::unexpected(io::error::io_failure);
  REQUIRE(n.run(accept_one(l, &r), seconds(1)));
  REQUIRE(r.has_value());
  // Its data goes in segments that fit the path (576 - 40).
  fixed_buffer_pool<2048, 4> pool;
  peer.captured.clear();
  n.ex.spawn(write_some(*r, pool, 1400));
  advance(n, milliseconds(5));
  std::size_t largest = 0, total = 0;
  for (auto& s : segments_to(peer, 42000)) {
    largest = std::max(largest, s.payload.size());
    total += s.payload.size();
  }
  CHECK(total >= 536u); // the first window (the peer acknowledges nothing)
  CHECK_EQ(largest, 536u);
  // The client of one that waits leaves, and the last one's retransmitted ACK takes its place.
  peer.send(tcp_frame(h.port.mac(), addr(2), 42005, 7001, (cookies[5] + 1).v, tcp::flag::rst));
  advance(n, milliseconds(1));
  return_cookie(n, peer, h, 42032, cookies[32]);
  CHECK_EQ(h.net.stats().tcp_syn_cookies_accepted, 33u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: an accept woken for a connection that is reset at once says so, and is "
          "not canceled") {
  sim_network n(23);
  auto& h = n.add_host(2);
  auto listener = h.net.tcp_listen(80);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  peer.captured.clear();
  peer.send(syn_frame(h.port.mac(), addr(2), 40000, 1000));
  advance(n, milliseconds(1));
  auto answers = segments_to(peer, 40000);
  REQUIRE(answers.size() == 1u);
  const std::uint32_t next = (answers[0].sequence + 1).v;
  io::result<net::tcp_stream> r = std::unexpected(io::error::io_failure);
  n.ex.spawn(accept_one(listener, &r));
  advance(n, milliseconds(1));
  peer.send(tcp_frame(h.port.mac(), addr(2), 40000, 1001, next, tcp::flag::ack));
  peer.send(tcp_frame(h.port.mac(), addr(2), 40000, 1001, next, tcp::flag::rst));
  advance(n, milliseconds(1));
  REQUIRE(!r.has_value());
  CHECK(r.error() == io::error::connection_aborted); // not canceled: try again
  CHECK_EQ(h.net.connections_in_use(), 0u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: a SYN flood takes nothing from connections that wait to be accepted, and "
          "no memory for each SYN once the table is full") {
  sim_network n(31);
  auto& h = n.add_host(2);
  auto listener = h.net.tcp_listen(80);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  REQUIRE(completed(n, peer, h, 12));
  syn_flood(n, peer, h, 200);
  CHECK_EQ(h.net.connections_in_use(), 32u);
  CHECK_EQ(h.net.stats().tcp_syn_cookies_sent, 212u); // 232 SYNs, 20 free connections
  CHECK_EQ(h.net.stats().tcp_syn_evicted, 0u);
  CHECK_EQ(h.net.stats().tcp_syn_dropped, 0u);
  for (std::uint16_t i = 0; i < 12; ++i) {
    io::result<net::tcp_stream> r = std::unexpected(io::error::io_failure);
    REQUIRE(n.run(accept_one(listener, &r), seconds(1)));
    REQUIRE(r.has_value());
    CHECK_EQ(r->peer_endpoint().port(), 43000u + i);
    r->close();
  }
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: a forged, altered or stale SYN cookie is reset, not accepted") {
  sim_network n(28);
  auto& h = n.add_host(2);
  auto l = h.net.tcp_listen(80);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  syn_flood(n, peer, h, 0);
  peer.captured.clear();
  peer.send(segment_frame(h.port.mac(), client_syn(41001, false)));
  advance(n, milliseconds(1));
  auto out = segments_to(peer, 41001);
  REQUIRE(out.size() == 1u);
  const tcp::seq cookie = out[0].sequence;
  auto ack_with = [&](tcp::seq seq, tcp::seq ack) {
    tcp::segment a;
    a.source_port = 41001;
    a.destination_port = 80;
    a.sequence = seq;
    a.acknowledgment = ack;
    a.flags = tcp::flag::ack;
    a.window = 8192;
    peer.send(segment_frame(h.port.mac(), a));
    advance(n, milliseconds(1));
  };
  const auto resets = h.net.stats().tcp_resets_sent;
  ack_with(tcp::seq{7001}, cookie + 2);                // not the cookie
  ack_with(tcp::seq{7001}, cookie + (1 + (1u << 16))); // a MAC bit far from the low ones
  ack_with(tcp::seq{7001}, cookie + (1 + (1u << 24))); // another MSS index
  ack_with(tcp::seq{7002}, cookie + 1);                // another client ISN
  CHECK_EQ(h.net.stats().tcp_resets_sent, resets + 4);
  CHECK_EQ(h.net.stats().tcp_syn_cookies_accepted, 0u);
  // Two periods later (at least 128 s): stale.
  advance(n, seconds(130));
  peer.send(arp_reply_to(h.port.mac(), addr(2))); // the neighbor entry has expired
  advance(n, milliseconds(1));
  ack_with(tcp::seq{7001}, cookie + 1);
  CHECK_EQ(h.net.stats().tcp_resets_sent, resets + 5);
  CHECK_EQ(h.net.stats().tcp_syn_cookies_accepted, 0u);
  // A fresh one returned within a period (63 s later: perhaps in the next) is good.
  syn_flood(n, peer, h, 0); // the first flood's handshakes have timed out
  peer.captured.clear();
  peer.send(segment_frame(h.port.mac(), client_syn(41001, false)));
  advance(n, milliseconds(1));
  out = segments_to(peer, 41001);
  REQUIRE(out.size() == 1u);
  CHECK_EQ(h.net.stats().tcp_syn_cookies_sent, 2u);
  advance(n, seconds(63));
  ack_with(tcp::seq{7001}, out[0].sequence + 1);
  CHECK_EQ(h.net.stats().tcp_syn_cookies_accepted, 1u);
  CHECK_EQ(h.net.stats().tcp_resets_sent, resets + 5);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: frames waiting on evicted ARP resolutions are released") {
  manual_clock clock;
  fixed_buffer_pool<2048, 64> tx, rx;
  net::stack_config cfg{.secret = random::key{5, 6}};
  cfg.mac = io::mac_address{{0x02, 0, 0, 0, 0, 0x02}};
  cfg.ip = {addr(2), 24, {}};
  paged_buffer_pool<> tcp_rx(cfg.tcp_rx_buffer), tcp_tx(cfg.tcp_tx_buffer);
  net::protocol_stack<> st(cfg, {}, time::clock_ref(clock), tx, {tcp_rx, tcp_tx});
  capture_sink out;
  st.attach(&capture_sink::transmit, &out, {});
  // Echo requests from 40 addresses nobody answers ARP for: each reply is parked, and the
  // 16-entry neighbor cache evicts resolutions to make room for newer ones.
  for (std::uint8_t i = 0; i < 40; ++i) {
    std::vector<std::byte> echo(8 + 32);
    echo[0] = std::byte{8};
    store_be16(echo.data() + 2, ip::checksum(echo));
    auto f = ipv4_frame(cfg.mac, addr(2), ip::proto::icmp, echo);
    store_be32(f.data() + 14 + 12, addr(static_cast<std::uint8_t>(100 + i)).value);
    store_be16(f.data() + 14 + 10, 0);
    store_be16(f.data() + 14 + 10, ip::checksum(std::span(f).subspan(14, 20)));
    auto l = rx.try_acquire();
    std::memcpy(l.append(static_cast<std::uint32_t>(f.size())).data(), f.data(), f.size());
    st.input(std::move(l));
    st.poll();
  }
  CHECK(st.stats().arp_pending_dropped > 0u);
  // Once every resolution has given up, no frame is left holding a buffer.
  for (int s = 0; s < 10; ++s) {
    clock.t = clock.t + seconds(1);
    st.poll();
  }
  out.frames.clear();
  CHECK_EQ(tx.available(), 64u);
}

// --- the M4 re-review (plan/reviews/2026-12-12-m4-rereview.md) ---------------------------
namespace {
// Acknowledges, for each source port 43000..43031, everything the host has sent to it, with
// `window` (a live peer that reads slowly).
void ack_what_arrived(raw_peer& peer, net::testing::sim_host& h,
                      std::array<std::uint32_t, 32>& acked, std::uint16_t window) {
  for (auto& f : peer.captured) {
    if (f.size() < 54 || load_be16(f.data() + 12) != 0x0800 ||
        std::to_integer<std::uint8_t>(f[23]) != ip::proto::tcp)
      continue;
    const std::uint16_t port = load_be16(f.data() + 36);
    if (port < 43000 || port >= 43032)
      continue;
    const std::size_t ihl = (std::to_integer<std::size_t>(f[14]) & 0xf) * 4;
    const std::size_t total = load_be16(f.data() + 16);
    const std::size_t doff = (std::to_integer<std::size_t>(f[14 + ihl + 12]) >> 4) * 4;
    const std::uint8_t flags = std::to_integer<std::uint8_t>(f[14 + ihl + 13]);
    const std::uint32_t seq = load_be32(f.data() + 14 + ihl + 4);
    const std::uint32_t end =
        seq + static_cast<std::uint32_t>(total - ihl - doff) + ((flags & tcp::flag::fin) ? 1u : 0u);
    auto& a = acked[port - 43000];
    if (static_cast<std::int32_t>(end - a) > 0)
      a = end;
  }
  peer.captured.clear();
  for (std::uint16_t i = 0; i < 32; ++i)
    peer.send(tcp_frame(h.port.mac(), addr(2), static_cast<std::uint16_t>(43000 + i), 1001,
                        acked[i], tcp::flag::ack, window));
}

struct drain_result {
  std::size_t in_use_after_30s = 0;
  std::uint64_t reset_by_10s = 0, reset = 0;
  bool admitted = false;
};
// 32 peers each take a 2,000-byte response through an 8-byte window and acknowledge what
// arrives every 100 ms, as a slow but live reader does; the application has closed every
// connection. After 30 s (the 2,000 bytes take minutes), a new client tries to connect.
drain_result slow_readers(bool cookies, time::duration drain_limit) {
  static time::duration limit;
  limit = drain_limit;
  sim_network n(29);
  n.syn_cookies = cookies;
  n.configure = [](net::stack_config& c) { c.tcp_orphan_drain_limit = limit; };
  auto& h = n.add_host(2);
  auto l = h.net.tcp_listen(80);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  std::vector<net::tcp_stream> accepted;
  io::cancel_source stop;
  n.ex.spawn(accept_all(l, &accepted, stop.token()));
  std::array<std::uint32_t, 32> acked{};
  for (std::uint16_t i = 0; i < 32; ++i) {
    acked[i] = handshake(n, peer, h, static_cast<std::uint16_t>(43000 + i));
    REQUIRE(acked[i] != 0);
  }
  advance(n, milliseconds(1));
  REQUIRE(accepted.size() == 32u);
  // Open for 15 s before the close: the drain limit counts from the close, not the open.
  advance(n, seconds(15));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  peer.captured.clear();
  ack_what_arrived(peer, h, acked, 8); // the window closes to 8 bytes
  advance(n, milliseconds(1));
  fixed_buffer_pool<2048, 40> pool;
  for (auto& s : accepted)
    n.ex.spawn(write_n(s, pool, 2000));
  advance(n, milliseconds(1));
  for (auto& s : accepted)
    s.close();
  drain_result out;
  for (int r = 0; r < 300; ++r) { // 30 s
    advance(n, milliseconds(100));
    ack_what_arrived(peer, h, acked, 8);
    if (r % 50 == 0)
      peer.send(arp_reply_to(h.port.mac(), addr(2)));
    if (r == 100) { // 10 s: a SYN on the full table, the limit (20 s) not reached yet
      peer.send(syn_frame(h.port.mac(), addr(2), 44500, 1000));
      advance(n, milliseconds(1));
      out.reset_by_10s = h.net.stats().tcp_orphans_reset;
    }
  }
  out.in_use_after_30s = h.net.connections_in_use();
  const std::uint32_t next = handshake(n, peer, h, 44000);
  advance(n, milliseconds(1));
  out.admitted = next != 0 && accepted.size() == 33;
  out.reset = h.net.stats().tcp_orphans_reset;
  stop.request_cancel();
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
  return out;
}
} // namespace

TEST_CASE("netstack-ipv4: closed connections that slow readers drain are reset past the "
          "application's drain limit for a new client on a full table (M4RR-1, decision 0065)") {
  // Review M4RR-1: such orphans never time out (each ACK is new), so decision 0064 alone
  // leaves them draining for minutes and the full table refuses every new client.
  for (const bool cookies : {false, true}) {
    const auto r = slow_readers(cookies, seconds(20));
    std::fprintf(stderr, "  cookies %d, drain limit 20 s: in use %zu, reset %llu (by 10 s %llu)\n",
                 cookies ? 1 : 0, r.in_use_after_30s, static_cast<unsigned long long>(r.reset),
                 static_cast<unsigned long long>(r.reset_by_10s));
    CHECK_EQ(r.reset_by_10s, 0u);      // within the limit they drain undisturbed
    CHECK_EQ(r.in_use_after_30s, 32u); // the table has room otherwise: nothing reset early
    CHECK(r.admitted);
    CHECK_EQ(r.reset, 1u);
  }
  // Without a limit (the default) a graceful close is not bounded: they drain as long as
  // their peers acknowledge, and the full table refuses the new client (RFC 9293 3.10.4).
  const auto r = slow_readers(true, time::duration::max());
  CHECK_EQ(r.in_use_after_30s, 32u);
  CHECK(!r.admitted);
  CHECK_EQ(r.reset, 0u);
}

TEST_CASE("netstack-ipv4: with SYN cookies, a SYN on a full table gets a cookie and resets no "
          "closed connection that timed out (M4RR-2)") {
  // One client's response (100 bytes and the FIN) loses a segment: its first retransmission
  // timeout passes. Meanwhile spoofed SYNs (sources that will never complete a handshake)
  // fill the table's free slots. The next spoofed SYN must get a cookie, which costs
  // nothing, rather than reset the client's connection to take its slot.
  sim_network n(30);
  n.syn_cookies = true;
  auto& h = n.add_host(2);
  auto l = h.net.tcp_listen(80);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  const std::uint32_t next = handshake(n, peer, h, 43000);
  REQUIRE(next != 0);
  io::result<net::tcp_stream> r = std::unexpected(io::error::io_failure);
  REQUIRE(n.run(accept_one(l, &r), seconds(1)));
  REQUIRE(r.has_value());
  fixed_buffer_pool<2048, 4> pool;
  n.ex.spawn(write_n(*r, pool, 100));
  advance(n, milliseconds(1));
  r->close(); // FIN-WAIT-1, 100 bytes and the FIN unacknowledged (the segment was lost)
  for (std::uint16_t i = 0; i < 31; ++i) // spoofed SYNs take the free slots
    peer.send(syn_frame(h.port.mac(), addr(2), static_cast<std::uint16_t>(45000 + i), 7000));
  advance(n, milliseconds(1));
  CHECK_EQ(h.net.connections_in_use(), 32u);
  advance(n, milliseconds(300)); // one retransmission timeout (rto_min 200 ms)
  const auto st0 = h.net.stats();
  peer.send(syn_frame(h.port.mac(), addr(2), 46000, 7000)); // one more spoofed SYN
  advance(n, milliseconds(1));
  const auto st1 = h.net.stats();
  CHECK_EQ(st1.tcp_orphans_reset, st0.tcp_orphans_reset);
  CHECK_EQ(st1.tcp_syn_cookies_sent, st0.tcp_syn_cookies_sent + 1);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

namespace {
struct zero_window_result {
  std::uint64_t reset_while_answered = 0, reset = 0;
  bool admitted_while_answered = false, admitted = false;
};
// One connection takes 100 bytes, closes its window with 100 more waiting, and is closed by
// the application; its peer answers every probe with the window still zero. The other 31
// slots hold connections the application keeps. A new client completes a SYN-cookie
// handshake 10 s later; then the peer stops answering (`answer_until`) and another client
// tries after 30 s more.
zero_window_result zero_window_orphan(time::duration drain_limit) {
  static time::duration limit;
  limit = drain_limit;
  sim_network n(31);
  n.configure = [](net::stack_config& c) { c.tcp_orphan_drain_limit = limit; };
  auto& h = n.add_host(2);
  auto l = h.net.tcp_listen(80);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  std::vector<net::tcp_stream> accepted;
  io::cancel_source stop;
  n.ex.spawn(accept_all(l, &accepted, stop.token()));
  std::uint32_t first = 0;
  for (std::uint16_t i = 0; i < 32; ++i) {
    const std::uint32_t next = handshake(n, peer, h, static_cast<std::uint16_t>(43000 + i));
    REQUIRE(next != 0);
    if (i == 0)
      first = next;
  }
  advance(n, milliseconds(1));
  REQUIRE(accepted.size() == 32u);
  fixed_buffer_pool<2048, 4> pool;
  n.ex.spawn(write_n(accepted[0], pool, 100));
  advance(n, milliseconds(1));
  auto answer = [&] {
    peer.send(tcp_frame(h.port.mac(), addr(2), 43000, 1001, first + 100, tcp::flag::ack, 0));
  };
  answer();
  advance(n, milliseconds(1));
  n.ex.spawn(write_n(accepted[0], pool, 100));
  advance(n, milliseconds(1));
  accepted[0].close(); // orphaned in FIN-WAIT-1 behind a zero window
  zero_window_result out;
  for (int r = 0; r < 100; ++r) { // 10 s, every probe answered
    advance(n, milliseconds(100));
    answer();
    if (r % 30 == 0)
      peer.send(arp_reply_to(h.port.mac(), addr(2)));
  }
  advance(n, milliseconds(1));
  out.admitted_while_answered = handshake(n, peer, h, 44000) != 0;
  advance(n, milliseconds(1));
  out.admitted_while_answered = out.admitted_while_answered && accepted.size() == 33;
  out.reset_while_answered = h.net.stats().tcp_orphans_reset;
  // The peer goes silent: its probes go unanswered.
  for (int r = 0; r < 30; ++r) {
    advance(n, seconds(1));
    if (r % 3 == 0)
      peer.send(arp_reply_to(h.port.mac(), addr(2)));
  }
  advance(n, milliseconds(1));
  out.admitted = handshake(n, peer, h, 44001) != 0;
  advance(n, milliseconds(1));
  out.admitted = out.admitted && accepted.size() >= 33 && h.net.stats().tcp_orphans_reset > 0;
  out.reset = h.net.stats().tcp_orphans_reset;
  stop.request_cancel();
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
  return out;
}
} // namespace

TEST_CASE("netstack-ipv4: a closed connection held by a zero window whose peer answers the "
          "probes is not reset on a full table (RFC 9293 MUST-37, M4RR-3)") {
  // Without a drain limit, the window may stay zero as long as the peer answers: the new
  // client is refused (a cookie is all it gets), and the orphan is reset only once its
  // peer stops answering probes.
  const auto r = zero_window_orphan(time::duration::max());
  std::fprintf(stderr, "  no limit: answered: admitted %d reset %llu; silent: admitted %d\n",
               r.admitted_while_answered ? 1 : 0,
               static_cast<unsigned long long>(r.reset_while_answered), r.admitted ? 1 : 0);
  CHECK(!r.admitted_while_answered);
  CHECK_EQ(r.reset_while_answered, 0u);
  CHECK(r.admitted);
  CHECK_EQ(r.reset, 1u);
  // With the application's drain limit (5 s) passed, its ABORT is carried out even while
  // the peer answers (decision 0065).
  const auto lim = zero_window_orphan(seconds(5));
  CHECK(lim.admitted_while_answered);
  CHECK_EQ(lim.reset_while_answered, 1u);
}
