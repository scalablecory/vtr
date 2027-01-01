// hello.cpp's memory per request: its route table, served by http's connection over
// simulated streams as the hosts serve it (web_host::server_config's limits, the default
// pool for the connection's frames, web_host::arena_pages for the request arenas' pages),
// counts what each request takes from the default pool and the arena pages, and how much
// of its arena it uses. The numbers are the hello-web showcase's (showcases/hello-web.md,
// "Where a request's memory comes from"), from linux-clang.
//
// A request takes, from the arena memory: its arena's page (the spare the request before
// gave back, else one from the default pool), and a heap run (from the default pool) for an
// allocation larger than a page; the spare goes back before the count, so the pool's
// numbers are the requests' alone. From the default pool: the router's body-pulling
// coroutine (web::router::pull_body: hello.cpp's table has a body route, so every request
// goes through it) and the connection's own frames (under optimized Clang, one for a
// request without a body, the peer watch; a POST's body is read through two body_stream
// reads and the peer watch is restarted around them, five frames per request in the
// pipeline measure below, four for a connection's last request; more where the compiler
// elides fewer). Everything else a
// request needs is in its arena: the head and its fields, the response's text, a coroutine
// handler's frame and, where Clang elides it, the frame of the task the handler awaits.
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
#include <vtr/allocators/pool.hpp>
#include <vtr/arena/arena.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/http/server.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/timebase/timescale.hpp>
#include <vtr/web_host/application.hpp>
#include <vtr/web_host/arena_pages.hpp>

namespace http = vtr::http;
using namespace vtr::time;

namespace {

using router_t = web::router<api, store, web::tls_identity, web::wall_clock, web::host_view>;

// Whether this build elides coroutine frames as the image's compiler does (Clang,
// optimized): then the connection's frame counts are exact, else only bounded.
// AddressSanitizer keeps the frames of the awaited tasks.
#if defined(__clang__) && defined(__OPTIMIZE__)
#if defined(__SANITIZE_ADDRESS__)
constexpr bool elides = false;
#elif defined(__has_feature)
constexpr bool elides = !__has_feature(address_sanitizer);
#else
constexpr bool elides = true;
#endif
#else
constexpr bool elides = false;
#endif

// The default pool's counters on this thread: blocks from its buckets, blocks too large
// for them (an arena's heap run is one), and the frees of each.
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
  pool_count pool;                // from the default pool, the connection's frames included
  std::uint64_t frames = 0;       // the connection's coroutine frames
  vtr::alloc::arena_stats arenas; // the arena pages' memory: pages, runs, the highest use
  std::size_t answers = 0;        // responses with the expected status line
  bool pages_back = false;        // every page and run back by the connection's end, one page kept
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
  http::server_config cfg = vtr::web_host::server_config();
  http::server_stats stats;
  vtr::io::cancel_source stop;
  vtr::web_host::arena_pages pages; // the hosts' default page size
  std::size_t spares_kept = 0;      // the pages the memory kept when the connection ended
  counted_frames frames;
  store db;
  web::tls_identity identity;
  vtr::timebase::leap_table leaps = vtr::timebase::leap_table::builtin();
  web::wall_clock wall{&never_set, nullptr, leaps, 60};
  web::host_view view;
  router_t router{db, identity, wall, view};
};

// Sends `text` on a new connection to the router, half-closes, and reads to EOF; counts
// the default pool around it. The client writes once and reads without a coroutine of its
// own, so what the pool gives per request is the server's.
vtr::task<void> exchange(fixture& f, std::string text, std::string* reply, pool_count* before,
                         pool_count* after) {
  auto [client, server] = vtr::sim::legacy::make_stream_pair(f.backend);
  *before = pool_now();
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.router,
                                    f.cfg, f.stats, f.stop.token(), f.frames, f.pages.memory()));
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
  // The page the arena memory keeps as its spare is the host's, not the request's: it
  // goes back before the count.
  f.spares_kept = f.pages.memory().spare.page != nullptr ? 1 : 0;
  f.pages.memory().spare.drain();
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
  const vtr::alloc::arena_stats& arenas = f.pages.memory().stats;
  return {
      {after.bucketed - before.bucketed, after.large - before.large, after.frees - before.frees},
      f.frames.allocations,
      arenas,
      count_of(reply, status_line),
      arenas.pages_given == arenas.pages_taken && arenas.runs_given == arenas.runs_taken &&
          f.spares_kept <= 1};
}

