// Coroutine handlers at the router (handler_task.hpp): what a table with a coroutine route
// returns, when its handler runs, where its frame lives, what an arena without room, a
// binding failure, a throw and a destroyed answer do. The answer is awaited by a test
// coroutine standing in for the server; the handlers wait on a gate the test opens. The
// server's side (the connection, its frames, a stop, an upstream fetch) is
// web_serve_test.cpp.
#include <coroutine>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/arena/testing/memory.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/router.hpp>

namespace web = vtr::web;
namespace http = vtr::http;
using std::string_view_literals::operator""sv;

namespace {

// Suspends whoever awaits it until open().
struct gate {
  std::coroutine_handle<> waiting;
  bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<> h) noexcept { waiting = h; }
  void await_resume() const noexcept {}
  void open() { std::exchange(waiting, {}).resume(); }
};

// The application state the handlers see.
struct app {
  gate wait;
  unsigned runs = 0;           // handler bodies started
  unsigned destroyed = 0;      // witnesses destroyed (frames ended, finished or not)
  const void* local = nullptr; // a local of the last handler that ran
  bool stopped = false;        // what the last stop-reading handler saw
};

// Counts its destruction: a handler's local, to see its frame end.
struct witness {
  app& owner;
  explicit witness(app& state) noexcept : owner(state) {}
  witness(const witness&) = delete;
  ~witness() { ++owner.destroyed; }
};

web::handler_task<std::string_view> slow(app& a, web::arena& arena) {
  (void)arena;
  witness w(a);
  ++a.runs;
  a.local = &w;
  co_await a.wait;
  co_return "late\n";
}

// Out of line, so that a buffer they see stays whole in its frame.
[[gnu::noinline]] void fill(char* at, std::size_t n) { std::memset(at, 'b', n); }
[[gnu::noinline]] bool whole(const char* at, std::size_t n) {
  for (std::size_t i = 0; i < n; ++i)
    if (at[i] != 'b')
      return false;
  return true;
}

// Holds 4 KB across its suspension: more than the test's 2 KB arenas.
web::handler_task<std::string_view> big(app& a, const http::request& rq) {
  (void)rq;
  char buffer[4096];
  fill(buffer, sizeof buffer);
  ++a.runs;
  co_await a.wait;
  co_return whole(buffer, sizeof buffer) ? "big\n" : "torn\n";
}

web::handler_task<web::status> thrower(app& a, web::arena& arena) {
  (void)arena;
  ++a.runs;
  co_await a.wait;
  throw std::runtime_error("handler failed");
}

// "<id>:<q>" in the arena, from a capture and a query bound by value.
web::handler_task<std::string_view> item(app& a, web::arena& arena, std::uint32_t id,
                                         std::string_view name,
                                         web::query<"q", std::string_view, "none"> q) {
  ++a.runs;
  co_await a.wait;
  const std::string text =
      std::to_string(id) + ":" + std::string(name) + ":" + std::string(q.value);
  char* out = static_cast<char*>(arena.allocate(text.size(), 1));
  if (out == nullptr)
    co_return "no room";
  std::memcpy(out, text.data(), text.size());
  co_return std::string_view(out, text.size());
}

// Writes its own response.
web::handler_task<void> writes(app& a, const http::request& rq, http::response& rs) {
  (void)rq;
  ++a.runs;
  co_await a.wait;
  rs.status = 202;
  (void)rs.write("written");
}

web::handler_task<std::string_view> watches(app& a, const http::request& rq,
                                            vtr::io::cancel_token stop) {
  (void)rq;
  co_await a.wait;
  a.stopped = stop.requested();
  co_return "watched";
}

std::string_view plain() { return "plain\n"; }

struct api
    : web::routes<web::get<"/slow", slow>, web::get<"/big", big>, web::get<"/throw", thrower>,
                  web::get<"/item/{id}/{name}", item>, web::get<"/void", writes>,
                  web::get<"/watch", watches>, web::get<"/plain", plain>> {};
using router_t = web::router<api, app>;
static_assert(std::same_as<decltype(std::declval<router_t&>()(std::declval<const http::request&>(),
                                                              std::declval<http::response&>())),
                           web::awaited_response>);

// The arenas' memory (vtr/arena/testing/memory.hpp): without pages every allocation is a
// take of its own, so `fail_at = k` fails the k-th.
using memory_t = vtr::alloc::testing::test_memory;

