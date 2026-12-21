// A connection whose stream carries the sources of its buffers (vtr/http/sources.hpp): what
// it waits for, for how long, what ends the wait and what a source's failure does, with
// buffered and awaited handlers. Over simulated streams with a virtual clock; the streaming
// kind is in http_sources_stream_test.cpp, the native stack and io_uring in
// tests/integration/http_sources_test.cpp.
#include "http_sources_fixture.hpp"
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace {
constexpr std::uint32_t request_size = 16384, response_size = 4096;

template <std::uint32_t Requests, std::uint32_t Responses, class Handler = echo_handler>
using fixed_lab = source_lab<Handler, fixed_storage<request_size, Requests>,
                             fixed_storage<response_size, Responses>>;
using paged_lab =
    source_lab<echo_handler, paged_storage<request_size>, paged_storage<response_size>>;

// A connection finds no request buffer, waits without trying again, and is served once the
// source recovers.
template <class Lab>
void request_recovery() {
  Lab lab;
  lab.requests.exhaust();
  session& peer = lab.open(get_close);
  lab.pass(seconds(1));
  const auto tries = lab.requests.failed_tries();
  lab.pass(seconds(20));
  CHECK_EQ(lab.requests.failed_tries(), tries);
  CHECK(!peer.ended);
  lab.requests.recover();
  REQUIRE(lab.ends(peer));
  CHECK_EQ(lab.ended_after(peer), 21);
  CHECK(peer.reply.starts_with(ok_line));
  CHECK(peer.reply.ends_with("GET /a 0 "));
  CHECK_EQ(lab.world.stats.no_buffer, 0u);
  CHECK_EQ(lab.world.stats.timeouts, 0u);
  CHECK(lab.storage_back());
}

// The same for the response's buffer, the request parsed and held meanwhile.
template <class Lab>
void response_recovery() {
  Lab lab;
  lab.responses.exhaust();
  session& peer = lab.open(get_close);
  lab.pass(seconds(1));
  const auto tries = lab.responses.failed_tries();
  lab.pass(seconds(20));
  CHECK_EQ(lab.responses.failed_tries(), tries);
  CHECK(!peer.ended);
  lab.responses.recover();
  REQUIRE(lab.ends(peer));
  CHECK_EQ(lab.ended_after(peer), 21);
  CHECK(peer.reply.starts_with(ok_line));
  CHECK_EQ(lab.world.stats.timeouts, 0u);
  // The storage serves the next connection too.
  session& next = lab.open(get_close);
  REQUIRE(lab.ends(next));
  CHECK(next.reply.starts_with(ok_line));
  CHECK(lab.storage_back());
}
} // namespace

TEST_CASE("http sources: a request is served from both sources, which get their buffers back") {
  fixed_lab<1, 1> lab;
  session& peer = lab.open(get_close);
  REQUIRE(lab.ends(peer));
  CHECK_EQ(count(peer.reply, ok_line), 1u);
  CHECK(peer.reply.ends_with("GET /a 0 "));
  CHECK_EQ(lab.request_source.acquires, 1);
  CHECK(lab.storage_back());
}

TEST_CASE("http sources: a connection waits for a request buffer until a lease goes back") {
  request_recovery<fixed_lab<1, 1>>();
}

TEST_CASE("http sources: a connection waits until a refusing allocator recovers, no lease alive") {
  request_recovery<paged_lab>();
}

TEST_CASE("http sources: a response waits for its buffer until a lease goes back") {
  response_recovery<fixed_lab<1, 1>>();
}

TEST_CASE("http sources: a response waits until a refusing allocator recovers, no lease alive") {
  response_recovery<paged_lab>();
}

