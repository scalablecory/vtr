// A coroutine handler that takes the request's arena, over an arena_memory whose blocks
// come from operator new (the default pool keeps freed blocks and so hides a use after free
// from ASan). Under linux-asan a frame written after its block went back is a
// heap-use-after-free; on the other presets the cases check what the memory got back and
// when. web_coro_test has the same over a memory that counts and fails.
#include <coroutine>
#include <cstring>
#include <new>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/arena/arena.hpp>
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

// Blocks from operator new, so ASan sees a freed one; counts what is out. A block given back is
// overwritten first, so a frame still running in it fails on every preset, not only
// under ASan.
struct malloc_blocks {
  unsigned live = 0;  // blocks out now
  unsigned freed = 0; // blocks given back
  static void* take(void* ctx, std::size_t n, std::size_t align) noexcept {
    ++static_cast<malloc_blocks*>(ctx)->live;
    return ::operator new(n, std::align_val_t{align}, std::nothrow);
  }
  static void give(void* ctx, void* p, std::size_t n, std::size_t align) noexcept {
    auto* self = static_cast<malloc_blocks*>(ctx);
    --self->live;
    ++self->freed;
    std::memset(p, 0xdd, n);
    ::operator delete(p, std::align_val_t{align});
  }
};

struct state {
  explicit state(vtr::alloc::arena_memory& memory) : kept(memory) {}
  gate wait;
  vtr::alloc::arena kept; // what `keeps` took
};

// Takes the arena into a local: the local ends before the frame does.
web::handler_task<std::string_view> takes(state& s, const http::request& rq) {
  (void)rq.arena().allocate(64, 8); // so that the arena holds a block
  vtr::alloc::arena held(*rq.arena().memory());
  rq.take_arena(held);
  co_await s.wait;
  co_return held.held() != 0 ? "taken\n" : "none\n";
}
// Takes it into a local and gives it back at once, then suspends.
web::handler_task<std::string_view> drops(state& s, const http::request& rq) {
  (void)rq.arena().allocate(64, 8);
  {
    vtr::alloc::arena held(*rq.arena().memory());
    rq.take_arena(held);
  }
  co_await s.wait;
  co_return "dropped\n";
}
// Takes it into the state, past the request.
web::handler_task<std::string_view> keeps(state& s, const http::request& rq) {
  (void)rq.arena().allocate(64, 8);
  rq.take_arena(s.kept);
  co_await s.wait;
  co_return "kept\n";
}
// Binds the request and never takes the arena.
web::handler_task<std::string_view> leaves(state& s, const http::request& rq) {
  (void)rq.arena().allocate(64, 8);
  co_await s.wait;
  co_return rq.head.method;
}
// Binds the request and the arena, holds the taken arena across its suspension, gives it
// back, then allocates through its web::arena& (the request's arena, empty after the take).
web::handler_task<std::string_view> takes_both(state& s, const http::request& rq,
                                               web::arena& handle) {
  (void)rq.arena().allocate(64, 8);
  vtr::alloc::arena held(*rq.arena().memory());
  rq.take_arena(held);
  co_await s.wait;
  held.release();
  co_return handle.allocate(8, 8) != nullptr ? "handle\n" : "none\n";
}
struct api
    : web::routes<web::get<"/take", takes>, web::get<"/drop", drops>, web::get<"/keep", keeps>,
                  web::get<"/leave", leaves>, web::get<"/both", takes_both>> {};

vtr::task<void> await_answer(web::awaited_response& a) { co_await std::move(a); }

// Serves `path` as a server would: the request and its arena outlive the answer, the
// handler is resumed once after it suspends. Returns the body; `request_held` is what the
// request's arena held at its end.
std::string run(state& s, std::string_view path, vtr::alloc::arena_memory& memory,
                std::size_t* request_held) {
  web::router<api, state> r(s);
  http::request_head head{};
  head.method = "GET";
  head.target = path;
  head.host = "a";
  std::vector<std::byte> mem(vtr::buffer_pool::memory_required(4096, 1));
  vtr::buffer_pool pool(mem, 4096, 1);
  vtr::lease out = pool.try_acquire(http::response::header_room);
  std::string body;
  {
    vtr::alloc::arena arena(memory);
    http::response rs(out);
    const http::request rq(head, {}, nullptr, arena);
    {
      web::awaited_response answer = r(rq, rs);
      vtr::task<void> w = await_answer(answer);
      w.handle().resume();
      s.wait.open(); // the body ends: a local arena is released before the frame ends
    }
    *request_held = arena.held();
  }
  body.assign(reinterpret_cast<const char*>(out.bytes().data()), out.size());
  return body;
}

// An arena_memory over `blocks`: pages of 1 KiB, so the frame and the handler's
// allocation take blocks of their own; no spare kept, so every block is back in `blocks`
// when its arena ends.
vtr::alloc::arena_memory memory_over(malloc_blocks& blocks) {
  return {.page_bytes = 1024,
          .take = &malloc_blocks::take,
          .give = &malloc_blocks::give,
          .ctx = &blocks,
          .keep_spare = false};
}

} // namespace

TEST_CASE("web: a coroutine handler's local arena that took the request's does not free its "
          "frame") {
  malloc_blocks blocks;
  vtr::alloc::arena_memory memory = memory_over(blocks);
  state s(memory);
  std::size_t request_held = 0;
  CHECK_EQ(run(s, "/take", memory, &request_held), "taken\n"sv);
  CHECK_EQ(request_held, 0u); // the handler's local had it
  CHECK_EQ(blocks.live, 0u);
  CHECK(blocks.freed >= 2u); // the frame's block and the request's
}

TEST_CASE("web: a coroutine handler's web::arena& stays usable after it took the request's "
          "arena") {
  malloc_blocks blocks;
  vtr::alloc::arena_memory memory = memory_over(blocks);
  state s(memory);
  std::size_t request_held = 0;
  CHECK_EQ(run(s, "/both", memory, &request_held), "handle\n"sv);
  CHECK(request_held != 0u); // the handle's allocation, after the take
  CHECK_EQ(blocks.live, 0u);
}

TEST_CASE("web: a coroutine handler that gives the arena back at once still runs") {
  malloc_blocks blocks;
  vtr::alloc::arena_memory memory = memory_over(blocks);
  state s(memory);
  std::size_t request_held = 0;
  CHECK_EQ(run(s, "/drop", memory, &request_held), "dropped\n"sv);
  CHECK_EQ(request_held, 0u);
  CHECK_EQ(blocks.live, 0u);
}

TEST_CASE("web: a coroutine handler that never takes the arena leaves it with the request") {
  malloc_blocks blocks;
  vtr::alloc::arena_memory memory = memory_over(blocks);
  state s(memory);
  std::size_t request_held = 0;
  CHECK_EQ(run(s, "/leave", memory, &request_held), "GET"sv);
  CHECK(request_held != 0u); // the handler's allocation, until the request ended
  CHECK_EQ(blocks.live, 0u);
}

TEST_CASE("web: a coroutine handler that keeps the arena frees it when the state releases it") {
  malloc_blocks blocks;
  vtr::alloc::arena_memory memory = memory_over(blocks);
  state s(memory);
  std::size_t request_held = 0;
  CHECK_EQ(run(s, "/keep", memory, &request_held), "kept\n"sv);
  CHECK_EQ(request_held, 0u);
  CHECK_EQ(blocks.live, 1u); // the state's: the request's block, still whole
  CHECK(s.kept.allocate(64, 8) != nullptr);
  s.kept.release();
  CHECK_EQ(blocks.live, 0u);
}
