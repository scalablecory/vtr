// hello_web_events_h2 (tests/events_app.cpp with HELLO_EVENTS_H2: web::https and web::h2, no
// web::h3) on the simulated web host: what it announces by Alt-Svc (decision 0108 item 17). Port 80
// names every TLS alternative the host serves, HTTP/2 alone here; the HTTPS port names none. And a
// live-log stream over HTTP/2 logged from its client's address, and the HTTP/2 server's request
// deadline taken from HTTP/1.1's timeouts. Host 2 is the application, 4 the
// client; one segment, fixed seeds.
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/h2.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/live_log.hpp>
#include <vtr/x509/certificate.hpp>

#include "../../web-app/test_credentials.hpp"
#include "h2_frames.hpp"
#include "logged.hpp"
#include "tls_client.hpp"

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;

namespace {

using hello_tls::get;
using hello_tls::get_secure;
using hello_tls::reply;
using authenticator = tls::x509_authenticator<hello_tls::provider::schemes>;

// Wall time in the simulation: a fixed start plus the virtual time, inside the test
// certificates' validity (events_twin.hpp's).
struct virtual_wall_clock {
  exec::executor* ex;
  std::uint64_t unix_ms() const noexcept {
    return 1'796'083'200'000ull + static_cast<std::uint64_t>(ex->now().ns / 1'000'000);
  }
};

// The test root, the client's one trust anchor: parsed once, alive to the program's end.
std::span<const x509::certificate> test_root() {
  static const x509::certificate anchors[1] = {
      *x509::parse_trust_anchor(std::as_bytes(std::span(web_app::credentials::root)))};
  return anchors;
}

using client_tls = hello_tls::client_tls<authenticator, virtual_wall_clock>;

struct twin {
  explicit twin(sim::link_config link = {}) : env(random::key{5, 2}), sim(5, link) {
    for (std::uint8_t host = 1; host <= 4; ++host)
      sim.add_host(host);
    env.stack = &sim.hosts[1]->net;
    env.ex = &sim.ex;
    env.dns_server = addr(1);
    env.stop = stop.token();
    web::sim_host::current = &env;
    started = vtr::platform::app_main();
    web::sim_host::current = nullptr;
  }
  ~twin() {
    stop.request_cancel();
    (void)sim.run_until([&] { return sim.ex.stats().live_tasks == 0; }, seconds(60));
  }
  reply request(std::string path) {
    reply out;
    REQUIRE(sim.run(get(sim.hosts[3]->net, client_pool, std::move(path), &out), seconds(120)));
    return out;
  }
  reply request_secure(std::string path) {
    reply out;
    REQUIRE(sim.run(get_secure(sim.hosts[3]->net, client_pool, *tls_side,
                               io::ipv4_endpoint{addr(2), 443}, std::move(path), &out),
                    seconds(120)));
    return out;
  }

  // The pool and the environment (which owns the application's pools) before the network:
  // its stacks hold buffers until they are destroyed.
  fixed_buffer_pool<4096, 32> client_pool;
  web::sim_host::environment env;
  net::testing::sim_network sim;
  std::optional<client_tls> tls_side{std::in_place, sim.ex, authenticator{test_root()}};
  io::cancel_source stop;
  int started = -1;
};

constexpr std::string_view h2_line = "\r\nAlt-Svc: h2=\":443\"; ma=86400\r\n";

} // namespace

TEST_CASE("hello-web events h2 twin: with web::h2 and no web::h3 port 80 announces h2 by "
          "Alt-Svc, an error answer too") {
  twin t;
  REQUIRE(t.started == 0);
  const auto plain = t.request("/");
  CHECK_EQ(plain.code, 200);
  CHECK(plain.head.find(h2_line) != std::string::npos);
  CHECK(plain.head.find("h3=") == std::string::npos);
  const auto missing = t.request("/nowhere");
  CHECK_EQ(missing.code, 404);
  CHECK(missing.head.find(h2_line) != std::string::npos);
}

TEST_CASE("hello-web events h2 twin: the HTTPS port announces nothing") {
  twin t;
  REQUIRE(t.started == 0);
  const auto secure = t.request_secure("/");
  CHECK(secure.handshake);
  CHECK_EQ(secure.code, 200);
  CHECK(secure.head.find("Alt-Svc") == std::string::npos);
}

TEST_CASE("hello-web events h2 twin: an HTTP/2 connection on the HTTPS port gets no ALTSVC "
          "frame") {
  twin t;
  REQUIRE(t.started == 0);
  hello_tls::h2_seen seen;
  REQUIRE(t.sim.run(hello_tls::h2_frames(t.sim.hosts[3]->net, *t.tls_side,
                                         io::ipv4_endpoint{addr(2), 443}, {{}}, {}, 1, &seen),
                    seconds(120)));
  REQUIRE(seen.h2);
  CHECK_EQ(seen.payloads(http2::frame_type::headers, 1).size(), 1u);
  CHECK(seen.payloads(http2::frame_type::altsvc, 0).empty());
}

