// hello_web_waits (tests/waits_app.cpp) on the simulated web host: connections that wait
// for their HTTP buffers (web::buffer_waits, decision 0123). Each pool is run out by
// clients (idle connections hold request buffers, POSTs whose body has not come hold
// response buffers) or by refusing its slabs (waits_pages.hpp), and recovers or does not.
// Host 2 serves the application, 4 is the clients; one segment, fixed seed, virtual time.
// Built twice: over the program with HTTPS, and with HELLO_WAITS_PLAIN over the one without.
#include <cstring>
#include <deque>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vtr/io/stream_util.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/app.hpp>
#include <vtr/web_host/waiting_config.hpp>
#ifndef HELLO_WAITS_PLAIN
#include <vtr/http2/server.hpp>
#include <vtr/tls/client.hpp>
#include <vtr/x509/certificate.hpp>

#include "../../web-app/test_credentials.hpp"
#include "tls_client.hpp"
#endif
#include "../tests/waits_pages.hpp"

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;

namespace {

constexpr std::string_view get_close = "GET / HTTP/1.1\r\nHost: vtr\r\nConnection: close\r\n\r\n";
constexpr std::string_view get_keep = "GET / HTTP/1.1\r\nHost: vtr\r\n\r\n";
constexpr std::string_view metrics_close =
    "GET /metrics HTTP/1.1\r\nHost: vtr\r\nConnection: close\r\n\r\n";
constexpr std::string_view ticks_close =
    "GET /ticks HTTP/1.1\r\nHost: vtr\r\nConnection: close\r\n\r\n";
constexpr std::string_view note = R"({"id":1})";
// The head of a POST of `note`, whose body the client sends later or never.
constexpr std::string_view post_head =
    "POST /notes HTTP/1.1\r\nHost: vtr\r\nConnection: close\r\n"
    "Content-Type: application/json\r\nContent-Length: 8\r\n\r\n";

// One plain connection of a client: what it read, and when it ended.
struct visit {
  std::string reply;
  std::optional<net::legacy::tcp_stream> stream; // while connected
  io::cancel_source leave;                       // ends its read: the client closes
  bool ended = false;
  double ended_at = 0; // seconds of virtual time
};

task<void> say(net::legacy::tcp_stream& stream, buffer_pool& pool, std::string_view text) {
  vtr::lease out = pool.try_acquire();
  std::memcpy(out.append(static_cast<std::uint32_t>(text.size())).data(), text.data(), text.size());
  (void)co_await io::write_all(stream, std::move(out), {}, io::write_option::flush);
}

double seconds_of(instant at) { return static_cast<double>(at.ns) / 1e9; }

// Connects, sends `text` (nothing when empty) and reads until the server closes or the
// client leaves.
task<void> converse(net::stack& client, buffer_pool& pool, exec::executor& ex,
                    std::string_view text, visit& out) {
  net::legacy::tcp_stream_source streams(net::tcp_stream_source{&client});
  auto connected = co_await streams.connect({addr(2), 80}, {});
  if (connected) {
    out.stream.emplace(std::move(*connected));
    if (!text.empty())
      co_await say(*out.stream, pool, text);
    vtr::lease in = pool.try_acquire();
    for (;;) {
      auto got = co_await out.stream->read(std::move(in), out.leave.token());
      in = std::move(got.buffer);
      if (!got.status || *got.status == 0)
        break;
      out.reply.append(reinterpret_cast<const char*>(in.bytes().data()), in.size());
      in.clear();
    }
    out.stream->close();
    out.stream.reset();
  }
  out.ended_at = seconds_of(ex.now());
  out.ended = true;
}

#ifndef HELLO_WAITS_PLAIN
using authenticator = tls::x509_authenticator<hello_tls::provider::schemes>;
// Wall time inside the test certificates' validity.
struct virtual_wall_clock {
  exec::executor* ex;
  std::uint64_t unix_ms() const noexcept {
    return 1'796'083'200'000ull + static_cast<std::uint64_t>(ex->now().ns / 1'000'000);
  }
};
std::span<const x509::certificate> test_root() {
  static const x509::certificate anchors[1] = {
      *x509::parse_trust_anchor(std::as_bytes(std::span(web_app::credentials::root)))};
  return anchors;
}
using client_tls = hello_tls::client_tls<authenticator, virtual_wall_clock>;
#endif

struct twin {
  // `request_slabs`, `response_slabs`: what each pool may take from the host's start.
  explicit twin(std::size_t request_slabs = waits_app::request_slabs,
                std::size_t response_slabs = waits_app::response_slabs)
      : env(random::key{1, 2}), sim(1) {
    waits_app::requests = {request_slabs};
    waits_app::responses = {response_slabs};
    sim.add_host(2);
    sim.add_host(4);
    env.stack = &sim.hosts[0]->net;
    env.ex = &sim.ex;
    env.stop = stop.token();
    web::sim_host::current = &env;
    started = vtr::platform::app_main();
    web::sim_host::current = nullptr;
  }
  ~twin() {
    stop.request_cancel();
    for (visit& each : visits)
      each.leave.request_cancel();
    // Every task ends before the pools its leases come from.
    (void)sim.run_until([&] { return sim.ex.stats().live_tasks == 0; }, seconds(120));
  }

