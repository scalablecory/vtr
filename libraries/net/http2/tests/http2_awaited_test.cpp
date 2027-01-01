// The HTTP/2 server's awaited handler kind and its per-stream failure boundary (server.hpp's
// header comment; decisions 0102, 0108 item 16, 0096 item 19), and a handler's
// always_fields (0108 item 17), over simulated streams with a virtual clock: handlers that
// run at once on one connection, at most one per open stream; a throw answered 500 or by
// failure_response; a reset stream's handler stopped and its response dropped; the server's
// stop and the peer's close reaching running handlers.
#include "adapter_fixture.hpp"
#include <algorithm>
#include <coroutine>
#include <new>
#include <stdexcept>
#include <string>
#include <vector>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace http2_twin;

namespace {

struct awaited_h;

// Resumes after a sleep on the executor (or at once when `ready`), counts the handler as no
// longer running, records whether the sleep was stopped, then throws when `fail` says so.
struct later {
  exec::executor::sleep_awaiter sleep;
  awaited_h* owner;
  bool fail = false;
  bool ready = false;
  bool await_ready() noexcept { return ready || sleep.await_ready(); }
  void await_suspend(std::coroutine_handle<> h) noexcept { sleep.await_suspend(h); }
  inline void await_resume();
};

// Writes "waited <path>" at once, then returns an awaitable: /slow waits 500 ms, /watch a
// minute unless its request's stop comes first, /deaf 200 ms whatever its stop, /throw
// fails after 1 ms (having set a status and a field), /now completes at once; anything
// else waits 1 ms.
struct awaited_h {
  exec::executor* ex = nullptr;
  int calls = 0, running = 0, peak = 0, failures = 0, stopped = 0;
  later operator()(const http::request& rq, http::response& rs) {
    ++calls;
    peak = std::max(peak, ++running);
    (void)rs.write("waited ");
    (void)rs.write(rq.path());
    const std::string_view path = rq.path();
    if (path == "/throw") {
      rs.status = 201;
      (void)rs.add_field("X-Leak", "1");
      return later{ex->sleep_for(milliseconds(1)), this, true};
    }
    if (path == "/watch")
      return later{ex->sleep_for(seconds(60), rq.stop()), this};
    if (path == "/deaf")
      return later{ex->sleep_for(milliseconds(200)), this};
    if (path == "/now")
      return later{ex->sleep_for(milliseconds(1)), this, false, true};
    return later{ex->sleep_for(milliseconds(path == "/slow" ? 500 : 1)), this};
  }
  void on_failure(const http::request_head&, const std::exception*) noexcept { ++failures; }
};

void later::await_resume() {
  --owner->running;
  if (!ready && !sleep.await_resume().has_value())
    ++owner->stopped;
  if (fail)
    throw std::runtime_error("late failure");
}

// The same, answering its own failures (decision 0105).
struct answering_h : awaited_h {
  void failure_response(const http::request_head&, const std::exception*,
                        http::response& rs) noexcept {
    rs.status = 503;
    (void)rs.write("sorry");
  }
};

// A buffered handler: /throw throws after writing, anything else answers "ok".
struct throwing_h {
  int failures = 0;
  void operator()(const http::request& rq, http::response& rs) {
    if (rq.path() == "/throw") {
      (void)rs.write("partial");
      (void)rs.add_field("X-Leak", "1");
      throw std::runtime_error("handler failure");
    }
    (void)rs.write("ok");
  }
  void on_failure(const http::request_head&, const std::exception*) noexcept { ++failures; }
};

template <class H>
struct awaited_fixture : fixture_t<H> {
  awaited_fixture() { this->h.ex = &this->ex; }
  // A connection served with `Storage` (its stream slots: SETTINGS_MAX_CONCURRENT_STREAMS).
  template <class Storage>
  sim::legacy::stream serve_with() {
    auto [client, server] = sim::legacy::make_stream_pair(this->b, this->stream_cfg);
    this->ex.spawn(http2::serve_connection<Storage>(std::move(server), this->ex, this->conn_pool,
                                                    this->resp_pool, this->h, this->scfg,
                                                    this->sstats, this->stop.token()));
    return std::move(client);
  }
};

// Sends one request for `path` per entry of `paths` at once and waits for every answer.
struct batch {
  explicit batch(std::vector<std::string> p) : paths(std::move(p)), slots(paths.size()) {
    for (const auto& path : paths)
      rq.push_back({.authority = "a", .path = path});
    for (auto& x : slots)
      rs.push_back(x.r);
  }
  std::vector<std::string> paths;
  std::vector<slot> slots;
  std::vector<http2::client_request> rq;
  std::vector<http2::client_response> rs;
  bool ok = false;
};

// A raw client's request for `path`, without a body.
std::uint32_t send_get(raw_peer& p, std::string_view path) {
  const http::field pseudo[] = {
      {":method", "GET"}, {":scheme", "http"}, {":path", path}, {":authority", "h"}};
  std::uint32_t id = 0;
  auto w = p.c.write_request({pseudo, {}, {}}, true, p.spare(), id);
  CHECK(w.has_value());
  p.used += w.value_or(0);
  return id;
}

// Flushes what `p` has to send, then reads until stream `id` ends (its status, or 0 when
// it was reset: `code` then) or the stream does.
task<void> await_stream(raw_peer& p, std::uint32_t id, io::cancel_token stop, std::uint16_t* status,
                        http2::error_code* code) {
  bool ended = false;
  while (!ended) {
    if (!co_await flush(p))
      break;
    if (!co_await read_some(p, stop))
      break;
    for (;;) {
      const http2::receive_result r = p.c.receive(std::span(p.in.data(), p.have));
      if (r.ev.kind == http2::event_kind::none) {
        p.take(r.consumed);
        break;
      }
      if (r.ev.stream == id) {
        if (r.ev.kind == http2::event_kind::headers)
          *status = r.ev.status;
        if (r.ev.kind == http2::event_kind::data)
          p.c.consume(id, r.ev.data.size());
        if (r.ev.kind == http2::event_kind::reset)
          *code = r.ev.code;
        ended = r.ev.end_stream || r.ev.kind == http2::event_kind::reset ||
                r.ev.kind == http2::event_kind::stream_error;
      }
      p.take(r.consumed);
    }
  }
}

task<void> flush_only(raw_peer& p, bool* ok) { *ok = co_await flush(p); }

} // namespace

