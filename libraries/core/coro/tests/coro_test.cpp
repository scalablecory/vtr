#include <array>
#include <cstdint>
#include <cstring>
#include <vector>
#include <vtr/allocators/single_instance.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/task_awaiter.hpp>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/testing/panics.hpp>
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

template <class A>
vtr::task<int> pooled(std::allocator_arg_t, A&, int x) {
  co_return x + 1;
}

// Not inlined, so the optimizer cannot elide the child frame into the parent's (HALO,
// which clang does at -O2): the test needs the allocation to actually happen.
template <class A>
[[gnu::noinline]] vtr::task<int> make_pooled(A& r, int x) {
  return pooled(std::allocator_arg, r, x);
}

template <class A>
vtr::task<void> uses_pool(A& r, int* out) {
  *out = co_await make_pooled(r, 41);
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

TEST_CASE("coro: a frame from an allocator passed by argument is freed to it") {
  vtr::testing::counting_frames pool;
  int out = 0;
  vtr::start_detached(uses_pool(pool, &out));
  CHECK_EQ(out, 42);
  CHECK_EQ(pool.in_use(), 0u);
  CHECK_EQ(pool.high_water, 1u);
}

namespace {
// Member coroutines of a frame_allocator_owner use its allocator with no allocator argument.
template <class P>
struct owner {
  P* frames;
  int value = 0;
  P& coroutine_frame_allocator() const noexcept { return *frames; }
  // noinline: clang -O2 would otherwise elide inner's frame into outer's (HALO).
  [[gnu::noinline]] vtr::task<int> inner() { co_return value + 1; }
  vtr::task<void> outer(int* out) {
    std::byte big[600]; // a larger frame than inner()'s: all of it live across the await
    std::memset(big, 1, sizeof big);
    const int v = co_await inner();
    *out = v + std::to_integer<int>(big[static_cast<std::size_t>(v) % sizeof big]);
  }
};
static_assert(vtr::frame_allocator_owner<owner<vtr::testing::counting_frames>>);
// A stateless allocator may be named by value; a stateful one only by reference (its
// frames keep its address).
struct default_owner {
  vtr::alloc::default_pool coroutine_frame_allocator() const noexcept { return {}; }
};
static_assert(vtr::frame_allocator_owner<default_owner>);
struct stateful_by_value {
  struct alloc {
    int state = 0;
    void* allocate(std::size_t, std::size_t = vtr::alloc::natural) noexcept { return nullptr; }
    void deallocate(void*, std::size_t, std::size_t = vtr::alloc::natural) noexcept {}
  };
  alloc coroutine_frame_allocator() const noexcept { return {}; }
};
static_assert(!vtr::frame_allocator_owner<stateful_by_value>);
// The allocator a class keeps costs it nothing when stateless, a pointer otherwise.
struct keeps_default {
  void* p;
  [[no_unique_address]] vtr::alloc::held_allocator<vtr::alloc::default_pool> frames;
};
static_assert(sizeof(keeps_default) == sizeof(void*));
static_assert(sizeof(vtr::alloc::held_allocator<vtr::testing::counting_frames>) == sizeof(void*));
} // namespace

TEST_CASE("coro: member coroutines of a frame_allocator_owner use its frames") {
  vtr::testing::counting_frames pool;
  owner<decltype(pool)> o{&pool, 40};
  int out = 0;
  vtr::start_detached(o.outer(&out));
  CHECK_EQ(out, 42);
  CHECK_EQ(pool.high_water, 2u); // outer and inner, both from the pool
  CHECK(pool.largest > 600);     // outer's array is in its frame
  CHECK_EQ(pool.in_use(), 0u);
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
  const auto before = vtr::alloc::default_pool::stats();
  vtr::start_detached(join_three(a, b, counter, done));
  CHECK_EQ(counter, 1);
  CHECK(!done);
  b.fire();
  CHECK(!done);
  a.fire();
  CHECK_EQ(counter, 3);
  CHECK(done);
  const auto after = vtr::alloc::default_pool::stats(); // each frame freed, and freed once
  CHECK_EQ(after.allocations - before.allocations, after.frees - before.frees);
}

namespace {
// Counts the objects of it that live, in the frames of tasks that a test destroys.
struct counted {
  int& live;
  explicit counted(int& n) : live(n) { ++live; }
  counted(const counted&) = delete;
  counted& operator=(const counted&) = delete;
  ~counted() { --live; }
};
vtr::task<void> holds(manual_event& e, int& live, int& ended) {
  counted mine(live);
  co_await e;
  ++ended;
}
vtr::task<void> holds_three(std::array<manual_event, 3>& on, int& live, int& ended) {
  counted mine(live);
  co_await vtr::when_all(holds(on[0], live, ended), holds(on[1], live, ended),
                         holds(on[2], live, ended));
  ++ended;
}
vtr::task<void> holds_nested(std::array<manual_event, 3>& on, manual_event& own, int& live,
                             int& ended) {
  co_await vtr::when_all(holds(own, live, ended), holds_three(on, live, ended));
  ++ended;
}
} // namespace

TEST_CASE("coro: destroying a coroutine whose when_all still runs destroys the children that "
          "have not ended") {
  // Every set of children that have ended before the coroutine is destroyed, but all three.
  for (unsigned fired = 0; fired < 7; ++fired) {
    std::array<manual_event, 3> on;
    int live = 0, ended = 0;
    const auto before = vtr::alloc::default_pool::stats();
    const auto waiting = vtr::make_detached(holds_three(on, live, ended));
    waiting.resume();
    CHECK_EQ(live, 4);
    int expected = 0;
    for (unsigned i = 0; i < 3; ++i)
      if (fired >> i & 1) {
        on[i].fire();
        ++expected;
      }
    CHECK_EQ(live, 4 - expected);
    waiting.destroy();
    CHECK_EQ(live, 0);
    CHECK_EQ(ended, expected); // no child ran on, and nor did the coroutine
    const auto after = vtr::alloc::default_pool::stats(); // each frame freed, and freed once
    CHECK_EQ(after.allocations - before.allocations, after.frees - before.frees);
  }
}

TEST_CASE("coro: destroying a coroutine destroys a when_all inside its when_all") {
  std::array<manual_event, 3> on;
  manual_event own;
  int live = 0, ended = 0;
  const auto before = vtr::alloc::default_pool::stats();
  const auto waiting = vtr::make_detached(holds_nested(on, own, live, ended));
  waiting.resume();
  CHECK_EQ(live, 5);
  on[1].fire();
  waiting.destroy();
  CHECK_EQ(live, 0);
  CHECK_EQ(ended, 1);
  const auto after = vtr::alloc::default_pool::stats();
  CHECK_EQ(after.allocations - before.allocations, after.frees - before.frees);
}

namespace {
// Fires an event when it is destroyed, as a guard that lets the next waiter go on does.
struct fires_at_end {
  manual_event& next;
  explicit fires_at_end(manual_event& e) : next(e) {}
  fires_at_end(const fires_at_end&) = delete;
  fires_at_end& operator=(const fires_at_end&) = delete;
  ~fires_at_end() {
    if (next.waiter)
      next.fire();
  }
};
vtr::task<void> holds_and_fires(manual_event& e, manual_event& next, int& live, int& ended) {
  counted mine(live);
  fires_at_end at_end(next);
  co_await e;
  ++ended;
}
vtr::task<void> join_two_linked(manual_event& a, manual_event& b, int& live, int& ended,
                                bool& resumed) {
  co_await vtr::when_all(holds_and_fires(a, b, live, ended), holds_and_fires(b, a, live, ended));
  resumed = true;
}
} // namespace

TEST_CASE("coro: a child that ends while its when_all is destroyed is destroyed once, and "
          "does not resume the coroutine") {
  manual_event a, b;
  int live = 0, ended = 0;
  bool resumed = false;
  const auto before = vtr::alloc::default_pool::stats();
  const auto waiting = vtr::make_detached(join_two_linked(a, b, live, ended, resumed));
  waiting.resume();
  CHECK_EQ(live, 2);
  // The child destroyed first fires the other's event. That one then runs to its end, and
  // must not fire back at a frame that is going: its event has no waiter any more.
  std::exchange(b.waiter, {}); // the second child's own wait: nobody will fire it
  waiting.destroy();
  CHECK_EQ(live, 0);
  CHECK_EQ(ended, 1);
  CHECK(!resumed);
  const auto after = vtr::alloc::default_pool::stats();
  CHECK_EQ(after.allocations - before.allocations, after.frees - before.frees);
}

TEST_CASE("coro: a when_all never awaited frees its children") {
  vtr::testing::counting_frames pool;
  owner<decltype(pool)> o{&pool, 1};
  int out = 0;
  {
    auto all = vtr::when_all(o.outer(&out), o.inner());
    CHECK(pool.in_use() >= 1u); // two, or one where clang -O2 elides inner()'s (HALO)
  }
  CHECK_EQ(pool.in_use(), 0u);
  CHECK_EQ(out, 0); // never ran
}

// ---------------------------------------------------------------- the allocator family

namespace {
// A stateful allocator with a real deallocate: its frames carry a two-word trailer.
struct counting_alloc {
  int live = 0;
  int allocations = 0;
  std::size_t bytes = 0; // back to 0 only if every deallocate gives the allocated size
  int unnatural = 0;     // requests for other than the natural alignment, either way
  void* allocate(std::size_t n, std::size_t align = vtr::alloc::natural) noexcept {
    ++live;
    ++allocations;
    bytes += n;
    unnatural += align != vtr::alloc::natural;
    return ::operator new(n, std::align_val_t{vtr::alloc::resolve_alignment(n, align)},
                          std::nothrow);
  }
  void deallocate(void* p, std::size_t n, std::size_t align = vtr::alloc::natural) noexcept {
    --live;
    bytes -= n;
    unnatural += align != vtr::alloc::natural;
    ::operator delete(p, n, std::align_val_t{vtr::alloc::resolve_alignment(n, align)});
  }
};

// A stateful arena whose deallocate is a no-op: its frames carry no trailer. Bumps through
// a room of its own, aligning each block as asked.
struct bump_arena {
  static constexpr bool deallocate_is_noop = true;
  alignas(64) std::byte room[8192];
  std::size_t used = 0;
  int allocations = 0;
  void* allocate(std::size_t n, std::size_t align = vtr::alloc::natural) noexcept {
    const std::size_t a = vtr::alloc::resolve_alignment(n, align);
    const std::size_t start = (used + a - 1) & ~(a - 1);
    if (start > sizeof room || n > sizeof room - start)
      return nullptr;
    used = start + n;
    ++allocations;
    return room + start;
  }
  void deallocate(void*, std::size_t, std::size_t = vtr::alloc::natural) noexcept {}
};

// noinline throughout: clang -O2 would otherwise elide the child frames (HALO), and the
// tests need the allocations to happen.
template <class A>
[[gnu::noinline]] vtr::task<int> child(std::allocator_arg_t, A&, int x) {
  co_return x + 1;
}
template <class A>
[[gnu::noinline]] vtr::task<int> typed_child(std::allocator_arg_t, A&, int x) {
  co_return x * 3;
}
[[gnu::noinline]] vtr::task<int> default_child(int x) { co_return x - 1; }

vtr::task<void> run_typed(counting_alloc& c, bump_arena& ar, int* out) {
  vtr::alloc::cpu_bump per_cpu;
  vtr::alloc::default_pool pool;
  *out = co_await typed_child(std::allocator_arg, c, 1);        // 3: two-word trailer
  *out += co_await typed_child(std::allocator_arg, ar, 2);      // 6: deallocate is a no-op
  *out += co_await typed_child(std::allocator_arg, per_cpu, 3); // 9: stateless, noop
  *out += co_await typed_child(std::allocator_arg, pool, 4);    // 12: the default
}

// A loop calling a child again and again, its frame from one single-instance pool over the
// allocator it was given (by type, as every coroutine takes its allocator).
template <class A>
vtr::task<void> loop(std::allocator_arg_t, A& a, int n, int* sum, std::size_t* acquisitions) {
  vtr::alloc::single_instance_over<A> cache(a);
  for (int i = 0; i < n; ++i)
    *sum += co_await child(std::allocator_arg, cache, i);
  *acquisitions = cache.acquisitions();
}
} // namespace

TEST_CASE("coro: a frame from any allocator of the family is freed to it") {
  counting_alloc c;
  bump_arena ar;
  int out = 0;
  vtr::start_detached(run_typed(c, ar, &out));
  CHECK_EQ(out, 3 + 6 + 9 + 12);
  CHECK_EQ(c.allocations, 1);
  CHECK_EQ(c.live, 0); // freed through the trailer's object pointer
  CHECK_EQ(c.bytes, 0u);
  CHECK_EQ(c.unnatural, 0); // frames ask for the natural alignment, both ways
  CHECK_EQ(ar.allocations, 1);
}

TEST_CASE("coro: frames default to the bucketed pool") {
  const auto before = vtr::alloc::default_pool::stats();
  int out = 0;
  vtr::start_detached(outer(&out));
  CHECK_EQ(out, 2 * 3 + 2 * 6 + 7);
  const auto after = vtr::alloc::default_pool::stats();
  CHECK(after.allocations > before.allocations);
  CHECK_EQ(after.allocations - before.allocations, after.frees - before.frees);
  // Freed frames are reused: the same coroutine again carves nothing new.
  vtr::start_detached(outer(&out));
  CHECK_EQ(vtr::alloc::default_pool::stats().carved, after.carved);
  auto t = default_child(5);
  CHECK(t.valid());
}

TEST_CASE("coro: an allocator passed by type carries through nested calls") {
  counting_alloc c;
  int sum = 0;
  std::size_t acquisitions = 0;
  // loop's frame and the cache's block
  vtr::start_detached(loop(std::allocator_arg, c, 10, &sum, &acquisitions));
  CHECK_EQ(sum, 55);
  CHECK_EQ(acquisitions, 1u); // one block for ten calls
  CHECK_EQ(c.allocations, 2);
  CHECK_EQ(c.live, 0);
  CHECK_EQ(c.bytes, 0u);
  vtr::alloc::default_pool d;
  vtr::start_detached(loop(std::allocator_arg, d, 5, &sum, &acquisitions));
  CHECK_EQ(sum, 55 + 15);
  CHECK_EQ(acquisitions, 1u);
  vtr::testing::counting_frames pool;
  vtr::start_detached(loop(std::allocator_arg, pool, 3, &sum, &acquisitions));
  CHECK_EQ(pool.high_water, 2u);
  CHECK_EQ(pool.in_use(), 0u);
}

namespace {
// A frame over 64 bytes: its natural alignment is 64. The buffer lives across a suspension
// point, so it is in the frame.
[[gnu::noinline]] vtr::task<int> wide(int x) {
  volatile char buf[200];
  buf[x] = static_cast<char>(x);
  co_await std::suspend_never{};
  co_return buf[x];
}
template <class A>
[[gnu::noinline]] vtr::task<int> wide_from(std::allocator_arg_t, A&, int x) {
  volatile char buf[200];
  buf[x] = static_cast<char>(x);
  co_await std::suspend_never{};
  co_return buf[x];
}
bool frame_aligned_64(const auto& t) {
  return reinterpret_cast<std::uintptr_t>(t.handle().address()) % 64 == 0;
}
} // namespace

TEST_CASE("coro: frames are aligned naturally, from every source") {
  bool ok = true;
  // The allocators first: they must outlive the frames (destroyed with `held`).
  bump_arena ar;
  vtr::testing::counting_frames pool;
  vtr::alloc::cpu_bump per_cpu;
  std::vector<vtr::task<int>> held; // live at once, so each is a separate block
  for (int i = 0; i < 8; ++i)
    held.push_back(wide(i));
  for (int i = 0; i < 4; ++i) {
    held.push_back(wide_from(std::allocator_arg, ar, i));
    held.push_back(wide_from(std::allocator_arg, pool, i));
    held.push_back(wide_from(std::allocator_arg, per_cpu, i));
  }
  for (auto& t : held)
    ok &= frame_aligned_64(t);
  CHECK(ok);
}

namespace {
vtr::task<int> counted_leaf(int x, int* started) {
  ++*started;
  if (x < 0)
    throw x;
  co_return x * 2;
}
vtr::task<void> await_as_awaiter(int x, int* started, int* before, int* out) {
  vtr::task_awaiter<int> made(counted_leaf(x, started));
  vtr::task_awaiter<int> moved(std::move(made)); // the frame stays where it is
  *before = *started;
  try {
    *out = co_await moved;
  } catch (int thrown) {
    *out = thrown;
  }
}
} // namespace

TEST_CASE("coro: a task_awaiter starts its task when awaited and gives its value or its throw") {
  int started = 0, before = -1, out = 0;
  vtr::start_detached(await_as_awaiter(21, &started, &before, &out));
  CHECK_EQ(before, 0);
  CHECK_EQ(started, 1);
  CHECK_EQ(out, 42);
  vtr::start_detached(await_as_awaiter(-5, &started, &before, &out));
  CHECK_EQ(started, 2);
  CHECK_EQ(out, -5);
}

TEST_CASE("coro: a task_awaiter that is not awaited frees its task's frame") {
  vtr::testing::counting_frames frames;
  {
    vtr::task_awaiter<int> unused(child(std::allocator_arg, frames, 1)); // never elided
    CHECK_EQ(frames.in_use(), 1u);
  }
  CHECK_EQ(frames.in_use(), 0u);
}

// CA-8: below 256 bytes the default pool's buckets are not all 64-aligned, so a frame of
// 65 to 192 bytes is aligned naturally only if it asks for natural alignment, and is
// reused from its bucket only if the free names the same one.
TEST_CASE("coro: small default-pool frames are 64-aligned and reused from their bucket") {
  for (std::size_t n : {72u, 100u, 140u, 180u}) {
    void* p = vtr::frame_allocate(n, vtr::alloc::default_pool{});
    CHECK(reinterpret_cast<std::uintptr_t>(p) % 64 == 0);
    vtr::frame_deallocate(p, n);
    void* q = vtr::frame_allocate(n, vtr::alloc::default_pool{});
    CHECK(q == p);
    vtr::frame_deallocate(q, n);
  }
}
