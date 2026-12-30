// hello_web_events_h3 (tests/events_app.cpp with HELLO_EVENTS_H3: web::https and web::h3, no
// web::ipv6) on the simulated web host: HTTP/3 on an IPv4-only UDP socket, so each QUIC peer
// arrives as an IPv4 address, not a mapped one, and the event log's connection, handshake and
// requests name it as one. Host 2 is the application, 4 the client; one segment, fixed seeds.
#include <array>
#include <deque>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/h3.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/live_log.hpp>

#include "../../web-app/test_credentials.hpp"
#include "h3_client.hpp"
#include "logged.hpp"

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;
using std::string_view_literals::operator""sv;

namespace {

struct twin {
  twin() : env(random::key{5, 3}), sim(5, sim::link_config{}), client(sim.ex) {
    for (std::uint8_t host = 1; host <= 4; ++host)
      sim.add_host(host);
    env.stack = &sim.hosts[1]->net;
    env.ex = &sim.ex;
    env.dns_server = addr(1);
    env.stop = stop.token();
    web::sim_host::current = &env;
    started = vtr::platform::app_main();
    web::sim_host::current = nullptr;
    client.auth.pin = hello_h3::pin_of(std::as_bytes(std::span(web_app::credentials::leaf)));
  }
  ~twin() {
    stop.request_cancel();
    (void)sim.run_until([&] { return sim.ex.stats().live_tasks == 0; }, seconds(60));
  }
  // `requests` over one QUIC connection from host 4 to the application's IPv4 address.
  std::deque<hello_h3::exchange> fetch_all(std::deque<hello_h3::exchange> requests) {
    http3::testing::client app;
    app.requests = std::move(requests);
    hello_h3::fetched seen;
    sim.ex.spawn(hello_h3::fetch(sim.hosts[3]->net, sim.ex, client, app,
                                 io::ipv4_endpoint{addr(2), 443}, stop.token(), &seen));
    REQUIRE(sim.run_until([&] { return seen.ended; }, seconds(60)));
    return std::move(app.requests);
  }

  // The environment (which owns the application's pools) before the network: its stacks
  // hold buffers until they are destroyed.
  web::sim_host::environment env;
  net::testing::sim_network sim;
  hello_h3::quic_client client;
  io::cancel_source stop;
  int started = -1;
};

} // namespace

TEST_CASE("hello-web events h3 twin: with as few buffer bytes as it takes, one of two clients that "
          "come at once has to ask again, and both are served") {
  twin t;
  REQUIRE(t.started == 0);
  std::array<http3::testing::client, 2> apps;
  std::array<hello_h3::fetched, 2> seen;
  for (std::size_t i = 0; i < 2; ++i) {
    apps[i].requests.push_back(hello_h3::get("/"));
    t.sim.ex.spawn(hello_h3::fetch(t.sim.hosts[2 + i]->net, t.sim.ex, t.client, apps[i],
                                   io::ipv4_endpoint{addr(2), 443}, t.stop.token(), &seen[i]));
  }
  REQUIRE(t.sim.run_until([&] { return seen[0].ended && seen[1].ended; }, seconds(60)));
  for (const auto& app : apps)
    CHECK_EQ(app.requests[0].status, 200u);
  // There is memory for one handshake: the other client's got a Retry, and its answer came
  // when the first was through.
  CHECK(seen[0].retried != seen[1].retried);
  CHECK_EQ(t.env.h3->connections, 2u);
}

TEST_CASE(
    "h3 buffers: the rings and the handshakes have a limit each, which make up buffer_bytes") {
  constexpr std::size_t limit = std::size_t{1} << 20;
  web_host::h3_buffers few(limit);
  // Each buffer in use, and the bytes that its pool then has taken: whole slabs.
  const auto take_all = [](auto& pool, std::size_t each, std::vector<vtr::lease>& held) {
    std::size_t bytes = 0;
    while (vtr::lease one = pool.try_acquire()) {
      REQUIRE(bytes <= limit);
      held.push_back(std::move(one));
      bytes += each;
    }
    return bytes;
  };
  std::vector<vtr::lease> held;
  const std::size_t in_rings = take_all(few.rings, web_host::h3_ring, held);
  CHECK(in_rings <= limit / 4 * 3);
  CHECK(in_rings > limit / 2);
  CHECK(few.send_rings.try_acquire().empty()); // of the same bytes
  // Streams that hold all of theirs leave the handshakes their quarter.
  const auto handshake = few.handshakes.try_acquire();
  const auto session = few.sessions.try_acquire();
  CHECK(!handshake.empty());
  CHECK(!session.empty());
  const std::size_t in_handshakes = take_all(few.sessions, sizeof(web_host::h3_tls), held);
  CHECK(handshake.capacity() + session.capacity() + in_handshakes <= limit / 4);
  CHECK(few.handshakes.try_acquire().empty()); // of the same bytes
  // Unset, there is none.
  web_host::h3_buffers many(web::h3{}.buffer_bytes);
  std::vector<vtr::lease> more;
  while (more.size() * web_host::h3_ring <= limit)
    more.push_back(many.rings.try_acquire());
  CHECK(!more.back().empty());
  // What the boot report counts: every buffer in use, or as many as there may be.
  using service = web_host::h3_service<net::legacy::udp_socket, exec::executor>;
  CHECK_EQ(service::most_bytes(10, web::h3{}.buffer_bytes), 10 * std::uint64_t{service::slot_most});
  CHECK_EQ(service::most_bytes(10, limit), 10 * std::uint64_t{service::slot_bytes} + limit);
}