TEST_CASE("http sources: a wait for a request buffer ends at idle_timeout with no response") {
  fixed_lab<1, 1> lab;
  lab.requests.exhaust();
  session& peer = lab.open(get_close);
  REQUIRE(lab.ends(peer));
  CHECK_EQ(lab.ended_after(peer), 30);
  CHECK(peer.reply.empty());
  CHECK_EQ(lab.world.stats.timeouts, 1u);
  CHECK_EQ(lab.world.stats.no_buffer, 0u);
  lab.requests.recover();
  session& next = lab.open(get_close);
  REQUIRE(lab.ends(next));
  CHECK(next.reply.starts_with(ok_line));
  CHECK(lab.storage_back());
}

TEST_CASE("http sources: the first byte is due idle_timeout after the connection's start") {
  fixed_lab<1, 1> lab;
  lab.requests.exhaust();
  session& peer = lab.open("");
  lab.pass(seconds(20));
  lab.requests.recover();
  REQUIRE(lab.ends(peer)); // it sends nothing: ten seconds are left, not thirty
  CHECK_EQ(lab.ended_after(peer), 30);
  CHECK(peer.reply.empty());
  CHECK(lab.storage_back());
}

TEST_CASE("http sources: a request after the first has an idle_timeout of its own") {
  fixed_lab<1, 1> lab;
  lab.requests.exhaust();
  session& peer = lab.open(get_keep);
  lab.pass(seconds(20));
  lab.requests.recover();
  lab.pass(seconds(25)); // past the connection's own first deadline
  CHECK(!peer.ended);
  lab.say(peer, get_close);
  REQUIRE(lab.ends(peer));
  CHECK_EQ(count(peer.reply, ok_line), 2u);
}

TEST_CASE("http sources: the server's stop ends both waits with no response") {
  for (const bool for_response : {false, true}) {
    fixed_lab<1, 1> lab;
    if (for_response)
      lab.responses.exhaust();
    else
      lab.requests.exhaust();
    session& peer = lab.open(get_close);
    lab.pass(seconds(5));
    CHECK(!peer.ended);
    lab.world.stop.request_cancel();
    REQUIRE(lab.ends(peer));
    CHECK_EQ(lab.ended_after(peer), 5);
    CHECK(peer.reply.empty());
    CHECK_EQ(lab.world.stats.timeouts, 0u);
    lab.requests.recover();
    lab.responses.recover();
    CHECK(lab.storage_back());
  }
}

TEST_CASE("http sources: a peer that closed while its connection waited gives the buffer back") {
  fixed_lab<1, 1> lab;
  lab.requests.exhaust();
  session& gone = lab.open("");
  lab.pass(seconds(1));
  gone.client.close();
  lab.pass(seconds(1));
  lab.requests.recover();
  lab.pass(seconds(3)); // read to its end and closed, long before the idle deadline
  CHECK(lab.storage_back());
  session& next = lab.open(get_close);
  REQUIRE(lab.ends(next));
  CHECK(next.reply.starts_with(ok_line));
}

TEST_CASE("http sources: stopping one waiting connection leaves the other waiting") {
  for (const bool for_response : {false, true}) {
    fixed_lab<2, 1> lab;
    if (for_response)
      lab.responses.exhaust();
    else
      lab.requests.exhaust();
    io::cancel_source first_stop;
    session& first = lab.open(get_close, first_stop.token());
    session& second = lab.open(get_close);
    lab.pass(seconds(5));
    first_stop.request_cancel();
    REQUIRE(lab.ends(first));
    CHECK(first.reply.empty());
    lab.pass(seconds(5));
    CHECK(!second.ended);
    lab.requests.recover();
    lab.responses.recover();
    REQUIRE(lab.ends(second));
    CHECK_EQ(lab.ended_after(second), 10);
    CHECK(second.reply.starts_with(ok_line));
    CHECK(lab.storage_back());
  }
}

TEST_CASE("http sources: a response's wait ends at write_timeout with no response") {
  fixed_lab<1, 1> lab;
  lab.responses.exhaust();
  session& peer = lab.open(get_keep);
  REQUIRE(lab.ends(peer));
  CHECK_EQ(lab.ended_after(peer), 30);
  CHECK(peer.reply.empty());
  CHECK_EQ(lab.world.stats.timeouts, 1u);
  CHECK_EQ(lab.world.stats.no_buffer, 0u); // no source failed
  lab.responses.recover();
  lab.pass(seconds(2)); // the lingering close
  CHECK(lab.storage_back());
}

