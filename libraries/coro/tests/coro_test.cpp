#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/testing/testing.hpp>

namespace {

vtr::task<int> leaf(int x) { co_return x * 2; }

vtr::task<int> middle(int x) {
  int a = co_await leaf(x);
  int b = co_await leaf(a);
  co_return a + b;
}

struct move_only {
  explicit move_only(int v) : value(v) {}
  move_only(move_only&&) = default;
  move_only& operator=(move_only&&) = default;
  int value;
};

vtr::task<move_only> make_move_only() { co_return move_only{7}; }

vtr::task<void> outer(int* out) {
  *out = co_await middle(3);
  auto m = co_await make_move_only();
  *out += m.value;
}

// A manual "event" so tests can suspend and resume a task without an executor.
struct manual_event {
  std::coroutine_handle<> waiter;
  bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<> h) noexcept { waiter = h; }
  void await_resume() noexcept {}
  void fire() { std::exchange(waiter, {}).resume(); }
};

vtr::task<void> waits(manual_event& e, int& stage) {
  stage = 1;
  co_await e;
  stage = 2;
}

vtr::task<int> pooled(std::allocator_arg_t, vtr::frame_resource&, int x) { co_return x + 1; }

vtr::task<void> uses_pool(vtr::frame_resource& r, int* out) {
  *out = co_await pooled(std::allocator_arg, r, 41);
}

} // namespace

static_assert(sizeof(vtr::task<int>) == sizeof(void*));
static_assert(!std::is_copy_constructible_v<vtr::task<int>>);

TEST_CASE("coro: nested tasks with symmetric transfer") {
  int out = 0;
  vtr::start_detached(outer(&out));
  CHECK_EQ(out, 6 + 12 + 7);
}

TEST_CASE("coro: lazy start and external resumption") {
  manual_event e;
  int stage = 0;
  auto t = waits(e, stage);
  CHECK_EQ(stage, 0); // lazy
  struct hook : vtr::detached_hook {
    bool done = false;
  } h;
  h.on_done = [](vtr::detached_hook* self) noexcept { static_cast<hook*>(self)->done = true; };
  vtr::start_detached(std::move(t), &h);
  CHECK_EQ(stage, 1);
  CHECK(!h.done);
  e.fire();
  CHECK_EQ(stage, 2);
  CHECK(h.done);
}

TEST_CASE("coro: destroying an unstarted task frees it") {
  manual_event e;
  int stage = 0;
  {
    auto t = waits(e, stage);
  }
  CHECK_EQ(stage, 0);
}

TEST_CASE("coro: fixed frame pool provides bounded frame storage") {
  vtr::fixed_frame_pool<256, 2> pool;
  int out = 0;
  vtr::start_detached(uses_pool(pool, &out));
  CHECK_EQ(out, 42);
  CHECK_EQ(pool.in_use(), 0u);
  CHECK_EQ(pool.high_water(), 1u);
}