TEST_CASE("hello-web events h2 twin: a refusal has the program's form over HTTP/1.1, over TLS and "
          "over HTTP/2, one of a request that cannot be read too") {
  twin t;
  REQUIRE(t.started == 0);
  CHECK_EQ(t.request("/nowhere").body, "ours: not here");
  const auto unread = t.request("/no where");
  CHECK_EQ(unread.code, 400);
  CHECK_EQ(unread.body, "ours: no");
  // An events route's path in another spelling is none.
  CHECK_EQ(t.request("/tick%73").body, "ours: not here");
  CHECK_EQ(t.request_secure("/nowhere").body, "ours: not here");
  const auto unread_there = t.request_secure("/no where");
  CHECK_EQ(unread_there.code, 400);
  CHECK_EQ(unread_there.body, "ours: no");
  hello_tls::h2_seen seen;
  REQUIRE(t.sim.run(hello_tls::h2_frames(t.sim.hosts[3]->net, *t.tls_side,
                                         io::ipv4_endpoint{addr(2), 443},
                                         {hello_tls::h2_get("vtr.local", "/nowhere"),
                                          hello_tls::h2_get("vtr.local", "/tick%73")},
                                         {}, 2, &seen),
                    seconds(120)));
  REQUIRE(seen.h2);
  for (const std::uint32_t stream : {1u, 3u}) {
    std::string body;
    for (const std::string& part : seen.payloads(http2::frame_type::data, stream))
      body += part;
    CHECK_EQ(body, "ours: not here");
  }
}

namespace {
// Holds `idle` connections to port 80 while it asks for / on one more.
task<void> get_beside(net::stack& client, buffer_pool& pool, std::size_t idle, reply* out) {
  std::vector<net::legacy::tcp_stream> held;
  net::legacy::tcp_stream_source streams(net::tcp_stream_source{&client});
  while (held.size() < idle) {
    auto s = co_await streams.connect({addr(2), 80}, {});
    REQUIRE(s.has_value());
    held.push_back(std::move(*s));
  }
  co_await get(client, pool, "/", out);
}
} // namespace

TEST_CASE("hello-web events h2 twin: a connection too many is told in the program's form") {
  twin t;
  REQUIRE(t.started == 0);
  reply got;
  // The application's limit is eight, two of which are kept for the HTTPS port.
  REQUIRE(t.sim.run(get_beside(t.sim.hosts[3]->net, t.client_pool, 6, &got), seconds(120)));
  CHECK_EQ(got.code, 503);
  CHECK_EQ(got.body, "ours: full");
}

TEST_CASE("hello-web events h2 twin: the host's HTTP/2 server bounds a request's receipt by "
          "HTTP/1.1's head and body timeouts together") {
  http::server_config h1;
  h1.head_timeout = seconds(3);
  h1.body_timeout = seconds(4);
  web_host::h1_h2 versions;
  CHECK(versions.cfg.request_timeout == duration{}); // http2's: none until configured
  versions.configure(h1);
  CHECK(versions.cfg.request_timeout == seconds(7));
  CHECK(versions.cfg.head_timeout == seconds(3));
  CHECK(versions.cfg.read_timeout == seconds(4));
  CHECK(versions.cfg.valid());
}

TEST_CASE("hello-web events h2 twin: a live-log stream over HTTP/2 is logged when it ends, "
          "from the client's address") {
  twin t;
  REQUIRE(t.started == 0);
  hello_tls::h2_seen seen;
  // GET /log, then the connection closed at once (no stream waited for): the stream's
  // handler is stopped by the connection's end.
  REQUIRE(t.sim.run(hello_tls::h2_frames(t.sim.hosts[3]->net, *t.tls_side,
                                         io::ipv4_endpoint{addr(2), 443},
                                         {hello_tls::h2_get("vtr.local", "/log")}, {}, 0, &seen),
                    seconds(120)));
  REQUIRE(seen.h2);
  REQUIRE(t.sim.run_until([&] { return t.env.live_log->streams() == 0; }, seconds(120)));
  (void)t.sim.run_until([] { return false; }, milliseconds(1));
  std::vector<std::string> lines;
  for (std::string& line : hello_twin::logged_lines(t.env.log))
    if (line.find(" GET /log ") != std::string::npos)
      lines.push_back(std::move(line));
  REQUIRE(lines.size() == 2u); // the request's start, then its end
  CHECK_EQ(lines[0], "I http > 10.0.0.4 GET /log HTTP/2");
  CHECK(lines[1].starts_with("I http 10.0.0.4 GET /log HTTP/2 "));
  // A request that ends at once (no response left to deliver) gives its connection's line
  // its status too (decision 0244 A2), quiet: the console prints no line for it.
  bool status = false;
  for (const hello_twin::logged_op& op : hello_twin::logged_ops(t.env.log))
    if (op.what == log::kind::progress && op.line == "I net ~ HTTP/2 · 1 request")
      status = op.quiet;
  CHECK(status);
}