TEST_CASE("http sources: a buffer that comes after the deadline is given back, not used") {
  for (const bool for_response : {false, true}) {
    fixed_lab<1, 1> lab;
    auto delay_source = [](auto& source) {
      source.delay = seconds(40); // past the deadline, and deaf to it
      source.deaf = true;
    };
    if (for_response)
      delay_source(lab.response_source);
    else
      delay_source(lab.request_source);
    session& peer = lab.open(get_close);
    REQUIRE(lab.ends(peer));
    CHECK_EQ(lab.ended_after(peer), 40);
    CHECK(peer.reply.empty());
    CHECK_EQ(lab.world.stats.requests, for_response ? 1u : 0u);
    lab.pass(seconds(2));
    CHECK(lab.storage_back());
  }
}

TEST_CASE("http sources: a buffer that comes after the server's stop is given back, not used") {
  fixed_lab<1, 1> lab;
  lab.request_source.delay = seconds(10);
  lab.request_source.deaf = true;
  session& peer = lab.open(get_close);
  lab.pass(seconds(5));
  lab.world.stop.request_cancel();
  REQUIRE(lab.ends(peer));
  CHECK_EQ(lab.ended_after(peer), 10);
  CHECK(peer.reply.empty());
  CHECK_EQ(lab.world.stats.requests, 0u);
  CHECK(lab.storage_back());
}

TEST_CASE("http sources: a held pipelined response goes out before the next one's wait") {
  fixed_lab<1, 1> lab; // the held response has the only buffer
  std::string both(get_keep);
  both += get_close;
  session& peer = lab.open(both);
  REQUIRE(lab.ends(peer));
  CHECK_EQ(lab.ended_after(peer), 0);
  CHECK_EQ(count(peer.reply, ok_line), 2u);
  CHECK(peer.reply.find("GET /k 0 ") < peer.reply.find("GET /a 0 "));
  CHECK_EQ(lab.world.stats.batched, 1u);
  CHECK(lab.storage_back());
}

// --- a source that fails ---------------------------------------------------------------

TEST_CASE("http sources: a request source that fails is answered 503 without a second wait") {
  for (const trouble kind : {trouble::out_of_space, trouble::io_failure}) {
    fixed_lab<1, 1> lab;
    lab.request_source.failure = kind;
    session& peer = lab.open(get_close);
    REQUIRE(lab.ends(peer));
    CHECK_EQ(lab.ended_after(peer), 0);
    CHECK(peer.reply.starts_with("HTTP/1.1 503 Service Unavailable\r\n"));
    CHECK_EQ(lab.request_source.acquires, 1);
    CHECK_EQ(lab.response_source.acquires, 0);
    CHECK_EQ(lab.world.stats.no_buffer, 1u);
    CHECK_EQ(lab.world.stats.timeouts, 0u);
    lab.request_source.failure = trouble::none;
    session& next = lab.open(get_close);
    REQUIRE(lab.ends(next));
    CHECK(next.reply.starts_with(ok_line));
    CHECK_EQ(lab.world.stats.no_buffer, 1u);
    CHECK(lab.storage_back());
  }
}

TEST_CASE("http sources: a request source that fails with no response buffer closes at once") {
  fixed_lab<1, 1> lab;
  lab.request_source.failure = trouble::io_failure;
  lab.responses.exhaust();
  session& peer = lab.open(get_close);
  REQUIRE(lab.ends(peer));
  CHECK_EQ(lab.ended_after(peer), 0); // the 503 is one try, never a wait
  CHECK(peer.reply.empty());
  CHECK_EQ(lab.response_source.acquires, 0);
  CHECK_EQ(lab.world.stats.no_buffer, 1u);
}

