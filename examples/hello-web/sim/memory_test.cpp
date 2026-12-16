// hello.cpp's memory per request: its route table, served by http's connection over
// simulated streams as the hosts serve it (web_host::server_config_for's limits, the
// default pool for the connection's frames, http::default_arenas for each request's
// arena), counts what each request takes from the default pool and how much of its arena
// it uses. The numbers are the hello-web showcase's (showcases/hello-web.md, "Where a
// request's memory comes from"), from linux-clang.
//
// A request takes, from the default pool: its arena (one block, too large for the pool's
// buckets); the router's body-pulling coroutine (web::router::pull_body: hello.cpp's table
// has a body route, so every request goes through it); and the connection's own frames
// (one under optimized Clang, two for a POST, whose body is read; more where the compiler
// elides fewer). Everything else a request needs is in its arena: the head and its fields,
// the response's text, a coroutine handler's frame and, where Clang elides it, the frame of
// the task the handler awaits.
//
// The file includes hello.cpp itself, so the table, the handlers and the store are the
// application's own; its app_main is compiled and never called. The test links
// hello_web_sim for hello.cpp's dependencies and host headers: every symbol of that
// library's one object is defined here too, so the linker takes nothing from it.
//
// Served by the router alone: the hosts' event log and error page, which wrap it, are not
// in the count (the error page writes the page into the same arena).
#include "../hello.cpp" // NOLINT(bugprone-suspicious-include): the application, unchanged

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <tuple>
#include <vtr/allocators/arena.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/http/server.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/timebase/timescale.hpp>
#include <vtr/web_host/application.hpp>

namespace http = vtr::http;
using namespace vtr::time;

namespace {

using router_t = web::router<api, store, web::tls_identity, web::wall_clock>;

// Whether this build elides coroutine frames as the image's compiler does (Clang,
// optimized): then the connection's frame counts are exact, else only bounded.
#if defined(__clang__) && defined(__OPTIMIZE__)
constexpr bool elides = true;
#else
constexpr bool elides = false;
#endif

// http::default_arenas, the source the hosts give every connection, recording each
// arena's high water when it goes back.
struct peak_arenas {
  using arena_type = vtr::alloc::span_arena;
  explicit peak_arenas(const http::limits& lim) noexcept : inner(lim) {}
  [[nodiscard]] arena_type* acquire() noexcept {
    ++lent;
    return inner.acquire();
  }
  void release(arena_type* arena) noexcept {
    ++returned;
    peak = std::max(peak, arena->high_water());
    inner.release(arena);
  }
  http::default_arenas inner;
  std::size_t lent = 0, returned = 0, peak = 0; // arenas lent, given back; the highest use
};

// The default pool's counters on this thread: blocks from its buckets, blocks too large
// for them (an arena is one), and the frees of each.
struct pool_count {
  std::uint64_t bucketed = 0, large = 0, frees = 0;
};
pool_count pool_now() noexcept {
  const vtr::alloc::pool_stats s = vtr::alloc::default_pool::stats();
  return {s.allocations, s.large, s.frees + s.large_frees};
}

// The connection's coroutine frames, from the default pool as the hosts take them,
// counted: an allocator of coro's family.
struct counted_frames {
  std::uint64_t allocations = 0, frees = 0;
  void* allocate(std::size_t size, std::size_t align) noexcept {
    ++allocations;
    return vtr::alloc::default_pool::allocate(size, align);
  }
  void deallocate(void* frame, std::size_t size, std::size_t align) noexcept {
    ++frees;
    vtr::alloc::default_pool::deallocate(frame, size, align);
  }
};

// What one connection carrying `count` copies of a request took.
struct served {
  pool_count pool;                  // from the default pool, the connection's frames included
  std::uint64_t frames = 0;         // the connection's coroutine frames
  std::size_t arenas = 0, peak = 0; // arenas lent; the highest use of one (bytes)
  std::size_t answers = 0;          // responses with the expected status line
  std::size_t arena_bytes = 0;      // the bytes each arena holds
};

// The raw monotonic clock of a wall clock that is never set: /now answers 503.
std::int64_t never_set(const void*) noexcept { return 0; }

// One simulated world with an executor and hello.cpp's state, as a host holds them.
// The run loop is mirrored in libraries/net/web/tests/web_serve_test.cpp: change both.
struct fixture {
  fixture() : backend(world), clock(world), ex(clock_ref(clock)) {}
  ~fixture() {
    stop.request_cancel();
    (void)run_until([this] { return ex.stats().live_tasks == 0; }, seconds(60));
  }
  bool run(vtr::task<void> t, duration limit = seconds(600)) {
    struct hook_t : vtr::detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](vtr::detached_hook* hk) noexcept { static_cast<hook_t*>(hk)->done = true; };
    vtr::start_detached(std::move(t), &hook);
    return run_until([&] { return hook.done; }, limit);
  }
  template <class Done>
  bool run_until(Done&& done, duration limit) {
    const instant end = world.now() + limit;
    while (!done()) {
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(64) > 0;
      progress |= world.poll();
      if (progress)
        continue;
      const instant d = std::min(ex.next_timer(), world.next_event());
      if (d == instant::max() || d > end)
        return false;
      world.wait(d);
    }
    return true;
  }

