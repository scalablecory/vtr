// The simulated twin of hosted-http-client (C-I1, C-I2): client_app's exchange against
// its origin over the native stack on two simulated hosts, with fixed seeds, loss,
// duplication and reordering (jitter larger than a segment's spacing).
#include "client_app.hpp"

#include <cstdio>
#include <string>
#include <vtr/net/legacy.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {

using network = net::testing::sim_network;
constexpr std::uint16_t http_port = 80;

task<void> client(network& n, net::stack& st, buffer_pool& pool, std::string_view body,
                  client_app::exchange_result* out, bool* connected) {
  auto s = co_await net::legacy::tcp_connect(st, {net::testing::addr(1), http_port});
  if (!s)
    co_return;
  *connected = true;
  co_await client_app::exchange(*s, n.ex, pool, body, out);
  s->close();
}

struct outcome {
  bool finished = false, connected = false;
  client_app::exchange_result r;
  std::uint64_t connections = 0;
  std::uint64_t retransmissions = 0, out_of_order = 0; // both stacks
};

outcome run(std::uint64_t seed, sim::link_config link, std::size_t body_size) {
  // The pools and the origin outlive the network, whose stacks hold leases until they go.
  fixed_buffer_pool<16384, 8> client_pool, conn_pool;
  fixed_buffer_pool<4096, 8> resp_pool;
  client_app::origin o;
  network n(seed, link);
  auto& server = n.add_host(1);
  auto& client_host = n.add_host(2);
  auto l = net::legacy::tcp_listen(server.net, http_port);
  REQUIRE(l.has_value());
  n.ex.spawn(
      http::serve(*l, n.ex, n.ex, conn_pool, resp_pool, o.g, o.cfg, o.stats, 4, o.stop.token()));
  std::string body(body_size, '\0');
  for (std::size_t i = 0; i < body.size(); ++i)
    body[i] = static_cast<char>('a' + i % 26);
  outcome out;
  out.finished = n.run(client(n, client_host.net, client_pool, body, &out.r, &out.connected),
                       time::seconds(600));
  out.connections = o.stats.connections;
  for (const auto* h : {&server, &client_host}) {
    out.retransmissions += h->net.stats().tcp_retransmissions;
    out.out_of_order += h->net.stats().tcp_out_of_order;
  }
  o.stop.request_cancel();
  (void)n.run_until([&] { return n.ex.stats().live_tasks == 0; }, time::seconds(120));
  return out;
}

void check(const outcome& o, std::size_t body_size) {
  CHECK(o.finished);
  CHECK(o.connected);
  CHECK(o.r.ok);
  CHECK_EQ(o.r.first_status, 200);
  CHECK(o.r.first == "hello GET /first 0");
  CHECK_EQ(o.r.second_status, 200);
  CHECK(o.r.second == "hello POST /second " + std::to_string(body_size));
  CHECK_EQ(o.connections, 1u);
}

// An origin that takes the request and never answers; it keeps the connection until the
// client closes it.
task<void> silent_origin(net::legacy::tcp_listener& l, buffer_pool& pool, bool* closed) {
  auto s = co_await l.accept();
  if (!s)
    co_return;
  for (;;) {
    auto r = co_await s->read(pool.try_acquire());
    if (!r.status || *r.status == 0)
      break;
  }
  *closed = true;
  s->close();
}

} // namespace

// The failure path (M3 review M3N-9): a server that never answers fails the exchange at
// the client's head timeout (30 s), and the client closes its connection.
TEST_CASE("hosted-client-sim: a server that never answers fails the exchange at its timeout") {
  fixed_buffer_pool<16384, 8> client_pool, server_pool;
  network n(7);
  auto& server = n.add_host(1);
  auto& client_host = n.add_host(2);
  auto l = net::legacy::tcp_listen(server.net, http_port);
  REQUIRE(l.has_value());
  bool closed = false;
  n.ex.spawn(silent_origin(*l, server_pool, &closed));
  client_app::exchange_result r;
  bool connected = false;
  const time::instant start = n.ex.now();
  REQUIRE(n.run(client(n, client_host.net, client_pool, {}, &r, &connected), time::seconds(600)));
  const time::duration took = n.ex.now() - start;
  CHECK(connected);
  CHECK(!r.ok);
  CHECK_EQ(r.first_status, 0);
  CHECK(took >= time::seconds(30));
  CHECK(took < time::seconds(31));
  REQUIRE(n.run_until([&] { return closed; }, time::seconds(60)));
}

TEST_CASE("hosted-client-sim: two requests on one connection over the native stack") {
  const auto o = run(1, {}, 12);
  check(o, 12);
}

// A body of nine segments (longer than the 8 KiB windows), so loss and reordering hit the
// request stream in flight; TCP must deliver it whole and in order. The origin buffers a
// body in its 16 KiB connection buffer (a larger one gets 413, as in the tool).
TEST_CASE("hosted-client-sim: the exchange completes under loss, duplication and reordering") {
  std::uint64_t faults = 0; // the link faults reached the streams
  for (std::uint64_t seed = 1; seed <= 6; ++seed) {
    sim::link_config link;
    link.loss = 0.05;
    link.duplicate = 0.05;
    link.jitter = time::microseconds(300); // above the 20 us latency: frames reorder
    const auto o = run(200 + seed, link, 12000);
    std::printf("seed %llu: finished %d ok %d, %llu retransmissions, %llu out of order\n",
                static_cast<unsigned long long>(seed), o.finished ? 1 : 0, o.r.ok ? 1 : 0,
                static_cast<unsigned long long>(o.retransmissions),
                static_cast<unsigned long long>(o.out_of_order));
    check(o, 12000);
    faults += o.retransmissions + o.out_of_order;
  }
  CHECK(faults > 6);
}