// What one request of the route takes: the difference between a connection carrying one
// copy and one carrying five, divided by four, so the connection's own costs drop out.
struct per_request {
  std::uint64_t pages = 0;       // arena pages
  std::uint64_t runs = 0;        // heap runs (an allocation larger than a page)
  std::uint64_t frames = 0;      // the connection's coroutine frames
  std::uint64_t other = 0;       // the rest from the pool's buckets
  std::uint64_t frames_left = 0; // what the connection's frames don't divide evenly by
  bool balanced = false;         // every allocation and page given back by the connection's end
  bool exact = false;            // the differences divide evenly
  std::size_t peak = 0;          // the most one arena used (bytes)
  bool answered = false;
};

per_request measure(std::string_view name, std::string_view request, std::string_view status_line) {
  constexpr std::size_t more = 4;
  const served one = serve(request, 1, status_line);
  const served many = serve(request, 1 + more, status_line);
  const std::uint64_t pages = many.arenas.pages_taken - one.arenas.pages_taken;
  const std::uint64_t runs = many.arenas.runs_taken - one.arenas.runs_taken;
  const std::uint64_t frames = many.frames - one.frames;
  // The pool's blocks, bucketed or large, less the connection's frames and the arena's runs
  // (from the default pool too, in a bucket when one is large enough): the router's.
  const std::uint64_t blocks =
      many.pool.bucketed + many.pool.large - one.pool.bucketed - one.pool.large;
  const std::uint64_t other = blocks - frames - runs;
  per_request r;
  r.pages = pages / more;
  r.runs = runs / more;
  r.frames = frames / more;
  r.other = other / more;
  r.frames_left = frames % more;
  r.exact = pages % more == 0 && runs % more == 0 && other % more == 0;
  r.balanced = one.pool.bucketed + one.pool.large == one.pool.frees &&
               many.pool.bucketed + many.pool.large == many.pool.frees && one.pages_back &&
               many.pages_back;
  r.peak = std::max(one.arenas.peak_used, many.arenas.peak_used);
  r.answered = one.answers == 1 && many.answers == 1 + more;
  std::printf("%-16s per request: %llu page(s), %llu run(s), %llu connection frame(s), %llu "
              "other; arena peak %zu bytes\n",
              std::string(name).c_str(), static_cast<unsigned long long>(r.pages),
              static_cast<unsigned long long>(r.runs), static_cast<unsigned long long>(r.frames),
              static_cast<unsigned long long>(r.other), r.peak);
  return r;
}

constexpr std::string_view item_post = "POST /items HTTP/1.1\r\nHost: vtr\r\n"
                                       "Content-Type: application/json\r\nContent-Length: 15\r\n"
                                       "\r\n{\"name\":\"post\"}";

} // namespace

