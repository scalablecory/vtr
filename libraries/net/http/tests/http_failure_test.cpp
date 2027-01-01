// The handler boundary (server.hpp's header comment; decision 0096 item 19): a handler
// that throws before its response head went out is answered 500 with an empty body and
// none of what it set, the connection kept by the usual rules; one that throws after it
// ends the connection, never with a complete-looking body: its framing shows the cut, or, where
// the close ends the body, a reset does (a close on a stream without abort()).
// Both are counted and reach the handler's on_failure; a handler of any kind with a
// failure_response answers a failure before its head itself. A request the parser refuses
// stays a value. Over simulated streams; the native stack and io_uring run it in
// tests/integration/http_failure_test.cpp, an image in tests/freestanding/. Last, a
// coroutine frame refused (out of memory, decision 0124): serve() answers or closes that
// connection, counted, and serves the next.
#include "http_fixture.hpp"
#include <coroutine>
#include <exception>
#include <string>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/testing/testing.hpp>

namespace {

// What a handler's on_failure saw.
struct failure_log {
  int failures = 0;
  int without_std = 0; // calls with nullptr: a thrown type not derived from std::exception
  std::string last_target, last_what;
  void record(const http::request_head& head, const std::exception* what) noexcept {
    ++failures;
    last_target.assign(head.target);
    if (what)
      last_what = what->what();
    else
      ++without_std;
  }
};

// Buffered: /boom sets a status, a field and a body, then throws a vtr kind; /odd throws
// an int; anything else answers "fine".
struct buffered_thrower {
  failure_log log;
  void operator()(const http::request& rq, http::response& rs) {
    if (rq.path() == "/boom") {
      rs.status = 201;
      rs.content_type = "x/secret";
      (void)rs.add_field("X-Leak", "1");
      (void)rs.write("never sent");
      vtr::raise<vtr::state_conflict>(vtr::errc::exists);
    }
    if (rq.path() == "/odd")
      throw 7;
    (void)rs.write("fine");
  }
  void on_failure(const http::request_head& head, const std::exception* what) noexcept {
    log.record(head, what);
  }
};

// buffered_thrower that answers its own failures: what failure_response writes goes out,
// none of what the handler left before it threw.
struct answering_thrower : buffered_thrower {
  int answered = 0;
  bool emptied = false; // whether failure_response was given an emptied 500
  void failure_response(const http::request_head& head, const std::exception* what,
                        http::response& rs) noexcept {
    ++answered;
    emptied = rs.status == 500 && rs.body_size() == 0 && rs.content_type != "x/secret";
    rs.content_type = "text/plain";
    (void)rs.add_field("X-Failed", head.target);
    (void)rs.write(what != nullptr ? "failed: std\n" : "failed: other\n");
  }
};

// Buffered, with no on_failure: the boundary still answers and counts.
struct quiet_thrower {
  void operator()(const http::request& rq, http::response& rs) {
    if (rq.path() == "/boom")
      vtr::raise<vtr::io_failure>(vtr::errc::io_failure);
    (void)rs.write("fine");
  }
};

// Streaming: /early buffers a body and a field, unflushed, then throws; /odd throws an int
// before writing; /read reads its body to the end or its failure, then throws; /late flushes
// "partial " (the head goes out) and then throws; anything else answers "ok".
struct streaming_thrower {
  failure_log log;
  template <class Body, class Out>
  task<void> stream(const http::request_head& head, Body& body, Out& out) {
    if (head.target == "/early") {
      out.status = 201;
      (void)out.add_field("X-Leak", "1");
      (void)co_await out.write("secret");
      vtr::raise<vtr::io_failure>(vtr::errc::io_failure);
    }
    if (head.target == "/odd")
      throw 7;
    if (head.target == "/read") { // reads the body until it fails, then throws
      while (auto piece = co_await body.read())
        if (piece->empty())
          break;
      vtr::raise<vtr::malformed_data>(vtr::errc::malformed);
    }
    if (head.target == "/late") {
      (void)co_await out.write("partial ");
      (void)co_await out.flush();
      vtr::raise<vtr::protocol_failure>(vtr::errc::protocol_violation);
    }
    if (head.target == "/gives-up") {
      (void)co_await out.write("partial ");
      (void)co_await out.flush();
      out.abort();
      co_return;
    }
    (void)co_await out.write("ok");
  }
  void on_failure(const http::request_head& head, const std::exception* what) noexcept {
    log.record(head, what);
  }
};

// streaming_thrower that answers its own failures, as answering_thrower: before the head
// what failure_response writes goes out with a Content-Length, none of what the handler
// buffered; after it the connection closes as before, failure_response not called.
struct answering_streamer : streaming_thrower {
  int answered = 0;
  bool emptied = false; // whether failure_response was given an emptied 500
  void failure_response(const http::request_head& head, const std::exception* what,
                        http::response& rs) noexcept {
    ++answered;
    emptied = rs.status == 500 && rs.body_size() == 0;
    rs.content_type = "text/plain";
    (void)rs.add_field("X-Failed", head.target);
    (void)rs.write(what != nullptr ? "failed: std\n" : "failed: other\n");
  }
};

// A mixed handler whose failure_response forwards a body (response::forward), which a
// streamed request's answer cannot carry: POST /keep is awaited and keeps its body
// (request::detach), other paths answer "fine"; /s/odd streams and throws, and
// failure_response adds a field and forwards the kept body.
struct forwarding_streamer {
  http::retention_budget budget{1 << 20};
  http::retained kept;
  int answered = 0;
  bool streams(const http::request_head& head) const noexcept {
    return head.target.starts_with("/s/");
  }
  std::suspend_never operator()(const http::request& rq, http::response& rs) {
    if (rq.path() != "/keep") {
      (void)rs.write("fine");
      return {};
    }
    kept = rq.detach(budget);
    (void)rs.write(kept ? "kept" : "refused");
    return {};
  }
  template <class Body, class Out>
  task<void> stream(const http::request_head&, Body&, Out&) {
    throw 7;
    co_return;
  }
  void failure_response(const http::request_head&, const std::exception*,
                        http::response& rs) noexcept {
    ++answered;
    (void)rs.add_field("X-Failed", "1");
    rs.forward(std::move(kept));
  }
};

// A simulated stream without abort(): the server closes it instead.
struct closing_stream {
  sim::legacy::stream inner;
  auto read(lease buffer, io::cancel_token stop = {}) {
    return inner.read(std::move(buffer), stop);
  }
  auto write(lease buffer, io::cancel_token stop = {}, io::write_mode mode = io::write) {
    return inner.write(std::move(buffer), stop, mode);
  }
  io::result<void> shutdown_write() { return inner.shutdown_write(); }
  void close() { inner.close(); }
};
static_assert(io::byte_stream<closing_stream> && !io::abortable_stream<closing_stream>);
static_assert(io::abortable_stream<sim::legacy::stream>);

// What the client read, and how its stream ended.
struct transcript {
  std::string bytes;
  bool eof = false;
  io::error error{};
};

// Serves one connection over `Wrap` (sim::legacy::stream or closing_stream), sends `text`,
// half-closes, and reads until end of stream or an error.
template <class Wrap = sim::legacy::stream, class F>
task<void> converse(F& f, std::string text, transcript* out) {
  auto [client, server] = sim::legacy::make_stream_pair(f.b);
  if constexpr (std::same_as<Wrap, sim::legacy::stream>)
    f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.h, f.cfg,
                                      f.stats, f.stop.token()));
  else
    f.ex.spawn(http::serve_connection(Wrap{std::move(server)}, f.ex, f.conn_pool, f.resp_pool, f.h,
                                      f.cfg, f.stats, f.stop.token()));
  co_await send_text(client, f.client_pool.try_acquire(), text);
  (void)client.shutdown_write();
  io::cancel_source bound;
  exec::executor::deadline dl(f.ex, bound, f.ex.now() + seconds(120));
  for (;;) {
    auto c = co_await client.read(f.client_pool.try_acquire(), bound.token());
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

constexpr std::string_view status_500 = "HTTP/1.1 500 Internal Server Error\r\n";
constexpr std::string_view get_fine = "GET /fine HTTP/1.1\r\nHost: a\r\n\r\n";

std::string get(std::string_view target) {
  return "GET " + std::string(target) + " HTTP/1.1\r\nHost: a\r\n\r\n";
}
} // namespace