  vtr::sim::world world;
  vtr::sim::io_backend backend;
  vtr::sim::virtual_clock clock;
  vtr::exec::executor ex;
  vtr::fixed_buffer_pool<16384, 8> conn_pool;
  vtr::fixed_buffer_pool<16384, 8> resp_pool;
  vtr::fixed_buffer_pool<16384, 8> client_pool;
  http::server_config cfg = vtr::web_host::server_config_for<router_t>();
  http::server_stats stats;
  vtr::io::cancel_source stop;
  peak_arenas arenas{cfg.limits};
  counted_frames frames;
  store db;
  web::tls_identity identity;
  vtr::timebase::leap_table leaps = vtr::timebase::leap_table::builtin();
  web::wall_clock wall{&never_set, nullptr, leaps, 60};
  router_t router{db, identity, wall};
};

// Sends `text` on a new connection to the router, half-closes, and reads to EOF; counts
// the default pool around it. The client writes once and reads without a coroutine of its
// own, so what the pool gives per request is the server's.
vtr::task<void> exchange(fixture& f, std::string text, std::string* reply, pool_count* before,
                         pool_count* after) {
  auto [client, server] = vtr::sim::legacy::make_stream_pair(f.backend);
  *before = pool_now();
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.router,
                                    f.cfg, f.stats, f.stop.token(), f.frames, f.arenas));
  vtr::lease buffer = f.client_pool.try_acquire();
  std::memcpy(buffer.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
              text.size());
  (void)co_await client.write(std::move(buffer));
  (void)client.shutdown_write();
  for (;;) {
    auto c = co_await client.read(f.client_pool.try_acquire(), {});
    if (!c.status || *c.status == 0)
      break;
    reply->append(reinterpret_cast<const char*>(c.buffer.bytes().data()), c.buffer.size());
  }
  // The connection's task ends after its last response: wait for it, then count.
  while (f.stats.active != 0)
    (void)co_await f.ex.sleep_for(milliseconds(1));
  *after = pool_now();
}

std::size_t count_of(std::string_view text, std::string_view what) {
  std::size_t n = 0;
  for (std::size_t at = text.find(what); at != std::string_view::npos; at = text.find(what, at + 1))
    ++n;
  return n;
}

// `count` copies of `request` pipelined on one connection, against hello.cpp's state.
served serve(std::string_view request, std::size_t count, std::string_view status_line) {
  fixture f;
  std::string text, reply;
  for (std::size_t i = 0; i < count; ++i)
    text += request;
  pool_count before, after;
  VTR_ASSERT(f.run(exchange(f, text, &reply, &before, &after)));
  return {
      {after.bucketed - before.bucketed, after.large - before.large, after.frees - before.frees},
      f.frames.allocations,
      f.arenas.lent,
      f.arenas.peak,
      count_of(reply, status_line),
      f.arenas.inner.bytes()};
}

// What one request of the route takes: the difference between a connection carrying one
// copy and one carrying five, divided by four, so the connection's own costs drop out.
struct per_request {
  std::uint64_t large = 0;  // blocks too large for the pool's buckets: the arena
  std::uint64_t frames = 0; // the connection's coroutine frames
  std::uint64_t other = 0;  // the rest from the pool's buckets
  bool balanced = false;    // every allocation freed by the connection's end
  bool exact = false;       // the differences divide evenly
  std::size_t peak = 0, arena_bytes = 0;
  bool answered = false;
};

per_request measure(std::string_view name, std::string_view request, std::string_view status_line) {
  constexpr std::size_t more = 4;
  const served one = serve(request, 1, status_line);
  const served many = serve(request, 1 + more, status_line);
  const std::uint64_t large = many.pool.large - one.pool.large;
  const std::uint64_t frames = many.frames - one.frames;
  const std::uint64_t other = many.pool.bucketed - one.pool.bucketed - frames;
  per_request r;
  r.large = large / more;
  r.frames = frames / more;
  r.other = other / more;
  r.exact = large % more == 0 && frames % more == 0 && other % more == 0;
  r.balanced = one.pool.bucketed + one.pool.large == one.pool.frees &&
               many.pool.bucketed + many.pool.large == many.pool.frees;
  r.peak = std::max(one.peak, many.peak);
  r.arena_bytes = one.arena_bytes;
  r.answered = one.answers == 1 && many.answers == 1 + more && many.arenas == 1 + more;
  std::printf("%-16s per request: %llu arena, %llu connection frame(s), %llu other; arena peak "
              "%zu of %zu bytes\n",
              std::string(name).c_str(), static_cast<unsigned long long>(r.large),
              static_cast<unsigned long long>(r.frames), static_cast<unsigned long long>(r.other),
              r.peak, r.arena_bytes);
  return r;
}

