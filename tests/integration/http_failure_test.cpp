// The HTTP server's handler boundary (decision 0096 item 19) over two real transports: the
// native stack on two simulated hosts, and io_uring kernel sockets on loopback. The
// server over simulated byte streams has its own cases in libraries/net/http/tests.
//
// A handler that throws before its response head went out is answered 500 with an empty
// body, and the connection goes on to the next request; one that throws after its head
// went out, in an answer that only the close ends (HTTP/1.0), aborts the connection, which the
// client sees as a reset (TCP RST), never as an end of stream that would make the truncated body
// look whole.
#include <vtr/net/testing/sim_network.hpp>

#include <cstdio>
#include <exception>
#include <optional>
#include <string>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/http/server.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uring/legacy.hpp>

using namespace vtr;

namespace {

// /early throws before writing, /late after its head and part of its body went out,
// /odd throws a type not derived from std::exception; anything else answers "ok".
struct failing_handler {
  int failures = 0, without_std = 0;
  std::string last_target;
  task<void> stream(const http::request_head& head, auto& body, auto& out) {
    (void)body;
    if (head.target == "/early")
      vtr::raise<vtr::io_failure>(vtr::errc::io_failure);
    if (head.target == "/odd")
      throw 7; // a bare throw: a test's
    if (head.target == "/late") {
      (void)co_await out.write("partial ");
      (void)co_await out.flush();
      vtr::raise<vtr::protocol_failure>(vtr::errc::protocol_violation);
    }
    (void)co_await out.write("ok");
  }
  void on_failure(const http::request_head& head, const std::exception* e) noexcept {
    ++failures;
    if (e == nullptr)
      ++without_std;
    last_target.assign(head.target);
  }
};

// What the client saw: every byte, then end of stream or the error that ended it.
struct transcript {
  std::string bytes;
  bool eof = false;
  std::optional<io::error> error;
};

// Sends `request`, half-closes when asked, and reads until end of stream, an error or
// `stop`.
template <class Stream>
task<void> converse(Stream& s, buffer_pool& pool, std::string request, bool half_close,
                    transcript* out, io::cancel_token stop = {}) {
  lease sent = pool.try_acquire();
  std::memcpy(sent.append(static_cast<std::uint32_t>(request.size())).data(), request.data(),
              request.size());
  (void)co_await io::write_all(s, std::move(sent));
  if (half_close)
    (void)s.shutdown_write();
  for (;;) {
    auto c = co_await s.read(pool.try_acquire(), stop);
    if (!c.status) {
      out->error = c.status.error();
      co_return;
    }
    if (*c.status == 0) {
      out->eof = true;
      co_return;
    }
    out->bytes.append(reinterpret_cast<const char*>(c.buffer.bytes().data()), c.buffer.size());
  }
}

constexpr std::string_view early_then_ok = "GET /early HTTP/1.1\r\nHost: a\r\n\r\n"
                                           "GET /odd HTTP/1.1\r\nHost: a\r\n\r\n"
                                           "GET /fine HTTP/1.1\r\nHost: a\r\n\r\n";
constexpr std::string_view late = "GET /late HTTP/1.0\r\nHost: a\r\n\r\n";

std::size_t count(const std::string& s, std::string_view what) {
  std::size_t n = 0;
  for (auto p = s.find(what); p != std::string::npos; p = s.find(what, p + 1))
    ++n;
  return n;
}

// --- the native stack on the simulator -----------------------------------------------------

using network = net::testing::sim_network;
constexpr std::uint16_t http_port = 80;

struct native_outcome {
  bool finished = false;
  transcript seen;
  failing_handler handler;
  http::server_stats stats;
};

task<void> native_client(net::stack& st, buffer_pool& pool, std::string_view request,
                         bool half_close, transcript* out) {
  auto s = co_await net::legacy::tcp_connect(st, {net::testing::addr(1), http_port});
  if (!s)
    co_return;
  co_await converse(*s, pool, std::string(request), half_close, out);
  s->close();
}

void run_native(std::string_view request, bool half_close, native_outcome& o) {
  fixed_buffer_pool<16384, 8> conn_pool, client_pool;
  fixed_buffer_pool<4096, 8> resp_pool;
  http::server_config cfg;
  io::cancel_source stop;
  network n(11);
  auto& server = n.add_host(1);
  auto& client_host = n.add_host(2);
  auto listener = net::legacy::tcp_listen(server.net, http_port);
  REQUIRE(listener.has_value());
  n.ex.spawn(http::serve(*listener, n.ex, n.ex, conn_pool, resp_pool, o.handler, cfg, o.stats, 4,
                         stop.token()));
  o.finished = n.run(native_client(client_host.net, client_pool, request, half_close, &o.seen),
                     time::seconds(120));
  stop.request_cancel();
  (void)n.run_until([&] { return n.ex.stats().live_tasks == 0; }, time::seconds(60));
}

// --- io_uring on loopback -------------------------------------------------------------------

struct uring_outcome {
  bool connected = false;
  transcript seen;
  failing_handler handler;
  http::server_stats stats;
};

task<void> uring_main(uring::ring& r, exec::executor& ex, uring::legacy::tcp_listener& listener,
                      buffer_pool& client_pool, std::string_view request, bool half_close,
                      uring_outcome* o) {
  auto s = co_await uring::legacy::connect(r, listener.local_endpoint());
  if (!s)
    co_return;
  o->connected = true;
  io::cancel_source src; // a bound: a server that never answers fails the case, not the run
  exec::executor::deadline dl(ex, src, ex.now() + time::seconds(10));
  co_await converse(*s, client_pool, std::string(request), half_close, &o->seen, src.token());
  s->close();
}

void run_uring(std::string_view request, bool half_close, uring_outcome& o) {
  fixed_buffer_pool<16384, 8> conn_pool, client_pool;
  fixed_buffer_pool<4096, 8> resp_pool;
  uring::ring ring;
  REQUIRE(ring.init().has_value());
  uring::monotonic_clock clock;
  exec::executor ex{time::clock_ref(clock)};
  auto listener = uring::legacy::listen(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
  REQUIRE(listener.has_value());
  http::server_config cfg;
  io::cancel_source stop;
  ex.spawn(http::serve(*listener, ex, ex, conn_pool, resp_pool, o.handler, cfg, o.stats, 4,
                       stop.token()));
  exec::run(ex, uring_main(ring, ex, *listener, client_pool, request, half_close, &o), ring);
  stop.request_cancel();
  exec::drain(ex, ring);
}

} // namespace

TEST_CASE("http failure, native stack: a throw before the head is a 500 and the connection "
          "serves the next request") {
  native_outcome o;
  run_native(early_then_ok, true, o);
  CHECK(o.finished);
  CHECK_EQ(count(o.seen.bytes, "HTTP/1.1 500 Internal Server Error\r\n"), 2u);
  CHECK_EQ(count(o.seen.bytes, "Content-Length: 0\r\n"), 2u); // nothing of what() leaks
  CHECK(o.seen.bytes.find("HTTP/1.1 200 OK\r\n") != std::string::npos);
  CHECK(o.seen.bytes.ends_with("ok"));
  CHECK(o.seen.eof);
  CHECK_EQ(o.stats.handler_failures, 2u);
  CHECK_EQ(o.stats.requests, 3u);
  CHECK_EQ(o.handler.failures, 2);
  CHECK_EQ(o.handler.without_std, 1);
}

TEST_CASE("http failure, native stack: a throw after the head resets a connection whose end is "
          "the answer's") {
  native_outcome o;
  run_native(late, false, o);
  CHECK(o.finished);
  CHECK(o.seen.bytes.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK(o.seen.bytes.find("partial ") != std::string::npos);
  CHECK(o.seen.bytes.find("\r\n0\r\n\r\n") == std::string::npos); // no last chunk
  CHECK(!o.seen.eof);
  REQUIRE(o.seen.error.has_value());
  CHECK(*o.seen.error == io::error::connection_reset);
  CHECK_EQ(o.stats.handler_failures, 1u);
  CHECK(o.handler.last_target == "/late");
}

TEST_CASE("http failure, io_uring: a throw before the head is a 500 and the connection serves "
          "the next request") {
  uring_outcome o;
  run_uring(early_then_ok, true, o);
  CHECK(o.connected);
  CHECK_EQ(count(o.seen.bytes, "HTTP/1.1 500 Internal Server Error\r\n"), 2u);
  CHECK_EQ(count(o.seen.bytes, "Content-Length: 0\r\n"), 2u);
  CHECK(o.seen.bytes.ends_with("ok"));
  CHECK(o.seen.eof);
  CHECK_EQ(o.stats.handler_failures, 2u);
  CHECK_EQ(o.handler.without_std, 1);
}

TEST_CASE("http failure, io_uring: a throw after the head resets a connection whose end is the "
          "answer's") {
  uring_outcome o;
  run_uring(late, false, o);
  CHECK(o.connected);
  CHECK(o.seen.bytes.find("partial ") != std::string::npos);
  CHECK(o.seen.bytes.find("\r\n0\r\n\r\n") == std::string::npos);
  CHECK(!o.seen.eof);
  REQUIRE(o.seen.error.has_value());
  CHECK(*o.seen.error == io::error::connection_reset);
  CHECK_EQ(o.stats.handler_failures, 1u);
}
