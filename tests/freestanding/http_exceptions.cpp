// The HTTP server's handler boundary (decision 0096 items 19 and 21) in a no-OS image, on
// the in-tree unwinder and C++ runtime: http::connection over scripted byte streams
// (io::testing::scripted_stream), driven by an executor over a stepped clock. Every case
// prints a line the QEMU test expects and checks that the core's exception pool ends
// empty.
//
// Cases:
// - early: five connections' streaming handlers, more than the core's four exception
//   slots, are suspended at once, then each throws before its head: each is answered 500
//   with an empty body. Inside the server's catch (on_failure) the pool holds two slots,
//   the exception and the rethrow's dependent record, however many connections fail:
//   nothing is held across a suspension, so the pool bounds the depth of one failure, not
//   the number of connections failing;
// - late: a streaming handler throws after its head and part of its body went out: the
//   stream is aborted, with no last chunk;
// - buffered: a buffered handler throws (one slot in the catch: no rethrow), is answered
//   500, and the connection serves its next request.
#include <cstddef>
#include <cstring>
#include <exception>
#include <new>
#include <string_view>

#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/cxxabi/abi.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/http/server.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/io/testing/scripted_stream.hpp>
#include <vtr/platform/platform.hpp>

namespace {

using vtr::task;
using vtr::time::duration;
using vtr::time::instant;
using vtr::time::milliseconds;
// The old form while http is not converted (until 13j's E9).
using stream_type = vtr::io::legacy_stream<vtr::io::testing::scripted_stream<false, 2048>>;

std::size_t pool_in_use() noexcept { return vtr::cxxabi::this_core_state().pool.in_use(); }

constexpr std::size_t early_count = 5; // past the pool's slots
constexpr std::size_t late_index = early_count, buffered_first = early_count + 1;

// The streams and buffer pools, too large for the stack. Built in place by app_main and
// never destroyed: a global with a destructor would need hosted static initialization.
struct image_state {
  stream_type streams[early_count + 3];
  vtr::fixed_buffer_pool<4096, 8> conn_pool;
  vtr::fixed_buffer_pool<2048, 16> resp_pool;
};
alignas(image_state) std::byte state_storage[sizeof(image_state)];
image_state* state = nullptr;

// A clock the loop steps to each deadline: the image runs in no real time. Polling
// completes the scripted streams' operations.
struct step_clock {
  instant at{};
  [[nodiscard]] instant now() const noexcept { return at; }
};
struct step_source {
  step_clock* clock;
  bool poll() noexcept {
    bool any = false;
    for (stream_type& s : state->streams)
      any = s.poll() || any;
    return any;
  }
  void wait(instant deadline) noexcept {
    if (deadline.ns == instant{}.ns + duration::max().ns)
      vtr::panic("http exceptions: the loop waits with no timer armed");
    clock->at = deadline;
  }
};

struct env {
  step_clock clock;
  step_source source{&clock};
  vtr::exec::executor ex{vtr::time::clock_ref(clock)};
};

// What the server's catch saw: the calls, and the most pool slots in use inside it.
struct failures_seen {
  int calls = 0;
  std::size_t peak_slots = 0;
  void note() noexcept {
    ++calls;
    if (pool_in_use() > peak_slots)
      peak_slots = pool_in_use();
  }
};

// Every handler first sleeps, so all the connections are inside their handlers at once.
struct streaming_thrower {
  vtr::exec::executor* ex;
  failures_seen seen;
  task<void> stream(const vtr::http::request_head& head, auto& body, auto& out) {
    (void)body;
    (void)co_await ex->sleep_for(milliseconds(1));
    if (head.target == "/late") {
      (void)co_await out.write("partial ");
      (void)co_await out.flush();
    }
    vtr::raise<vtr::io_failure>(vtr::errc::io_failure);
  }
  void on_failure(const vtr::http::request_head&, const std::exception*) noexcept { seen.note(); }
};

struct buffered_thrower {
  failures_seen seen;
  void operator()(const vtr::http::request& rq, vtr::http::response& rs) {
    if (rq.path() == "/boom") {
      rs.write("never sent");
      vtr::raise<vtr::state_conflict>(vtr::errc::closed);
    }
    rs.write("fine");
  }
  void on_failure(const vtr::http::request_head&, const std::exception*) noexcept { seen.note(); }
};

template <class Handler>
task<void> serve_one(stream_type& s, vtr::exec::executor& ex, Handler& h,
                     const vtr::http::server_config& cfg, vtr::http::server_stats& stats) {
  vtr::alloc::arena_memory memory{}; // the request arenas' blocks, from the default pool
  vtr::http::connection<stream_type, vtr::exec::executor, Handler> c(
      s, ex, state->conn_pool, state->resp_pool, h, cfg, stats, vtr::default_frames, memory);
  co_await c.run({});
}

template <class Handler>
task<void> serve_all(vtr::exec::executor& ex, Handler& h, const vtr::http::server_config& cfg,
                     vtr::http::server_stats& stats, std::size_t first, std::size_t count) {
  vtr::exec::task_scope scope(ex);
  for (std::size_t i = first; i < first + count; ++i)
    scope.spawn(serve_one(state->streams[i], ex, h, cfg, stats));
  co_await scope.join();
}

void feed(stream_type& s, std::string_view text) {
  s.auto_writes = true;
  s.feed(text);
  s.feed_eof();
}

bool has(const stream_type& s, std::string_view what) {
  return s.wire().find(what) != std::string_view::npos;
}

bool streaming_cases() {
  env e;
  streaming_thrower h{&e.ex, {}};
  vtr::http::server_config cfg;
  vtr::http::server_stats stats;
  stream_type* streams = state->streams;
  for (std::size_t i = 0; i < early_count; ++i)
    feed(streams[i], "GET /early HTTP/1.1\r\nHost: a\r\n\r\n");
  feed(streams[late_index], "GET /late HTTP/1.1\r\nHost: a\r\n\r\n");
  vtr::exec::run(e.ex, serve_all(e.ex, h, cfg, stats, 0, early_count + 1), e.source);
  bool early = true;
  for (std::size_t i = 0; i < early_count; ++i)
    early = early && streams[i].wire().starts_with("HTTP/1.1 500 Internal Server Error\r\n") &&
            has(streams[i], "Content-Length: 0\r\n") && !streams[i].aborted();
  early = early && h.seen.peak_slots == 2 && pool_in_use() == 0;
  const stream_type& cut = streams[late_index];
  const bool late = cut.wire().starts_with("HTTP/1.1 200 OK\r\n") && has(cut, "partial ") &&
                    !has(cut, "\r\n0\r\n\r\n") && cut.aborted();
  const bool counted = stats.handler_failures == early_count + 1 && h.seen.calls == early_count + 1;
  vtr::platform::print("http early %s: %d connections answered 500, %d slots in the catch\n",
                       early ? "ok" : "FAILED", static_cast<int>(early_count),
                       static_cast<int>(h.seen.peak_slots));
  vtr::platform::print("http late %s: the stream aborted after its head\n", late ? "ok" : "FAILED");
  return early && late && counted;
}

bool buffered_case() {
  env e;
  buffered_thrower h;
  vtr::http::server_config cfg;
  vtr::http::server_stats stats;
  stream_type* streams = state->streams;
  for (std::size_t i = buffered_first; i < buffered_first + 2; ++i)
    feed(streams[i], "GET /boom HTTP/1.1\r\nHost: a\r\n\r\nGET /next HTTP/1.1\r\nHost: a\r\n\r\n");
  vtr::exec::run(e.ex, serve_all(e.ex, h, cfg, stats, buffered_first, 2), e.source);
  bool ok = stats.handler_failures == 2 && h.seen.peak_slots == 1 && pool_in_use() == 0;
  for (std::size_t i = buffered_first; i < buffered_first + 2; ++i)
    ok = ok && streams[i].wire().starts_with("HTTP/1.1 500 Internal Server Error\r\n") &&
         has(streams[i], "HTTP/1.1 200 OK\r\n") && has(streams[i], "fine") &&
         !has(streams[i], "never sent");
  vtr::platform::print("http buffered %s: 500, then the next request served\n",
                       ok ? "ok" : "FAILED");
  return ok;
}

} // namespace

int vtr::platform::app_main() noexcept {
  state = ::new (static_cast<void*>(state_storage)) image_state();
  bool ok = streaming_cases();
  ok = buffered_case() && ok;
  vtr::platform::print("http exceptions %s\n", ok ? "ok" : "FAILED");
  return ok ? 0 : 1;
}