TEST_CASE("http sources: a response source that fails is answered 503 in the request's buffer") {
  fixed_lab<1, 1> lab;
  lab.response_source.failure = trouble::io_failure;
  lab.responses.exhaust();
  session& peer = lab.open(get_close);
  REQUIRE(lab.ends(peer));
  CHECK_EQ(lab.ended_after(peer), 0);
  CHECK(peer.reply.starts_with("HTTP/1.1 503 Service Unavailable\r\n"));
  CHECK_EQ(lab.response_source.acquires, 1);
  CHECK_EQ(lab.world.stats.no_buffer, 1u);
  lab.response_source.failure = trouble::none;
  lab.responses.recover();
  session& next = lab.open(get_close);
  REQUIRE(lab.ends(next));
  CHECK(next.reply.starts_with(ok_line));
  CHECK(lab.storage_back());
}

TEST_CASE("http sources: a source's contract violation panics") {
  CHECK(vtr::testing::panics([] {
    fixed_lab<1, 1> lab;
    lab.request_source.failure = trouble::invalid;
    session& peer = lab.open(get_close);
    (void)lab.ends(peer);
    vtr::testing::exit_child(0); // no panic: leave before the lab's own checks
  }));
}

TEST_CASE("http sources: a pool that is not its source's provider panics") {
  for (const bool wrong_request : {false, true}) {
    CHECK(vtr::testing::panics([wrong_request] {
      fixed_lab<1, 1> lab;
      auto [client, server] = sim::legacy::make_stream_pair(lab.world.b);
      buffer_pool& requests =
          wrong_request ? static_cast<buffer_pool&>(lab.world.conn_pool) : lab.requests.pool;
      buffer_pool& responses =
          wrong_request ? static_cast<buffer_pool&>(lab.responses.pool) : lab.world.resp_pool;
      lab.world.ex.spawn(http::serve_connection(
          http::source_stream(std::move(server), lab.request_source, lab.response_source),
          lab.world.ex, requests, responses, lab.world.h, lab.world.cfg, lab.world.stats,
          lab.world.stop.token()));
      vtr::testing::exit_child(0);
    }));
  }
}

// --- detached requests -----------------------------------------------------------------

namespace {
// Keeps the request's buffer, when it can.
struct keeping_handler {
  http::retention_budget budget{1 << 20};
  http::retained kept;
  void operator()(const http::request& rq, http::response& rs) {
    http::retained taken = rq.detach(budget);
    (void)rs.write(taken ? "kept" : "refused");
    if (taken)
      kept = std::move(taken);
  }
};
constexpr std::string_view post_close = "POST /a HTTP/1.1\r\nHost: example\r\nConnection: close\r\n"
                                        "Content-Length: 5\r\n\r\nhello";
} // namespace

TEST_CASE("http sources: a detached request outlives its connection and its release is seen") {
  fixed_lab<2, 1, keeping_handler> lab;
  session& first = lab.open(post_close);
  REQUIRE(lab.ends(first));
  CHECK(first.reply.ends_with("kept"));
  lab.pass(seconds(2)); // the connection is gone, its body is not
  const auto body = lab.world.h.kept.bytes();
  CHECK_EQ(std::string_view(reinterpret_cast<const char*>(body.data()), body.size()), "hello");
  CHECK_EQ(lab.requests.pool.available(), 1u);
  lab.requests.exhaust(); // the kept buffer is the one that will come back
  session& second = lab.open(get_close);
  lab.pass(seconds(5));
  CHECK(!second.ended);
  lab.world.h.kept.release();
  REQUIRE(lab.ends(second));
  CHECK(second.reply.ends_with("refused")); // its one buffer cannot be replaced: no wait
  lab.requests.recover();
  CHECK(lab.storage_back());
}

// --- awaited handlers ------------------------------------------------------------------