TEST_CASE("h3 buffers: fewer bytes than one handshake takes are refused at the start") {
  const auto [ended, said] = vtr::testing::panics_with(
      [] { const web_host::h3_buffers few(web_host::h3_buffers::least - 1); });
  CHECK(ended);
  CHECK(said.find("not even one handshake") != std::string::npos);
}

namespace {
// Datagrams of a byte to the application's HTTP/3 port, from a socket of their own.
task<void> crowd(net::stack& from, exec::executor& ex, std::size_t count, std::size_t* sent) {
  auto socket = net::legacy::udp_bind(from, 0);
  REQUIRE(socket);
  std::array<std::byte, 1> byte{};
  for (std::size_t i = 0; i < count; ++i) {
    vtr::lease one = vtr::lease::borrow(byte);
    one.commit(1);
    const auto out = co_await socket->send_to(std::move(one), {addr(2), 443});
    REQUIRE(out.status);
    ++*sent;
    if (i % 8 == 0) // one waits while the neighbor is unknown, and the card has room for some
      (void)co_await ex.sleep_for(milliseconds(1));
  }
}
} // namespace

TEST_CASE("web::h3 on the native stack: its socket holds the datagrams of a crowd while nobody "
          "reads them") {
  net::testing::sim_network sim(7, sim::link_config{});
  net::testing::sim_host& server = sim.add_host(2);
  net::testing::sim_host& client = sim.add_host(4);
  const auto socket = web_host::bind_native_h3<false>(server.net, 443);
  REQUIRE(socket);
  std::size_t sent = 0;
  sim.ex.spawn(crowd(client.net, sim.ex, 100, &sent));
  REQUIRE(sim.run_until([&] { return sent == 100; }, seconds(5)));
  (void)sim.run_until([] { return false; }, milliseconds(20)); // the last ones arrive
  CHECK_EQ(server.net.stats().udp_queue_drops, 0u);
  CHECK(server.net.stats().rx_frames >= 100);
}

TEST_CASE("hello-web events h3 twin: on an IPv4-only socket a QUIC client's connection, "
          "handshake and requests name its IPv4 address") {
  twin t;
  REQUIRE(t.started == 0);
  REQUIRE(t.env.h3 != nullptr);
  const auto got = t.fetch_all({hello_h3::get("/"), hello_h3::get("/big")});
  REQUIRE(got.size() == 2);
  CHECK_EQ(got[0].status, 200u);
  CHECK_EQ(got[0].response_body, "Hello from vtr!\n"sv);
  CHECK_EQ(got[1].status, 200u);
  CHECK_EQ(t.client.auth.accepted, 1u);
  (void)t.sim.run_until([] { return false; }, seconds(1)); // the client's close arrives
  const std::vector<hello_twin::logged_op> ops = hello_twin::logged_ops(t.env.log);
  const auto find = [&](log::kind what, std::string_view prefix) -> const hello_twin::logged_op* {
    for (const hello_twin::logged_op& op : ops)
      if (op.what == what && op.line.starts_with(prefix))
        return &op;
    return nullptr;
  };
  const auto* conn = find(log::kind::start, "I net > QUIC client 10.0.0.4");
  const auto* shake = find(log::kind::start, "I tls > QUIC handshake from 10.0.0.4");
  const auto* small = find(log::kind::start, "I http > 10.0.0.4 GET / HTTP/3");
  const auto* big = find(log::kind::start, "I http > 10.0.0.4 GET /big HTTP/3");
  REQUIRE(conn != nullptr);
  REQUIRE(shake != nullptr);
  REQUIRE(small != nullptr);
  REQUIRE(big != nullptr);
  CHECK_EQ(shake->parent, conn->id);
  CHECK_EQ(small->parent, conn->id);
  CHECK_EQ(big->parent, conn->id);
  CHECK(find(log::kind::done, "I http 10.0.0.4 GET /big HTTP/3 200") != nullptr);
  const auto* closed = find(log::kind::done, "I net closed after 2 requests");
  REQUIRE(closed != nullptr);
  CHECK_EQ(closed->id, conn->id);
}
