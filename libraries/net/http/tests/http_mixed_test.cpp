// The per-request handler kind (mixed_handler, decision 0117 item 1): a handler that is
// awaited and also streams is asked `streams(head)` per request, and the requests it claims
// take the streaming path; its streamed request's response_stream::stop() is requested
// when the peer closes or resets while the handler streams (item 6); an awaited response
// held for a streamed request (decision 0052) goes out although that request sends nothing.
// Over simulated streams with a virtual clock.
#include "http_fixture.hpp"
#include <coroutine>
#include <string>
#include <vector>
#include <vtr/testing/testing.hpp>

namespace {

// Resumes after a millisecond on the executor.
struct soon {
  exec::executor::sleep_awaiter sleep;
  bool await_ready() noexcept { return sleep.await_ready(); }
  void await_suspend(std::coroutine_handle<> h) noexcept { sleep.await_suspend(h); }
  void await_resume() noexcept { (void)sleep.await_resume(); }
};

// Paths under /s/ stream; the others are awaited and answer "awaited <path>". /s/now writes
// "streamed" and returns; /s/echo writes the body it read; /s/unread writes "unread", flushes
// and sleeps a minute without reading its body; /s/abort... abort() (/s/abort-status600
// after setting status 600); /s/status600 sets status 600 and returns, after writing "never
// sent" (buffered, not flushed) for /s/status600-buffered, or after writing and flushing
// "sent" for /s/status600-late; /s/wait writes "a", flushes, sleeps a minute unless its stop
// comes first, then writes "b".
struct mixed {
  exec::executor* ex = nullptr;
  int awaited_calls = 0, streamed_calls = 0;
  bool stopped = false;      // whether the last /s/wait sleep was stopped
  bool reading_body = false; // whether the handler is waiting for a body piece
  std::string seen;          // the body pieces the last streamed request read
  bool streams(const http::request_head& head) const noexcept {
    return head.target.starts_with("/s/");
  }
  soon operator()(const http::request& rq, http::response& rs) {
    ++awaited_calls;
    (void)rs.write("awaited ");
    (void)rs.write(rq.path());
    return soon{ex->sleep_for(milliseconds(1))};
  }
  template <class Body, class Out>
  task<void> stream(const http::request_head& head, Body& body, Out& out) {
    ++streamed_calls;
    if (head.target == "/s/unread") {
      (void)co_await out.write(std::string_view("unread"));
      (void)co_await out.flush();
      const auto slept = co_await ex->sleep_for(seconds(60), out.stop());
      stopped = !slept.has_value();
      co_return;
    }
    seen.clear();
    for (;;) { // a body is read to its end
      reading_body = true;
      auto piece = co_await body.read();
      reading_body = false;
      if (!piece || piece->empty())
        break;
      seen.append(reinterpret_cast<const char*>(piece->data()), piece->size());
    }
    if (head.target == "/s/now") {
      (void)co_await out.write(std::string_view("streamed"));
      co_return;
    }
    if (head.target == "/s/echo") {
      (void)co_await out.write(seen);
      co_return;
    }
    if (head.target.starts_with("/s/abort")) { // gives up before anything went out
      if (head.target == "/s/abort-buffered")
        (void)co_await out.write(std::string_view("dropped"));
      if (head.target == "/s/abort-status600")
        out.status = 600;
      out.abort();
      co_return;
    }
    if (head.target.starts_with("/s/status600")) { // returns without finish()
      if (head.target == "/s/status600-buffered")
        (void)co_await out.write(std::string_view("never sent"));
      if (head.target == "/s/status600-late") { // after its head went out
        (void)co_await out.write(std::string_view("sent"));
        (void)co_await out.flush();
      }
      out.status = 600;
      co_return;
    }
    (void)co_await out.write(std::string_view("a"));
    (void)co_await out.flush();
    const auto slept = co_await ex->sleep_for(seconds(60), out.stop());
    stopped = !slept.has_value();
    (void)co_await out.write(std::string_view("b"));
  }
};

struct mfixture : fixture_t<mixed> {
  mfixture() { h.ex = &ex; }
};

// Sends `head`, then `more` `after` later, then aborts the client `after` again.
template <class Pool>
task<void> send_then_drop(sim::legacy::stream& client, Pool& pool, exec::executor& ex,
                          std::string_view head, std::string_view more, duration after) {
  co_await send_text(client, pool.try_acquire(), head);
  (void)co_await ex.sleep_for(after);
  co_await send_text(client, pool.try_acquire(), more);
  (void)co_await ex.sleep_for(after);
  client.abort();
}

} // namespace

