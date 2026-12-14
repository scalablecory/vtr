// Review repro WEB-1 under ASan: a coroutine handler that takes the request's arena into a
// local, the arena a heap block (as http::default_arenas's are, whose default pool keeps
// its blocks instead, hiding it from ASan): the frame is written after the block is freed.
//   tools/probe.py libraries/net/web/tests/review/take_arena_asan.cpp --cxx clang \
//     --flags="-fsanitize=address -O1"
#include "../../../uri/src/percent.cpp"
#include "../../../uri/src/uri.cpp"
#include "../../src/negotiate.cpp"
#include "../../src/respond.cpp"
#include <coroutine>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/web/router.hpp>

namespace web = vtr::web;
namespace http = vtr::http;

struct gate {
  std::coroutine_handle<> waiting;
  bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<> h) noexcept { waiting = h; }
  void await_resume() const noexcept {}
};
struct state {
  gate wait;
};
web::handler_task<std::string_view> takes(state& s, const http::request& rq) {
  vtr::alloc::owned_arena held = rq.take_arena();
  co_await s.wait;
  co_return "taken\n";
}
struct api : web::routes<web::get<"/take", takes>> {};

// Blocks from malloc, so ASan sees a freed arena.
struct malloc_blocks {
  void* allocate(std::size_t n, std::size_t align) noexcept {
    return std::aligned_alloc(align, (n + align - 1) / align * align);
  }
  void deallocate(void* p, std::size_t, std::size_t) noexcept { std::free(p); }
};

vtr::task<void> await_answer(web::awaited_response& a) { co_await std::move(a); }

int main() {
  state s;
  web::router<api, state> r(s);
  vtr::alloc::block_arenas<malloc_blocks> source(32 * 1024);
  http::request_head head{};
  head.method = "GET";
  head.target = "/take";
  head.host = "a";
  vtr::alloc::owned_arena arena(source, source.acquire());
  std::vector<std::byte> mem(vtr::buffer_pool::memory_required(4096, 1));
  vtr::buffer_pool pool(mem, 4096, 1);
  vtr::lease out = pool.try_acquire(http::response::header_room);
  http::response rs(out);
  const http::request rq(head, {}, nullptr, &arena);
  web::awaited_response answer = r(rq, rs);
  vtr::task<void> w = await_answer(answer);
  w.handle().resume();
  std::exchange(s.wait.waiting, {}).resume(); // the body ends: `held` frees the block
  std::printf("status %u\n", rs.status);
}
