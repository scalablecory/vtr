// A connection's task that is destroyed while it reads: the system may write into the read's
// memory until the read has ended, as io_uring does (io/concepts.hpp: "Destroying a suspended
// awaiter abandons the operation"). So the connection's buffer goes back to its pool only then,
// in each of the ways in which a connection reads. Over a stream that keeps an abandoned read's
// lease until the test gives it back.
#include "http_fixture.hpp"
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vtr/io/testing/keeping_stream.hpp>
#include <vtr/testing/testing.hpp>

namespace {

using io::testing::keeping_stream;
using io::testing::keeping_wire;

struct plain_h {
  void operator()(const http::request&, http::response& rs) { (void)rs.write("plain"); }
};
// Waits for long; a body is read first.
struct waiting_h {
  exec::executor* ex = nullptr;
  duration wait = seconds(60);
  task<void> operator()(const http::request&, http::response&) {
    (void)co_await ex->sleep_for(wait);
  }
};
struct pulling_h {
  static constexpr bool pulls_body = true;
  exec::executor* ex = nullptr;
  duration wait = seconds(60);
  task<void> operator()(const http::request& rq, http::response&) {
    while (rq.streamed_body() != nullptr) {
      const auto piece = co_await rq.streamed_body()->read();
      if (!piece || piece->empty())
        break;
    }
    (void)co_await ex->sleep_for(wait);
  }
};
struct streaming_h {
  template <class Body, class Out>
  task<void> stream(const http::request_head&, Body& body, Out&) {
    for (;;) {
      const auto piece = co_await body.read();
      if (!piece || piece->empty())
        break;
    }
  }
};
struct mixed_h : waiting_h {
  using waiting_h::operator();
  bool streams(const http::request_head&) const noexcept { return true; }
  template <class Body, class Out>
  task<void> stream(const http::request_head&, Body&, Out&) {
    (void)co_await ex->sleep_for(wait);
  }
};

constexpr std::string_view get = "GET / HTTP/1.1\r\nHost: a\r\n\r\n";
constexpr std::string_view half = "POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 9\r\n\r\nabcd";
constexpr std::string_view last = "GET / HTTP/1.1\r\nHost: a\r\nConnection: close\r\n\r\n";

// One connection over a keeping stream, and all that it takes its memory from.
template <class Handler>
struct one_connection {
  simulated_world world;
  fixed_buffer_pool<16384, 1> conn_pool;
  fixed_buffer_pool<4096, 1> resp_pool;
  http::server_config cfg;
  http::server_stats stats;
  alloc::arena_memory memory;
  Handler handler;
  frame_set frames;
  io::cancel_source stop;
  keeping_wire on;
  std::optional<task<void>> serving;

  explicit one_connection(std::string_view request) {
    on.comes = request;
    if constexpr (requires { handler.ex; })
      handler.ex = &world.ex;
  }
  void begin() {
    serving.emplace(http::serve_connection(keeping_stream(on), world.ex, conn_pool, resp_pool,
                                           handler, cfg, stats, stop.token(), frames, memory));
    serving->handle().resume();
  }
  [[nodiscard]] bool ended() const { return serving->handle().done(); }
  void run_for(duration limit) {
    const instant end = world.w.now() + limit;
    while (!ended() && world.w.now() < end) {
      (void)world.run_until([&] { return ended() || on.poll(); }, milliseconds(1));
      world.w.wait(std::min(end, world.w.now() + milliseconds(1)));
    }
  }
  // The task has gone with a read under way, whose memory the system writes on.
  void check_kept() {
    REQUIRE(!on.kept.empty());
    CHECK(conn_pool.try_acquire().empty()); // no other connection's, while the system has it
    const auto room = on.kept.spare();
    std::memset(room.data(), 0xee, room.size()); // on linux-asan: it is memory still
    on.kept.reset();
    check_all_back();
  }
  void check_all_back() {
    CHECK(!conn_pool.try_acquire().empty());
    CHECK(!resp_pool.try_acquire().empty());
    CHECK_EQ(frames.in_use(), 0u);
  }
};

// The connection reads behind `request`, its task is destroyed, and the system writes on.
template <class Handler>
void check_kept(std::string_view request) {
  one_connection<Handler> one(request);
  one.begin();
  REQUIRE(one.on.reading);
  CHECK(one.conn_pool.try_acquire().empty());
  one.serving.reset();
  one.check_kept();
}

// The same with each block that the connection asks for refused in its turn, the one for the read's
// owner among them. Returns how many of the refusals left a read to the system.
template <class Handler>
unsigned each_refused(std::string_view request) {
  unsigned left = 0;
  for (std::size_t nth = 0;; ++nth) {
    REQUIRE(nth < 100);
    one_connection<Handler> one(request);
    if constexpr (requires { one.handler.wait; })
      one.handler.wait = milliseconds(5);
    one.frames.refuse_after = nth;
    one.frames.refusals = 1;
    try {
      one.begin();
      one.run_for(milliseconds(20));
    } catch (const vtr::out_of_space&) { // the connection's own frame
    }
    const bool refused = one.frames.refused != 0;
    const bool by_refusal = refused && one.serving && one.ended();
    one.serving.reset();
    left += by_refusal && !one.on.kept.empty() ? 1 : 0;
    if (one.on.kept.empty())
      one.check_all_back();
    else
      one.check_kept();
    if (!refused)
      return left;
  }
}

// Gives up a read of the body, and then returns or reads again.
template <bool Mixed>
struct abandoning_h {
  exec::executor* ex = nullptr;
  io::cancel_source* stops = nullptr; // requested in between
  duration late{};                    // how long the read that is given up had
  duration rest{};                    // how long the handler waits after that
  bool again = false;
  std::optional<io::error> got;