TEST_CASE("http: a mixed handler is asked per request which kind serves it") {
  CHECK(http::mixed_handler<mixed>);
  CHECK(!http::mixed_handler<echo_handler>);
  mfixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f,
                         "GET /a HTTP/1.1\r\nHost: a\r\n\r\nGET /s/now HTTP/1.1\r\nHost: a\r\n\r\n"
                         "GET /c HTTP/1.1\r\nHost: a\r\n\r\n",
                         &reply)));
  CHECK_EQ(f.h.awaited_calls, 2);
  CHECK_EQ(f.h.streamed_calls, 1);
  CHECK_EQ(f.stats.streamed, 1u);
  const auto a = reply.find("awaited /a"), s = reply.find("streamed"), c = reply.find("awaited /c");
  CHECK(a != std::string::npos && s != std::string::npos && c != std::string::npos);
  CHECK(a < s && s < c);
  CHECK_EQ(count(reply, "HTTP/1.1 200 OK\r\n"), 3u);
}

TEST_CASE("http: a held awaited response goes out before the close of a streamed request "
          "that aborts with nothing sent") {
  // /a's response is held for the pipelined /s/abort... (decision 0052), whose handler gives
  // up before its head went out: /a is still answered, then the connection closes with no
  // response to the aborted request.
  for (const char* target : {"/s/abort", "/s/abort-buffered", "/s/abort-status600"}) {
    mfixture f;
    std::string reply;
    REQUIRE(f.run(exchange(f,
                           "GET /a HTTP/1.1\r\nHost: a\r\n\r\nGET " + std::string(target) +
                               " HTTP/1.1\r\nHost: a\r\n\r\nGET /c HTTP/1.1\r\nHost: a\r\n\r\n",
                           &reply)));
    CHECK_EQ(f.stats.batched, 1u);
    CHECK_EQ(f.h.streamed_calls, 1);
    CHECK_EQ(f.h.awaited_calls, 1); // /c is not served
    CHECK_EQ(count(reply, "HTTP/1.1 "), 1u);
    CHECK(reply.starts_with("HTTP/1.1 200 OK\r\n"));
    CHECK(reply.ends_with("awaited /a"));
  }
}