namespace {
// An operation's records in the log: its start and its end, with the end's place.
struct stream_ops {
  hello_twin::logged_op start, done;
  std::size_t done_at = 0; // the end's place among the records
  bool ended = false;
};
stream_ops ops_of(const std::vector<hello_twin::logged_op>& ops, std::string_view start) {
  stream_ops out;
  for (std::size_t i = 0; i < ops.size(); ++i) {
    const hello_twin::logged_op& op = ops[i];
    if (op.what == log::kind::start && op.line == start) {
      out.start = op;
    } else if (out.start.id != 0 && op.id == out.start.id && op.what == log::kind::done) {
      out.done = op;
      out.done_at = i;
      out.ended = true;
    }
  }
  return out;
}
} // namespace

TEST_CASE("hello-web events h2 twin: a live-log stream that its client resets ends in the log at "
          "once, while its connection stays") {
  // The client resets the stream as its first DATA arrives, over a link of 40 ms each way. /big
  // waits for its stream's window for as long as the host lets it, 30 s, and keeps the connection
  // open meanwhile.
  constexpr duration one_way = milliseconds(40);
  twin t(sim::link_config{.latency = one_way});
  REQUIRE(t.started == 0);
  hello_tls::h2_seen seen;
  REQUIRE(t.sim.run(hello_tls::h2_frames(t.sim.hosts[3]->net, *t.tls_side,
                                         io::ipv4_endpoint{addr(2), 443},
                                         {hello_tls::h2_get("vtr.local", "/log"),
                                          hello_tls::h2_get("vtr.local", "/big")},
                                         {}, 1, &seen, 1000, 0, true),
                    seconds(120)));
  REQUIRE(seen.h2);
  (void)t.sim.run_until([] { return false; }, milliseconds(1));
  const std::vector<hello_twin::logged_op> ops = hello_twin::logged_ops(t.env.log);
  const stream_ops log_stream = ops_of(ops, "I http > 10.0.0.4 GET /log HTTP/2");
  const stream_ops big = ops_of(ops, "I http > 10.0.0.4 GET /big HTTP/2");
  REQUIRE(log_stream.ended);
  REQUIRE(big.ended);
  CHECK(big.done.elapsed >= seconds(30));
  // The reset is there a round trip after the first DATA, which the request's turn sent, and the
  // handler ends in the turn that reads it.
  CHECK_EQ(log_stream.done.elapsed.ns, (one_way * 2).ns);
}

TEST_CASE("hello-web events h2 twin: each HTTP/2 request ends when its own response's last "
          "byte is sent, its streams interleaved") {
  // Over a link of 40 ms each way, / (stream 1, one segment) and /big (stream 3, 32 KiB, more than
  // the first congestion window) on one connection, both answered in one turn: / goes whole in the
  // first flush with /big's first bytes and ends with the TLS record that carries it; /big ends
  // when its last segment goes, round trips later, which its own stream's mark alone decides (taken
  // when /'s response was written, it would end with /).
  constexpr duration one_way = milliseconds(40);
  twin t(sim::link_config{.latency = one_way});
  REQUIRE(t.started == 0);
  hello_tls::h2_seen seen;
  REQUIRE(
      t.sim.run(hello_tls::h2_frames(
                    t.sim.hosts[3]->net, *t.tls_side, io::ipv4_endpoint{addr(2), 443},
                    {hello_tls::h2_get("vtr.local", "/"), hello_tls::h2_get("vtr.local", "/big")},
                    {}, 2, &seen),
                seconds(120)));
  REQUIRE(seen.h2);
  (void)t.sim.run_until([] { return false; }, milliseconds(400));
  const std::vector<hello_twin::logged_op> ops = hello_twin::logged_ops(t.env.log);
  const stream_ops big = ops_of(ops, "I http > 10.0.0.4 GET /big HTTP/2");
  const stream_ops small = ops_of(ops, "I http > 10.0.0.4 GET / HTTP/2");
  REQUIRE(big.ended);
  REQUIRE(small.ended);
  // / ends when the TLS record holding its last byte has gone: the flush sealed it with
  // /big's first frames into one record, whose last segment leaves a round trip after the
  // first (taken when its server told, the TCP mark would end it a round trip early, before
  // the client could open the record); /big's last segment goes round trips after.
  CHECK(small.done.elapsed > one_way * 2);
  CHECK(small.done.elapsed <= one_way * 4);
  CHECK(small.done_at < big.done_at);
  CHECK(big.done.line.starts_with("I http 10.0.0.4 GET /big HTTP/2 200 "));
  CHECK(big.done.elapsed >= small.done.elapsed + one_way * 2);
  CHECK(big.done.elapsed < one_way * 9);
  // Both ended before their connection closed, not by its close.
  const stream_ops conn = ops_of(ops, "I net > HTTPS client 10.0.0.4");
  REQUIRE(conn.ended);
  CHECK(small.done_at < conn.done_at);
  CHECK(big.done_at < conn.done_at);
}

