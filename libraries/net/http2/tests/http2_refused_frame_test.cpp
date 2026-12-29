// The HTTP/2 server when a frame that it needs is refused (server_connection::run's contract), at
// each step of a connection in turn: its handlers are stopped and awaited before it ends, the
// connection is closed and counted, and serve_connection's own count goes back.
#include "adapter_fixture.hpp"
#include <cstring>
#include <string_view>
#include <vtr/allocators/testing/refuse_nth.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/testing/testing.hpp>

using namespace http2_twin;

namespace {

// Waits a minute, or until it is told to stop, and takes 5 ms more in any case.
struct waits_h {
  exec::executor* ex = nullptr;
  int running = 0, stopped = 0;
  task<void> operator()(const http::request& rq, http::response& rs) {
    ++running;
    const auto slept = co_await ex->sleep_for(seconds(60), rq.stop());
    stopped += slept.has_value() ? 0 : 1;
    (void)co_await ex->sleep_for(milliseconds(5));
    (void)rs.write("waited");
    --running;
  }
};

// Two pieces, the second left to the end that the server writes for the handler.
struct writes_h {
  task<void> stream(const http::request_head&, auto&, auto& out) {
    (void)co_await out.write("one");
    (void)co_await out.flush();
    (void)co_await out.write("two");
  }
};

// Writes what `p` has, after a millisecond: begun before the refusal, it needs no block then.
task<void> send_soon(exec::executor& ex, raw_peer& p) {
  (void)co_await ex.sleep_for(milliseconds(1));
  lease bytes = lease::borrow(std::span(p.out.data(), p.used));
  bytes.commit(static_cast<std::uint32_t>(p.used));
  const std::size_t all = std::exchange(p.used, 0);
  const auto sent = co_await p.stream->write(std::move(bytes), {});
  CHECK(sent.status.has_value());
  CHECK_EQ(sent.status.value_or(0), all);
}

void ask_for(raw_peer& p, std::string_view path) {
  const http::field pseudo[] = {
      {":method", "GET"}, {":scheme", "http"}, {":path", path}, {":authority", "h"}};
  std::uint32_t id = 0;
  p.used += p.c.write_control(p.spare());
  const auto written = p.c.write_request({pseudo, {}, {}}, true, p.spare(), id);
  REQUIRE(written.has_value());
  p.used += *written;
}
void add_ping(raw_peer& p) {
  static constexpr unsigned char frame[] = {0, 0, 8, 6, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8};
  std::memcpy(p.spare().data(), frame, sizeof frame);
  p.used += sizeof frame;
}

} // namespace

TEST_CASE("h2 refused frame: a connection that gets none stops its handlers and awaits them") {
  bool more = true;
  std::uint64_t ended = 0;
  for (std::size_t n = 1; more; ++n) {
    REQUIRE(n < 100u);
    fixture_t<waits_h> f;
    f.h.ex = &f.ex;
    auto s = f.serve();
    raw_peer p(s, http2::role::client);
    ask_for(p, "/wait");
    REQUIRE(f.run(send_soon(f.ex, p)));
    REQUIRE(f.run_until([&] { return f.h.running == 1; }, seconds(1)));
    add_ping(p);
    start_detached(send_soon(f.ex, p));
    {
      refused_frames::refuse_nth refusal(n);
      (void)f.run_until([&] { return f.sstats.active == 0; }, seconds(1));
      more = refusal.refused() != 0;
    }
    CHECK_EQ(f.sstats.active + f.sstats.frame_refusals, 1u);
    if (f.sstats.active == 0) {
      CHECK_EQ(f.h.running, 0);
      CHECK_EQ(f.h.stopped, 1);
      ++ended;
    }
  }
  CHECK(ended >= 1u); // GCC: a write's frame and a read's; Clang makes one of them
}

TEST_CASE("h2 refused frame: the client hears of it before the handlers have ended") {
  fixture_t<waits_h> f;
  f.h.ex = &f.ex;
  auto s = f.serve();
  raw_peer p(s, http2::role::client);
  ask_for(p, "/wait");
  REQUIRE(f.run(send_soon(f.ex, p)));
  REQUIRE(f.run_until([&] { return f.h.running == 1; }, seconds(1)));
  struct listener {
    static task<void> until_the_end(raw_peer& p, bool* ended) {
      while (co_await read_some(p, {}))
        p.have = 0;
      *ended = true;
    }
  };
  bool ended = false;
  start_detached(listener::until_the_end(p, &ended));
  (void)f.run_until([] { return false; }, milliseconds(100)); // it has read what there is
  add_ping(p);
  start_detached(send_soon(f.ex, p));
  int running = 0;
  {
    refused_frames::refuse_nth refusal(1, refused_frames::refuse_nth::every_later);
    // The listener waits already, and needs its next frame only after the end.
    REQUIRE(f.run_until([&] { return ended || f.sstats.active == 0; }, seconds(1)));
    running = f.h.running;
  }
  CHECK(ended);
  CHECK_EQ(running, 1);
  REQUIRE(f.run_until([&] { return f.sstats.active == 0; }, seconds(1)));
  CHECK_EQ(f.h.running, 0);
}

TEST_CASE("h2 refused frame: a goodbye that gets none closes the connection, counted") {
  bool more = true;
  std::uint64_t refused = 0;
  for (std::size_t n = 1; more; ++n) {
    REQUIRE(n < 100u);
    fixture_t<waits_h> f;
    f.h.ex = &f.ex;
    f.scfg.idle_timeout = seconds(1);
    auto s = f.serve();
    raw_peer p(s, http2::role::client);
    p.used += p.c.write_control(p.spare());
    REQUIRE(f.run(send_soon(f.ex, p)));
    (void)f.run_until([] { return false; }, milliseconds(500)); // it waits for a request
    {
      refused_frames::refuse_nth refusal(n);
      REQUIRE(f.run_until([&] { return f.sstats.active == 0; }, seconds(5)));
      more = refusal.refused() != 0;
    }
    CHECK_EQ(f.sstats.frame_refusals, more ? 1u : 0u);
    refused += f.sstats.frame_refusals;
  }
  CHECK(refused >= 1u); // finish(), and what it awaits where that has a frame of its own
}

TEST_CASE("h2 refused frame: a streamed response whose end gets none is a reset or a 503") {
  bool more = true;
  std::uint64_t without = 0;
  for (std::size_t n = 1; more; ++n) {
    REQUIRE(n < 100u);
    fixture_t<writes_h> f;
    auto s = f.serve();
    raw_peer p(s, http2::role::client);
    ask_for(p, "/");
    start_detached(send_soon(f.ex, p));
    {
      refused_frames::refuse_nth refusal(n);
      (void)f.run_until([] { return false; }, seconds(1));
      more = refusal.refused() != 0;
    }
    without += f.sstats.no_frame;
    CHECK_EQ(f.sstats.active + f.sstats.frame_refusals, 1u);
    if (!more)
      CHECK_EQ(f.sstats.responses, 1u);
  }
  CHECK(without >= 1u); // GCC: the task's own frame, and those behind the handler's end
}
