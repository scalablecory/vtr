// The arena's fast path against the forms decision 0114 measured
// (research/arena-fast-path/arena_probe.cpp, whose cases these are): each operation makes 8
// field entries (32 bytes, alignment 8, both constants) and 8 text copies (run-time sizes,
// alignment 1), then goes back to where it started: 16 allocations. `arena: loop alone`
// runs the same loop with no arena, `arena: rewind alone` the arena's mark and rewind with
// no allocation; an arena case's instructions per allocation are (case - rewind alone) / 16,
// the others' (case - loop alone) / 16 (`tools/perf/insn.py`). The slow path's cases take a
// page from a pool, or a run from default_pool, and give it back, per operation.
#include <cstddef>
#include <cstdint>
#include <new>
#include <vtr/allocators/arena.hpp>
#include <vtr/arena/arena.hpp>
#include <vtr/bench/bench.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace {

struct field {
  const char* name;
  std::size_t name_size;
  const char* value;
  std::size_t value_size;
};

alignas(64) std::byte region[1 << 16];
volatile std::size_t text_sizes_v[8] = {4, 10, 7, 22, 15, 3, 40, 9};
std::size_t text_sizes[8];
std::size_t failures = 0;

// The arenas' memory: a 64 KiB page for each arena case, never short, so the slow path
// never runs.
vtr::fixed_buffer_pool<1 << 16, 3>& page_pool() {
  static vtr::fixed_buffer_pool<1 << 16, 3> pool;
  return pool;
}
vtr::alloc::arena_memory& page_memory() {
  static vtr::alloc::arena_memory memory{.pages = &page_pool()};
  return memory;
}

template <class A>
[[gnu::noinline]] void use(A& a) {
  a.start();
  for (int i = 0; i < 8; ++i) {
    void* f = a.allocate_field();
    void* t = a.allocate_text(text_sizes[i]);
    failures += (f == nullptr) + (t == nullptr);
    vtr::bench::do_not_optimize(f);
    vtr::bench::do_not_optimize(t);
  }
  a.reset();
}

// The bare bump, as the probe has it: a base, an offset and a capacity held in the object,
// a constant alignment, a bound check, the commit.
struct bare_adapter {
  std::byte* base = region;
  std::size_t used = 0;
  std::size_t cap = sizeof region;
  template <std::size_t Align>
  void* bump(std::size_t n) noexcept {
    const std::size_t start = (used + (Align - 1)) & ~(Align - 1);
    if (start > cap || n > cap - start)
      return nullptr;
    used = start + n;
    return base + start;
  }
  void start() noexcept {}
  void* allocate_field() noexcept { return bump<alignof(field)>(sizeof(field)); }
  void* allocate_text(std::size_t n) noexcept { return bump<1>(n); }
  void reset() noexcept { used = 0; }
};
// The arena, back to a position taken after its page, per operation.
struct arena_adapter {
  vtr::alloc::arena a{page_memory()};
  vtr::alloc::arena::position at{};
  arena_adapter() noexcept {
    (void)a.allocate(16, 16); // the page, taken once
    at = a.mark();
  }
  void start() noexcept {}
  void* allocate_field() noexcept { return a.allocate(sizeof(field), alignof(field)); }
  void* allocate_text(std::size_t n) noexcept { return a.allocate(n, 1); }
  void reset() noexcept { a.rewind(at); }
};
struct make_adapter : arena_adapter { // make<field>: value-initializes the entry
  void* allocate_field() noexcept { return a.make<field>(); }
};
struct rewind_adapter : arena_adapter { // the rewind alone: subtracted from the arena's
  void* allocate_field() noexcept { return region; }
  void* allocate_text(std::size_t n) noexcept { return region + n; }
};
struct span_adapter {
  vtr::alloc::span_arena span{region};
  void start() noexcept {}
  void* allocate_field() noexcept { return span.allocate(sizeof(field), alignof(field)); }
  void* allocate_text(std::size_t n) noexcept { return span.allocate(n, 1); }
  void reset() noexcept { span.reset(); }
};
struct ref_adapter {
  vtr::alloc::span_arena span{region};
  vtr::alloc::arena_ref ref{span};
  void start() noexcept {}
  void* allocate_field() noexcept { return ref.allocate(sizeof(field), alignof(field)); }
  void* allocate_text(std::size_t n) noexcept { return ref.allocate(n, 1); }
  void reset() noexcept { span.reset(); }
};
struct none_adapter { // the loop alone: subtracted from the others
  void start() noexcept {}
  void* allocate_field() noexcept { return region; }
  void* allocate_text(std::size_t n) noexcept { return region + n; }
  void reset() noexcept { vtr::bench::clobber(); }
};

template <class A>
void run(std::uint64_t iters) {
  for (int i = 0; i < 8; ++i)
    text_sizes[i] = text_sizes_v[i];
  // Through a pointer the compiler cannot see through, so the fields are not folded to
  // their initial values.
  static A a;
  A* volatile where = &a;
  A& live = *where;
  for (std::uint64_t i = 0; i < iters; ++i)
    use(live);
}

} // namespace

BENCHMARK("arena: loop alone", iters) { run<none_adapter>(iters); }
BENCHMARK("arena: rewind alone", iters) { run<rewind_adapter>(iters); }
BENCHMARK("arena: bare offset bump", iters) { run<bare_adapter>(iters); }
BENCHMARK("arena: alloc::arena allocate", iters) { run<arena_adapter>(iters); }
BENCHMARK("arena: alloc::arena make<field>", iters) { run<make_adapter>(iters); }
BENCHMARK("arena: span_arena inlined", iters) { run<span_adapter>(iters); }
BENCHMARK("arena: span_arena through arena_ref", iters) { run<ref_adapter>(iters); }

// The slow path: a fresh arena's first allocation takes a page from the pool, its release
// gives it back.
BENCHMARK("arena: a page taken and given back", iters) {
  static vtr::fixed_buffer_pool<4096, 1> pool;
  vtr::alloc::arena_memory memory{.pages = &pool};
  vtr::alloc::arena a(memory);
  for (std::uint64_t i = 0; i < iters; ++i) {
    vtr::bench::do_not_optimize(a.allocate(64, 8));
    a.release();
  }
}
// A request over a page's room: a run from default_pool, given back at release.
BENCHMARK("arena: a run taken and given back", iters) {
  static vtr::fixed_buffer_pool<4096, 1> pool;
  vtr::alloc::arena_memory memory{.pages = &pool};
  vtr::alloc::arena a(memory);
  for (std::uint64_t i = 0; i < iters; ++i) {
    vtr::bench::do_not_optimize(a.allocate(8192, 8));
    a.release();
  }
}

VTR_BENCH_MAIN