namespace {
// A wait or a wait's end told, not a response's acknowledgment.
bool tells_wait(const hello_twin::logged_op& op) {
  return op.what == log::kind::progress && op.aside && op.line.starts_with("I http = ");
}
} // namespace

TEST_CASE("hello-web events h2 twin: an HTTP/2 response its client's window holds back tells "
          "once, on its request, what it waits for and when it is reset") {
  // The client's stream window is 1,000 bytes and it returns none: /big's response sends that
  // much and waits for the stream's window until the server resets it, HTTP/1.1's write_timeout
  // later. / fits and tells no wait.
  twin t;
  REQUIRE(t.started == 0);
  hello_tls::h2_seen seen;
  REQUIRE(
      t.sim.run(hello_tls::h2_frames(
                    t.sim.hosts[3]->net, *t.tls_side, io::ipv4_endpoint{addr(2), 443},
                    {hello_tls::h2_get("vtr.local", "/big"), hello_tls::h2_get("vtr.local", "/")},
                    {}, 2, &seen, 1000),
                seconds(120)));
  REQUIRE(seen.h2);
  REQUIRE(seen.first(http2::frame_type::rst_stream, 1) < seen.frames.size());
  (void)t.sim.run_until([] { return false; }, milliseconds(400));
  const std::vector<hello_twin::logged_op> ops = hello_twin::logged_ops(t.env.log);
  const stream_ops big = ops_of(ops, "I http > 10.0.0.4 GET /big HTTP/2");
  const stream_ops small = ops_of(ops, "I http > 10.0.0.4 GET / HTTP/2");
  REQUIRE(big.start.id != 0);
  REQUIRE(small.start.id != 0);
  std::vector<std::string> big_waits, small_waits;
  for (const hello_twin::logged_op& op : ops) {
    if (!tells_wait(op))
      continue;
    if (op.id == big.start.id)
      big_waits.push_back(op.line);
    if (op.id == small.start.id)
      small_waits.push_back(op.line);
  }
  CHECK_EQ(big_waits.size(), 1u);
  REQUIRE(!big_waits.empty());
  CHECK_EQ(big_waits[0], "I http = stream's window, 30.0 s left"); // the host's write_timeout
  CHECK(small_waits.empty());
}

TEST_CASE("hello-web events h2 twin: an HTTP/2 response whose window the client reopens tells "
          "its wait's end once, when its DATA goes again, before its own end") {
  // As above, but the client returns 64 KiB to /big's stream once it has spent its 1,000
  // bytes: the response's wait ends at the DATA after that update, a round trip on, and the
  // response ends unreset. A link of 40 ms each way.
  constexpr duration one_way = milliseconds(40);
  twin t(sim::link_config{.latency = one_way});
  REQUIRE(t.started == 0);
  hello_tls::h2_seen seen;
  REQUIRE(t.sim.run(
      hello_tls::h2_frames(t.sim.hosts[3]->net, *t.tls_side, io::ipv4_endpoint{addr(2), 443},
                           {hello_tls::h2_get("vtr.local", "/big")}, {}, 1, &seen, 1000, 65536),
      seconds(120)));
  REQUIRE(seen.h2);
  CHECK(seen.first(http2::frame_type::rst_stream, 1) == seen.frames.size()); // never reset
  (void)t.sim.run_until([] { return false; }, milliseconds(400));
  const std::vector<hello_twin::logged_op> ops = hello_twin::logged_ops(t.env.log);
  const stream_ops big = ops_of(ops, "I http > 10.0.0.4 GET /big HTTP/2");
  REQUIRE(big.start.id != 0);
  REQUIRE(big.ended);
  std::vector<hello_twin::logged_op> waits;
  for (const hello_twin::logged_op& op : ops)
    if (op.id == big.start.id && tells_wait(op))
      waits.push_back(op);
  REQUIRE(waits.size() == 2u);
  CHECK_EQ(waits[0].line, "I http = stream's window, 30.0 s left");
  CHECK_EQ(waits[1].line, "I http = resumed");
  CHECK(waits[1].elapsed >= waits[0].elapsed + one_way * 2); // the update's round trip
  CHECK(waits[1].elapsed <= big.done.elapsed);
  CHECK(big.done.line.starts_with("I http 10.0.0.4 GET /big HTTP/2 200 "));
}