TEST_CASE("http boundary: a buffered handler's throw is a 500 with an empty body and none of "
          "its fields, and the connection serves the next request") {
  fixture_t<buffered_thrower> f;
  transcript seen;
  REQUIRE(f.run(converse(f, get("/boom") + std::string(get_fine), &seen)));
  CHECK_EQ(count(seen.bytes, status_500), 1u);
  CHECK_EQ(count(seen.bytes, "Content-Length: 0\r\n"), 1u);
  CHECK_EQ(count(seen.bytes, "never sent"), 0u);
  CHECK_EQ(count(seen.bytes, "X-Leak"), 0u);
  CHECK_EQ(count(seen.bytes, "x/secret"), 0u);
  CHECK_EQ(count(seen.bytes, "state_conflict"), 0u); // what() never reaches the client
  CHECK_EQ(count(seen.bytes, "HTTP/1.1 200 OK\r\n"), 1u);
  CHECK(seen.bytes.ends_with("fine"));
  CHECK(seen.eof);
  CHECK_EQ(f.stats.handler_failures, 1u);
  CHECK_EQ(f.stats.requests, 2u);
  CHECK_EQ(f.h.log.failures, 1);
  CHECK_EQ(f.h.log.without_std, 0);
  CHECK(f.h.log.last_target == "/boom");
  CHECK(f.h.log.last_what == vtr::to_string(vtr::errc::exists));
}

