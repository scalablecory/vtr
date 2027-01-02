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
  CHECK_EQ(established.send, 0u);
  CHECK_EQ(answered.receive, quiet_connections * net::default_tcp_buffer);
  CHECK_EQ(answered.send, 0u);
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
  CHECK_EQ(on.held().send, 0u);
}

namespace {

// What ends the wait for an acknowledgment of a first answer.
enum class ends : std::uint8_t { acknowledged, peer_resets, we_abort, we_close };

struct send_ring_seen {
  std::size_t unwritten = 0, empty_write = 0, lent = 0; // before anything was copied
  std::size_t sent = 0, after = 0;
  std::size_t slots = 0; // connections that the server has left
};

lease filled(buffer_pool& from, std::uint32_t count) {
  lease some = from.try_acquire();
  (void)some.append(count);
  return some;
}

// The server's buffers around its first copied bytes, which leave at once (io::flush).
task<void> copies_once(held_network& on, ends how, bool owned, send_ring_seen& seen) {
  paged_buffer_pool<> buffers(4096);
  net::tcp_listener listener = on.hosts[1]->net.tcp_listen(80);
  net::tcp_stream &ours = on.ours[0], &theirs = on.theirs[0];
  co_await when_all(accept_into(listener, &ours),
                    connect_into(on.hosts[0]->net, {addr(2), 80}, &theirs));
  seen.unwritten = on.held().send;
  (void)co_await ours.write(buffers.try_acquire(), {}, io::flush);
  seen.empty_write = on.held().send;
  (void)co_await ours.write_owned(filled(buffers, 3000), {}, io::flush); // over a segment: lent
  seen.lent = on.held().send;
  (void)co_await on.ex.sleep_for(seconds(1));
  if (owned)
    (void)co_await ours.write_owned(filled(buffers, 300), {}, io::flush);
  else
    (void)co_await ours.write(filled(buffers, 300), {}, io::flush);
  seen.sent = on.held().send;
  if (how == ends::peer_resets)
    theirs.abort();
  else if (how == ends::we_abort)
    ours.abort();
  else if (how == ends::we_close)
    ours.close();
  (void)co_await on.ex.sleep_for(seconds(1));
  seen.after = on.held().send;
  seen.slots = on.hosts[1]->net.connections_in_use();
}

} // namespace

TEST_CASE("netstack memory: a connection holds a send buffer from its first copied byte until all "
          "is acknowledged or it ends") {
  for (const ends how : {ends::acknowledged, ends::peer_resets, ends::we_abort, ends::we_close})
    for (const bool owned : {false, true}) {
      held_network on;
      send_ring_seen seen;
      REQUIRE(on.run(copies_once(on, how, owned, seen)));
      CHECK_EQ(seen.unwritten, 0u);
      CHECK_EQ(seen.empty_write, 0u);
      CHECK_EQ(seen.lent, 0u);
      CHECK_EQ(seen.sent, net::default_tcp_buffer);
      CHECK_EQ(seen.after, 0u);
      // A handle whose peer reset, and a closed connection whose client is still there, keep
      // their slots, without a send buffer.
      CHECK_EQ(seen.slots, how == ends::we_abort ? 0u : 1u);
    }
}

namespace {
// Far more than the send buffer, so that the writer waits for room most of the time.
task<void> streams(held_network& on, std::size_t total, std::size_t& got, std::size_t& most) {
  net::tcp_listener listener = on.hosts[1]->net.tcp_listen(80);
  co_await when_all(accept_into(listener, &on.ours[0]),
                    connect_into(on.hosts[0]->net, {addr(2), 80}, &on.theirs[0]));
  co_await push(on.ours[0], on.theirs[0], total, &got);
  most = on.hosts[1]->tcp.tx.stats().high_water_live;
  (void)co_await on.ex.sleep_for(seconds(1));
}
} // namespace

TEST_CASE("netstack memory: a writer that waits for room goes on, over one send buffer") {
  held_network on;
  constexpr std::size_t total = 20 * net::default_tcp_buffer;
  std::size_t got = 0, most = 0;
  REQUIRE(on.run(streams(on, total, got, most), seconds(60)));
  CHECK_EQ(got, total);
  CHECK_EQ(most, net::default_tcp_buffer);
  CHECK_EQ(on.held().send, 0u);
}
