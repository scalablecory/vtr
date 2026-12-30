// netstack_ipv4_test: who gives way to a new connection when the table or the memory is full, with
// SYN cookies (see ipv4_test.hpp; ipv6_test_room.cpp has the same over IPv6).
#include "ipv4_test.hpp"

#include <vector>

namespace {
constexpr std::uint16_t served = 80, unserved = 81; // the second port's program never accepts

task<void> accept_into(net::tcp_listener& at, std::vector<net::tcp_stream>* out) {
  auto got = co_await at.accept();
  if (got)
    out->push_back(std::move(*got));
}

// A host that listens at both ports, and a peer that plays all clients.
struct two_ports {
  sim_network network;
  net::testing::sim_host& host;
  raw_peer peer;
  net::tcp_listener good, dead;
  std::vector<net::tcp_stream> accepted;

  explicit two_ports(net::stack_limits limits = {})
      : network(77, {}, limits), host(network.add_host(2)), peer(network.seg),
        good(host.net.tcp_listen(served)), dead(host.net.tcp_listen(unserved)) {
    network.ex.spawn(capture(peer));
    peer.send(arp_reply_to(host.port.mac(), addr(2)));
    advance(network, milliseconds(1));
  }
  ~two_ports() {
    peer.stop.request_cancel();
    advance(network, milliseconds(1));
  }
  std::uint32_t client(std::uint16_t from, std::uint16_t to) {
    return handshake(network, peer, host, from, to);
  }
  // Whether the program at `served` gets the connection of the client that comes now.
  bool serves(std::uint16_t from) { return client(from, served) != 0 && accepts(from); }
  // Whether the next connection that it accepts is that client's.
  bool accepts(std::uint16_t from) {
    const std::size_t before = accepted.size();
    return network.run(accept_into(good, &accepted), milliseconds(5)) &&
           accepted.size() == before + 1 && accepted.back().peer_endpoint().port() == from;
  }
  // The client whose connection was reset since the last one came; 0 for none.
  [[nodiscard]] std::uint16_t reset_client() const {
    for (const auto& f : peer.captured)
      if (f.size() >= 54 && std::to_integer<std::uint8_t>(f[23]) == ip::proto::tcp &&
          (std::to_integer<std::uint8_t>(f[47]) & tcp::flag::rst) != 0)
        return load_be16(f.data() + 36);
    return 0;
  }
};
} // namespace

TEST_CASE("netstack-ipv4: a table full of clients that nobody accepts at one port gives its places "
          "to the clients of another, the longest waiting first, and never an accepted one") {
  two_ports t;
  for (std::uint16_t i = 0; i < 32; ++i)
    REQUIRE(t.client(static_cast<std::uint16_t>(20000 + i), unserved) != 0);
  REQUIRE(t.host.net.connections_in_use() == 32u);
  for (std::uint16_t i = 0; i < 32; ++i) {
    REQUIRE(t.serves(static_cast<std::uint16_t>(30000 + i)));
    CHECK_EQ(t.reset_client(), 20000u + i);
  }
  CHECK_EQ(t.host.net.stats().tcp_syn_evicted, 32u);
  // All 32 are accepted now: one more finds nobody who gives way.
  REQUIRE(t.client(30032, served) != 0);
  CHECK_EQ(t.reset_client(), 0u);
  CHECK_EQ(t.host.net.stats().tcp_syn_dropped, 1u);
  CHECK_EQ(t.host.net.connections_in_use(), 32u);
}

TEST_CASE("netstack-ipv4: memory full of clients that nobody accepts at one port serves the "
          "clients of another") {
  two_ports t({.connections = 4096});
  t.host.pages.page_limit = t.host.pages.pages_held() + 64;
  std::uint16_t waiting = 0;
  while (waiting < 2000 && t.host.net.stats().tcp_syn_dropped == 0)
    REQUIRE(t.client(static_cast<std::uint16_t>(20000 + waiting++), unserved) != 0);
  REQUIRE(t.host.net.stats().tcp_syn_dropped == 1u); // memory ended, long before the table
  const std::size_t full = t.host.net.connections_in_use();
  REQUIRE(full >= 4u);
  for (std::uint16_t i = 0; i < 3; ++i) {
    REQUIRE(t.serves(static_cast<std::uint16_t>(30000 + i)));
    CHECK_EQ(t.reset_client(), 20000u + i);
  }
  CHECK_EQ(t.host.net.connections_in_use(), full);
}