  template <class Body, class Out>
  task<void> stream(const http::request_head&, Body& body, Out&) {
    (void)co_await body.read(); // what has come
    {
      auto given_up = body.read();
      given_up.handle().resume();
      if (late != duration{})
        (void)co_await ex->sleep_for(late);
    }
    if (rest != duration{})
      (void)co_await ex->sleep_for(rest);
    if (stops != nullptr)
      stops->request_cancel();
    if (again)
      if (const auto piece = co_await body.read(); !piece)
        got = piece.error();
  }
  bool streams(const http::request_head&) const noexcept
    requires Mixed
  {
    return true;
  }
  task<void> operator()(const http::request&, http::response&)
    requires Mixed
  {
    co_return;
  }
};

template <bool Mixed>
void check_given_up(bool again, bool stops) {
  one_connection<abandoning_h<Mixed>> one(half);
  one.cfg.linger = {};
  one.handler.again = again;
  one.handler.late = milliseconds(Mixed ? 2 : 0); // (its watch ends first)
  if (stops)
    one.handler.stops = &one.stop;
  one.begin();
  one.run_for(milliseconds(5));
  CHECK(one.ended()); // this connection alone
  if (again)
    CHECK(one.handler.got == (stops ? io::error::canceled : io::error::connection_reset));
  one.serving.reset();
  one.check_kept();
}

// Writes its answer in pieces.
struct writing_h {
  template <class Body, class Out>
  task<void> stream(const http::request_head&, Body&, Out& out) {
    (void)co_await out.write(std::string_view("part"));
    (void)co_await out.flush();
  }
};

template <class Handler>
void check_write_kept(std::string_view text) {
  one_connection<Handler> one(get);
  one.on.writes_wait = true;
  one.begin();
  REQUIRE(one.on.writing);
  one.serving.reset();
  REQUIRE(!one.on.kept_write.empty());
  CHECK(one.resp_pool.try_acquire().empty()); // the system reads it
  const auto bytes = one.on.kept_write.bytes();
  const std::string_view sent(reinterpret_cast<const char*>(bytes.data()), bytes.size());
  CHECK(sent.starts_with("HTTP/1.1 200"));
  CHECK(sent.find(text) != sent.npos);
  one.on.kept_write.reset();
  one.on.kept.reset(); // (a mixed handler's watch)
  one.check_all_back();
}

} // namespace

TEST_CASE("http abandoned read: a quiet connection's buffer stays away from its pool") {
  check_kept<plain_h>({});
  check_kept<plain_h>(get);
}
TEST_CASE("http abandoned read: the watch beside a waiting handler keeps the buffer") {
  check_kept<waiting_h>(get);
  check_kept<pulling_h>(get);
  check_kept<mixed_h>(get);
}
TEST_CASE("http abandoned read: a body's reader keeps the buffer") {
  check_kept<plain_h>(half);
  check_kept<waiting_h>(half);
  check_kept<pulling_h>(half);
  check_kept<streaming_h>(half);
  check_kept<mixed_h>(half);
}
TEST_CASE("http abandoned read: the linger behind a last answer keeps the buffer") {
  check_kept<plain_h>(last);
}
TEST_CASE("http abandoned read: a connection that a refused block ends, the owner's too, keeps the "
          "buffer for its read") {
  // The frame that ends the watch is refused, and the watch still reads. Clang has none there.
  const unsigned waiting = each_refused<waiting_h>(get), mixed = each_refused<mixed_h>(get);
  if (!vtr::testing::elides_awaited_frames) {
    CHECK(waiting > 0);
    CHECK(mixed > 0);
  }
  (void)each_refused<pulling_h>(get);
  for (const std::string_view request : {get, half, last}) {
    (void)each_refused<plain_h>(request);
    (void)each_refused<streaming_h>(request);
  }
}
TEST_CASE("http abandoned read: a handler that gives up a read of the body ends its connection "
          "and nothing else") {
  for (const bool again : {false, true})
    for (const bool stops : {false, true}) {
      check_given_up<false>(again, stops);
      check_given_up<true>(again, stops);
    }
}
TEST_CASE("http abandoned read: a body's read that is given up while the watch still ends loses "
          "nothing") {
  one_connection<abandoning_h<true>> one(half);
  one.handler.again = true;
  one.handler.rest = milliseconds(2); // in which the watch ends, with nobody there
  one.begin();
  one.run_for(milliseconds(5));
  REQUIRE(one.on.reading); // the next read, for the rest
  CHECK(!one.handler.got.has_value());
  one.serving.reset();
  one.check_kept();
}
TEST_CASE("http abandoned read: a write under way keeps an answer's buffer") {
  check_write_kept<plain_h>("plain");
  check_write_kept<writing_h>("part");
}