// One request through the router, held while its answer is awaited.
struct in_flight {
  // `held`: bytes the request's arena holds before the route runs, as a server's copy of
  // the head does.
  in_flight(router_t& r, memory_t& source, vtr::buffer_pool& pool, std::string_view target,
            vtr::io::cancel_token stop = {}, std::size_t held = 0)
      : head(make_head(target)), arena(source), held_before(preload(arena, held)),
        out(pool.try_acquire(http::response::header_room)), rs(out),
        rq(head, {}, nullptr, arena, stop), answer(r(rq, rs)) {}
  in_flight(const in_flight&) = delete;

  static std::size_t preload(vtr::alloc::arena& into, std::size_t bytes) {
    if (bytes != 0)
      REQUIRE(into.allocate(bytes) != nullptr);
    return into.used();
  }

  static http::request_head make_head(std::string_view target) {
    http::request_head h{};
    h.method = "GET";
    h.target = target;
    h.host = "example.com";
    return h;
  }
  // Awaits the answer as the server does; a throw is recorded.
  static vtr::task<void> await_answer(web::awaited_response& answer, bool& threw, bool& finished) {
    try {
      co_await std::move(answer);
    } catch (const std::runtime_error&) {
      threw = true;
    }
    finished = true;
  }
  // Starts awaiting: runs the handler to its first suspension (or its end).
  void drive() {
    waiter = await_answer(answer, threw, finished);
    waiter.handle().resume();
  }
  std::string body() const {
    return {reinterpret_cast<const char*>(out.bytes().data()), out.size()};
  }
  std::size_t used() const { return arena.used(); }

  http::request_head head;
  vtr::alloc::arena arena;
  std::size_t held_before; // what the arena held when the route ran
  vtr::lease out;
  http::response rs;
  http::request rq;
  web::awaited_response answer;
  vtr::task<void> waiter;
  bool threw = false, finished = false;
};

struct fixture {
  static constexpr std::uint32_t buffer_size = 2048;
  fixture()
      : memory(vtr::buffer_pool::memory_required(buffer_size, 4)), pool(memory, buffer_size, 4),
        source(std::make_unique<memory_t>()), router(state) {}
  std::unique_ptr<in_flight> start(std::string_view target, vtr::io::cancel_token stop = {},
                                   std::size_t held = 0) {
    return std::make_unique<in_flight>(router, *source, pool, target, stop, held);
  }
  std::vector<std::byte> memory;
  vtr::buffer_pool pool;
  std::unique_ptr<memory_t> source;
  app state;
  router_t router;
};

} // namespace

TEST_CASE("web: a coroutine handler runs when its answer is awaited, its frame in the request's "
          "arena") {
  fixture f;
  auto x = f.start("/slow");
  CHECK(!x->answer.await_ready());
  CHECK_EQ(f.state.runs, 0u);    // built, not started: the server starts it
  CHECK(x->used() > 0);          // its frame is in the arena already
  CHECK_EQ(f.source->takes, 1u); // the frame: nothing else (web::arena& is the arena itself)
  CHECK_EQ(f.source->live_bytes, x->arena.held());
  x->drive();
  CHECK_EQ(f.state.runs, 1u);
  CHECK(!x->finished);
  CHECK(x->body().empty()); // nothing written while it waits
  f.state.wait.open();
  CHECK(x->finished);
  CHECK(!x->threw);
  CHECK_EQ(x->rs.status, 200);
  CHECK_EQ(x->body(), "late\n");
  CHECK_EQ(f.state.destroyed, 1u);
}

TEST_CASE("web: a plain route and a refusal in a coroutine table answer at once") {
  fixture f;
  auto p = f.start("/plain");
  CHECK(p->answer.await_ready());
  CHECK_EQ(p->body(), "plain\n");
  auto n = f.start("/none");
  CHECK(n->answer.await_ready());
  CHECK_EQ(n->rs.status, 404);
  p->drive();
  CHECK(p->finished);
  CHECK_EQ(p->body(), "plain\n");
}

TEST_CASE("web: a coroutine handler's frame larger than a page takes a run of its own") {
  fixture f;
  f.source = std::make_unique<memory_t>(nullptr, 2048);
  auto x = f.start("/big"); // 4 KB of locals, 2 KB pages
  CHECK(!x->answer.await_ready());
  x->drive();
  f.state.wait.open();
  CHECK(x->finished);
  CHECK_EQ(x->body(), "big\n");
  CHECK_EQ(f.source->memory().stats.runs_taken, 1u);
}