TEST_CASE("http boundary: a handler's failure_response answers its throw, given an emptied "
          "500, after on_failure, and the connection serves the next request") {
  fixture_t<answering_thrower> f;
  transcript seen;
  REQUIRE(f.run(converse(f, get("/boom") + get("/odd") + std::string(get_fine), &seen)));
  CHECK_EQ(count(seen.bytes, status_500), 2u);
  CHECK_EQ(count(seen.bytes, "X-Failed: /boom\r\n"), 1u);
  CHECK_EQ(count(seen.bytes, "X-Failed: /odd\r\n"), 1u);
  CHECK_EQ(count(seen.bytes, "failed: std\n"), 1u);
  CHECK_EQ(count(seen.bytes, "failed: other\n"), 1u);
  CHECK_EQ(count(seen.bytes, "never sent"), 0u);
  CHECK_EQ(count(seen.bytes, "X-Leak"), 0u);
  CHECK(seen.bytes.ends_with("fine"));
  CHECK(f.h.emptied);
  CHECK_EQ(f.h.answered, 2);
  CHECK_EQ(f.h.log.failures, 2);
  CHECK_EQ(f.stats.handler_failures, 2u);
}

TEST_CASE("http boundary: a buffered handler throwing a type not derived from std::exception "
          "is a 500, with on_failure given nullptr") {
  fixture_t<buffered_thrower> f;
  transcript seen;
  REQUIRE(f.run(converse(f, get("/odd") + std::string(get_fine), &seen)));
  CHECK_EQ(count(seen.bytes, status_500), 1u);
  CHECK(seen.bytes.ends_with("fine"));
  CHECK_EQ(f.stats.handler_failures, 1u);
  CHECK_EQ(f.h.log.failures, 1);
  CHECK_EQ(f.h.log.without_std, 1);
}

TEST_CASE("http boundary: a handler with no on_failure is answered and counted the same") {
  fixture_t<quiet_thrower> f;
  transcript seen;
  REQUIRE(f.run(converse(f, get("/boom") + std::string(get_fine), &seen)));
  CHECK_EQ(count(seen.bytes, status_500), 1u);
  CHECK(seen.bytes.ends_with("fine"));
  CHECK_EQ(f.stats.handler_failures, 1u);
}

