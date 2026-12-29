// A handler that pulls the body (server.hpp's header comment, http::pulling_handler): an
// awaited handler called once the head is in, which reads the body through
// request::streamed_body() as it arrives, so the body need not fit the connection buffer.
// What it leaves is read and discarded after it; a body that fails is answered by its
// status. Over simulated streams with a virtual clock.
#include "http_fixture.hpp"
#include <stdexcept>
#include <string>
#include <vtr/testing/testing.hpp>

namespace {

// Reads the body unless the path is /ignore or /wait (/slow sleeps 10 ms per piece; /wait
// and /after wait on the request's stop after or instead of reading), then answers
// "read <bytes>" (/echo writes the body read; /throw throws instead); records what it saw.
struct pulling_h {
  static constexpr bool pulls_body = true;
  exec::executor* ex = nullptr;
  int calls = 0;
  std::uint64_t got = 0;   // bytes the last request's handler read
  std::string seen;        // the bytes the last request's handler read
  bool had_stream = false; // whether it had a body to pull
  bool failed = false;     // whether its body's read failed
  bool waiting = false;    // whether the handler is in its wait
  bool stopped = false;    // whether that wait's stop was requested
  task<void> operator()(const http::request& rq, http::response& rs) {
    ++calls;
    got = 0;
    seen.clear();
    failed = false;
    waiting = false;
    stopped = false;
    http::body_stream* body = rq.streamed_body();
    had_stream = body != nullptr;
    CHECK(rq.body.empty());
    if (rq.path() == "/wait") {
      waiting = true;
      const auto slept = co_await ex->sleep_for(seconds(60), rq.stop());
      waiting = false;
      stopped = !slept.has_value();
      (void)rs.write(stopped ? "stopped" : "slept");
      co_return;
    }
    if (body != nullptr && rq.path() != "/ignore") {
      for (;;) {
        auto piece = co_await body->read();
        if (!piece) {
          failed = true;
          break;
        }
        if (piece->empty())
          break;
        got += piece->size();
        seen.append(reinterpret_cast<const char*>(piece->data()), piece->size());
        if (rq.path() == "/slow")
          co_await ex->sleep_for(milliseconds(10));
      }
    }
    if (rq.path() == "/after") {
      waiting = true;
      const auto slept = co_await ex->sleep_for(seconds(60), rq.stop());
      waiting = false;
      stopped = !slept.has_value();
    }
    if (rq.path() == "/throw")
      throw std::runtime_error("after the body");
    if (rq.path() == "/echo") {
      (void)rs.write("echo ");
      (void)rs.write(seen);
      co_return;
    }
    (void)rs.write("read ");
    (void)rs.write_number(got);
  }
};

struct pfixture : fixture_t<pulling_h> {
  pfixture() {
    h.ex = &ex;
    cfg.limits.max_body = 1 << 20;
  }
};

std::string post(std::string_view path, std::size_t size) {
  return "POST " + std::string(path) +
         " HTTP/1.1\r\nHost: a\r\nContent-Length: " + std::to_string(size) + "\r\n\r\n" +
         std::string(size, 'b');
}

// A chunked body of `chunks` chunks of `size` bytes each.
std::string chunked(std::string_view path, std::size_t chunks, std::size_t size) {
  std::string text =
      "POST " + std::string(path) + " HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n";
  char line[16];
  std::snprintf(line, sizeof line, "%zx\r\n", size);
  for (std::size_t i = 0; i < chunks; ++i)
    text += line + std::string(size, 'c') + "\r\n";
  return text + "0\r\n\r\n";
}

} // namespace

TEST_CASE("http: a pulling handler reads a body many times the connection buffer") {
  // The connection buffer holds 16,384 octets; the body is twelve times that.
  pfixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f, post("/big", 200000), &reply, 4000, milliseconds(1))));
  CHECK(reply.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK(reply.ends_with("\r\n\r\nread 200000"));
  CHECK_EQ(f.h.got, 200000u);
  CHECK(f.h.had_stream);
  CHECK(!f.h.failed);
}