TEST_CASE("web: a memory that refuses a coroutine handler's frame answers 500 and runs nothing") {
  fixture f;
  f.source->none = true;
  auto x = f.start("/big");
  CHECK(x->answer.await_ready());
  CHECK_EQ(x->rs.status, 500);
  CHECK_EQ(f.router.stats().no_room, 1u);
  CHECK_EQ(x->used(), 0u); // rewound
  CHECK_EQ(f.source->live, 0u);
  x->drive();
  CHECK(x->finished);
  CHECK_EQ(f.state.runs, 0u);
}

TEST_CASE("web: a coroutine handler's frame that does not fit leaves what the request's arena "
          "held before the route") {
  // The head's copy is the arena's first take, the frame its second: the frame fails, and
  // the arena is rewound to the head, not emptied.
  fixture f;
  f.source->fail_at = 2;
  auto x = f.start("/slow", {}, 64);
  REQUIRE(x->held_before >= 64u);
  CHECK(x->answer.await_ready());
  CHECK_EQ(x->rs.status, 500);
  CHECK_EQ(f.router.stats().no_room, 1u);
  CHECK_EQ(x->used(), x->held_before);
  CHECK_EQ(f.state.runs, 0u);
}

TEST_CASE("web: a coroutine handler's frame or its arena apart that does not fit answers 500") {
  // The frame is the arena's only allocation: it fails, and nothing is left in the arena.
  {
    fixture f;
    f.source->fail_at = 1;
    auto x = f.start("/slow");
    CHECK(x->answer.await_ready());
    CHECK_EQ(x->rs.status, 500);
    CHECK_EQ(x->used(), 0u);
    CHECK_EQ(f.source->live, 0u);
    CHECK_EQ(f.state.runs, 0u);
  }
  // After two decoded values ("a b", then "x+y", each a run of its own): the frame fails,
  // and the values go back with it.
  {
    fixture f;
    f.source->fail_at = 3;
    auto x = f.start("/item/42/a%20b?q=x%2By");
    CHECK(x->answer.await_ready());
    CHECK_EQ(x->rs.status, 500);
    CHECK_EQ(f.source->takes, 3u);
    CHECK_EQ(x->used(), 0u);
    CHECK_EQ(f.source->live, 0u);
    CHECK_EQ(f.state.runs, 0u);
  }
  // A handler that binds the request: its frame's arena (whose first block holds the
  // frame_arena), then the frame.
  for (std::size_t fail : {1u, 2u}) {
    fixture f;
    f.source->fail_at = fail;
    auto x = f.start("/void");
    CHECK(x->answer.await_ready());
    CHECK_EQ(x->rs.status, 500);
    CHECK_EQ(f.source->live, 0u);
    CHECK_EQ(f.state.runs, 0u);
  }
}

TEST_CASE(
    "web: a coroutine handler binds captures and queries by value, decoded before its frame") {
  fixture f;
  auto x = f.start("/item/42/a%20b?q=x%2By");
  x->drive();
  f.state.wait.open();
  CHECK_EQ(x->body(), "42:a b:x+y");
  // An overflowing capture is 400: no frame was made, nothing is left in the arena.
  auto bad = f.start("/item/99999999999/a");
  CHECK(bad->answer.await_ready());
  CHECK_EQ(bad->rs.status, 400);
  CHECK_EQ(bad->used(), 0u);
  CHECK_EQ(f.state.runs, 1u);
}

TEST_CASE("web: a coroutine handler returning nothing writes its own response") {
  fixture f;
  auto x = f.start("/void");
  x->drive();
  f.state.wait.open();
  CHECK_EQ(x->rs.status, 202);
  CHECK_EQ(x->body(), "written");
}

TEST_CASE("web: a coroutine handler's throw comes from the await, and on_failure names its route") {
  fixture f;
  auto x = f.start("/throw");
  x->drive();
  // Another request runs while it waits: the router's running route is now that one's.
  auto p = f.start("/plain");
  CHECK_EQ(p->body(), "plain\n");
  f.state.wait.open();
  CHECK(x->threw);
  CHECK(x->body().empty());
  f.router.on_failure(x->head, nullptr); // what the server's boundary does after the catch
  CHECK_EQ(f.router.last_failure().path, "/throw"sv);
  CHECK_EQ(f.router.stats().failures, 1u);
}

TEST_CASE("web: destroying an answer while its coroutine handler waits destroys the frame once") {
  fixture f;
  auto x = f.start("/slow");
  x->drive();
  CHECK_EQ(f.state.runs, 1u);
  CHECK_EQ(f.state.destroyed, 0u);
  x.reset(); // the connection torn down: the waiting task, then the answer and its frame
  CHECK_EQ(f.state.destroyed, 1u);
  f.state.wait.waiting = {}; // the gate held a handle into the destroyed frame
  CHECK_EQ(f.source->live, 0u);
}

