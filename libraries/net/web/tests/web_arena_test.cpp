// A coroutine handler that takes the request's arena, over arenas that are heap blocks
// (block_arenas over malloc, the shape of http::default_arenas, whose default pool keeps
// freed blocks and so hides a use after free from ASan). Under linux-asan a frame written
// after its arena went back is a heap-use-after-free; on the other presets the cases
// check what the source got back and when. web_coro_test has the same over a source that
// counts.
#include <coroutine>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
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

struct state {
  gate wait;
  vtr::alloc::owned_arena kept; // what `keeps` moved here
};

// Takes the arena into a local: the local ends before the frame does.
web::handler_task<std::string_view> takes(state& s, const http::request& rq) {
  vtr::alloc::owned_arena held = rq.take_arena();
  co_await s.wait;
  co_return held ? "taken\n" : "none\n";
}
// Takes it into a local and gives it back at once, then suspends in the arena.
web::handler_task<std::string_view> drops(state& s, const http::request& rq) {
  rq.take_arena().release();
  co_await s.wait;
  co_return "dropped\n";
}
// Moves it into the state, past the request.
web::handler_task<std::string_view> keeps(state& s, const http::request& rq) {
  s.kept = rq.take_arena();
  co_await s.wait;
  co_return "kept\n";
}
// Binds the request and never takes the arena.
web::handler_task<std::string_view> leaves(state& s, const http::request& rq) {
  co_await s.wait;
  co_return rq.head.method;
}
struct api : web::routes<web::get<"/take", takes>, web::get<"/drop", drops>,
                         web::get<"/keep", keeps>, web::get<"/leave", leaves>> {};

// Blocks from malloc, so ASan sees a freed arena; counts what goes back.
struct malloc_blocks {
  unsigned* freed;
  void* allocate(std::size_t n, std::size_t align) noexcept {
    return std::aligned_alloc(align, (n + align - 1) / align * align);
  }
  void deallocate(void* p, std::size_t, std::size_t) noexcept {
    ++*freed;
    std::free(p);
  }
};

vtr::task<void> await_answer(web::awaited_response& a) { co_await std::move(a); }

// Serves `path` as a server would: the request and its arena outlive the answer, the
// handler is resumed once after it suspends. Returns the body; `freed` counts the arenas
// given back to the heap.
std::string run(state& s, std::string_view path, unsigned& freed,
                vtr::alloc::block_arenas<malloc_blocks>& source) {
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
    vtr::alloc::owned_arena arena(source, source.acquire());
    http::response rs(out);
    const http::request rq(head, {}, nullptr, &arena);
    {
      web::awaited_response answer = r(rq, rs);
      vtr::task<void> w = await_answer(answer);
      w.handle().resume();
      s.wait.open(); // the body ends: a local holder is destroyed before the frame
      CHECK_EQ(freed, 0u);
    }
    CHECK_EQ(freed, 0u); // the request still holds it, or the state does
  }
  body.assign(reinterpret_cast<const char*>(out.bytes().data()), out.size());
  return body;
}

} // namespace

TEST_CASE("web: a coroutine handler's local holder of the arena does not free its frame") {
  unsigned freed = 0;
  vtr::alloc::block_arenas<malloc_blocks> source(32 * 1024, malloc_blocks{&freed});
  state s;
  CHECK_EQ(run(s, "/take", freed, source), "taken\n"sv);
  CHECK_EQ(freed, 1u); // given back when the request ended
}

TEST_CASE("web: a coroutine handler that gives the arena back at once still runs in it") {
  unsigned freed = 0;
  vtr::alloc::block_arenas<malloc_blocks> source(32 * 1024, malloc_blocks{&freed});
  state s;
  CHECK_EQ(run(s, "/drop", freed, source), "dropped\n"sv);
  CHECK_EQ(freed, 1u);
}

TEST_CASE("web: a coroutine handler that never takes the arena leaves it with the request") {
  unsigned freed = 0;
  vtr::alloc::block_arenas<malloc_blocks> source(32 * 1024, malloc_blocks{&freed});
  state s;
  CHECK_EQ(run(s, "/leave", freed, source), "GET"sv);
  CHECK_EQ(freed, 1u); // back with the request when its frame ended, freed with it
}

TEST_CASE("web: a coroutine handler that keeps the arena frees it when the state releases it") {
  unsigned freed = 0;
  vtr::alloc::block_arenas<malloc_blocks> source(32 * 1024, malloc_blocks{&freed});
  state s;
  CHECK_EQ(run(s, "/keep", freed, source), "kept\n"sv);
  CHECK_EQ(freed, 0u);
  CHECK(s.kept.allocate(64, 8) != nullptr); // the head and the frame's arena, still whole
  s.kept.release();
  CHECK_EQ(freed, 1u);
}