TEST_CASE("hello-web memory: a plain handler's request takes its arena's pages, the router's "
          "frame and the connection's") {
  // The arena's pages and runs, the router's pull_body frame (with its body reader's elided
  // into it), and the connection's frames under optimized Clang: two for a request without
  // a body (the peer watch, and the handler's task behind a held answer, which each of the
  // four requests that are counted here has in front of it), six for the POST (also its body's
  // two stream reads, and the peer watch restarted after each). The last POST waits for its
  // body's reader to end the watch, so the held answer goes first, a frame of its own. The
  // head, its field entries and what the handler writes are in the arena: each route's peak,
  // in bytes, is the last column (the same on every 64-bit build).
  for (const auto& [name, request, status, pages, runs, peak] :
       {std::tuple{"GET /", "GET / HTTP/1.1\r\nHost: vtr\r\n\r\n", "HTTP/1.1 200 ", 1u, 0u, 64u},
        std::tuple{"GET /items/1", "GET /items/1 HTTP/1.1\r\nHost: vtr\r\n\r\n", "HTTP/1.1 200 ",
                   1u, 0u, 72u},
        std::tuple{"POST /items", item_post.data(), "HTTP/1.1 201 ", 1u, 0u, 199u},
        std::tuple{"GET /now", "GET /now HTTP/1.1\r\nHost: vtr\r\n\r\n", "HTTP/1.1 503 ", 1u, 0u,
                   64u},
        std::tuple{"GET /ntp", "GET /ntp HTTP/1.1\r\nHost: vtr\r\n\r\n", "HTTP/1.1 200 ", 1u, 1u,
                   4160u},
        std::tuple{"GET /cert", "GET /cert HTTP/1.1\r\nHost: vtr\r\n\r\n", "HTTP/1.1 200 ", 1u, 0u,
                   85u},
        std::tuple{"GET /fail/plain", "GET /fail/plain HTTP/1.1\r\nHost: vtr\r\n\r\n",
                   "HTTP/1.1 500 ", 1u, 0u, 72u}}) {
    const per_request r = measure(name, request, status);
    const bool post = std::string_view(name).starts_with("POST");
    CHECK(r.answered);
    CHECK(r.exact);
    CHECK(r.balanced);
    CHECK_EQ(r.pages, std::uint64_t{pages});
    CHECK_EQ(r.runs, std::uint64_t{runs});
    if (elides) {
      CHECK_EQ(r.other, 1u);
      CHECK_EQ(r.frames, post ? 6u : 2u);
      CHECK_EQ(r.frames_left, post ? 1u : 0u);
    } else { // GCC keeps the body reader's frame (read_whole) out of pull_body's
      CHECK(r.other >= 1u && r.other <= (post ? 2u : 1u));
      CHECK(r.frames >= (post ? 2u : 1u));
    }
    CHECK_EQ(r.peak, std::size_t{peak});
  }
}

TEST_CASE("hello-web memory: a coroutine handler's frame is in its arena, not from the pool") {
  // /fail is a coroutine that does not bind the request: its frame is in the request's
  // arena (handler_task's promise allocates there), so its arena holds more than
  // /fail/plain's, a plain handler that fails the same way, in the same page; under
  // optimized Clang the frame of the vtr::task it awaits is elided into it, so the request
  // takes from the default pool what the plain one takes.
  const per_request plain =
      measure("GET /fail/plain", "GET /fail/plain HTTP/1.1\r\nHost: vtr\r\n\r\n", "HTTP/1.1 500 ");
  const per_request coro =
      measure("GET /fail", "GET /fail HTTP/1.1\r\nHost: vtr\r\n\r\n", "HTTP/1.1 500 ");
  CHECK(coro.answered);
  CHECK(coro.exact);
  CHECK(coro.balanced);
  CHECK_EQ(coro.pages, plain.pages);
  CHECK_EQ(coro.runs, 0u);
  if (elides) {
    CHECK_EQ(coro.other, plain.other);
    CHECK_EQ(coro.frames, plain.frames);
    // The showcase's figure: fail's frame, with ship's elided into it. 40 of its bytes are what
    // VTR_ASYNC_FRAMES keeps, so that a failure names who awaited whom.
    CHECK_EQ(coro.peak, 248u);
  } else {
    CHECK(coro.other <= plain.other + 1);
  }
  // Beyond the plain handler's: more than a frame's resume and destroy pointers (the handler's
  // web::arena& is the request's arena itself, which the router copies nowhere).
  CHECK(coro.peak > plain.peak + 2 * sizeof(void*));
  CHECK(coro.peak < vtr::web_host::default_arena_page_bytes);
}