TEST_CASE("http boundary: a streaming handler's throw before its head is a 500 with none of "
          "what it buffered, its unread body drained and the connection kept") {
  fixture_t<streaming_thrower> f;
  transcript seen;
  REQUIRE(f.run(converse(f,
                         "POST /early HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\n\r\nhello" +
                             get("/odd") + std::string(get_fine),
                         &seen)));
  CHECK_EQ(count(seen.bytes, status_500), 2u);
  CHECK_EQ(count(seen.bytes, "Content-Length: 0\r\n"), 2u);
  CHECK_EQ(count(seen.bytes, "secret"), 0u);
  CHECK_EQ(count(seen.bytes, "X-Leak"), 0u);
  CHECK_EQ(count(seen.bytes, "201"), 0u);
  CHECK_EQ(count(seen.bytes, "HTTP/1.1 200 OK\r\n"), 1u);
  CHECK(seen.bytes.ends_with("ok"));
  CHECK(seen.eof);
  CHECK_EQ(f.stats.handler_failures, 2u);
  CHECK_EQ(f.stats.requests, 3u);
  CHECK_EQ(f.h.log.failures, 2);
  CHECK_EQ(f.h.log.without_std, 1);
}

TEST_CASE("http boundary: a streaming handler's throw before its head, with the client still "
          "waiting for 100 Continue, is a 500 that closes the connection") {
  fixture_t<streaming_thrower> f;
  transcript seen;
  REQUIRE(f.run(converse(f,
                         "POST /early HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\n"
                         "Expect: 100-continue\r\n\r\n",
                         &seen)));
  CHECK_EQ(count(seen.bytes, status_500), 1u);
  CHECK_EQ(count(seen.bytes, "Connection: close\r\n"), 1u);
  CHECK(seen.eof);
  CHECK_EQ(f.stats.handler_failures, 1u);
}

TEST_CASE("http boundary: a streaming handler that throws after its body failed is answered "
          "500, not the body's status, and the connection closes") {
  fixture_t<streaming_thrower> f;
  transcript seen;
  REQUIRE(f.run(converse(f,
                         "POST /read HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n"
                         "zz\r\n",
                         &seen)));
  CHECK_EQ(count(seen.bytes, status_500), 1u);
  CHECK_EQ(count(seen.bytes, "HTTP/1.1 400 "), 0u);
  CHECK_EQ(count(seen.bytes, "Connection: close\r\n"), 1u);
  CHECK_EQ(f.stats.handler_failures, 1u);
}

TEST_CASE("http boundary: a streaming handler's throw after its head closes the connection: "
          "no last chunk, and nothing behind it") {
  fixture_t<streaming_thrower> f;
  transcript seen;
  REQUIRE(f.run(converse(f, get("/late") + std::string(get_fine), &seen)));
  CHECK_EQ(count(seen.bytes, "HTTP/1.1 200 OK\r\n"), 1u);
  CHECK_EQ(count(seen.bytes, "partial "), 1u);
  CHECK_EQ(count(seen.bytes, "\r\n0\r\n\r\n"), 0u);
  CHECK_EQ(count(seen.bytes, status_500), 0u);
  CHECK(seen.eof);
  CHECK_EQ(f.stats.handler_failures, 1u);
  CHECK_EQ(f.stats.requests, 1u); // the pipelined request behind it is never served
  CHECK(f.h.log.last_target == "/late");
}

