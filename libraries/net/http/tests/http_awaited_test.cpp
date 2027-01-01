// The awaited handler kind (server.hpp's header comment): the handler's call returns an
// awaitable, which the connection awaits from one site before it sends anything. The
// response the handler built stays in the response buffer until the awaitable completes;
// what its await throws is answered 500 before the head (decision 0096 item 19). Over
// simulated streams with a virtual clock; each coroutine's frame against its budget in
// tests/frames_awaited.json (http_frames_awaited).
#include "http_fixture.hpp"
#include <coroutine>
#include <stdexcept>
#include <string>
#include <vector>
#include <vtr/testing/testing.hpp>

namespace {

struct awaited_echo;

// Resumes after a sleep on the executor, then throws when `fail` says so. With `owner`, it
// tells the handler whether the sleep was stopped, and detaches `rq` when set.
struct later {
  exec::executor::sleep_awaiter sleep;
  bool fail = false;
  awaited_echo* owner = nullptr;
  const http::request* rq = nullptr;
  bool await_ready() noexcept { return sleep.await_ready(); }
  void await_suspend(std::coroutine_handle<> h) noexcept { sleep.await_suspend(h); }
  inline void await_resume();
};

// Writes "waited <path>" at once, then returns an awaitable: /slow waits 500 ms, /throw
// fails from its await after setting a status and a field, /watch waits a minute unless
// its request's stop comes first, /detach waits 1 ms then detaches the request, anything
// else waits 1 ms.
struct awaited_echo {
  exec::executor* ex = nullptr;
  int calls = 0, failures = 0;
  bool stopped = false;  // whether the last /watch sleep was stopped
  bool detached = false; // whether the last /detach got the buffer
  http::retention_budget budget{1 << 20};
  later operator()(const http::request& rq, http::response& rs) {
    ++calls;
    (void)rs.write("waited ");
    (void)rs.write(rq.path());
    const bool fail = rq.path() == "/throw";
    if (fail) {
      rs.status = 201;
      (void)rs.add_field("X-Leak", "1");
    }
    if (rq.path() == "/watch")
      return later{ex->sleep_for(seconds(60), rq.stop()), false, this};
    if (rq.path() == "/detach")
      return later{ex->sleep_for(milliseconds(1)), false, this, &rq};
    return later{ex->sleep_for(milliseconds(rq.path() == "/slow" ? 500 : 1)), fail};
  }
  void on_failure(const http::request_head&, const std::exception*) noexcept { ++failures; }
};

void later::await_resume() {
  const bool slept = sleep.await_resume().has_value();
  if (owner != nullptr)
    owner->stopped = !slept;
  if (owner != nullptr && rq != nullptr) {
    http::retained kept = rq->detach(owner->budget);
    owner->detached = static_cast<bool>(kept);
  }
  if (fail)
    throw std::runtime_error("late failure");
}

struct afixture : fixture_t<awaited_echo> {
  afixture() { h.ex = &ex; }
};

} // namespace

TEST_CASE("http: an awaited handler's response is sent only when its awaitable completes") {
  afixture f;
  std::string reply;
  const instant start = f.w.now();
  REQUIRE(f.run(exchange(f, "GET /slow HTTP/1.1\r\nHost: a\r\n\r\n", &reply)));
  CHECK(reply.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK(reply.ends_with("\r\n\r\nwaited /slow"));
  CHECK(f.w.now() - start >= milliseconds(500)); // the reply waited for the sleep
  CHECK_EQ(f.h.calls, 1);
  CHECK_EQ(f.stats.requests, 1u);
}

TEST_CASE("http: an awaited handler that throws from its await is answered 500 before the head") {
  afixture f;
  std::string reply;
  REQUIRE(f.run(exchange(
      f, "GET /throw HTTP/1.1\r\nHost: a\r\n\r\nGET /x HTTP/1.1\r\nHost: a\r\n\r\n", &reply)));
  // What it wrote and set is discarded; the connection is kept and answers the next one.
  CHECK(reply.starts_with("HTTP/1.1 500 Internal Server Error\r\n"));
  CHECK(reply.find("X-Leak") == std::string::npos);
  CHECK(reply.find("waited /throw") == std::string::npos);
  CHECK(reply.ends_with("waited /x"));
  CHECK_EQ(count(reply, "HTTP/1.1 "), 2u);
  CHECK_EQ(f.stats.handler_failures, 1u);
  CHECK_EQ(f.h.failures, 1);
}

TEST_CASE("http: pipelined requests to an awaited handler are answered in order") {
  afixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f,
                         "GET /slow HTTP/1.1\r\nHost: a\r\n\r\nGET /b HTTP/1.1\r\nHost: a\r\n\r\n"
                         "GET /c HTTP/1.1\r\nHost: a\r\n\r\n",
                         &reply)));
  const auto a = reply.find("waited /slow"), b = reply.find("waited /b"),
             c = reply.find("waited /c");
  CHECK(a != std::string::npos && b != std::string::npos && c != std::string::npos);
  CHECK(a < b && b < c);
  CHECK_EQ(f.h.calls, 3);
}

TEST_CASE("http: an awaited handler without a response buffer is answered 503") {
  afixture f;
  std::vector<lease> held; // every response buffer, so the request finds none
  for (lease l = f.resp_pool.try_acquire(); !l.empty(); l = f.resp_pool.try_acquire())
    held.push_back(std::move(l));
  std::string reply;
  REQUIRE(f.run(exchange(f, "GET /slow HTTP/1.1\r\nHost: a\r\n\r\n", &reply)));
  CHECK(reply.starts_with("HTTP/1.1 503 Service Unavailable\r\n"));
  CHECK(reply.find("no response buffer") != std::string::npos);
  CHECK_EQ(f.h.calls, 0); // the handler is not called without a buffer for its response
}