TEST_CASE("http: a held awaited response goes out before the close of a streamed request "
          "that finds no response buffer") {
  // The held response has the last response buffer: the streamed request behind it gets
  // none, so its response fails before its head; the held one still goes, then the close.
  mfixture f;
  std::vector<lease> taken; // every response buffer but one
  for (lease l = f.resp_pool.try_acquire(); !l.empty(); l = f.resp_pool.try_acquire())
    taken.push_back(std::move(l));
  REQUIRE(taken.size() == 8u);
  taken.pop_back();
  std::string reply;
  REQUIRE(f.run(exchange(
      f, "GET /a HTTP/1.1\r\nHost: a\r\n\r\nGET /s/now HTTP/1.1\r\nHost: a\r\n\r\n", &reply)));
  CHECK_EQ(f.stats.batched, 1u);
  CHECK_EQ(f.h.streamed_calls, 1);
  CHECK_EQ(count(reply, "HTTP/1.1 "), 1u);
  CHECK(reply.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK(reply.ends_with("awaited /a"));
}

TEST_CASE("http: a streamed status outside 200 to 599 left unfinished is answered 500") {
  // The handler sets the status and returns without finish() or a flush, so nothing of the
  // response was sent: the server answers 500 for it, with a held response in front, and
  // closes. Without a held one the same.
  for (const char* target : {"/s/status600", "/s/status600-buffered"}) {
    for (const bool held : {false, true}) {
      mfixture f;
      std::string reply;
      const std::string first = held ? "GET /a HTTP/1.1\r\nHost: a\r\n\r\n" : "";
      REQUIRE(f.run(exchange(f,
                             first + "GET " + target +
                                 " HTTP/1.1\r\nHost: a\r\n\r\nGET /c HTTP/1.1\r\nHost: a\r\n\r\n",
                             &reply)));
      CHECK_EQ(f.stats.invalid_status, 1u);
      CHECK_EQ(f.stats.batched, held ? 1u : 0u);
      CHECK_EQ(f.h.awaited_calls, held ? 1 : 0); // /c is not served
      CHECK_EQ(count(reply, "HTTP/1.1 "), held ? 2u : 1u);
      if (held) {
        CHECK(reply.starts_with("HTTP/1.1 200 OK\r\n"));
        CHECK(reply.find("awaited /a") < reply.find("HTTP/1.1 500 "));
      } else {
        CHECK(reply.starts_with("HTTP/1.1 500 "));
      }
      CHECK(reply.find("never sent") == std::string::npos);
      CHECK(reply.ends_with("invalid response status\n"));
    }
  }
}

TEST_CASE("http: a streamed 500 for an unfinished status goes in the connection buffer "
          "when the response pool is empty") {
  // Every response buffer but the one the handler's unsent write holds is taken: the 500
  // goes in the closing connection's buffer.
  mfixture f;
  std::vector<lease> taken;
  for (lease l = f.resp_pool.try_acquire(); !l.empty(); l = f.resp_pool.try_acquire())
    taken.push_back(std::move(l));
  REQUIRE(taken.size() == 8u);
  taken.pop_back();
  std::string reply;
  REQUIRE(f.run(exchange(f, "GET /s/status600-buffered HTTP/1.1\r\nHost: a\r\n\r\n", &reply)));
  CHECK_EQ(f.stats.invalid_status, 1u);
  CHECK(reply.starts_with("HTTP/1.1 500 "));
  CHECK(reply.find("never sent") == std::string::npos);
}

TEST_CASE("http: a streamed status outside 200 to 599 left unfinished outranks a failed body") {
  // The chunk size is not hexadecimal: the body fails (400 if the handler's status were
  // valid), and the handler's invalid status is answered with 500 instead.
  mfixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f,
                         "POST /s/status600 HTTP/1.1\r\nHost: a\r\n"
                         "Transfer-Encoding: chunked\r\n\r\nzz\r\n",
                         &reply)));
  CHECK_EQ(f.stats.invalid_status, 1u);
  CHECK_EQ(f.stats.bad_requests, 0u);
  CHECK_EQ(count(reply, "HTTP/1.1 "), 1u);
  CHECK(reply.starts_with("HTTP/1.1 500 "));
}

TEST_CASE("http: a streamed status set after its head went out changes nothing") {
  // The 200 head and "sent" went out before the status changed: the response ends as it
  // began, and the connection serves the next request.
  mfixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f,
                         "GET /s/status600-late HTTP/1.1\r\nHost: a\r\n\r\n"
                         "GET /c HTTP/1.1\r\nHost: a\r\n\r\n",
                         &reply)));
  CHECK_EQ(f.stats.invalid_status, 0u);
  CHECK_EQ(f.h.awaited_calls, 1);
  CHECK_EQ(count(reply, "HTTP/1.1 200 OK\r\n"), 2u);
  CHECK_EQ(count(reply, "HTTP/1.1 "), 2u);
  CHECK(reply.find("sent") < reply.find("awaited /c"));
}

TEST_CASE("http: a mixed handler's streamed request stops when its peer half-closes") {
  mfixture f;
  std::string reply;
  const instant start = f.w.now();
  REQUIRE(f.run(exchange(f, "GET /s/wait HTTP/1.1\r\nHost: a\r\n\r\n", &reply)));
  CHECK(f.h.stopped);
  CHECK(f.w.now() - start < seconds(1)); // not the minute it would have slept
  CHECK(reply.find("Transfer-Encoding: chunked\r\n") != std::string::npos);
  CHECK(reply.ends_with("\r\n1\r\na\r\n1\r\nb\r\n0\r\n\r\n")); // what it wrote after goes out
}