  visit& open(std::string_view text) {
    visit& out = visits.emplace_back();
    sim.ex.spawn(converse(sim.hosts[1]->net, client_pool, sim.ex, text, out));
    return out;
  }
  // Runs until `at` seconds of virtual time.
  void until(double at) {
    const double left = at - seconds_of(sim.ex.now());
    REQUIRE(left > 0);
    (void)sim.run_until([] { return false; }, microseconds(static_cast<std::int64_t>(left * 1e6)));
  }
  bool ends(visit& each) {
    return sim.run_until([&] { return each.ended; }, seconds(300));
  }
  void send(visit& each, std::string_view text) {
    sim.ex.spawn(say(*each.stream, client_pool, text));
  }
  // Every request buffer held by an idle connection.
  void hold_requests() {
    for (std::size_t i = 0; i < waits_app::request_slabs; ++i)
      open("");
    until(seconds_of(sim.ex.now()) + 0.5);
  }
  // Every response buffer held by a POST whose body does not come.
  void hold_responses() {
    for (std::size_t i = 0; i < waits_app::response_buffers; ++i)
      open(post_head);
    until(seconds_of(sim.ex.now()) + 0.5);
  }
  [[nodiscard]] const http::server_stats& stats() const { return *env.server; }

  paged_buffer_pool<> client_pool{4096};
  std::deque<visit> visits; // neither moved nor dropped: their tasks refer to them
  web::sim_host::environment env;
  net::testing::sim_network sim;
#ifndef HELLO_WAITS_PLAIN
  client_tls tls_side{sim.ex, authenticator{test_root()}};
#endif
  io::cancel_source stop;
  int started = -1;
};

bool greeted(const std::string& reply) {
  return reply.starts_with("HTTP/1.1 200 ") && reply.ends_with("Hello from vtr!\n");
}

} // namespace

TEST_CASE("hello-web waits twin: a connection with no request buffer is served once another "
          "closes, the others still open") {
  twin t;
  REQUIRE(t.started == 0);
  t.hold_requests();
  visit& waiting = t.open(get_close);
  t.until(5);
  CHECK(waiting.reply.empty());
  CHECK(!waiting.ended);
  t.visits[3].leave.request_cancel();
  REQUIRE(t.ends(waiting));
  CHECK(greeted(waiting.reply));
  CHECK(waiting.ended_at < 6);
  CHECK(!t.visits[0].ended);
  CHECK_EQ(t.stats().timeouts, 0u);
  CHECK_EQ(t.stats().no_buffer, 0u);
}