TEST_CASE("http boundary: a streaming handler's failure_response answers its throw before its "
          "head, with a Content-Length and none of what it buffered, and the connection is kept") {
  fixture_t<answering_streamer> f;
  transcript seen;
  REQUIRE(f.run(converse(f,
                         "POST /early HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\n\r\nhello" +
                             get("/odd") + std::string(get_fine),
                         &seen)));
  CHECK_EQ(count(seen.bytes, status_500), 2u);
  CHECK_EQ(count(seen.bytes, "X-Failed: /early\r\n"), 1u);
  CHECK_EQ(count(seen.bytes, "X-Failed: /odd\r\n"), 1u);
  CHECK_EQ(count(seen.bytes, "Content-Length: 12\r\n"), 1u); // "failed: std\n"
  CHECK_EQ(count(seen.bytes, "Content-Length: 14\r\n"), 1u); // "failed: other\n"
  CHECK_EQ(count(seen.bytes, "\r\n\r\nfailed: std\n"), 1u);
  CHECK_EQ(count(seen.bytes, "\r\n\r\nfailed: other\n"), 1u);
  CHECK_EQ(count(seen.bytes, "Transfer-Encoding"), 0u);
  CHECK_EQ(count(seen.bytes, "secret"), 0u);
  CHECK_EQ(count(seen.bytes, "X-Leak"), 0u);
  CHECK_EQ(count(seen.bytes, "201"), 0u);
  CHECK(seen.bytes.ends_with("ok"));
  CHECK(seen.eof);
  CHECK(f.h.emptied);
  CHECK_EQ(f.h.answered, 2);
  CHECK_EQ(f.h.log.failures, 2);
  CHECK_EQ(f.stats.handler_failures, 2u);
  CHECK_EQ(f.stats.requests, 3u);
}

TEST_CASE("http boundary: a HEAD whose streaming handler throws gets failure_response's head, "
          "its Content-Length that of the body, and no body") {
  fixture_t<answering_streamer> f;
  transcript seen;
  REQUIRE(
      f.run(converse(f, "HEAD /odd HTTP/1.1\r\nHost: a\r\n\r\n" + std::string(get_fine), &seen)));
  CHECK_EQ(count(seen.bytes, status_500), 1u);
  CHECK_EQ(count(seen.bytes, "X-Failed: /odd\r\n"), 1u);
  CHECK_EQ(count(seen.bytes, "Content-Length: 14\r\n"), 1u);
  CHECK_EQ(count(seen.bytes, "failed: other"), 0u);
  CHECK_EQ(count(seen.bytes, "HTTP/1.1 200 OK\r\n"), 1u);
  CHECK(seen.bytes.ends_with("ok"));
  CHECK_EQ(f.h.answered, 1);
}

TEST_CASE("http boundary: a streaming handler that throws after its body failed is answered by "
          "its failure_response, not the body's status, and the connection closes") {
  fixture_t<answering_streamer> f;
  transcript seen;
  REQUIRE(f.run(converse(f,
                         "POST /read HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n"
                         "zz\r\n",
                         &seen)));
  CHECK_EQ(count(seen.bytes, status_500), 1u);
  CHECK_EQ(count(seen.bytes, "HTTP/1.1 400 "), 0u);
  CHECK_EQ(count(seen.bytes, "X-Failed: /read\r\n"), 1u);
  CHECK_EQ(count(seen.bytes, "Connection: close\r\n"), 1u);
  CHECK(seen.bytes.ends_with("\r\n\r\nfailed: std\n"));
  CHECK_EQ(f.h.answered, 1);
}

TEST_CASE("http boundary: a streaming handler's failure_response is not called for a throw "
          "after its head: the connection closes") {
  fixture_t<answering_streamer> f;
  transcript seen;
  REQUIRE(f.run(converse(f, get("/late") + std::string(get_fine), &seen)));
  CHECK_EQ(count(seen.bytes, "partial "), 1u);
  CHECK_EQ(count(seen.bytes, "failed: "), 0u);
  CHECK_EQ(count(seen.bytes, status_500), 0u);
  CHECK_EQ(count(seen.bytes, "\r\n0\r\n\r\n"), 0u);
  CHECK(seen.eof);
  CHECK_EQ(f.h.answered, 0);
  CHECK_EQ(f.h.log.failures, 1);
}

TEST_CASE("http boundary: a streaming handler's failure answer takes the buffer its unsent "
          "response held when every other response buffer is in use") {
  fixture_t<answering_streamer> f;
  std::vector<lease> held;
  for (int i = 0; i < 7; ++i)
    held.push_back(f.resp_pool.try_acquire());
  REQUIRE(!held.back().empty());
  transcript seen;
  REQUIRE(f.run(
      converse(f, "POST /early HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\n\r\nhello", &seen)));
  CHECK_EQ(count(seen.bytes, "X-Failed: /early\r\n"), 1u);
  CHECK_EQ(count(seen.bytes, "failed: std\n"), 1u);
  CHECK_EQ(f.h.answered, 1);
}

