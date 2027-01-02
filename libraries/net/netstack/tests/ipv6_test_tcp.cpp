// netstack_ipv6_test: TCP over IPv6; SYN cookies and the connection index (see
// ipv6_test.hpp).
#include "ipv6_test.hpp"
#include "receive_fixture.hpp"

#include <memory>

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
    io::result<net::tcp6_stream> s = std::unexpected(io::error::io_failure);
    co_await connect6(st, to, &s);
    if (!s)
      std::fprintf(stderr, "connect: %s\n", io::to_string(s.error()).data());
    VTR_ASSERT(s.has_value());
    *out = std::move(*s);
  }
  task<std::pair<net::tcp6_stream, net::tcp6_stream>> connect() {
    auto l = n.hosts[1]->net.tcp6_listen(++port);
    net::tcp6_stream a, b;
    co_await when_all(do_accept(l, &b),
                      do_connect(n.hosts[0]->net, {n.hosts[1]->net.ipv6_link_local(), port}, &a));
    co_return std::pair{std::move(a), std::move(b)};
  }
  lease buffer() {
    auto l = pool.try_acquire();
    VTR_ASSERT(!l.empty());
    return l;
  }
  bool run(task<void> t) { return n.run(std::move(t)); }
  std::size_t buffers_free() const noexcept { return pool.available(); }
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

task<void> accept_one(net::tcp6_listener& l, io::result<net::tcp6_stream>* out) {
  *out = co_await l.accept();
}
// Hosts 0 and 2 each connect to host 1's listener: host 1 holds two IPv6 connections with
// different peer addresses, each kept beside its own slot.
task<void> two_peers6(stream6_fixture& f, net::tcp6_stream (&client)[2],
                      net::tcp6_stream (&server)[2]) {
  auto listener = f.n.hosts[1]->net.tcp6_listen(++f.port);
  const io::ipv6_endpoint to{f.n.hosts[1]->net.ipv6_link_local(), f.port};
  co_await when_all(stream6_fixture::do_connect(f.n.hosts[0]->net, to, &client[0]),
                    stream6_fixture::do_accept(listener, &server[0]));
  co_await when_all(stream6_fixture::do_connect(f.n.hosts[2]->net, to, &client[1]),
                    stream6_fixture::do_accept(listener, &server[1]));
}
task<void> read_until_the_end(net::tcp6_stream& stream, vtr::lease room, io::error* out) {
  try {
    auto got = co_await stream.read(std::move(room));
    *out = got.status ? io::error{} : got.status.error();
  } catch (const vtr::failure& f) {
    *out = f.code();
  }
}
task<void> connect4(net::stack& st, io::ipv4_endpoint to, io::result<net::tcp_stream>* out) {
  try {
    *out = co_await st.tcp_connect(to);
  } catch (const vtr::failure& f) {
    *out = std::unexpected(f.code());
  }
}
} // namespace

namespace {
// Streams between addresses that can go: fd00::1 and fd00::2.
struct unique_local_fixture : stream6_fixture {
  static io::ipv6_address own(std::uint16_t number) {
    return io::ipv6_address::from_groups(0xfd00, 0, 0, 0, 0, 0, 0, number);
  }
  unique_local_fixture() : stream6_fixture(23) {
    for (std::uint16_t i = 0; i < 2; ++i) {
      net::stack& on = n.hosts[i]->net;
      const io::ipv6_address a = own(static_cast<std::uint16_t>(i + 1));
      VTR_ASSERT(on.add_ipv6_address(a, 64));
      VTR_ASSERT(n.run_until([&] { return on.find_ipv6_address(a)->usable(); }, seconds(5)));
    }
  }
  task<std::pair<net::tcp6_stream, net::tcp6_stream>> connect() {
    auto listener = n.hosts[1]->net.tcp6_listen(++port);
    net::tcp6_stream a, b;
    co_await when_all(do_accept(listener, &b), do_connect(n.hosts[0]->net, {own(2), port}, &a));
    co_return std::pair{std::move(a), std::move(b)};
  }
};
} // namespace

TEST_CASE("netstack-ipv6: TCP over IPv6 passes the receive contract") {
  CHECK(passes_receive_contract(
      [] { return std::make_unique<receive_fixture<stream6_fixture>>(23); }));
}