TEST_CASE("netstack-ipv4: memory full of half-open connections gives the oldest one's to a client "
          "that answers its cookie") {
  two_ports t({.connections = 4096});
  t.host.pages.page_limit = t.host.pages.pages_held() + 64;
  for (std::uint16_t i = 0; i < 2000 && t.host.net.stats().tcp_syn_cookies_sent == 0; ++i) {
    t.peer.send(syn_frame(t.host.port.mac(), addr(2), static_cast<std::uint16_t>(20000 + i), 1000));
    advance(t.network, microseconds(100));
  }
  REQUIRE(t.host.net.stats().tcp_syn_cookies_sent == 1u);
  const std::size_t full = t.host.net.connections_in_use();
  REQUIRE(full < 4096u);
  CHECK(t.serves(30000));
  CHECK_EQ(t.host.net.stats().tcp_syn_evicted, 1u);
  CHECK_EQ(t.host.net.stats().tcp_syn_dropped, 0u);
  CHECK_EQ(t.host.net.connections_in_use(), full);
}

TEST_CASE("netstack-ipv4: a port takes a waiting client's place only from one where more wait, so "
          "its share of a full table grows as its program accepts") {
  two_ports t;
  for (std::uint16_t i = 0; i < 18; ++i)
    REQUIRE(t.client(static_cast<std::uint16_t>(20000 + i), unserved) != 0);
  for (std::uint16_t i = 0; i < 14; ++i)
    REQUIRE(t.client(static_cast<std::uint16_t>(30000 + i), served) != 0);
  REQUIRE(t.host.net.connections_in_use() == 32u);
  // 18 against 14, then 17 against 15: both give way. At 16 each, nobody does.
  for (std::uint16_t i = 14; i < 16; ++i) {
    REQUIRE(t.client(static_cast<std::uint16_t>(30000 + i), served) != 0);
    CHECK_EQ(t.reset_client(), 20000u + i - 14);
  }
  REQUIRE(t.client(30016, served) != 0);
  CHECK_EQ(t.reset_client(), 0u);
  CHECK_EQ(t.host.net.stats().tcp_syn_dropped, 1u);
  // Its program accepts one: 15 wait there, fewer than at the other port.
  REQUIRE(t.accepts(30000));
  REQUIRE(t.client(30017, served) != 0);
  CHECK_EQ(t.reset_client(), 20002u);
  CHECK_EQ(t.host.net.stats().tcp_syn_dropped, 1u);
  CHECK_EQ(t.host.net.connections_in_use(), 32u);
}

TEST_CASE("netstack-ipv4: an open on a table full of waiting clients takes the place of the "
          "longest waiting one at the port with the most") {
  two_ports t;
  auto third = t.host.net.tcp_listen(82);
  for (std::uint16_t i = 0; i < 8; ++i) { // before all others, but fewer at each port
    REQUIRE(t.client(static_cast<std::uint16_t>(10000 + i), 82) != 0);
    REQUIRE(t.client(static_cast<std::uint16_t>(11000 + i), served) != 0);
  }
  for (std::uint16_t i = 0; i < 16; ++i)
    REQUIRE(t.client(static_cast<std::uint16_t>(20000 + i), unserved) != 0);
  REQUIRE(t.host.net.connections_in_use() == 32u);
  t.peer.captured.clear();
  auto open = t.host.net.tcp_connect({addr(99), 5432});
  CHECK(!open.await_ready()); // under way, not no_buffer_space
  advance(t.network, milliseconds(1));
  CHECK_EQ(t.reset_client(), 20000u);
  CHECK_EQ(t.host.net.connections_in_use(), 32u);
}