TEST_CASE("http boundary: with no response buffer, a streaming handler's throw before its head "
          "is not handed to failure_response, and the connection closes unanswered") {
  fixture_t<answering_streamer> f;
  std::vector<lease> held;
  for (lease l = f.resp_pool.try_acquire(); !l.empty(); l = f.resp_pool.try_acquire()) {
    REQUIRE(held.size() < 8u);
    held.push_back(std::move(l));
  }
  transcript seen;
  REQUIRE(f.run(converse(f, get("/odd") + std::string(get_fine), &seen)));
  CHECK_EQ(seen.bytes, "");
  CHECK(seen.eof);
  CHECK_EQ(f.h.answered, 0);
  CHECK_EQ(f.stats.handler_failures, 1u);
  CHECK_EQ(f.stats.requests, 1u);
}

TEST_CASE("http boundary: a streamed failure answer that forwards a body is replaced by the bare "
          "500, the forwarded body given back") {
  fixture_t<forwarding_streamer> f;
  transcript seen;
  REQUIRE(f.run(converse(f,
                         "POST /keep HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\n\r\nhello" +
                             get("/s/odd") + std::string(get_fine),
                         &seen)));
  CHECK_EQ(count(seen.bytes, "HTTP/1.1 200 OK\r\n"), 2u);
  CHECK_EQ(count(seen.bytes, "kept"), 1u);
  CHECK_EQ(count(seen.bytes, status_500), 1u);
  CHECK_EQ(count(seen.bytes, "Content-Length: 0\r\n"), 1u);
  CHECK_EQ(count(seen.bytes, "X-Failed"), 0u);
  CHECK_EQ(count(seen.bytes, "hello"), 0u);
  CHECK_EQ(f.h.answered, 1);
  CHECK(!f.h.kept);
  CHECK_EQ(f.h.budget.used, 0u);
}

TEST_CASE("http boundary: a close-delimited HTTP/1.0 body cut by a throw or by abort() ends in a "
          "reset, so it never looks whole") {
  for (const char* target : {"/late", "/gives-up"}) {
    fixture_t<streaming_thrower> f;
    transcript seen;
    REQUIRE(f.run(converse(f, "GET " + std::string(target) + " HTTP/1.0\r\n\r\n", &seen)));
    CHECK_EQ(count(seen.bytes, "partial "), 1u);
    CHECK(!seen.eof);
    CHECK(seen.error == io::error::connection_reset);
  }
}

TEST_CASE("http boundary: a stream without abort() is closed after a throw past the head, with "
          "no last chunk") {
  fixture_t<streaming_thrower> f;
  transcript seen;
  REQUIRE(f.run(converse<closing_stream>(f, get("/late") + std::string(get_fine), &seen)));
  CHECK_EQ(count(seen.bytes, "partial "), 1u);
  CHECK_EQ(count(seen.bytes, "\r\n0\r\n\r\n"), 0u);
  CHECK(seen.eof);
  CHECK_EQ(f.stats.handler_failures, 1u);
  CHECK_EQ(f.stats.requests, 1u);
}

TEST_CASE("http boundary: a request the parser refuses is answered by value, not counted as a "
          "handler failure") {
  fixture_t<buffered_thrower> f;
  transcript seen;
  REQUIRE(f.run(converse(f, "GET /fine HTTP/1.1\r\nHost a\r\n\r\n", &seen)));
  CHECK_EQ(count(seen.bytes, "HTTP/1.1 400 "), 1u);
  CHECK_EQ(f.stats.handler_failures, 0u);
  CHECK_EQ(f.h.log.failures, 0);
}

// --- frames refused (decision 0124): the connection fails, not the server --------------

