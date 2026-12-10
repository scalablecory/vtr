#include <cstdint>
#include <cstring>
#include <vector>
#include <vtr/allocators/single_instance.hpp>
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

namespace {
// Member coroutines of a frame_resource_owner use its resource with no allocator argument.
struct owner {
  vtr::frame_resource* frames = nullptr;
  int value = 0;
  vtr::frame_resource* coroutine_frame_resource() const noexcept { return frames; }
  // noinline: clang -O2 would otherwise elide inner's frame into outer's (HALO).
  [[gnu::noinline]] vtr::task<int> inner() { co_return value + 1; }
  vtr::task<void> outer(int* out) {
    std::byte big[600]; // a larger frame than inner()'s: all of it live across the await
    std::memset(big, 1, sizeof big);
    const int v = co_await inner();
    *out = v + std::to_integer<int>(big[static_cast<std::size_t>(v) % sizeof big]);
  }
};
static_assert(vtr::frame_resource_owner<owner>);
} // namespace

TEST_CASE("coro: member coroutines of a frame_resource_owner use its frames") {
  vtr::fixed_frame_pool<2048, 2> pool;
  owner o{&pool, 40};
  int out = 0;
  vtr::start_detached(o.outer(&out));
  CHECK_EQ(out, 42);
  CHECK_EQ(pool.high_water(), 2u); // outer and inner, both from the pool
  CHECK_EQ(pool.in_use(), 0u);
  o.frames = nullptr; // the default again
  vtr::start_detached(o.outer(&out));
  CHECK_EQ(pool.high_water(), 2u);
}

