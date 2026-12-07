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

// Not inlined, so the optimizer cannot elide the child frame into the parent's (HALO,
// which clang does at -O2): the test needs the allocation to actually happen.
[[gnu::noinline]] vtr::task<int> make_pooled(vtr::frame_resource& r, int x) {
  return pooled(std::allocator_arg, r, x);
}

vtr::task<void> uses_pool(vtr::frame_resource& r, int* out) { *out = co_await make_pooled(r, 41); }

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

#include <vtr/coro/when_all.hpp>

namespace {
vtr::task<void> step(manual_event& e, int& counter) {
  co_await e;
  ++counter;
}
vtr::task<int> immediate(int& counter) {
  ++counter;
  co_return 5;
}
vtr::task<void> join_three(manual_event& a, manual_event& b, int& counter, bool& done) {
  co_await vtr::when_all(step(a, counter), step(b, counter), immediate(counter));
  done = true;
}
} // namespace

TEST_CASE("coro: when_all resumes parent after the last child") {
  manual_event a, b;
  int counter = 0;
  bool done = false;
  vtr::start_detached(join_three(a, b, counter, done));
  CHECK_EQ(counter, 1);
  CHECK(!done);
  b.fire();
  CHECK(!done);
  a.fire();
  CHECK_EQ(counter, 3);
  CHECK(done);
}