TEST_CASE("http: a pulling handler reads a chunked body many times the connection buffer") {
  pfixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f, chunked("/big", 40, 3000), &reply, 4000, milliseconds(1))));
  CHECK(reply.ends_with("\r\n\r\nread 120000"));
  CHECK_EQ(f.h.got, 120000u);
}

TEST_CASE("http: a slow pulling handler is answered once it has read every byte") {
  // Ten milliseconds per piece: the rest of the body waits in the stream meanwhile.
  pfixture f;
  std::string reply;
  const instant start = f.w.now();
  REQUIRE(f.run(exchange(f, post("/slow", 100000), &reply, 2000)));
  CHECK(reply.ends_with("\r\n\r\nread 100000"));
  CHECK(f.w.now() - start >= milliseconds(10 * 100000 / 16384));
}

TEST_CASE("http: a pulling handler's request without a body has no stream to pull") {
  pfixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f, "GET /x HTTP/1.1\r\nHost: a\r\n\r\n", &reply)));
  CHECK(reply.ends_with("\r\n\r\nread 0"));
  CHECK(!f.h.had_stream);
  CHECK_EQ(f.h.calls, 1);
}

TEST_CASE("http: a body a pulling handler leaves unread is discarded and the next request served") {
  pfixture f;
  std::string reply;
  REQUIRE(f.run(
      exchange(f, post("/ignore", 50000) + "GET /next HTTP/1.1\r\nHost: a\r\n\r\n", &reply, 4096)));
  CHECK_EQ(count(reply, "HTTP/1.1 200 OK\r\n"), 2u);
  CHECK(reply.find("read 0") != std::string::npos);
  CHECK_EQ(f.h.calls, 2);
  CHECK(!f.h.failed);
}

TEST_CASE("http: a chunked body over max_body is answered 413 instead of the handler's response") {
  pfixture f;
  f.cfg.limits.max_body = 30000;
  std::string reply;
  REQUIRE(f.run(exchange(f, chunked("/big", 20, 3000), &reply, 4096)));
  CHECK(reply.starts_with("HTTP/1.1 413 "));
  CHECK(reply.find("read ") == std::string::npos);
  CHECK(f.h.failed);
  CHECK(f.h.got <= 30000u);
  CHECK_EQ(count(reply, "HTTP/1.1 "), 1u);
}

TEST_CASE("http: a declared length over max_body is refused before the pulling handler") {
  pfixture f;
  f.cfg.limits.max_body = 30000;
  std::string reply;
  REQUIRE(f.run(exchange(f, post("/big", 40000), &reply, 4096)));
  CHECK(reply.starts_with("HTTP/1.1 413 "));
  CHECK_EQ(f.h.calls, 0);
}

TEST_CASE("http: a peer that closes mid-body ends the pulling handler's read with an error, "
          "answered 400") {
  pfixture f;
  std::string reply;
  std::string text = post("/big", 100000);
  text.resize(text.size() - 60000); // the rest never comes: the client half-closes
  REQUIRE(f.run(exchange(f, text, &reply, 4096)));
  CHECK(f.h.failed);
  // An incomplete request (RFC 9112 section 8): the server's error, never the handler's
  // answer, and the connection closes.
  CHECK(reply.starts_with("HTTP/1.1 400 "));
  CHECK_EQ(count(reply, "HTTP/1.1 "), 1u);
  CHECK(reply.find("request body incomplete") != std::string::npos);
  CHECK_EQ(f.stats.bad_requests, 1u);
  CHECK_EQ(f.h.got, 40000u);
}

TEST_CASE("http: a pulling handler that throws after a body the client closed early gets the "
          "400, not a 500") {
  pfixture f;
  std::string reply;
  std::string text = post("/throw", 100000);
  text.resize(text.size() - 60000);
  REQUIRE(f.run(exchange(f, text, &reply, 4096)));
  CHECK(f.h.failed);
  CHECK(reply.starts_with("HTTP/1.1 400 "));
  CHECK_EQ(count(reply, "HTTP/1.1 "), 1u);
  CHECK_EQ(f.stats.handler_failures, 1u);
}