TEST_CASE("h2 awaited: handlers of one connection run at once, each answered when its "
          "awaitable completes") {
  awaited_fixture<awaited_h> f;
  auto s = f.serve();
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  batch b({"/slow", "/slow", "/slow", "/slow", "/now", "/fast"});
  const instant start = f.w.now();
  REQUIRE(f.run(exchange(c, b.rq, b.rs, &b.ok)));
  CHECK(b.ok);
  // Four 500 ms waits at once, not one after another.
  CHECK(f.w.now() - start < milliseconds(700));
  CHECK_EQ(f.h.peak, 5); // /now ends within its call, before /fast's starts
  for (std::size_t i = 0; i < b.rs.size(); ++i) {
    CHECK_EQ(b.rs[i].status, 200);
    b.slots[i].r = b.rs[i];
    CHECK_EQ(b.slots[i].text(), "waited " + b.paths[i]);
  }
  CHECK_EQ(f.sstats.responses, 6u);
  REQUIRE(f.run(close(c)));
}

TEST_CASE("h2 awaited: a handler that runs past read_timeout is answered, the connection kept") {
  awaited_fixture<awaited_h> f;
  f.scfg.read_timeout = milliseconds(100); // the peer is silent while it waits
  auto s = f.serve();
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  batch b({"/slow"});
  REQUIRE(f.run(exchange(c, b.rq, b.rs, &b.ok)));
  CHECK(b.ok);
  CHECK_EQ(b.rs[0].status, 200);
  CHECK_EQ(f.sstats.timeouts, 0u);
  REQUIRE(f.run(close(c)));
}

TEST_CASE("h2 awaited: at most SETTINGS_MAX_CONCURRENT_STREAMS handlers run at once") {
  awaited_fixture<awaited_h> f;
  auto s = f.serve_with<http2::connection_storage<3>>();
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  batch first({"/fast"}); // the client learns the server's SETTINGS
  REQUIRE(f.run(exchange(c, first.rq, first.rs, &first.ok)));
  batch b({"/slow", "/slow", "/slow", "/slow", "/slow", "/slow"});
  const instant start = f.w.now();
  REQUIRE(f.run(exchange(c, b.rq, b.rs, &b.ok)));
  CHECK(b.ok);
  CHECK_EQ(f.h.peak, 3);
  CHECK(f.w.now() - start >= milliseconds(1000)); // two waves of three
  for (const auto& r : b.rs)
    CHECK_EQ(r.status, 200);
  CHECK_EQ(f.sstats.responses, 7u);
  REQUIRE(f.run(close(c)));
}

TEST_CASE("h2 awaited: a handler that throws from its await is answered 500 without what it "
          "wrote, and the connection goes on") {
  awaited_fixture<awaited_h> f;
  auto s = f.serve();
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  batch b({"/throw", "/fast"});
  REQUIRE(f.run(exchange(c, b.rq, b.rs, &b.ok)));
  CHECK_EQ(b.rs[0].status, 500);
  CHECK_EQ(b.rs[0].body_size, 0u);
  CHECK(head(b.rs[0]).find("x-leak") == std::string::npos);
  CHECK_EQ(b.rs[1].status, 200);
  CHECK_EQ(f.sstats.handler_failures, 1u);
  CHECK_EQ(f.h.failures, 1);
  REQUIRE(f.run(close(c)));
}