namespace {
// A queue_listener that, when `refuse_last` is set, has `frames` refuse the next frame as
// it hands out its last connection.
struct arming_listener : queue_listener {
  frame_set* frames = nullptr;
  bool refuse_last = false;
  auto accept(io::cancel_token stop = {}) {
    if (refuse_last && queued.size() == 1)
      frames->refusals = 1;
    return queue_listener::accept(stop);
  }
};
static_assert(io::stream_listener<arming_listener>);

// serve() over two queued connections, `limit` at once, with its frames from `frames` (the
// second's first frame refused when `refuse_second`), then a GET on each: what each client
// read until EOF.
task<void> two_connections(fixture& f, frame_set& frames, std::string* first, std::string* second,
                           unsigned limit = 4, bool refuse_second = false) {
  auto [c1, s1] = sim::legacy::make_stream_pair(f.b);
  auto [c2, s2] = sim::legacy::make_stream_pair(f.b);
  arming_listener listener;
  listener.frames = &frames;
  listener.refuse_last = refuse_second;
  listener.queued.push_back(std::move(s1));
  listener.queued.push_back(std::move(s2));
  co_await http::serve(listener, f.ex, f.ex, f.conn_pool, f.resp_pool, f.h, f.cfg, f.stats, limit,
                       f.stop.token(), frames);
  co_await send_text(c1, f.client_pool.try_acquire(), "GET /a HTTP/1.1\r\nHost: a\r\n\r\n");
  (void)c1.shutdown_write();
  co_await read_all(f, c1, first, seconds(5));
  co_await send_text(c2, f.client_pool.try_acquire(), "GET /b HTTP/1.1\r\nHost: a\r\n\r\n");
  (void)c2.shutdown_write();
  co_await read_all(f, c2, second, seconds(5));
}
} // namespace

TEST_CASE("http: a connection whose task's frame is refused gets the busy 503 and is closed, "
          "counted, and the next connection is served") {
  fixture f;
  frame_set frames;
  frames.refusals = 1; // the first connection's frame
  std::string first, second;
  REQUIRE(f.run(two_connections(f, frames, &first, &second), seconds(30)));
  CHECK_EQ(frames.refused, 1u);
  CHECK_EQ(f.stats.frame_refusals, 1u);
  CHECK_EQ(f.stats.rejected_connections, 0u);
  CHECK(first.starts_with("HTTP/1.1 503 Service Unavailable\r\n"));
  CHECK(first.find("\r\nRetry-After: 1\r\n") != std::string::npos);
  CHECK(second.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK_EQ(f.stats.active, 0u);
  CHECK_EQ(frames.in_use(), 0u);
}

TEST_CASE("http: a connection whose request frame is refused is closed and counted, and the "
          "next connection is served") {
  fixture f;
  frame_set frames;
  frames.refuse_after = 2; // both connections' frames; then the first one's request block
  frames.refusals = 1;
  std::string first, second;
  REQUIRE(f.run(two_connections(f, frames, &first, &second), seconds(30)));
  if constexpr (vtr::testing::elides_awaited_frames) {
    // The connection's frame holds every frame its requests take: none to refuse.
    CHECK_EQ(frames.allocations, 2u);
    CHECK_EQ(frames.refused, 0u);
    CHECK_EQ(f.stats.frame_refusals, 0u);
    CHECK(first.starts_with("HTTP/1.1 200 OK\r\n"));
  } else {
    CHECK_EQ(frames.refused, 1u);
    CHECK_EQ(f.stats.frame_refusals, 1u);
    CHECK(first.empty());
  }
  CHECK(second.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK_EQ(f.stats.active, 0u);
  CHECK_EQ(frames.in_use(), 0u);
}

TEST_CASE("http: a rejection whose lingering task's frame is refused still gets its 503, "
          "written by the accept loop") {
  fixture f;
  f.cfg.lingering_rejections = 2;
  frame_set frames;
  std::string first, second; // the second is over the limit; its rejection's frame refused
  REQUIRE(f.run(two_connections(f, frames, &first, &second, 1, true), seconds(30)));
  CHECK_EQ(frames.refused, 1u);
  CHECK_EQ(f.stats.frame_refusals, 1u);
  CHECK_EQ(f.stats.rejected_connections, 1u);
  CHECK_EQ(f.stats.rejecting, 0u);
  CHECK(first.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK(second.starts_with("HTTP/1.1 503 Service Unavailable\r\n"));
  CHECK_EQ(frames.in_use(), 0u);
}