TEST_CASE("netstack-ipv6: what was received stays for its reader when the connection's address is "
          "removed, or runs out") {
  using looking = receive_fixture<unique_local_fixture>;
  const auto make = [] { return std::make_unique<looking>(); };
  CHECK(stack_end_loses_nothing(make, [](looking& on) {
    CHECK(on.n.hosts[1]->net.remove_ipv6_address(unique_local_fixture::own(2)));
  }));
  // Nobody tells the connection: it ends at its next use, which is the reader's own.
  CHECK(stack_end_loses_nothing(make, [](looking& on) {
    const instant now = on.n.w.now();
    CHECK(on.n.hosts[1]->net.set_ipv6_address(unique_local_fixture::own(2), 64, now, now));
  }));
}

TEST_CASE("netstack-ipv6: TCP over IPv6 passes the stream contract") {
  stream6_fixture f(21);
  auto r = io::testing::run_stream_contract(f);
  print(r);
  CHECK(r.ok());
  // Every segment went over IPv6: no ARP, no IPv4 TCP.
  CHECK_EQ(f.n.hosts[0]->net.stats().arp_requests, 0u);
  CHECK(f.n.hosts[0]->net.stats().tcp_segments_out > 0u);
}

namespace {
// Three short writes in one turn, then a flush: the frames after the third, after the turn and
// after the flush.
task<void> writes_three6(stream6_fixture& f, std::uint64_t (&frames)[3]) {
  auto [a, b] = co_await f.connect();
  (void)co_await f.n.ex.sleep_for(seconds(1));
  const auto sent = [&] { return f.n.hosts[0]->net.stats().tx_frames; };
  const std::uint64_t before = sent();
  for (int i = 0; i < 3; ++i) {
    lease some = f.buffer();
    some.append(100);
    (void)co_await a.write(std::move(some));
  }
  frames[0] = sent() - before;
  (void)co_await f.n.ex.sleep_for(microseconds(1));
  frames[1] = sent() - before;
  lease some = f.buffer();
  some.append(100);
  (void)co_await a.write(std::move(some), {}, io::flush);
  frames[2] = sent() - before;
  a.abort();
}
} // namespace

TEST_CASE("netstack-ipv6: the short writes of one turn leave in one segment as it ends") {
  stream6_fixture f(25);
  std::uint64_t frames[3]{};
  REQUIRE(f.run(writes_three6(f, frames)));
  CHECK_EQ(frames[0], 0u);
  CHECK_EQ(frames[1], 1u);
  CHECK_EQ(frames[2], 2u);
}

namespace {
struct change6 {
  bool open = false;
  std::optional<net::tcp_stream::marks> marks;
};
task<void> sees_changes6(const net::tcp6_stream& stream, std::vector<change6>& seen) {
  bool open = true;
  while (open) {
    open = co_await stream.changed();
    seen.push_back({open, stream.send_marks()});
  }
}
task<void> writes_watched6(stream6_fixture& f, std::vector<change6>& seen) {
  auto [ours, peer] = co_await f.connect();
  (void)co_await f.n.ex.sleep_for(seconds(1));
  f.n.ex.spawn(sees_changes6(ours, seen));
  (void)co_await f.n.ex.sleep_for(seconds(1));
  lease some = f.buffer();
  some.append(100);
  (void)co_await ours.write(std::move(some));
  (void)co_await f.n.ex.sleep_for(seconds(1));
  ours.close();
  (void)co_await f.n.ex.sleep_for(seconds(1)); // before `ours` goes, who waits has ended
}
} // namespace

TEST_CASE("netstack-ipv6: a wait for changes ends as the turn sends, as the peer acknowledges and "
          "at the close") {
  stream6_fixture f(27);
  std::vector<change6> seen;
  REQUIRE(f.run(writes_watched6(f, seen)));
  REQUIRE(seen.size() == 3);
  REQUIRE(seen[0].marks.has_value());
  CHECK(seen[0].open);
  CHECK_EQ(seen[0].marks->sent, seen[0].marks->written);
  CHECK_EQ(seen[0].marks->written - seen[0].marks->acknowledged, 100u);
  REQUIRE(seen[1].marks.has_value());
  CHECK(seen[1].open);
  CHECK_EQ(seen[1].marks->acknowledged, seen[1].marks->written);
  CHECK(!seen[2].open);
  CHECK(!seen[2].marks.has_value());
}

namespace {
// An answer and a close in one turn while the peer's request is unread. `sent` is how many frames
// that took.
task<void> answers_unread6(stream6_fixture& f, std::uint64_t& sent) {
  auto [ours, peer] = co_await f.connect();
  lease request = f.buffer(), answer = f.buffer();
  request.append(100);
  answer.append(100);
  (void)co_await peer.write(std::move(request), {}, io::flush);
  (void)co_await f.n.ex.sleep_for(seconds(1));
  const std::uint64_t before = f.n.hosts[0]->net.stats().tx_frames;
  (void)co_await ours.write(std::move(answer));
  ours.close();
  sent = f.n.hosts[0]->net.stats().tx_frames - before;
}
} // namespace