TEST_CASE("http: a body that stops arriving ends the pulling handler's read with 408") {
  pfixture f;
  f.cfg.body_timeout = seconds(2);
  std::string reply;
  std::string text = post("/big", 1000);
  text.resize(text.size() - 500);
  const instant start = f.w.now();
  REQUIRE(f.run(exchange(f, text, &reply, 0, {}, false)));
  CHECK(f.h.failed);
  CHECK(reply.starts_with("HTTP/1.1 408 "));
  CHECK(f.w.now() - start >= seconds(2));
}

TEST_CASE("http: a pulling handler that leaves a body the client has not sent closes the "
          "connection") {
  // Expect: 100-continue and nothing read: no 100 goes out, and the connection closes after
  // the answer instead of waiting for a body the client holds back.
  pfixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f,
                         "POST /ignore HTTP/1.1\r\nHost: a\r\nExpect: 100-continue\r\n"
                         "Content-Length: 10\r\n\r\n",
                         &reply, 0, {}, false)));
  CHECK(reply.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK(reply.find("100 Continue") == std::string::npos);
  CHECK(reply.find("Connection: close\r\n") != std::string::npos);
}

TEST_CASE("http: a pulling handler that reads sends 100 Continue first") {
  // The head alone, then the body 100 ms later: the client waits for the 100.
  pfixture f;
  const std::string head = "POST /x HTTP/1.1\r\nHost: a\r\nExpect: 100-continue\r\n"
                           "Content-Length: 10\r\n\r\n";
  std::string reply;
  REQUIRE(f.run(exchange(f, head + "0123456789", &reply, head.size(), milliseconds(100))));
  CHECK(reply.starts_with("HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 200 OK\r\n"));
  CHECK(reply.ends_with("\r\n\r\nread 10"));
}

TEST_CASE("http: a pulling handler reads the body sent in pieces") {
  pfixture f;
  std::string reply;
  const std::string head = "POST /echo HTTP/1.1\r\nHost: a\r\nContent-Length: 8\r\n\r\n";
  REQUIRE(f.run(exchange(f, head + "abcdefgh", &reply, head.size() + 3, milliseconds(1))));
  CHECK(reply.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK(reply.ends_with("\r\n\r\necho abcdefgh"));
  CHECK_EQ(f.h.seen, "abcdefgh");
}

TEST_CASE("http: a pulling handler's stop is requested when its peer drops during the upload") {
  pfixture f;
  auto [client, server] = sim::legacy::make_stream_pair(f.b);
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.h, f.cfg,
                                    f.stats, f.stop.token()));
  f.ex.spawn(send_text(client, f.client_pool.try_acquire(),
                       "POST /wait HTTP/1.1\r\nHost: a\r\nContent-Length: 10\r\n\r\nabc"));
  REQUIRE(f.run_until([&] { return f.h.waiting; }, seconds(1)));
  const instant reset_at = f.w.now();
  client.abort();
  REQUIRE(f.run_until([&] { return f.ex.stats().live_tasks == 0; }, seconds(120)));
  CHECK(f.h.stopped);
  CHECK(f.w.now() - reset_at < seconds(1));
}

TEST_CASE("http: a pulling handler's stop is requested when its peer drops after the body") {
  pfixture f;
  auto [client, server] = sim::legacy::make_stream_pair(f.b);
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.h, f.cfg,
                                    f.stats, f.stop.token()));
  f.ex.spawn(send_text(client, f.client_pool.try_acquire(), post("/after", 1)));
  REQUIRE(f.run_until([&] { return f.h.waiting; }, seconds(1)));
  const instant reset_at = f.w.now();
  client.abort();
  REQUIRE(f.run_until([&] { return f.ex.stats().live_tasks == 0; }, seconds(120)));
  CHECK(f.h.stopped);
  CHECK(f.w.now() - reset_at < seconds(1));
}