constexpr std::string_view item_post = "POST /items HTTP/1.1\r\nHost: vtr\r\n"
                                       "Content-Type: application/json\r\nContent-Length: 15\r\n"
                                       "\r\n{\"name\":\"post\"}";

} // namespace

TEST_CASE("hello-web memory: a plain handler's request takes its arena, the router's frame and "
          "the connection's") {
  // One arena block, the router's pull_body frame (with its body reader's elided into it),
  // and the connection's frames (one, two for the POST's body), under optimized Clang; the
  // head, its field entries and what the handler writes are in the arena: each route's
  // peak, in bytes, is the last column (the same on every 64-bit build).
  for (const auto& [name, request, status, peak] :
       {std::tuple{"GET /", "GET / HTTP/1.1\r\nHost: vtr\r\n\r\n", "HTTP/1.1 200 ", 64u},
        std::tuple{"GET /items/1", "GET /items/1 HTTP/1.1\r\nHost: vtr\r\n\r\n", "HTTP/1.1 200 ",
                   72u},
        std::tuple{"POST /items", item_post.data(), "HTTP/1.1 201 ", 199u},
        std::tuple{"GET /now", "GET /now HTTP/1.1\r\nHost: vtr\r\n\r\n", "HTTP/1.1 503 ", 64u},
        std::tuple{"GET /ntp", "GET /ntp HTTP/1.1\r\nHost: vtr\r\n\r\n", "HTTP/1.1 200 ", 4160u},
        std::tuple{"GET /cert", "GET /cert HTTP/1.1\r\nHost: vtr\r\n\r\n", "HTTP/1.1 200 ", 85u},
        std::tuple{"GET /fail/plain", "GET /fail/plain HTTP/1.1\r\nHost: vtr\r\n\r\n",
                   "HTTP/1.1 500 ", 72u}}) {
    const per_request r = measure(name, request, status);
    const bool post = std::string_view(name).starts_with("POST");
    CHECK(r.answered);
    CHECK(r.exact);
    CHECK(r.balanced);
    CHECK_EQ(r.large, 1u);
    if (elides) {
      CHECK_EQ(r.other, 1u);
      CHECK_EQ(r.frames, post ? 2u : 1u);
    } else { // GCC keeps the body reader's frame (read_whole) out of pull_body's
      CHECK(r.other >= 1u && r.other <= (post ? 2u : 1u));
      CHECK(r.frames >= (post ? 2u : 1u));
    }
    CHECK_EQ(r.peak, std::size_t{peak});
    // The block: the head and trailer budgets, handler_room (a coroutine handler's frame
    // and a fetch's body) and, for a table with a body route, the body limit.
    CHECK_EQ(r.arena_bytes, 98880u);
  }
}

TEST_CASE("hello-web memory: a coroutine handler's frame is in its arena, not from the pool") {
  // /fail is a coroutine: its frame is in the request's arena (handler_task's promise
  // allocates there), so its arena holds more than /fail/plain's, a plain handler that
  // fails the same way; under optimized Clang the frame of the vtr::task it awaits is
  // elided into it, so the request takes from the pool what the plain one takes.
  const per_request plain =
      measure("GET /fail/plain", "GET /fail/plain HTTP/1.1\r\nHost: vtr\r\n\r\n", "HTTP/1.1 500 ");
  const per_request coro =
      measure("GET /fail", "GET /fail HTTP/1.1\r\nHost: vtr\r\n\r\n", "HTTP/1.1 500 ");
  CHECK(coro.answered);
  CHECK(coro.exact);
  CHECK(coro.balanced);
  CHECK_EQ(coro.large, 1u);
  if (elides) {
    CHECK_EQ(coro.other, plain.other);
    CHECK_EQ(coro.frames, plain.frames);
    // The showcase's figure: fail's frame, with ship's elided into it, and the handle.
    CHECK_EQ(coro.peak, 224u);
  } else {
    CHECK(coro.other <= plain.other + 1);
  }
  // Beyond the plain handler's: the arena handle the router keeps for it, its alignment, and
  // more than a frame's resume and destroy pointers. Without the frame, only the handle.
  const std::size_t handle_only = sizeof(vtr::alloc::arena_handle) + alignof(std::max_align_t);
  CHECK(coro.peak > plain.peak + handle_only + 2 * sizeof(void*));
  CHECK(coro.peak < coro.arena_bytes);
}
