// hello_web_events_h3 (tests/events_app.cpp with HELLO_EVENTS_H3: web::https and web::h3, no
// web::ipv6) on the simulated web host: HTTP/3 on an IPv4-only UDP socket, so each QUIC peer
// arrives as an IPv4 address, not a mapped one, and the event log's connection, handshake and
// requests name it as one. Host 2 is the application, 4 the client; one segment, fixed seeds.
#include <deque>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/net/testing/sim_network.hpp>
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
