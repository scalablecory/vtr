// A request body the client ends early (RFC 9112 section 8, an incomplete message): its side
// closed before a declared length or the last chunk. Whatever the handler does after the
// failure, the server never answers it with a success: 400 when no response has started (so
// the client learns why), a close when one has, the response never completed. A streaming,
// a pulling (http_pulled_test) and a buffered handler; a body ended whole and then closed is
// answered as usual. And a connection that nobody ends goes on. Over simulated streams with a
// virtual clock.
#include "http_fixture.hpp"
#include <stdexcept>
#include <string>
#include <vtr/testing/testing.hpp>

namespace {

// A streaming handler. Each path but /ignores reads its body until it ends or fails, then:
// /quiet returns; /answers sets 200, writes "ok" and finishes; /throws throws; /flushed has
// written and flushed "start " before reading, and writes "more" after. /ignores writes
// "early" without a flush and returns, its body unread. `writes_refused` counts the writes
// and finishes after the failure that returned false; `failed` and `whole` what the reads
// saw.
struct cut_h {
  int calls = 0, writes_refused = 0;
  bool failed = false, whole = false;
  std::uint64_t got = 0;
  template <class Body, class Out>
  task<void> stream(const http::request_head& head, Body& body, Out& out) {
    ++calls;
    const std::string_view path = head.target;
    if (path == "/ignores") {
      (void)co_await out.write("early");
      co_return;
    }
    if (path == "/flushed") {
      (void)co_await out.write("start ");
      (void)co_await out.flush();
    }
    for (;;) {
      auto piece = co_await body.read();
      if (!piece) {
        failed = true;
        break;
      }
      if (piece->empty()) {
        whole = true;
        break;
      }
      got += piece->size();
    }
    if (path == "/throws")
      throw std::runtime_error("after the body");
    if (path == "/answers") {
      out.status = 200;
      const bool wrote = co_await out.write("ok");
      writes_refused += wrote ? 0 : 1;
      const bool finished = co_await out.finish();
      writes_refused += finished ? 0 : 1;
    }
    if (path == "/flushed") {
      const bool wrote = co_await out.write("more");
      writes_refused += wrote ? 0 : 1;
    }
    if (whole) {
      (void)co_await out.write("read ");
      (void)co_await out.write(std::to_string(got));
    }
  }
};
using cut_fixture = fixture_t<cut_h>;

// 4 of the 100 bytes a head declares.
std::string cut_post(std::string_view path) {
  return "POST " + std::string(path) + " HTTP/1.1\r\nHost: a\r\nContent-Length: 100\r\n\r\nhalf";
}

// What a 400 for an incomplete body says, once, and nothing else.
void check_400(const std::string& reply) {
  CHECK(reply.starts_with("HTTP/1.1 400 "));
  CHECK_EQ(count(reply, "HTTP/1.1 "), 1u);
  CHECK(reply.find("request body incomplete") != std::string::npos);
  CHECK(reply.find("Connection: close\r\n") != std::string::npos);
}

// Aborts the client's side once the server has read the head: a reset, not a close.
task<void> abort_after(cut_fixture& f, std::string text, bool* done) {
  auto [client, server] = sim::legacy::make_stream_pair(f.b);
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.h, f.cfg,
                                    f.stats, f.stop.token()));
  co_await send_text(client, f.client_pool.try_acquire(), text);
  co_await f.ex.sleep_for(milliseconds(10));
  client.abort();
  co_await f.ex.sleep_for(milliseconds(10));
  *done = true;
}

} // namespace

TEST_CASE("http cut: a streaming handler that stops at a body cut by the client's close gets "
          "the server's 400, not an empty 200") {
  cut_fixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f, cut_post("/quiet"), &reply)));
  CHECK(f.h.failed);
  CHECK_EQ(f.h.got, 4u);
  check_400(reply);
  CHECK_EQ(f.stats.bad_requests, 1u);
}

TEST_CASE("http cut: what a streaming handler writes and finishes after the cut is not sent: "
          "the 400 goes instead") {
  cut_fixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f, cut_post("/answers"), &reply)));
  check_400(reply);
  CHECK(reply.find("ok") == std::string::npos);
  CHECK_EQ(f.h.writes_refused, 2); // the write and the finish
}

TEST_CASE("http cut: a streaming handler that throws after the cut gets the 400, not a 500") {
  cut_fixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f, cut_post("/throws"), &reply)));
  check_400(reply);
  CHECK_EQ(f.stats.handler_failures, 1u);
}

TEST_CASE("http cut: a chunked body closed before its last chunk gets the 400") {
  cut_fixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f,
                         "POST /quiet HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n"
                         "4\r\nhalf\r\n",
                         &reply)));
  CHECK(f.h.failed);
  CHECK_EQ(f.h.got, 4u);
  check_400(reply);
}

TEST_CASE("http cut: a response whose head went out before the cut is closed, never completed") {
  cut_fixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f, cut_post("/flushed"), &reply)));
  CHECK(reply.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK_EQ(count(reply, "HTTP/1.1 "), 1u);
  CHECK(reply.find("start ") != std::string::npos);
  CHECK(reply.find("more") == std::string::npos);
  CHECK(!reply.ends_with("0\r\n\r\n")); // no last chunk: the client sees the body cut short
  CHECK_EQ(f.h.writes_refused, 1);
}

TEST_CASE("http cut: a streaming handler that answers without reading is not sent when the "
          "rest of its body never comes: the 400 goes instead") {
  cut_fixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f, cut_post("/ignores"), &reply)));
  check_400(reply);
  CHECK(reply.find("early") == std::string::npos);
}

TEST_CASE("http cut: a body ended whole and then closed is answered by the handler") {
  cut_fixture f;
  std::string reply;
  REQUIRE(f.run(
      exchange(f, "POST /quiet HTTP/1.1\r\nHost: a\r\nContent-Length: 4\r\n\r\nhalf", &reply)));
  CHECK(f.h.whole);
  CHECK(!f.h.failed);
  CHECK(reply.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK(reply.ends_with("read 4"));
  CHECK_EQ(f.stats.bad_requests, 0u);
}

TEST_CASE("http cut: a body cut by the client's reset gets no answer and the handler's writes "
          "are refused") {
  cut_fixture f;
  bool done = false;
  REQUIRE(f.run(abort_after(f, cut_post("/answers"), &done)));
  REQUIRE(f.run_until([&] { return f.ex.stats().live_tasks == 0; }, seconds(5)));
  CHECK(done);
  CHECK(f.h.failed);
  CHECK_EQ(f.h.writes_refused, 2);
  CHECK_EQ(f.stats.bad_requests, 0u); // nobody to tell
}

TEST_CASE("http cut: a buffered handler's body cut by the client's close gets the 400, the "
          "handler not called") {
  fixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f, cut_post("/x"), &reply)));
  check_400(reply);
  CHECK(reply.find("POST /x") == std::string::npos);
  CHECK_EQ(f.stats.bad_requests, 1u);
}

TEST_CASE("http cut: a connection carries as many requests as its client sends") {
  fixture f;
  std::string text, reply;
  for (int i = 0; i < 5000; ++i)
    text += "GET /one HTTP/1.1\r\nHost: a\r\n\r\n";
  REQUIRE(f.run(exchange(f, text, &reply, 4000)));
  CHECK_EQ(count(reply, "HTTP/1.1 200 OK\r\n"), 5000u);
  CHECK_EQ(count(reply, "Connection: close\r\n"), 0u);
}