TEST_CASE("h2 awaited: a handler's failure_response answers its throw") {
  awaited_fixture<answering_h> f;
  auto s = f.serve();
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  batch b({"/throw"});
  REQUIRE(f.run(exchange(c, b.rq, b.rs, &b.ok)));
  CHECK_EQ(b.rs[0].status, 503);
  b.slots[0].r = b.rs[0];
  CHECK_EQ(b.slots[0].text(), "sorry");
  CHECK(head(b.rs[0]).find("x-leak") == std::string::npos);
  CHECK_EQ(f.sstats.handler_failures, 1u);
  REQUIRE(f.run(close(c)));
}

namespace {
struct no_memory_h {
  void operator()(const http::request&, http::response&) { throw std::bad_alloc(); }
};
} // namespace

TEST_CASE("h2 buffered: a handler's std::bad_alloc ends the program, with no answer to it") {
  CHECK(vtr::testing::panics_saying("out of memory: operator new", [] {
    fixture_t<no_memory_h> f;
    auto s = f.serve();
    client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
    batch b({"/"});
    (void)f.run(exchange(c, b.rq, b.rs, &b.ok));
  }));
}

TEST_CASE("h2 buffered: a handler that throws is answered 500 without what it wrote, and the "
          "connection goes on") {
  fixture_t<throwing_h> f;
  auto s = f.serve();
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  batch b({"/throw", "/fine"});
  REQUIRE(f.run(exchange(c, b.rq, b.rs, &b.ok)));
  CHECK_EQ(b.rs[0].status, 500);
  CHECK_EQ(b.rs[0].body_size, 0u);
  CHECK(head(b.rs[0]).find("x-leak") == std::string::npos);
  CHECK_EQ(b.rs[1].status, 200);
  CHECK_EQ(f.sstats.handler_failures, 1u);
  CHECK_EQ(f.h.failures, 1);
  REQUIRE(f.run(close(c)));
}

TEST_CASE("h2 awaited: a reset stream's handler is stopped and its response dropped") {
  awaited_fixture<awaited_h> f;
  auto s = f.serve();
  raw_peer p(s, http2::role::client);
  p.used += p.c.write_control(p.spare()); // the preface and SETTINGS
  const std::uint32_t watched = send_get(p, "/watch");
  bool ok = false;
  REQUIRE(f.run(flush_only(p, &ok)));
  REQUIRE(f.run_until([&] { return f.h.calls == 1; }, seconds(1)));
  p.c.reset(watched, http2::error_code::cancel);
  p.used += p.c.write_control(p.spare()); // the RST_STREAM before the next HEADERS
  const std::uint32_t next = send_get(p, "/fast");
  std::uint16_t status = 0;
  http2::error_code code{};
  const instant start = f.w.now();
  REQUIRE(f.run(await_stream(p, next, f.stop.token(), &status, &code)));
  CHECK_EQ(status, 200);
  CHECK(f.w.now() - start < seconds(1)); // not after the minute the handler would wait
  CHECK_EQ(f.h.stopped, 1);
  CHECK_EQ(f.sstats.responses, 1u); // /fast's alone
  REQUIRE(f.run_until([&] { return f.h.running == 0; }, seconds(1)));
  CHECK_EQ(f.sstats.protocol.resets_sent, 0u); // nothing written for the reset stream
}

TEST_CASE("h2 awaited: a new stream past the slots is refused while a reset stream's handler "
          "still holds one") {
  awaited_fixture<awaited_h> f;
  auto s = f.serve_with<http2::connection_storage<1>>();
  raw_peer p(s, http2::role::client);
  p.used += p.c.write_control(p.spare());
  const std::uint32_t deaf = send_get(p, "/deaf"); // ignores its stop for 200 ms
  bool ok = false;
  REQUIRE(f.run(flush_only(p, &ok)));
  REQUIRE(f.run_until([&] { return f.h.calls == 1; }, seconds(1)));
  p.c.reset(deaf, http2::error_code::cancel);
  p.used += p.c.write_control(p.spare()); // the RST_STREAM before the next HEADERS
  const std::uint32_t refused = send_get(p, "/fast");
  std::uint16_t status = 0;
  http2::error_code code{};
  REQUIRE(f.run(await_stream(p, refused, f.stop.token(), &status, &code)));
  CHECK_EQ(status, 0);
  CHECK(code == http2::error_code::refused_stream);
  CHECK_EQ(f.sstats.refused_no_slot, 1u);
  CHECK_EQ(f.sstats.protocol.streams_refused, 0u); // the core had a slot: the handler did not
  REQUIRE(f.run_until([&] { return f.h.running == 0; }, seconds(1)));
  const std::uint32_t after = send_get(p, "/fast");
  status = 0;
  REQUIRE(f.run(await_stream(p, after, f.stop.token(), &status, &code)));
  CHECK_EQ(status, 200);
  CHECK_EQ(f.sstats.responses, 1u);
}

