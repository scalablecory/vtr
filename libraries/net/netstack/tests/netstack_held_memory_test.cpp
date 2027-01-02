// How many bytes of connection buffers a stack holds while its connections do nothing
// (decision 0297 items 7 and 8), counted in its two pools.
#include "ipv4_test.hpp"

#include <vector>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace {

constexpr std::size_t quiet_connections = 1000;

struct held_bytes {
  std::size_t receive = 0, send = 0;
};

// Two hosts with the default buffers; the second one is the server that is counted.
struct held_network : sim_network {
  held_network() : sim_network(1, {}, {.connections = quiet_connections}) {
    tcp_rx_buffer = tcp_tx_buffer = net::default_tcp_buffer;
    add_host(1);
    add_host(2);
    ours.resize(quiet_connections);
    theirs.resize(quiet_connections);
  }
  held_bytes held() const {
    return {hosts[1]->tcp.rx.stats().live_bytes, hosts[1]->tcp.tx.stats().live_bytes};
  }
  std::vector<net::tcp_stream> ours, theirs; // the server's ends, and the clients'
};

// One small answer on each connection, read by its client.
task<void> opens_and_answers(held_network& on, held_bytes& established, held_bytes& answered) {
  paged_buffer_pool<> buffers(2048);
  net::tcp_listener listener = on.hosts[1]->net.tcp_listen(80);
  for (std::size_t i = 0; i < quiet_connections; ++i)
    co_await when_all(accept_into(listener, &on.ours[i]),
                      connect_into(on.hosts[0]->net, {addr(2), 80}, &on.theirs[i]));
  (void)co_await on.ex.sleep_for(seconds(1));
  established = on.held();
  for (std::size_t i = 0; i < quiet_connections; ++i) {
    lease answer = buffers.try_acquire();
    (void)answer.append(300);
    (void)co_await on.ours[i].write(std::move(answer));
    const auto got = co_await on.theirs[i].read(buffers.try_acquire());
    REQUIRE(got.status.value_or(0) == 300);
  }
  (void)co_await on.ex.sleep_for(seconds(1));
  answered = on.held();
}

} // namespace

TEST_CASE("netstack memory: what 1,000 quiet connections hold, before and after an answer") {
  held_network on;
  held_bytes established, answered;
  REQUIRE(on.run(opens_and_answers(on, established, answered)));
  CHECK_EQ(on.hosts[1]->net.connections_in_use(), quiet_connections);
  CHECK_EQ(established.receive, quiet_connections * net::default_tcp_buffer);
  CHECK_EQ(established.send, quiet_connections * net::default_tcp_buffer);
  CHECK_EQ(answered.receive, quiet_connections * net::default_tcp_buffer);
  CHECK_EQ(answered.send, quiet_connections * net::default_tcp_buffer);
}

TEST_CASE("netstack memory: what 1,000 half-open connections hold") {
  held_network on;
  raw_peer stranger(on.seg);
  net::tcp_listener listener = on.hosts[1]->net.tcp_listen(80);
  stranger.send(arp_reply_to(on.hosts[1]->port.mac(), addr(2)));
  for (std::size_t i = 0; i < quiet_connections; ++i) {
    stranger.send(syn_frame(on.hosts[1]->port.mac(), addr(2), static_cast<std::uint16_t>(5000 + i),
                            static_cast<std::uint32_t>(1000 * i)));
    advance(on, microseconds(100));
  }
  CHECK_EQ(on.hosts[1]->net.connections_in_use(), quiet_connections);
  CHECK_EQ(on.held().receive, quiet_connections * net::default_tcp_buffer);
  CHECK_EQ(on.held().send, quiet_connections * net::default_tcp_buffer);
}