TEST_CASE("http: an awaited handler's connection takes its frames from the allocator it is given") {
  // Every frame of the server's own coroutines comes from the given allocator, the same
  // number per request. Each frame's size: http_frames_awaited (frames_awaited.json). A further
  // request waits behind an answer that is held, which takes two frames of its own.
  afixture f;
  frame_set set;
  f.frames = &set;
  auto frames_for = [&](int requests) {
    std::string text, reply;
    for (int i = 0; i < requests; ++i)
      text += "GET /p HTTP/1.1\r\nHost: a\r\n\r\n";
    const std::size_t before = set.allocations;
    VTR_ASSERT(f.run(exchange(f, text, &reply)));
    VTR_ASSERT(count(reply, "HTTP/1.1 200 OK\r\n") == static_cast<std::size_t>(requests));
    return set.allocations - before;
  };
  const std::size_t one = frames_for(1), five = frames_for(5);
  std::printf("awaited: %zu frames for 1 request, %zu per further request, largest %zu B\n", one,
              (five - one) / 4, set.largest);
  CHECK_EQ((five - one) % 4, 0u);
  CHECK(five - one <= 4 * 9);
  CHECK_EQ(set.in_use(), 0u);
}

TEST_CASE("http: an awaited handler's stop is requested when its peer half-closes while it waits") {
  afixture f;
  std::string reply;
  const instant start = f.w.now();
  REQUIRE(f.run(exchange(f, "GET /watch HTTP/1.1\r\nHost: a\r\n\r\n", &reply)));
  CHECK(f.h.stopped);
  CHECK(f.w.now() - start < seconds(1));           // not the minute it would have slept
  CHECK(reply.ends_with("\r\n\r\nwaited /watch")); // and its answer still goes out
}

TEST_CASE("http: an awaited handler's stop is requested when its peer resets while it waits") {
  afixture f;
  auto [client, server] = sim::legacy::make_stream_pair(f.b);
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.h, f.cfg,
                                    f.stats, f.stop.token()));
  f.ex.spawn(
      send_text(client, f.client_pool.try_acquire(), "GET /watch HTTP/1.1\r\nHost: a\r\n\r\n"));
  REQUIRE(f.run_until([&] { return f.h.calls == 1; }, seconds(1)));
  CHECK(!f.h.stopped);
  const instant reset_at = f.w.now();
  client.abort();
  REQUIRE(f.run_until([&] { return f.ex.stats().live_tasks == 0; }, seconds(120)));
  CHECK(f.h.stopped);
  CHECK(f.w.now() - reset_at < seconds(1));
}

TEST_CASE("http: an awaited handler stops when its peer half-closes while it waits after a body") {
  afixture f;
  std::string reply;
  const instant start = f.w.now();
  REQUIRE(
      f.run(exchange(f, "POST /watch HTTP/1.1\r\nHost: a\r\nContent-Length: 1\r\n\r\nx", &reply)));
  CHECK(f.h.stopped);
  CHECK(f.w.now() - start < seconds(1));           // not the minute it would have slept
  CHECK(reply.ends_with("\r\n\r\nwaited /watch")); // and its answer still goes out
}

TEST_CASE("http: an awaited handler answers when its peer half-closes after a body and a "
          "pipelined request") {
  afixture f;
  std::string reply;
  const instant start = f.w.now();
  REQUIRE(f.run(exchange(f,
                         "POST /watch HTTP/1.1\r\nHost: a\r\nContent-Length: 1\r\n\r\nx"
                         "GET /x HTTP/1.1\r\nHost: a\r\n\r\n",
                         &reply)));
  CHECK(!f.h.stopped);
  CHECK(f.w.now() - start >= seconds(60)); // the handler's own sleep ended it, not the peer
  CHECK(reply.ends_with("\r\n\r\nwaited /x"));
  CHECK_EQ(f.h.calls, 2);
}

TEST_CASE("http: an awaited handler stops when its peer resets while it waits after a body") {
  afixture f;
  auto [client, server] = sim::legacy::make_stream_pair(f.b);
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.h, f.cfg,
                                    f.stats, f.stop.token()));
  f.ex.spawn(send_text(client, f.client_pool.try_acquire(),
                       "POST /watch HTTP/1.1\r\nHost: a\r\nContent-Length: 1\r\n\r\nx"));
  REQUIRE(f.run_until([&] { return f.h.calls == 1; }, seconds(1)));
  CHECK(!f.h.stopped);
  const instant reset_at = f.w.now();
  client.abort();
  REQUIRE(f.run_until([&] { return f.ex.stats().live_tasks == 0; }, seconds(120)));
  CHECK(f.h.stopped);
  CHECK(f.w.now() - reset_at < seconds(1));
}

TEST_CASE("http: an awaited handler cannot detach its request while the peer is watched") {
  afixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f, "GET /detach HTTP/1.1\r\nHost: a\r\n\r\n", &reply, 0, {}, false)));
  CHECK(!f.h.detached);
  CHECK_EQ(f.h.budget.refused, 1u);
  CHECK(reply.ends_with("\r\n\r\nwaited /detach")); // the connection served it
}

TEST_CASE("http: the statuses a handler answers for a failed upstream have their reasons") {
  // What an awaited handler that fetches from another server answers (RFC 9110 15.6.3, 15.6.5).
  CHECK_EQ(http::reason_phrase(502), "Bad Gateway");
  CHECK_EQ(http::reason_phrase(504), "Gateway Timeout");
}