TEST_CASE("http: a mixed handler's streamed request stops when its peer resets") {
  mfixture f;
  auto [client, server] = sim::legacy::make_stream_pair(f.b);
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.h, f.cfg,
                                    f.stats, f.stop.token()));
  f.ex.spawn(
      send_text(client, f.client_pool.try_acquire(), "GET /s/wait HTTP/1.1\r\nHost: a\r\n\r\n"));
  REQUIRE(f.run_until([&] { return f.h.streamed_calls == 1; }, seconds(1)));
  CHECK(!f.h.stopped);
  const instant reset_at = f.w.now();
  client.abort();
  REQUIRE(f.run_until([&] { return f.ex.stats().live_tasks == 0; }, seconds(120)));
  CHECK(f.h.stopped);
  CHECK(f.w.now() - reset_at < seconds(1));
}

TEST_CASE("http: a mixed handler's streamed request stops when the server stops") {
  mfixture f;
  auto [client, server] = sim::legacy::make_stream_pair(f.b);
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.h, f.cfg,
                                    f.stats, f.stop.token()));
  f.ex.spawn(
      send_text(client, f.client_pool.try_acquire(), "GET /s/wait HTTP/1.1\r\nHost: a\r\n\r\n"));
  REQUIRE(f.run_until([&] { return f.h.streamed_calls == 1; }, seconds(1)));
  const instant stop_at = f.w.now();
  f.stop.request_cancel();
  REQUIRE(f.run_until([&] { return f.ex.stats().live_tasks == 0; }, seconds(120)));
  CHECK(f.h.stopped);
  CHECK(f.w.now() - stop_at < seconds(5));
}

TEST_CASE("http: a mixed handler's streamed request stops when its peer half-closes after a body") {
  mfixture f;
  std::string reply;
  const instant start = f.w.now();
  REQUIRE(
      f.run(exchange(f, "POST /s/wait HTTP/1.1\r\nHost: a\r\nContent-Length: 1\r\n\r\nx", &reply)));
  CHECK(f.h.stopped);
  CHECK(f.w.now() - start < seconds(1));                       // not the minute it would have slept
  CHECK(reply.ends_with("\r\n1\r\na\r\n1\r\nb\r\n0\r\n\r\n")); // what it wrote after goes out
}

TEST_CASE("http: a mixed handler's streamed request stops when its peer drops during the body") {
  mfixture f;
  auto [client, server] = sim::legacy::make_stream_pair(f.b);
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.h, f.cfg,
                                    f.stats, f.stop.token()));
  f.ex.spawn(send_text(client, f.client_pool.try_acquire(),
                       "POST /s/wait HTTP/1.1\r\nHost: a\r\nContent-Length: 10\r\n\r\nabc"));
  REQUIRE(f.run_until([&] { return f.h.streamed_calls == 1; }, seconds(1)));
  const instant reset_at = f.w.now();
  client.abort();
  REQUIRE(f.run_until([&] { return f.ex.stats().live_tasks == 0; }, seconds(120)));
  CHECK(f.h.stopped);
  CHECK(f.w.now() - reset_at < seconds(1));
}

TEST_CASE("http: a mixed handler's streamed request stops when its peer half-closes after a "
          "chunked body") {
  mfixture f;
  std::string reply;
  const instant start = f.w.now();
  REQUIRE(f.run(exchange(f,
                         "POST /s/wait HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n"
                         "1\r\nx\r\n0\r\n\r\n",
                         &reply)));
  CHECK(f.h.stopped);
  CHECK(f.w.now() - start < seconds(1));
  CHECK(reply.ends_with("\r\n1\r\na\r\n1\r\nb\r\n0\r\n\r\n"));
}

TEST_CASE(
    "http: a mixed handler's streamed request is not stopped by a pipelined next request with "
    "its body") {
  mfixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f,
                         "POST /s/wait HTTP/1.1\r\nHost: a\r\nContent-Length: 1\r\n\r\nx"
                         "GET /s/now HTTP/1.1\r\nHost: a\r\n\r\n",
                         &reply),
                seconds(120)));
  CHECK(!f.h.stopped);
  const auto ab = reply.find("1\r\na\r\n1\r\nb\r\n0\r\n\r\n");
  const auto now_at = reply.find("\r\n\r\nstreamed");
  CHECK(ab != std::string::npos);
  CHECK(now_at != std::string::npos);
  CHECK(ab < now_at);
  CHECK_EQ(f.h.streamed_calls, 2);
}