TEST_CASE("netstack-ipv6: an answer goes before the reset of a close with input unread") {
  stream6_fixture f(26);
  std::uint64_t sent = 0;
  REQUIRE(f.run(answers_unread6(f, sent)));
  CHECK_EQ(sent, 2u); // the answer and the reset
}

TEST_CASE("netstack-ipv6: TCP over IPv6 passes the stream contract over a lossy, reordering "
          "link") {
  for (std::uint64_t seed : {31u, 32u}) {
    sim::link_config link;
    link.loss = 0.03;
    link.duplicate = 0.02;
    link.jitter = microseconds(300);
    stream6_fixture f(seed, link);
    // The abort cases run on the clean link above only: nothing acknowledges an RST, so a
    // lost one is never sent again, and the reader they wait on hears of the abort only if
    // it sends.
    for (const char* name : io::testing::stream_case_names) {
      if (std::string_view(name).starts_with("abort_"))
        continue;
      auto r = io::testing::run_stream_case(f, name);
      print(r);
      CHECK(r.ok());
    }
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

TEST_CASE("netstack-ipv6: connections from different peers each keep their own addresses") {
  stream6_fixture f(23);
  f.n.add_host(3);
  REQUIRE(
      f.n.run_until([&] { return !f.n.hosts[2]->net.ipv6_link_local().is_any(); }, seconds(10)));
  net::tcp6_stream client[2], server[2];
  REQUIRE(f.run(two_peers6(f, client, server)));
  for (std::size_t i = 0; i < 2; ++i) {
    const std::size_t host = i == 0 ? 0 : 2;
    CHECK(server[i].peer_endpoint() == client[i].local_endpoint());
    CHECK(server[i].peer_endpoint().address() == f.n.hosts[host]->net.ipv6_link_local());
    CHECK(server[i].local_endpoint() == client[i].peer_endpoint());
  }
  for (auto& s : client)
    s.close();
  for (auto& s : server)
    s.close();
  advance(f.n, milliseconds(10));
}

namespace {
enum class touch : std::uint8_t { write, nodelay, read };

// The first host loses its addresses while a coroutine of its waits on a connection; then the
// program uses the connection once. `how` read: the one that waits is a writer.
task<void> loses_address(stream6_fixture& f, touch how, io::result<std::size_t>& waited) {
  auto [ours, theirs] = co_await f.connect();
  if (how == touch::read) {
    lease some = f.buffer();
    (void)some.append(1000);
    (void)co_await theirs.write(std::move(some));
    (void)co_await f.n.ex.sleep_for(milliseconds(10));
  }
  const auto waits = [](stream6_fixture& on, net::tcp6_stream& s, bool writes,
                        io::result<std::size_t>& out) -> task<void> {
    try {
      if (writes) {
        for (;;) { // until a write throws
          lease more = on.buffer();
          (void)more.append(2000);
          (void)co_await s.write(std::move(more));
        }
      }
      (void)co_await s.read(on.buffer());
    } catch (const vtr::failure& ended) {
      out = std::unexpected(ended.code());
    }
  };
  const auto uses = [](stream6_fixture& on, net::tcp6_stream& s, touch as) -> task<void> {
    (void)co_await on.n.ex.sleep_for(seconds(1)); // the peer's window is shut by now
    net::v6::link_watch kept;
    on.n.hosts[0]->net.ask_routers_again({}, kept);
    lease buffer = on.buffer();
    if (as == touch::nodelay) {
      s.set_nodelay(true);
    } else if (as == touch::read) {
      (void)co_await s.read(std::move(buffer));
    } else {
      (void)buffer.append(300);
      (void)co_await s.write(std::move(buffer), {}, io::flush);
    }
  };
  waited = 0;
  co_await when_all(waits(f, ours, how == touch::read, waited), uses(f, ours, how));
}
} // namespace

TEST_CASE("netstack-ipv6: who waits on a connection whose address is gone hears of it at its next "
          "use (RFC 4862 5.5.4)") {
  for (const touch how : {touch::write, touch::nodelay, touch::read}) {
    stream6_fixture f(25);
    io::result<std::size_t> waited = 0;
    REQUIRE(f.n.run(loses_address(f, how, waited), seconds(3)));
    REQUIRE(!waited.has_value());
    CHECK(waited.error() == io::error::connection_aborted);
    CHECK_EQ(f.n.hosts[0]->tcp.tx.stats().live_bytes, 0u);
  }
}

TEST_CASE("netstack-ipv6: end_connections ends IPv4 and IPv6 connections, and the listener "
          "takes new ones") {
  stream6_fixture f(24);
  net::stack& ending = f.n.hosts[1]->net;
  auto listener = ending.tcp6_listen(80);
  io::result<net::tcp6_stream> server[2] = {std::unexpected(io::error::closed),
                                            std::unexpected(io::error::closed)};
  io::result<net::tcp6_stream> client[3] = {std::unexpected(io::error::closed),
                                            std::unexpected(io::error::closed),
                                            std::unexpected(io::error::closed)};
  const io::ipv6_endpoint to[] = {{ending.ipv6_link_local(), 80},
                                  io::ipv6_endpoint(io::ipv4_endpoint{net::testing::addr(2), 80})};
  for (std::size_t i = 0; i < 2; ++i)
    REQUIRE(f.run(
        both(accept_one(listener, &server[i]), connect6(f.n.hosts[0]->net, to[i], &client[i]))));
  REQUIRE(server[0].has_value());
  REQUIRE(server[1].has_value());
  io::error ended[2]{};
  for (std::size_t i = 0; i < 2; ++i)
    f.n.ex.spawn(read_until_the_end(*server[i], f.buffer(), &ended[i]));
  advance(f.n, milliseconds(1));
  ending.end_connections();
  advance(f.n, milliseconds(1));
  CHECK(ended[0] == io::error::connection_aborted);
  CHECK(ended[1] == io::error::connection_aborted);
  ending.end_connections(); // nothing is left to end
  CHECK(!ending.ipv6_link_local().is_any());
  io::result<net::tcp6_stream> again = std::unexpected(io::error::closed);
  REQUIRE(
      f.run(both(accept_one(listener, &again), connect6(f.n.hosts[0]->net, to[0], &client[2]))));
  CHECK(again.has_value());
  CHECK(client[2].has_value());
}

TEST_CASE("netstack-ipv6: an IPv4 client reaches a tcp6 listener and is seen mapped; "
          "tcp6_connect to a mapped address goes over IPv4") {
  stream6_fixture f(23);
  auto l = f.n.hosts[1]->net.tcp6_listen(80);
  CHECK(l.local_endpoint() == io::ipv6_endpoint(io::ipv6_address{}, 80));
  bool taken = false; // the port is taken for both
  try {
    (void)f.n.hosts[1]->net.tcp_listen(80);
  } catch (const vtr::state_conflict& e) {
    taken = e.code() == io::error::address_in_use;
  }
  CHECK(taken);
  io::result<net::tcp6_stream> server = std::unexpected(io::error::closed);
  io::result<net::tcp_stream> client = std::unexpected(io::error::closed);
  REQUIRE(f.run(both(accept_one(l, &server),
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
  REQUIRE(f.run(both(accept_one(l, &server2), connect6(f.n.hosts[0]->net, mapped, &client2))));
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
    const char* kind = "";
    REQUIRE(n4.run(connect6(h4.net, {peer_ll, 80}, &r, &kind)));
    REQUIRE(!r.has_value());
    CHECK(r.error() == io::error::unsupported);
    CHECK_EQ(std::string_view(kind), std::string_view("invalid_argument"));
    bool refused = false;
    try {
      (void)h4.net.tcp6_listen(80);
    } catch (const vtr::invalid_argument& e) {
      refused = e.code() == io::error::unsupported;
    }
    CHECK(refused);
  }
  lab t;
  io::result<net::tcp6_stream> r = std::unexpected(io::error::closed);
  const char* kind = "";
  // Before DAD passes there is no source address.
  REQUIRE(t.n.run(connect6(t.h.net, {peer_ll, 80}, &r, &kind)));
  CHECK(!r.has_value() && r.error() == io::error::address_unavailable);
  CHECK_EQ(std::string_view(kind), std::string_view("invalid_argument"));
  REQUIRE(t.link_local_up());
  REQUIRE(t.n.run(connect6(t.h.net, {io::ipv6_address::all_nodes(), 80}, &r, &kind)));
  CHECK(!r.has_value() && r.error() == io::error::invalid_argument);
  CHECK_EQ(std::string_view(kind), std::string_view("invalid_argument"));
  REQUIRE(t.n.run(connect6(t.h.net, {peer_ll, 0}, &r)));
  CHECK(!r.has_value() && r.error() == io::error::invalid_argument);
  // No route off the link.
  REQUIRE(t.n.run(connect6(t.h.net, {remote, 80}, &r, &kind)));
  CHECK(!r.has_value() && r.error() == io::error::network_unreachable);
  CHECK_EQ(std::string_view(kind), std::string_view("connection_failure"));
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
  l6.close();
  auto l4 = t.h.net.tcp_listen(81);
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
using small_network = net::testing::limited_sim_network<net::testing::with_ipv6, one_conn>;

task<void> serve_bytes(net::stack& st, std::uint16_t port, buffer_pool& pool, std::size_t total,
                       std::size_t piece = 1000) {
  auto l = st.tcp6_listen(port);
  auto s = co_await l.accept();
  VTR_ASSERT(s.has_value());
  for (std::size_t sent = 0; sent < total;) {
    auto b = pool.try_acquire();
    const auto n = static_cast<std::uint32_t>(std::min<std::size_t>(piece, total - sent));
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
  io::result<net::tcp_stream> s = std::unexpected(io::error::io_failure);
  co_await connect4(st, to, &s);
  *ok = s.has_value();
}
task<void> accept4(net::stack& st, std::uint16_t port, bool* ok) {
  auto l = st.tcp_listen(port);
  auto s = co_await l.accept();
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

// --- SYN cookies and the connection index over IPv6 --------------------------------------------

namespace {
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
  REQUIRE(t.n.run(accept_one(l, &r), seconds(1)));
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

TEST_CASE("netstack-ipv6: as many connections as the stack has wait to be accepted, and none is "
          "refused") {
  lab t;
  auto listener = t.h.net.tcp6_listen(80);
  REQUIRE(t.link_local_up());
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), ns_msg(t.ll(), true)));
  advance(t.n, milliseconds(1));
  for (std::uint16_t i = 0; i < 32; ++i) {
    const auto port = static_cast<std::uint16_t>(43000 + i);
    const std::size_t from = t.peer.captured.size();
    send_tcp6(t, syn6(port));
    auto out = tcp6_to(t.peer, port, from);
    REQUIRE(out.size() == 1u);
    send_tcp6(t, ack6(port, tcp::seq{7001}, out[0].sequence + 1));
  }
  CHECK_EQ(t.h.net.connections_in_use(), 32u);
  CHECK_EQ(t.h.net.stats().tcp_syn_dropped, 0u);
  CHECK_EQ(t.h.net.stats().tcp_syn_cookies_sent, 0u);
  for (std::uint16_t i = 0; i < 32; ++i) {
    io::result<net::tcp6_stream> r = std::unexpected(io::error::io_failure);
    REQUIRE(t.n.run(accept_one(listener, &r), seconds(1)));
    REQUIRE(r.has_value());
    CHECK_EQ(r->peer_endpoint().port(), 43000u + i);
  }
}

TEST_CASE("netstack-ipv6: connections from SYN cookies wait only for a free connection") {
  lab t;
  auto listener = t.h.net.tcp6_listen(80);
  flood6(t);
  REQUIRE(t.h.net.connections_in_use() == 32u);
  tcp::seq cookies[33]; // each but the last in the place of a flood's; nobody accepts them
  for (std::uint16_t i = 0; i < 33; ++i) {
    const std::size_t from = t.peer.captured.size();
    send_tcp6(t, syn6(static_cast<std::uint16_t>(42000 + i)));
    auto out = tcp6_to(t.peer, static_cast<std::uint16_t>(42000 + i), from);
    REQUIRE(out.size() == 1u);
    cookies[i] = out[0].sequence;
  }
  const std::uint64_t dropped = t.h.net.stats().tcp_syn_dropped;
  for (std::uint16_t i = 0; i < 32; ++i)
    send_tcp6(t, ack6(static_cast<std::uint16_t>(42000 + i), tcp::seq{7001}, cookies[i] + 1));
  CHECK_EQ(t.h.net.stats().tcp_syn_cookies_accepted, 32u);
  CHECK_EQ(t.h.net.stats().tcp_syn_dropped, dropped);
  send_tcp6(t, ack6(42032, tcp::seq{7001}, cookies[32] + 1));
  CHECK_EQ(t.h.net.stats().tcp_syn_cookies_accepted, 32u);
  CHECK_EQ(t.h.net.stats().tcp_resets_sent, 0u);          // the last is dropped, not reset
  CHECK_EQ(t.h.net.stats().tcp_syn_dropped, dropped + 1); // and counted
  // The client of one that waits leaves, and the last one's retransmitted ACK takes its place.
  tcp::segment rst = ack6(42005, tcp::seq{7001}, cookies[5] + 1);
  rst.flags = tcp::flag::rst;
  send_tcp6(t, rst);
  send_tcp6(t, ack6(42032, tcp::seq{7001}, cookies[32] + 1));
  CHECK_EQ(t.h.net.stats().tcp_syn_cookies_accepted, 33u);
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
  for (std::size_t i = 0; i < count; ++i) {
    io::result<net::tcp6_stream> x = std::unexpected(io::error::closed);
    io::result<net::tcp6_stream> y = std::unexpected(io::error::closed);
    co_await when_all(accept_one(l6, &y), connect6(a, {b.ipv6_link_local(), 9000}, &x));
    io::result<net::tcp_stream> p = std::unexpected(io::error::closed);
    io::result<net::tcp_stream> q = std::unexpected(io::error::closed);
    co_await when_all(accept_v4(l4, &q), connect4(a, {net::testing::addr(2), 9001}, &p));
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

namespace {
// The local ports of the host's connections, in slot order.
std::vector<std::uint16_t> local_ports(net::stack& s) {
  std::vector<std::uint16_t> ports;
  s.for_each_connection([&](const auto&, io::ipv4_endpoint local, io::ipv4_endpoint) {
    ports.push_back(local.port());
  });
  return ports;
}
} // namespace

TEST_CASE("netstack-ipv6: an IPv6 open skips a port only where a connection holds its "
          "four-tuple") {
  lab t;
  REQUIRE(t.link_local_up());
  net::stack& host = t.h.net;
  auto first = host.tcp6_connect({peer_ll, 80}); // SYN-SENT: it holds its four-tuple
  REQUIRE(!first.await_ready());
  REQUIRE(local_ports(host).size() == 1u);
  const std::uint16_t held = local_ports(host)[0];
  REQUIRE(held >= 49152);
  const auto after = [](std::uint16_t p) {
    return static_cast<std::uint16_t>(p == 65535 ? 49152 : p + 1);
  };
  // RFC 6056's offset for an IPv6 destination takes its address folded to 32 bits, so an
  // IPv4 endpoint of that value and the port draws the same ports (no IPv4 connection holds
  // them). Once round the range, the counter comes back to the held port: an open to the
  // same destination skips it.
  std::uint32_t folded = 0;
  for (int i = 0; i < 16; i += 4)
    folded ^= load_be32(reinterpret_cast<const std::byte*>(peer_ll.bytes.data() + i));
  const io::ipv4_endpoint same{io::ipv4_address{folded}, 80}, other{io::ipv4_address{folded}, 443};
  for (int i = 0; i < 16383; ++i)
    (void)host.next_ephemeral_port(same);
  auto second = host.tcp6_connect({peer_ll, 80});
  REQUIRE(!second.await_ready());
  const auto ports = local_ports(host);
  REQUIRE(ports.size() == 2u);
  CHECK_EQ(ports[0] == held ? ports[1] : ports[0], after(held));
  // An open to another destination port may take it (RFC 6056 algorithm 3): find where
  // that destination's ports reach the held one, go once round, and open.
  bool shared = false;
  for (int i = 0; i < 16384 && !shared; ++i)
    shared = host.next_ephemeral_port(other) == held;
  REQUIRE(shared);
  for (int i = 0; i < 16383; ++i)
    (void)host.next_ephemeral_port(other);
  auto third = host.tcp6_connect({peer_ll, 443});
  REQUIRE(!third.await_ready());
  std::size_t on_held = 0;
  for (const std::uint16_t p : local_ports(host))
    on_held += p == held ? 1 : 0;
  CHECK_EQ(on_held, 2u);
}

TEST_CASE("netstack-ipv6: TCP over IPv6 sends multi-segment frames a segmenting device "
          "cuts, with valid checksums") {
  stream6_fixture f(26);
  fixed_buffer_pool<65536, 8> large;
  auto& tx = *f.n.hosts[0];
  tx.enable_offload(65536, large);
  fixed_buffer_pool<2048, 64> wp, rp;
  std::size_t got = 0;
  // Pieces of more than a segment, so that a write can fill several.
  REQUIRE(f.run(both(serve_bytes(tx.net, 7100, wp, 500'000, 2000),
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
  auto s = co_await l.accept();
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
