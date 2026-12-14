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
#include <vtr/allocators/testing/arenas.hpp>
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

using arenas_t = vtr::alloc::testing::test_arenas<2, 2048>;

// One request through the router, held while its answer is awaited.
struct in_flight {
  in_flight(router_t& r, arenas_t& source, vtr::buffer_pool& pool, std::string_view target,
            vtr::io::cancel_token stop = {})
      : head(make_head(target)), arena(source, source.acquire()),
        out(pool.try_acquire(http::response::header_room)), rs(out),
        rq(head, {}, nullptr, &arena, stop), answer(r(rq, rs)) {}
  in_flight(const in_flight&) = delete;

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
  std::size_t used() const { return arena.mark().position; }

  http::request_head head;
  vtr::alloc::owned_arena arena;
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
        source(std::make_unique<arenas_t>()), router(state) {}
  std::unique_ptr<in_flight> start(std::string_view target, vtr::io::cancel_token stop = {}) {
    return std::make_unique<in_flight>(router, *source, pool, target, stop);
  }
  std::vector<std::byte> memory;
  vtr::buffer_pool pool;
  std::unique_ptr<arenas_t> source;
  app state;
  router_t router;
};

} // namespace

TEST_CASE("web: a coroutine handler runs when its answer is awaited, its frame in the request's "
          "arena") {
  fixture f;
  auto x = f.start("/slow");
  CHECK(!x->answer.await_ready());
  CHECK_EQ(f.state.runs, 0u); // built, not started: the server starts it
  CHECK(x->used() > 0);       // its frame (and arena handle) are in the arena already
  x->drive();
  CHECK_EQ(f.state.runs, 1u);
  CHECK(f.source->holds(f.state.local)); // a local of the handler lives in the arena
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

TEST_CASE("web: an arena too small for a coroutine handler's frame answers 500 and runs nothing") {
  fixture f;
  auto x = f.start("/big"); // 4 KB of locals, a 2 KB arena
  CHECK(x->answer.await_ready());
  CHECK_EQ(x->rs.status, 500);
  CHECK_EQ(f.router.stats().no_room, 1u);
  CHECK_EQ(x->used(), 0u); // rewound
  x->drive();
  CHECK(x->finished);
  CHECK_EQ(f.state.runs, 0u);
}

TEST_CASE("web: a coroutine handler's frame or arena handle that does not fit answers 500") {
  // The arena handle is the loan's first allocation, the frame its second: each fails in
  // turn, and nothing is left in the arena.
  for (unsigned fail : {1u, 2u}) {
    fixture f;
    f.source->fail_at = fail;
    auto x = f.start("/slow");
    CHECK(x->answer.await_ready());
    CHECK_EQ(x->rs.status, 500);
    CHECK_EQ(x->used(), 0u);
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
  CHECK_EQ(f.source->lent, f.source->returned);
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

// A coroutine handler's frame is in the arena that take_arena() hands out. A holder that is
// a local of the handler is destroyed when the body ends, before final_suspend, while the
// frame (its promise, the continuation the final awaiter resumes, the value finish_route
// writes) is still in the arena: the arena must not go back then. This source does not
// poison what it gets back, so the cases count returns rather than crash; web_arena_test
// runs the same over heap blocks, for ASan.
namespace {
struct quiet_arenas {
  using arena_type = vtr::alloc::span_arena;
  arena_type* acquire() noexcept {
    ++lent;
    arena.reset();
    return &arena;
  }
  void release(arena_type*) noexcept { ++returned; }
  [[nodiscard]] bool holds(const void* where) const noexcept {
    const auto* b = static_cast<const std::byte*>(where);
    return b >= mem && b < mem + sizeof mem;
  }
  alignas(16) std::byte mem[8192]{};
  arena_type arena{mem};
  unsigned lent = 0, returned = 0;
};
struct taker {
  quiet_arenas* source = nullptr;
  gate wait;
  unsigned returned_at_end = ~0u; // the source's returns when the body's last local ended
  bool local_in_arena = false;
  vtr::alloc::owned_arena kept; // what `keeps` moved into the state
};
struct end_watch {
  taker& owner;
  ~end_watch() {
    owner.returned_at_end = owner.source->returned;
    owner.local_in_arena = owner.source->holds(this);
  }
};
web::handler_task<std::string_view> takes(taker& t, const http::request& rq) {
  end_watch w{t};
  vtr::alloc::owned_arena held = rq.take_arena();
  co_await t.wait;
  co_return "taken\n";
}
// Moves the arena into the state, past the request.
web::handler_task<std::string_view> keeps(taker& t, const http::request& rq) {
  t.kept = rq.take_arena();
  co_await t.wait;
  co_return t.kept ? "kept\n" : "none\n";
}
struct taker_api : web::routes<web::get<"/take", takes>, web::get<"/keep", keeps>> {};
} // namespace

TEST_CASE("web: a coroutine handler that takes the arena into a local keeps it until its frame "
          "ends") {
  fixture f;
  quiet_arenas source;
  taker t;
  t.source = &source;
  web::router<taker_api, taker> r(t);
  const http::request_head head = in_flight::make_head("/take");
  vtr::alloc::owned_arena arena(source, source.acquire());
  vtr::lease out = f.pool.try_acquire(http::response::header_room);
  {
    http::response rs(out);
    const http::request rq(head, {}, nullptr, &arena);
    web::awaited_response answer = r(rq, rs);
    bool threw = false, finished = false;
    vtr::task<void> waiter = in_flight::await_answer(answer, threw, finished);
    waiter.handle().resume();
    t.wait.open();
    CHECK(finished);
    CHECK(t.local_in_arena);         // the frame is in the arena the handler took
    CHECK_EQ(t.returned_at_end, 0u); // not given back when the body's locals end
    CHECK_EQ(source.returned, 0u);   // nor while the answer still holds the frame
  }
  CHECK(arena); // back with the request after the frame, given back when the request ends
  CHECK_EQ(source.returned, 0u);
  arena.release();
  CHECK_EQ(source.returned, 1u);
}

TEST_CASE("web: a coroutine handler that keeps the arena it took gives it back when it releases") {
  fixture f;
  quiet_arenas source;
  taker t;
  t.source = &source;
  web::router<taker_api, taker> r(t);
  const http::request_head head = in_flight::make_head("/keep");
  vtr::alloc::owned_arena arena(source, source.acquire());
  vtr::lease out = f.pool.try_acquire(http::response::header_room);
  {
    http::response rs(out);
    const http::request rq(head, {}, nullptr, &arena);
    web::awaited_response answer = r(rq, rs);
    bool threw = false, finished = false;
    vtr::task<void> waiter = in_flight::await_answer(answer, threw, finished);
    waiter.handle().resume();
    t.wait.open();
    CHECK(finished);
  }
  CHECK(!arena); // the request's holder stays empty: the state holds the arena
  CHECK_EQ(source.returned, 0u);
  void* more = t.kept.allocate(16, 8); // still the request's arena, usable after its frame
  CHECK(more != nullptr);
  CHECK(source.holds(more));
  t.kept.release();
  CHECK_EQ(source.returned, 1u);
}