namespace {
// Sleeps `span`, under its request's stop unless `deaf`, then answers.
struct sleeping_handler {
  exec::executor* timers = nullptr;
  duration span{};
  bool deaf = false;
  int calls = 0;
  bool stopped = false;
  instant finished{};
  task<void> operator()(const http::request& rq, http::response& rs) {
    ++calls;
    const auto slept = co_await timers->sleep_for(span, deaf ? io::cancel_token{} : rq.stop());
    stopped = !slept.has_value();
    finished = timers->now();
    (void)rs.write("awake");
  }
};

struct sleeping_lab : fixed_lab<1, 1, sleeping_handler> {
  explicit sleeping_lab(duration span, bool deaf = false) {
    world.h = {.timers = &world.ex, .span = span, .deaf = deaf};
  }
};
} // namespace

TEST_CASE("http sources: an awaited handler is stopped at the deadline its wait began") {
  sleeping_lab lab(seconds(60));
  lab.responses.exhaust();
  session& peer = lab.open(get_keep);
  lab.pass(seconds(20));
  CHECK_EQ(lab.world.h.calls, 0);
  lab.responses.recover();
  REQUIRE(lab.ends(peer));
  CHECK_EQ(lab.world.h.calls, 1);
  CHECK(lab.world.h.stopped);
  CHECK_EQ((lab.world.h.finished - lab.began).ns / 1'000'000'000, 30); // ten seconds of its own
  CHECK(peer.reply.empty());
  lab.pass(seconds(2));
  CHECK(lab.storage_back());
}

TEST_CASE("http sources: an awaited response finished past its deadline is not sent") {
  sleeping_lab lab(seconds(40), true);
  session& peer = lab.open(get_keep);
  REQUIRE(lab.ends(peer));
  CHECK(!lab.world.h.stopped);
  CHECK_EQ(lab.ended_after(peer), 40);
  CHECK(peer.reply.empty());
}

TEST_CASE("http sources: an awaited handler within its deadline answers, and so does the next") {
  sleeping_lab lab(seconds(25));
  std::string both(get_keep);
  both += get_close;
  session& peer = lab.open(both);
  REQUIRE(lab.ends(peer));
  CHECK_EQ(lab.ended_after(peer), 50); // each has write_timeout from its own start
  CHECK_EQ(count(peer.reply, "\r\n\r\nawake"), 2u);
  CHECK(lab.storage_back());
}

TEST_CASE("http sources: an awaited response's wait ends at write_timeout, its handler unused") {
  sleeping_lab lab(seconds(1));
  lab.responses.exhaust();
  session& peer = lab.open(get_keep);
  REQUIRE(lab.ends(peer));
  CHECK_EQ(lab.ended_after(peer), 30);
  CHECK(peer.reply.empty());
  CHECK_EQ(lab.world.h.calls, 0);
  CHECK_EQ(lab.world.stats.timeouts, 1u);
  CHECK_EQ(lab.world.stats.no_buffer, 0u);
}

TEST_CASE("http sources: an awaited handler is not called with a buffer that came after the stop") {
  sleeping_lab lab(seconds(1));
  lab.responses.exhaust(); // found by the first try, so the source is asked
  lab.response_source.delay = seconds(10);
  lab.response_source.deaf = true;
  session& peer = lab.open(get_keep);
  lab.pass(seconds(5));
  lab.world.stop.request_cancel();
  lab.responses.recover();
  REQUIRE(lab.ends(peer));
  CHECK_EQ(lab.ended_after(peer), 10);
  CHECK_EQ(lab.world.h.calls, 0);
  CHECK(peer.reply.empty());
  CHECK(lab.storage_back());
}

TEST_CASE("http sources: the answer to a bad request has a deadline of its own") {
  fixed_lab<1, 1> lab;
  lab.world.cfg.write_timeout = seconds(10);
  session& peer = lab.open(get_keep);
  lab.pass(seconds(20)); // the last response's deadline is past
  lab.say(peer, "BAD\r\n\r\n");
  REQUIRE(lab.ends(peer));
  CHECK_EQ(count(peer.reply, ok_line), 1u);
  CHECK_EQ(count(peer.reply, "HTTP/1.1 400 Bad Request\r\n"), 1u);
}