TEST_CASE("coro: a frame pool set picks the smallest class that fits, then the fallback") {
  vtr::frame_pool_set<vtr::fixed_frame_pool<256, 1>, vtr::fixed_frame_pool<2048, 1>> set;
  owner o{&set, 1};
  int out = 0;
  vtr::start_detached(o.outer(&out)); // outer (> 600 bytes) in 2048; inner in 256
  CHECK_EQ(out, 3);
  CHECK_EQ(set.fallbacks(), 0u);
  CHECK_EQ(set.pool<0>().high_water(), 1u);
  CHECK_EQ(set.pool<1>().high_water(), 1u);
  CHECK(set.largest() > 600);
  // Two at once at the large size: the second has no class left and falls back.
  manual_event e1, e2;
  int stage = 0;
  struct waiter_owner {
    vtr::frame_resource* frames;
    vtr::frame_resource* coroutine_frame_resource() const noexcept { return frames; }
    vtr::task<void> wait(manual_event& ev, int& st) {
      std::byte pad[600];
      std::memset(pad, 2, sizeof pad);
      co_await ev; // the whole array is live here: the index below is only known later
      st += std::to_integer<int>(pad[static_cast<std::size_t>(st) % sizeof pad]);
    }
  } w{&set};
  vtr::start_detached(w.wait(e1, stage));
  vtr::start_detached(w.wait(e2, stage));
  CHECK_EQ(set.fallbacks(), 1u);
  CHECK_EQ(set.in_use(), 1u);
  e1.fire();
  e2.fire();
  CHECK_EQ(stage, 4);
  CHECK_EQ(set.in_use(), 0u);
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

TEST_CASE("coro: a when_all never awaited frees its children") {
  // The children's frames (and the tasks they hold) leaked: nothing ever destroyed them.
  vtr::fixed_frame_pool<2048, 4> pool;
  owner o{&pool, 1};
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

// noinline throughout: clang -O2 would otherwise elide the child frames (HALO), and the
// tests need the allocations to happen.
[[gnu::noinline]] vtr::task<int> child(vtr::use_frames, int x) { co_return x + 1; }
template <class A>
[[gnu::noinline]] vtr::task<int> typed_child(std::allocator_arg_t, A&, int x) {
  co_return x * 3;
}
[[gnu::noinline]] vtr::task<int> default_child(int x) { co_return x - 1; }

vtr::task<void> run_typed(counting_alloc& c,
                          vtr::alloc::arena<vtr::alloc::pages, vtr::alloc::local>& ar, int* out) {
  vtr::alloc::cpu_arena per_cpu;
  vtr::alloc::default_pool pool;
  *out = co_await typed_child(std::allocator_arg, c, 1);        // 3: two-word trailer
  *out += co_await typed_child(std::allocator_arg, ar, 2);      // 6: deallocate is a no-op
  *out += co_await typed_child(std::allocator_arg, per_cpu, 3); // 9: stateless, noop
  *out += co_await typed_child(std::allocator_arg, pool, 4);    // 12: the default
}

// A loop calling a child again and again, its frame from one single-instance pool.
vtr::task<void> loop(vtr::use_frames f, int n, int* sum, std::size_t* acquisitions) {
  vtr::alloc::single_instance_pool<vtr::frame_allocator> cache(f);
  for (int i = 0; i < n; ++i)
    *sum += co_await child(cache, i);
  *acquisitions = cache.acquisitions();
}
} // namespace

TEST_CASE("coro: a frame from any allocator of the family is freed to it") {
  counting_alloc c;
  vtr::alloc::arena<vtr::alloc::pages, vtr::alloc::local> ar;
  int out = 0;
  vtr::start_detached(run_typed(c, ar, &out));
  CHECK_EQ(out, 3 + 6 + 9 + 12);
  CHECK_EQ(c.allocations, 1);
  CHECK_EQ(c.live, 0); // freed through the trailer's object pointer
  CHECK_EQ(c.bytes, 0u);
  CHECK_EQ(c.unnatural, 0); // frames ask for the natural alignment, both ways
  CHECK_EQ(ar.chunks(), 1u);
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

TEST_CASE("coro: use_frames carries any allocator through nested calls") {
  counting_alloc c;
  int sum = 0;
  std::size_t acquisitions = 0;
  vtr::start_detached(loop(c, 10, &sum, &acquisitions)); // loop's frame and the cache's block
  CHECK_EQ(sum, 55);
  CHECK_EQ(acquisitions, 1u); // one block for ten calls
  CHECK_EQ(c.allocations, 2);
  CHECK_EQ(c.live, 0);
  CHECK_EQ(c.bytes, 0u);
  vtr::start_detached(loop({}, 5, &sum, &acquisitions)); // the default pool
  CHECK_EQ(sum, 55 + 15);
  CHECK_EQ(acquisitions, 1u);
  vtr::fixed_frame_pool<2048, 4> pool; // a frame_resource still works, one-word trailer
  vtr::start_detached(loop(&pool, 3, &sum, &acquisitions));
  CHECK_EQ(pool.high_water(), 2u);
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
[[gnu::noinline]] vtr::task<int> wide_from(vtr::use_frames, int x) {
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
  vtr::alloc::arena<vtr::alloc::pages, vtr::alloc::local> ar;
  vtr::fixed_frame_pool<512, 4> pool;
  std::vector<vtr::task<int>> held; // live at once, so each is a separate block
  for (int i = 0; i < 8; ++i)
    held.push_back(wide(i));
  for (int i = 0; i < 4; ++i) {
    held.push_back(wide_from(ar, i));
    held.push_back(wide_from(&pool, i));
    held.push_back(wide_from(vtr::alloc::cpu_arena{}, i));
  }
  for (auto& t : held)
    ok &= frame_aligned_64(t);
  CHECK(ok);
}

TEST_CASE("coro: frame_allocator names the default only when it is the default pool") {
  CHECK(vtr::frame_allocator{}.is_default());
  CHECK(vtr::frame_allocator{nullptr}.is_default());
  CHECK(vtr::frame_allocator{static_cast<vtr::frame_resource*>(nullptr)}.is_default());
  CHECK(vtr::frame_allocator{vtr::alloc::default_pool{}}.is_default());
  CHECK(!vtr::frame_allocator{vtr::alloc::cpu_arena{}}.is_default());
  counting_alloc c;
  vtr::frame_allocator a(c);
  void* p = a.allocate(40);
  CHECK_EQ(c.live, 1);
  a.deallocate(p, 40);
  CHECK_EQ(c.live, 0);
}