TEST_CASE("hello-web waits twin: a wait for a request buffer that runs out closes without a "
          "response, and /metrics counts it in timeouts") {
  twin t;
  t.hold_requests();
  visit& waiting = t.open(get_close);
  t.until(1);
  const auto before = t.stats().timeouts;
  // The holders each ask once more, so they outlast the wait.
  t.until(15);
  for (std::size_t i = 0; i < waits_app::request_slabs; ++i)
    t.send(t.visits[i], get_keep);
  REQUIRE(t.ends(waiting));
  CHECK(waiting.reply.empty());
  CHECK(waiting.ended_at > 30);
  CHECK(waiting.ended_at < 32);
  CHECK_EQ(t.stats().timeouts, before + 1);
  CHECK(!t.visits[0].ended);
  t.visits[0].leave.request_cancel();
  visit& next = t.open(metrics_close);
  REQUIRE(t.ends(next));
  CHECK(next.reply.contains(R"("timeouts":1,)"));
  CHECK(next.reply.contains(R"("no_buffer":0,)"));
}

TEST_CASE("hello-web waits twin: a response with no buffer is sent once an upload ends, and an "
          "events stream too") {
  twin t;
  t.hold_responses();
  visit& waiting = t.open(get_close);
  visit& stream = t.open(ticks_close);
  t.until(5);
  CHECK(waiting.reply.empty());
  CHECK(stream.reply.empty());
  t.send(t.visits[0], note);
  REQUIRE(t.ends(waiting));
  REQUIRE(t.ends(stream));
  CHECK(greeted(waiting.reply));
  CHECK(stream.reply.contains("data:3\n"));
  CHECK(stream.ended_at < 6);
  REQUIRE(t.ends(t.visits[0]));
  CHECK(t.visits[0].reply.ends_with("noted\n"));
  CHECK(!t.visits[1].ended);
  CHECK_EQ(t.stats().timeouts, 0u);
  CHECK_EQ(t.stats().no_buffer, 0u);
}

TEST_CASE("hello-web waits twin: a response's wait that runs out closes without a response, in "
          "timeouts") {
  twin t(waits_app::request_slabs, 0);
  visit& waiting = t.open(get_close);
  REQUIRE(t.ends(waiting));
  CHECK(waiting.reply.empty());
  // body_timeout and the host's own write_timeout, 30 s each.
  CHECK(waiting.ended_at > 60);
  CHECK(waiting.ended_at < 62);
  CHECK_EQ(t.stats().timeouts, 1u);
  CHECK_EQ(t.stats().no_buffer, 0u);
}

TEST_CASE("hello-web waits twin: a stalled upload is answered 408 at body_timeout") {
  twin t;
  visit& upload = t.open(post_head);
  REQUIRE(t.ends(upload));
  CHECK(upload.reply.starts_with("HTTP/1.1 408 "));
  CHECK(upload.ended_at > 30);
  CHECK(upload.ended_at < 32);
}

TEST_CASE("hello-web waits twin: pages that come back with no buffer out wake nobody: the wait "
          "runs out and the connection closes") {
  twin t(0);
  visit& waiting = t.open(get_close);
  t.until(5);
  const std::size_t tries = waits_app::requests.refusals;
  CHECK(tries > 0);
  waits_app::requests.slabs = waits_app::request_slabs;
  REQUIRE(t.ends(waiting));
  CHECK(waiting.reply.empty());
  CHECK(waiting.ended_at > 30);
  CHECK_EQ(waits_app::requests.refusals, tries); // it waited, without trying again
  CHECK_EQ(t.stats().timeouts, 1u);
  CHECK_EQ(t.stats().no_buffer, 0u);
}

TEST_CASE("hello-web waits twin: after pages come back, another connection's buffer given back "
          "wakes the one waiting") {
  twin t(0);
  visit& waiting = t.open(get_close);
  t.until(5);
  waits_app::requests.slabs = waits_app::request_slabs;
  t.until(10);
  CHECK(!waiting.ended);
  visit& other = t.open(get_close);
  REQUIRE(t.ends(other));
  REQUIRE(t.ends(waiting));
  CHECK(greeted(other.reply));
  CHECK(greeted(waiting.reply));
  CHECK(waiting.ended_at < 12);
  CHECK_EQ(t.stats().timeouts, 0u);
}