TEST_CASE("h2 awaited: stopping the server stops a running handler, answers it and ends the "
          "connection") {
  awaited_fixture<awaited_h> f;
  auto s = f.serve();
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  batch b({"/watch"});
  f.ex.spawn(exchange(c, b.rq, b.rs, &b.ok));
  REQUIRE(f.run_until([&] { return f.h.calls == 1; }, seconds(1)));
  const instant start = f.w.now();
  f.stop.request_cancel();
  REQUIRE(f.run_until([&] { return b.rs[0].status != 0; }, seconds(5)));
  CHECK(f.w.now() - start < milliseconds(100)); // not the handler's minute
  CHECK_EQ(b.rs[0].status, 200);
  CHECK_EQ(f.h.stopped, 1);
  REQUIRE(f.run_until([&] { return f.ex.stats().live_tasks == 0; }, seconds(5)));
  CHECK_EQ(f.sstats.active, 0u);
}

TEST_CASE("h2 awaited: the peer closing its connection stops a running handler") {
  awaited_fixture<awaited_h> f;
  auto s = f.serve();
  raw_peer p(s, http2::role::client);
  p.used += p.c.write_control(p.spare());
  (void)send_get(p, "/watch");
  bool ok = false;
  REQUIRE(f.run(flush_only(p, &ok)));
  REQUIRE(f.run_until([&] { return f.h.calls == 1; }, seconds(1)));
  const instant start = f.w.now();
  s.close();
  REQUIRE(f.run_until([&] { return f.sstats.active == 0; }, seconds(5)));
  CHECK(f.w.now() - start < seconds(2)); // the close's linger, not the handler's minute
  CHECK_EQ(f.h.stopped, 1);
  CHECK_EQ(f.sstats.responses, 0u);
}

namespace {
constexpr auto alt_svc =
    http::prepare([] { return std::array{http::field{"Alt-Svc", "h2=\":443\"; ma=86400"}}; });

// throwing_h with the host's fields (http::fielded_handler).
struct fielded_h : throwing_h {
  http::prepared_view fields = alt_svc.view();
  [[nodiscard]] http::prepared_view always_fields() const noexcept { return fields; }
};
} // namespace

TEST_CASE("h2: a handler's always_fields go on every response, error answers included") {
  fixture_t<fielded_h> f;
  f.scfg.limits.max_body = 10;
  auto s = f.serve();
  client_t c(s, f.ex, f.client_pool, f.ccfg, f.cstats);
  const std::string big(100, 'b');
  const http2::client_request rq[] = {
      {.authority = "a", .path = "/fine"},
      {.method = "POST", .authority = "a", .path = "/fine", .body = as_bytes(big)}, // 413
      {.authority = "a", .path = "/throw"}};                                        // 500
  std::vector<slot> sl(3);
  std::vector<http2::client_response> rs;
  for (auto& x : sl)
    rs.push_back(x.r);
  bool ok = false;
  REQUIRE(f.run(exchange(c, rq, rs, &ok)));
  CHECK_EQ(rs[0].status, 200);
  CHECK_EQ(rs[1].status, 413);
  CHECK_EQ(rs[2].status, 500);
  for (const auto& r : rs)
    CHECK(head(r).find("alt-svc: h2=\":443\"; ma=86400\n") != std::string::npos);
  REQUIRE(f.run(close(c)));
}

TEST_CASE("h2: a handler whose always_fields hold a status line, Server or Content-Type is "
          "refused, the connection closed at once") {
  static constexpr auto with_server =
      http::prepare([] { return std::array{http::field{"Server", "x"}}; });
  static constexpr auto with_type =
      http::prepare([] { return std::array{http::field{"Content-Type", "text/plain"}}; });
  static constexpr auto with_status =
      http::prepare_response<200>([] { return std::array{http::field{"X-A", "1"}}; });
  std::uint64_t refused = 0;
  for (const http::prepared_view bad : {with_server.view(), with_type.view(), with_status.view()}) {
    fixture_t<fielded_h> f;
    f.h.fields = bad;
    auto s = f.serve();
    REQUIRE(
        f.run_until([&] { return f.sstats.connections == 1 && f.sstats.active == 0; }, seconds(1)));
    CHECK_EQ(f.sstats.responses, 0u);
    refused += f.sstats.invalid_config;
  }
  CHECK_EQ(refused, 3u);
}
