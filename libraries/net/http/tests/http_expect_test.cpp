// `Expect: 100-continue` to a handler that has begun its answer before it reads the body (RFC 9110
// 10.1.1): a 100 (Continue) comes before the final head or not at all, and the body is read either
// way. Over simulated streams with a virtual clock.
#include "http_fixture.hpp"
#include <string>
#include <vtr/testing/testing.hpp>

namespace {

// Writes "start " and flushes it (/flushed), or gives it away in a buffer of its own, which sends
// it and the head (/given), or leaves it in the response's buffer (/kept); then reads the body
// and writes how long it was.
struct early_h {
  buffer_pool* pool = nullptr;
  bool failed = false;
  template <class Body, class Out>
  task<void> stream(const http::request_head& head, Body& body, Out& out) {
    if (head.target == "/given") {
      lease own = pool->try_acquire(64); // no room for the head in front of it
      std::memcpy(own.append(6).data(), "start ", 6);
      (void)co_await out.write(std::move(own));
    } else {
      (void)co_await out.write("start ");
      if (head.target == "/flushed")
        (void)co_await out.flush();
    }
    std::size_t got = 0;
    for (;;) {
      auto piece = co_await body.read();
      if (!piece)
        failed = true;
      if (!piece || piece->empty())
        break;
      got += piece->size();
    }
    (void)co_await out.write("read ");
    (void)co_await out.write(std::to_string(got));
  }
};

struct early_fixture : fixture_t<early_h> {
  early_fixture() { h.pool = &resp_pool; }
  // The head, and the body 100 ms later.
  std::string ask(const std::string& path) {
    const std::string head = "POST " + path +
                             " HTTP/1.1\r\nHost: a\r\nExpect: 100-continue\r\n"
                             "Content-Length: 10\r\n\r\n";
    std::string reply;
    REQUIRE(run(exchange(*this, head + "0123456789", &reply, head.size(), milliseconds(100))));
    return reply;
  }
};

} // namespace

TEST_CASE("http: no 100 Continue goes into an answer whose head has gone, and the body is read") {
  for (const char* const path : {"/flushed", "/given"}) {
    early_fixture f;
    const std::string reply = f.ask(path);
    CHECK(reply.starts_with("HTTP/1.1 200 OK\r\n"));
    CHECK_EQ(count(reply, "HTTP/1.1 "), 1u);
    CHECK(reply.find("6\r\nstart \r\n") != std::string::npos);
    CHECK(reply.ends_with("read 10\r\n0\r\n\r\n"));
    CHECK(!f.h.failed);
  }
}

TEST_CASE("http: 100 Continue goes ahead of an answer that is written and not sent") {
  early_fixture f;
  const std::string reply = f.ask("/kept");
  CHECK(reply.starts_with("HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 200 OK\r\n"));
  CHECK_EQ(count(reply, "HTTP/1.1 "), 2u);
  CHECK(reply.ends_with("\r\n\r\nstart read 10"));
}
