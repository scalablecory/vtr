// A connection's task that is destroyed while it reads: the system may write into the read's
// memory until the read has ended, as io_uring does (io/concepts.hpp: "Destroying a suspended
// awaiter abandons the operation"). So the connection's buffer goes back to its pool only then,
// in each of the ways in which a connection reads. Over a stream that keeps an abandoned read's
// lease until the test gives it back.
#include "http_fixture.hpp"
#include <coroutine>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vtr/testing/testing.hpp>

namespace {

// What the client has sent, and what the system has of ours.
struct wire {
  std::string_view comes;            // each read takes all of it; then reads wait
  lease kept;                        // an abandoned read's
  bool reading = false;              // a read waits
  std::string went;                  // what was written
  std::coroutine_handle<> waits;     // the read's caller
  io::result<std::size_t> ended{0u}; // the waiting read's result, once `waits` is resumed
};

class keeping_stream {
public:
  explicit keeping_stream(wire& of) noexcept : wire_(&of) {}

  struct read_op {
    wire* of;
    lease room;
    bool suspended = false;
    read_op(wire& w, lease into) noexcept : of(&w), room(std::move(into)) {}
    read_op(const read_op&) = delete;
    ~read_op() {
      if (suspended) {
        of->reading = false;
        of->kept = std::move(room);
      }
    }
    bool await_ready() const noexcept { return !of->comes.empty(); }
    void await_suspend(std::coroutine_handle<> h) noexcept {
      of->reading = suspended = true;
      of->waits = h;
    }
    io::completion<std::size_t> await_resume() noexcept {
      if (std::exchange(suspended, false)) {
        of->reading = false;
        return {of->ended, std::move(room)};
      }
      const std::size_t size = std::min<std::size_t>(of->comes.size(), room.tailroom());
      std::memcpy(room.append(size).data(), of->comes.data(), size);
      of->comes.remove_prefix(size);
      return {size, std::move(room)};
    }
  };
  struct write_op {
    wire* of;
    lease bytes;
    bool await_ready() const noexcept { return true; }
    void await_suspend(std::coroutine_handle<>) const noexcept {}
    io::completion<std::size_t> await_resume() noexcept {
      const auto all = bytes.bytes();
      of->went.append(reinterpret_cast<const char*>(all.data()), all.size());
      return {all.size(), std::move(bytes)};
    }
  };
  read_op read(lease room, io::cancel_token = {}) { return {*wire_, std::move(room)}; }
  write_op write(lease bytes, io::cancel_token = {}, io::write_mode = io::write) {
    return {wire_, std::move(bytes)};
  }
  io::result<void> shutdown_write() { return {}; }
  void close() noexcept {}

private:
  wire* wire_;
};
static_assert(io::byte_stream<keeping_stream>);

struct plain_h {
  void operator()(const http::request&, http::response& rs) { (void)rs.write("plain"); }
};
// Waits for good; a body is read first.
struct waiting_h {
  exec::executor* ex = nullptr;
  task<void> operator()(const http::request&, http::response&) {
    (void)co_await ex->sleep_for(seconds(60));
  }
};
struct pulling_h {
  static constexpr bool pulls_body = true;
  exec::executor* ex = nullptr;
  task<void> operator()(const http::request& rq, http::response&) {
    while (rq.streamed_body() != nullptr) {
      const auto piece = co_await rq.streamed_body()->read();
      if (!piece || piece->empty())
        break;
    }
    (void)co_await ex->sleep_for(seconds(60));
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
    (void)co_await ex->sleep_for(seconds(60));
  }
};

constexpr std::string_view get = "GET / HTTP/1.1\r\nHost: a\r\n\r\n";
constexpr std::string_view half = "POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 9\r\n\r\nabcd";
constexpr std::string_view last = "GET / HTTP/1.1\r\nHost: a\r\nConnection: close\r\n\r\n";

// The connection reads behind `request`, its task is destroyed, and the system writes on.
template <class Handler>
void check_kept(std::string_view request) {
  simulated_world world;
  fixed_buffer_pool<16384, 1> conn_pool;
  fixed_buffer_pool<4096, 4> resp_pool;
  http::server_config cfg;
  http::server_stats stats;
  alloc::arena_memory memory;
  Handler handler;
  if constexpr (requires { handler.ex; })
    handler.ex = &world.ex;
  frame_set frames;
  wire on;
  on.comes = request;
  {
    auto serving = http::serve_connection(keeping_stream(on), world.ex, conn_pool, resp_pool,
                                          handler, cfg, stats, io::cancel_token{}, frames, memory);
    serving.handle().resume();
    REQUIRE(on.reading);
    CHECK(conn_pool.try_acquire().empty());
  }
  REQUIRE(!on.kept.empty());
  CHECK(conn_pool.try_acquire().empty()); // no other connection's, while the system has it
  const auto room = on.kept.spare();
  std::memset(room.data(), 0xee, room.size()); // on linux-asan: it is memory still
  on.kept.reset();
  CHECK(!conn_pool.try_acquire().empty());
  CHECK_EQ(frames.in_use(), 0u);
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
