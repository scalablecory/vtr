// The HTTP/2 server when a frame that it needs is refused (server_connection::run's contract), at
// each step of a connection in turn: its handlers are stopped and awaited before it ends, the
// connection is closed and counted, and serve_connection's own count goes back.
#include "adapter_fixture.hpp"
#include "holding_stream.hpp"
#include <algorithm>
#include <cstring>
#include <optional>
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

// Returns at a point where the next frame anybody asks for is refused: the one of the end that
// the server writes for it.
struct leaves_h {
  bool begins; // whether the client has the head by then
  std::optional<refused_frames::refuse_nth> refusal{};
  task<void> stream(const http::request_head&, auto&, auto& out) {
    if (begins) {
      (void)co_await out.write("one");
      (void)co_await out.flush();
    }
    refusal.emplace(1);
  }
};
// Once told to stop, it takes the blocks that ended frames gave back, clears them and gives up on
// its response: who still points into one of those frames writes there.
struct aborts_h {
  exec::executor* ex = nullptr;
  int running = 0, touched = 0;
  task<void> stream(const http::request_head&, auto&, auto& out) {
    ++running;
    (void)co_await ex->sleep_for(seconds(60), out.stop());
    alloc::default_pool pool;
    std::vector<std::span<std::byte>> blocks;
    for (std::size_t size = 128; size <= 8192; size += 128)
      for (int i = 0; i < 4; ++i)
        if (void* at = pool.allocate(size, 16)) {
          blocks.emplace_back(static_cast<std::byte*>(at), size);
          std::memset(at, 0, size);
        }
    out.abort();
    for (const std::span<std::byte> one : blocks) {
      touched += std::ranges::any_of(one, [](std::byte b) { return b != std::byte{0}; }) ? 1 : 0;
      pool.deallocate(one.data(), one.size(), 16);
    }
    --running;
  }
};
// How many frames of `type` the client `p` was sent.
int how_many(const raw_peer& p, http2::frame_type type) {
  int found = 0;
  const auto octet = [&](std::size_t at) { return std::to_integer<std::size_t>(p.in[at]); };
  for (std::size_t at = 0; at + 9 <= p.have;
       at += 9 + (octet(at) << 16 | octet(at + 1) << 8 | octet(at + 2)))
    found += octet(at + 3) == static_cast<std::size_t>(type) ? 1 : 0;
  return found;
}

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

// Reads what has come to `p`.
task<void> read_all(raw_peer& p) {
  const bool more = co_await read_some(p, {});
  CHECK(more);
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

// A stream whose reads need a frame of their own, as TLS's: one is refused when `*short_of` says
// so.
struct framed_reads : sim::legacy::stream {
  framed_reads(sim::legacy::stream under, const bool* when)
      : sim::legacy::stream(std::move(under)), short_of(when) {}
  auto read(lease buffer, io::cancel_token stop = {}) {
    if (*short_of)
      raise<out_of_space>(errc::no_buffer_space);
    return sim::legacy::stream::read(std::move(buffer), stop);
  }
  const bool* short_of;
};

// A connection over a stream whose writes need a frame of their own, as TLS's: Clang gives the
// connection's own steps none, so that nothing else of it could be refused.
struct with_layer {
  layer_log layer; // outlives the fixture, whose end the connection's last write belongs to
};
template <class H>
struct framed_twin : with_layer, fixture_t<H> {
  sim::legacy::stream serve() {
    this->layer.clock = &this->w;
    auto [client, server] = sim::legacy::make_stream_pair(this->b, this->stream_cfg);
    this->ex.spawn(http2::serve_connection(holding_stream(std::move(server), this->layer), this->ex,
                                           this->conn_pool, this->resp_pool, this->h, this->scfg,
                                           this->sstats, this->stop.token()));
    return std::move(client);
  }
};

} // namespace

TEST_CASE("h2 refused frame: a handler that goes on after a read was refused wakes nobody") {
  fixture_t<aborts_h> f;
  f.h.ex = &f.ex;
  bool short_of = false;
  auto [client, server] = sim::legacy::make_stream_pair(f.b, f.stream_cfg);
  f.ex.spawn(http2::serve_connection(framed_reads(std::move(server), &short_of), f.ex, f.conn_pool,
                                     f.resp_pool, f.h, f.scfg, f.sstats, f.stop.token()));
  raw_peer p(client, http2::role::client);
  ask_for(p, "/wait");
  REQUIRE(f.run(send_soon(f.ex, p)));
  REQUIRE(f.run_until([&] { return f.h.running == 1; }, seconds(1)));
  short_of = true;
  add_ping(p);
  REQUIRE(f.run(send_soon(f.ex, p)));
  REQUIRE(f.run_until([&] { return f.sstats.active == 0; }, seconds(1)));
  CHECK_EQ(f.h.running, 0);
  CHECK_EQ(f.h.touched, 0);
  CHECK_EQ(f.sstats.frame_refusals, 1u);
}

TEST_CASE("h2 refused frame: a connection that gets none stops its handlers and awaits them") {
  bool more = true;
  std::uint64_t ended = 0;
  for (std::size_t n = 1; more; ++n) {
    REQUIRE(n < 100u);
    framed_twin<waits_h> f;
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
  CHECK(ended >= 1u); // the write's frame; GCC has the connection's own too
}

TEST_CASE("h2 refused frame: the client hears of it before the handlers have ended") {
  framed_twin<waits_h> f;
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
    framed_twin<waits_h> f;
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

TEST_CASE("h2 refused frame: a handler's end without one is a reset, or a 503 before the head") {
  for (const bool begins : {false, true}) {
    fixture_t<leaves_h> f;
    f.h.begins = begins;
    auto s = f.serve();
    raw_peer p(s, http2::role::client);
    ask_for(p, "/");
    REQUIRE(f.run(send_soon(f.ex, p)));
    (void)f.run_until([] { return false; }, seconds(1));
    REQUIRE(f.h.refusal.has_value());
    const std::uint64_t refused = f.h.refusal->refused();
    f.h.refusal.reset();
#ifdef __clang__ // may make the end one with its caller, so that another frame is refused, or none
    if (f.sstats.no_frame == 0)
      continue;
#endif
    CHECK_EQ(refused, 1u);
    CHECK_EQ(f.sstats.no_frame, 1u);
    CHECK_EQ(f.sstats.frame_refusals, 0u);
    REQUIRE(f.run(read_all(p)));
    CHECK_EQ(how_many(p, http2::frame_type::headers), 1);
    CHECK_EQ(how_many(p, http2::frame_type::rst_stream), begins ? 1 : 0);
    CHECK_EQ(f.sstats.active, 1u);
  }
}

TEST_CASE("h2 refused frame: a streamed response is told of at each frame that it asks for") {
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
