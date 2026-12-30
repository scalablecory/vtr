// netstack_ipv6_test: who gives way to a new connection over IPv6 when the table or the memory is
// full, with SYN cookies (see ipv6_test.hpp; ipv4_test_room.cpp has the same over IPv4).
#include "ipv6_test.hpp"

#include <vector>

namespace {
constexpr std::uint16_t served = 80, unserved = 81; // the second port's program never accepts

task<void> accept_into(net::tcp6_listener& at, std::vector<net::tcp6_stream>* out) {
  auto got = co_await at.accept();
  if (got)
    out->push_back(std::move(*got));
}

// A host that listens at both ports, and a peer that plays all clients.
struct two_ports {
  lab on;
  net::tcp6_listener good = on.h.net.tcp6_listen(served), dead = on.h.net.tcp6_listen(unserved);
  std::vector<net::tcp6_stream> accepted;

  two_ports() {
    REQUIRE(on.link_local_up());
    on.peer.send(icmp6_frame(on.mac(), peer_ll, on.ll(), ns_msg(on.ll(), true)));
    advance(on.n, milliseconds(1));
  }
  // A SYN, and with `whole` the ACK of its answer. False without an answer.
  bool client(std::uint16_t from, std::uint16_t to, bool whole = true) {
    on.peer.captured.clear();
    tcp::segment syn = syn6(from);
    syn.destination_port = to;
    send_tcp6(on, syn);
    const auto answers = tcp6_to(on.peer, from);
    if (answers.size() != 1)
      return false;
    tcp::segment ack = ack6(from, tcp::seq{7001}, answers[0].sequence + 1);
    ack.destination_port = to;
    if (whole)
      send_tcp6(on, ack);
    return true;
  }
  // Whether the program at `served` gets the connection of the client that comes now.
  bool serves(std::uint16_t from) {
    return client(from, served) && on.n.run(accept_into(good, &accepted), milliseconds(5)) &&
           accepted.back().peer_endpoint().port() == from;
  }
  // Whether that client's connection was reset since the last one came.
  [[nodiscard]] bool was_reset(std::uint16_t client) const {
    for (const tcp::segment& s : tcp6_to(on.peer, client))
      if (s.has(tcp::flag::rst))
        return true;
    return false;
  }
  // No memory for more than a few connections from here on.
  void shorten_memory() { on.h.pages.page_limit = on.h.pages.pages_held() + 64; }
  [[nodiscard]] const net::stack_stats& stats() { return on.h.net.stats(); }
};
} // namespace

TEST_CASE("netstack-ipv6: a table full of clients that nobody accepts at one port gives its places "
          "to the clients of another, the longest waiting first, and never an accepted one") {
  two_ports t;
  for (std::uint16_t i = 0; i < 32; ++i)
    REQUIRE(t.client(static_cast<std::uint16_t>(20000 + i), unserved));
  REQUIRE(t.on.h.net.connections_in_use() == 32u);
  for (std::uint16_t i = 0; i < 32; ++i) {
    REQUIRE(t.serves(static_cast<std::uint16_t>(30000 + i)));
    CHECK(t.was_reset(static_cast<std::uint16_t>(20000 + i)));
  }
  REQUIRE(t.client(30032, served));
  CHECK_EQ(t.stats().tcp_syn_dropped, 1u);
  CHECK_EQ(t.stats().tcp_syn_evicted, 32u);
  CHECK_EQ(t.on.h.net.connections_in_use(), 32u);
}

TEST_CASE("netstack-ipv6: memory full of clients that nobody accepts at one port serves the "
          "clients of another") {
  two_ports t;
  t.shorten_memory();
  for (std::uint16_t i = 0; i < 32 && t.stats().tcp_syn_dropped == 0; ++i)
    REQUIRE(t.client(static_cast<std::uint16_t>(20000 + i), unserved));
  REQUIRE(t.stats().tcp_syn_dropped == 1u);
  const std::size_t full = t.on.h.net.connections_in_use();
  REQUIRE(full >= 4u);
  REQUIRE(full < 32u); // memory ended, not the table
  for (std::uint16_t i = 0; i < 3; ++i) {
    REQUIRE(t.serves(static_cast<std::uint16_t>(30000 + i)));
    CHECK(t.was_reset(static_cast<std::uint16_t>(20000 + i)));
  }
  CHECK_EQ(t.on.h.net.connections_in_use(), full);
}

TEST_CASE("netstack-ipv6: memory full of half-open connections gives the oldest one's to a client "
          "that answers its cookie") {
  two_ports t;
  t.shorten_memory();
  for (std::uint16_t i = 0; i < 32 && t.stats().tcp_syn_cookies_sent == 0; ++i)
    REQUIRE(t.client(static_cast<std::uint16_t>(20000 + i), served, false));
  REQUIRE(t.stats().tcp_syn_cookies_sent == 1u);
  REQUIRE(t.on.h.net.connections_in_use() < 32u);
  CHECK(t.serves(30000));
  CHECK_EQ(t.stats().tcp_syn_evicted, 1u);
  CHECK_EQ(t.stats().tcp_syn_dropped, 0u);
}