TEST_CASE("http: a mixed handler's streamed request stops when its peer half-closes during the "
          "body") {
  mfixture f;
  std::string reply;
  const instant start = f.w.now();
  REQUIRE(f.run(
      exchange(f, "POST /s/wait HTTP/1.1\r\nHost: a\r\nContent-Length: 10\r\n\r\nabc", &reply)));
  CHECK(f.h.stopped);
  CHECK(f.w.now() - start < seconds(1));
  CHECK(reply.starts_with("HTTP/1.1 400 "));
}

TEST_CASE("http: a mixed handler's streamed request stops when its peer half-closes while it "
          "waits for the body") {
  mfixture f;
  auto [client, server] = sim::legacy::make_stream_pair(f.b);
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.h, f.cfg,
                                    f.stats, f.stop.token()));
  f.ex.spawn(send_text(client, f.client_pool.try_acquire(),
                       "POST /s/wait HTTP/1.1\r\nHost: a\r\nContent-Length: 10\r\n\r\n"));
  REQUIRE(f.run_until([&] { return f.h.reading_body; }, seconds(1)));
  const instant start = f.w.now();
  client.shutdown_write();
  std::string reply;
  REQUIRE(f.run(read_all(f, client, &reply, seconds(5))));
  CHECK(f.h.stopped);
  CHECK(f.w.now() - start < seconds(5));
  CHECK(reply.starts_with("HTTP/1.1 400 "));
}

TEST_CASE("http: a mixed handler reads the body sent in pieces") {
  mfixture f;
  std::string reply;
  const std::string head = "POST /s/echo HTTP/1.1\r\nHost: a\r\nContent-Length: 8\r\n\r\n";
  REQUIRE(f.run(exchange(f, head + "abcdefgh", &reply, head.size() + 3, milliseconds(1))));
  CHECK(reply.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK(reply.ends_with("\r\n\r\nabcdefgh"));
  CHECK_EQ(f.h.seen, "abcdefgh");
}

namespace {
task<void> send_later(mfixture& f, sim::legacy::stream& client, std::string* reply) {
  co_await send_text(client, f.client_pool.try_acquire(), "GET /s/now HTTP/1.1\r\nHost: a\r\n\r\n");
  co_await f.ex.sleep_for(milliseconds(1));
  co_await send_text(client, f.client_pool.try_acquire(), "GET /c HTTP/1.1\r\nHost: a\r\n\r\n");
  (void)client.shutdown_write();
  co_await read_all(f, client, reply);
}
} // namespace

TEST_CASE("http: a mixed handler's streamed request that finishes leaves the connection open") {
  mfixture f;
  auto [client, server] = sim::legacy::make_stream_pair(f.b);
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.h, f.cfg,
                                    f.stats, f.stop.token()));
  std::string reply;
  REQUIRE(f.run(send_later(f, client, &reply)));
  CHECK(reply.find("streamed") != std::string::npos);
  CHECK(reply.find("awaited /c") != std::string::npos);
  CHECK_EQ(f.h.streamed_calls, 1);
  CHECK_EQ(f.h.awaited_calls, 1);
}

TEST_CASE("http: a mixed handler's streamed request stops when its peer drops after a partial "
          "body arrives") {
  mfixture f;
  const instant start = f.w.now();
  auto [client, server] = sim::legacy::make_stream_pair(f.b);
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.h, f.cfg,
                                    f.stats, f.stop.token()));
  f.ex.spawn(send_then_drop(client, f.client_pool, f.ex,
                            "POST /s/unread HTTP/1.1\r\nHost: a\r\nContent-Length: 10\r\n\r\n",
                            "abc", milliseconds(2)));
  REQUIRE(f.run_until([&] { return f.h.streamed_calls == 1; }, seconds(1)));
  REQUIRE(f.run_until([&] { return f.ex.stats().live_tasks == 0; }, seconds(120)));
  CHECK(f.h.stopped);
  CHECK(f.w.now() - start < seconds(1));
}