TEST_CASE("hello-web waits twin: a response buffer given back wakes a connection waiting for a "
          "request buffer whose pages came back") {
  twin t;
  t.open(post_head); // holds a buffer of each pool
  t.until(1);
  waits_app::requests.slabs = 0;
  visit& waiting = t.open(get_close);
  t.until(2);
  CHECK(!waiting.ended);
  waits_app::requests.slabs = 1;
  // The upload's answer gives back its response buffer.
  t.send(t.visits[0], note);
  REQUIRE(t.ends(waiting));
  CHECK(greeted(waiting.reply));
  CHECK(waiting.ended_at < 4);
}

TEST_CASE("hello-web waits twin: the server's stop ends each wait at once") {
  twin t(waits_app::request_slabs, 0);
  visit& response = t.open(get_close);
  t.until(1);
  waits_app::requests.slabs = 0;
  visit& request = t.open(get_close);
  t.until(2);
  CHECK(!response.ended);
  CHECK(!request.ended);
  t.stop.request_cancel();
  REQUIRE(t.ends(response));
  REQUIRE(t.ends(request));
  CHECK(response.reply.empty());
  CHECK(request.reply.empty());
  CHECK(response.ended_at < 5);
  CHECK(request.ended_at < 5);
  CHECK_EQ(t.stats().timeouts, 0u);
}

#ifndef HELLO_WAITS_PLAIN
TEST_CASE("hello-web waits twin: an HTTPS connection waits for each buffer, HTTP/1.1 over TLS") {
  for (const bool requests : {true, false}) {
    twin t;
    if (requests)
      t.hold_requests();
    else
      t.hold_responses();
    hello_tls::reply out;
    t.sim.ex.spawn(hello_tls::get_secure(t.sim.hosts[1]->net, t.client_pool, t.tls_side,
                                         io::ipv4_endpoint{addr(2), 443}, "/", &out));
    t.until(5);
    CHECK(out.handshake);
    CHECK_EQ(out.code, 0);
    if (requests)
      t.visits[0].leave.request_cancel();
    else
      t.send(t.visits[0], note);
    t.until(6);
    CHECK_EQ(out.code, 200);
    CHECK_EQ(out.body, "Hello from vtr!\n");
    CHECK_EQ(t.stats().no_buffer, 0u);
  }
}

TEST_CASE("hello-web waits twin: HTTP/2 beside a waiting server keeps the host's own timeouts") {
  twin t;
  t.until(1);
  REQUIRE(t.env.h2_config != nullptr);
  CHECK_EQ(t.env.h2_config->write_timeout.ns, web_host::server_config().write_timeout.ns);
  CHECK_EQ(t.env.h2_config->read_timeout.ns, web_host::server_config().body_timeout.ns);
}
#endif

TEST_CASE("hello-web waits: the settings give a response its time after the body's, whatever the "
          "host's are") {
  http::server_config host;
  host.body_timeout = seconds(90);
  host.write_timeout = seconds(7);
  const auto derived = web_host::waiting_config::derived_from(host);
  CHECK_EQ(derived.write_timeout.ns, seconds(97).ns);
  CHECK_EQ(derived.body_timeout.ns, seconds(90).ns);
  CHECK_EQ(derived.http2().write_timeout.ns, seconds(7).ns);
}

TEST_CASE("hello-web waits: an application's own write_timeout is kept when longer than its "
          "body_timeout, and refused otherwise") {
  http::server_config own;
  own.body_timeout = seconds(30);
  own.write_timeout = seconds(31);
  const auto kept = web_host::waiting_config::checked(own);
  CHECK_EQ(kept.write_timeout.ns, seconds(31).ns);
  CHECK_EQ(kept.http2().write_timeout.ns, seconds(31).ns);
  own.write_timeout = seconds(30);
  CHECK(testing::panics([&] { (void)web_host::waiting_config::checked(own); }));
}