TEST_CASE("web: a coroutine handler sees the connection's stop through io::cancel_token") {
  fixture f;
  vtr::io::cancel_source stop;
  auto x = f.start("/watch", stop.token());
  x->drive();
  stop.request_cancel();
  f.state.wait.open();
  CHECK(f.state.stopped);
  CHECK_EQ(x->body(), "watched");
}

// A coroutine handler that binds the request has its frame in an arena apart from the
// request's (detail::frame_arena). An arena that took the request's and is a local of the
// handler is released when the body ends, before final_suspend, while the frame (its
// promise, the continuation the final awaiter resumes, the value finish_route writes) is
// still in use: the frame must not be among what goes back then. test_memory poisons what
// comes back, so a frame among it would end torn; web_arena_test runs the same over heap
// blocks, for ASan.
namespace {
struct taker {
  explicit taker(memory_t& m) : memory(&m), kept(m) {}
  memory_t* memory;
  gate wait;
  std::size_t gives_at_end = ~std::size_t{0}; // the memory's gives when the body's last
                                              // local ended
  vtr::alloc::arena kept;                     // what `keeps` took into the state
};
struct end_watch {
  taker& owner;
  ~end_watch() { owner.gives_at_end = owner.memory->gives; }
};
web::handler_task<std::string_view> takes(taker& t, const http::request& rq) {
  end_watch w{t};
  (void)rq.arena().allocate(64, 8); // so that the request's arena holds a block
  vtr::alloc::arena held(*rq.arena().memory());
  rq.take_arena(held);
  co_await t.wait;
  co_return held.held() != 0 ? "taken\n" : "none\n";
}
// Takes the arena into the state, past the request.
web::handler_task<std::string_view> keeps(taker& t, const http::request& rq) {
  (void)rq.arena().allocate(64, 8);
  rq.take_arena(t.kept);
  co_await t.wait;
  co_return t.kept.held() != 0 ? "kept\n" : "none\n";
}
struct taker_api : web::routes<web::get<"/take", takes>, web::get<"/keep", keeps>> {};
} // namespace

TEST_CASE("web: a coroutine handler that takes the arena into a local runs on in a frame of its "
          "own") {
  fixture f;
  memory_t memory(nullptr, 1024);
  taker t(memory);
  web::router<taker_api, taker> r(t);
  const http::request_head head = in_flight::make_head("/take");
  vtr::alloc::arena arena(memory);
  vtr::lease out = f.pool.try_acquire(http::response::header_room);
  {
    http::response rs(out);
    const http::request rq(head, {}, nullptr, arena);
    web::awaited_response answer = r(rq, rs);
    bool threw = false, finished = false;
    vtr::task<void> waiter = in_flight::await_answer(answer, threw, finished);
    waiter.handle().resume();
    t.wait.open();
    CHECK(finished);
    CHECK_EQ(t.gives_at_end, 1u); // the local's block (the request's) went back, not the frame's
    CHECK(memory.live > 0u);      // the frame's arena, while the answer holds the frame
  }
  CHECK_EQ(std::string_view(reinterpret_cast<const char*>(out.bytes().data()), out.size()),
           "taken\n"sv); // the frame was whole to the end
  CHECK_EQ(arena.held(), 0u);
  CHECK_EQ(memory.live, 0u); // the frame's arena went back with the answer
}

TEST_CASE("web: a coroutine handler that keeps the arena it took gives it back when it releases") {
  fixture f;
  memory_t memory(nullptr, 1024);
  taker t(memory);
  web::router<taker_api, taker> r(t);
  const http::request_head head = in_flight::make_head("/keep");
  vtr::alloc::arena arena(memory);
  vtr::lease out = f.pool.try_acquire(http::response::header_room);
  {
    http::response rs(out);
    const http::request rq(head, {}, nullptr, arena);
    web::awaited_response answer = r(rq, rs);
    bool threw = false, finished = false;
    vtr::task<void> waiter = in_flight::await_answer(answer, threw, finished);
    waiter.handle().resume();
    t.wait.open();
    CHECK(finished);
  }
  CHECK_EQ(arena.held(), 0u); // the request's arena stays empty: the state holds its blocks
  CHECK_EQ(memory.live, 1u);  // the request's page, in the state
  CHECK(t.kept.allocate(16, 8) != nullptr); // usable after the frame
  t.kept.release();
  CHECK_EQ(memory.live, 0u);
}
