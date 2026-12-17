// The probe behind decision 0114 item 1: instructions per allocation of the one arena's
// inline fast path, against a bare bump, span_arena called directly, and span_arena through
// arena_ref. Not built by the tree.
//
// Each operation makes 8 field entries (32 bytes, alignment 8, both constants) and 8 text
// copies (run-time sizes, alignment 1), then resets: 16 allocations. `p_none` runs the same
// loop with no arena; per allocation is (variant - p_none) / 16. Page room is never short,
// so the slow path never runs (it is counted in `failures` if it did).
//
//   tools/probe.py research/arena-fast-path/arena_probe.cpp --cxx clang \
//       --flags="-Itools/bench/include" --no-run
//   tools/perf/insn.py build/probe/arena_probe --filter p_arena --iterations 20000
//
// Results (2026-12-16, -O2, callgrind; instructions per operation, then per allocation):
//
//   variant                          clang-20        gcc-14
//   p_none (the loop)                37.1            48.6
//   p_bare (offset bump)            281.1  15.25    267.1  13.66
//   p_arena (decision 0114)         229.1  12.00    252.1  12.72
//   p_make (make<field>, zeroes)    278.1  15.06    284.1  14.72
//   p_span (span_arena, inlined)    337.1  18.75    323.1  17.16
//   p_ref (span_arena, arena_ref)   604.1  35.44    589.1  33.78
//
// The alternatives measured for the fast path, each the same on gcc: a consteval alignment
// type in place of `__builtin_constant_p` (229.1 on clang: no difference); the padding added
// to the pointer (cur + (-cur & (align - 1)), which keeps the pointer's provenance) in place
// of the integer round trip (245.1 on clang, one instruction more per allocation). GCC at
// -Og folds the constant alignment the same way (the field allocation is 9 instructions and
// a return).
#include <cstddef>
#include <cstdint>
#include <new>
#include <vtr/allocators/arena.hpp>
#include <vtr/bench/bench.hpp>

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

// The bare bump: an offset, a constant alignment, a bound check, the commit.
struct bare_bump {
  std::byte* base;
  std::size_t used = 0, cap;
  template <std::size_t Align>
  void* allocate(std::size_t n) noexcept {
    const std::size_t start = (used + (Align - 1)) & ~(Align - 1);
    if (start > cap || n > cap - start)
      return nullptr;
    used = start + n;
    return base + start;
  }
  void reset() noexcept { used = 0; }
};

// The fast path of decision 0114's arena, with its fields; the slow path is a stub.
class arena {
public:
  static constexpr std::size_t fast_align = 16;

  [[nodiscard]] __attribute__((always_inline)) void*
  allocate(std::size_t n, std::size_t align = alignof(std::max_align_t)) noexcept {
    // A run-time alignment, or one above the page end's, goes out of line.
    if (!__builtin_constant_p(align) || align > fast_align)
      return allocate_slow(n, align);
    if ((align & (align - 1)) != 0) // a constant: folds away, or always traps
      __builtin_trap();
    const auto c = reinterpret_cast<std::uintptr_t>(cur_);
    const std::uintptr_t at = (c + (align - 1)) & ~(align - 1);
    // end_ is aligned to fast_align, so at <= end_ and the difference cannot wrap.
    if (n > reinterpret_cast<std::uintptr_t>(end_) - at) [[unlikely]]
      return allocate_slow(n, align);
    cur_ = reinterpret_cast<std::byte*>(at + n);
    return reinterpret_cast<void*>(at);
  }
  template <class T>
  [[nodiscard]] __attribute__((always_inline)) T* make() noexcept {
    void* p = allocate(sizeof(T), alignof(T));
    return p == nullptr ? nullptr : ::new (p) T();
  }
  void reset() noexcept { cur_ = region; }

  __attribute__((noinline)) void* allocate_slow(std::size_t n, std::size_t align) noexcept;

  std::byte* cur_ = region;
  std::byte* end_ = region + sizeof region;
  void* current_ = nullptr;
  void* blocks_ = nullptr;
  std::size_t retired_ = 0;
  std::size_t peak_ = 0;
  void* memory_ = nullptr;
};

void* arena::allocate_slow(std::size_t, std::size_t) noexcept {
  ++failures;
  return nullptr;
}

template <class A>
__attribute__((noinline)) void use(A& a) {
  for (int i = 0; i < 8; ++i) {
    void* f = a.allocate_field();
    void* t = a.allocate_text(text_sizes[i]);
    failures += (f == nullptr) + (t == nullptr);
    vtr::bench::do_not_optimize(f);
    vtr::bench::do_not_optimize(t);
  }
  a.reset();
}

struct bare_adapter {
  bare_bump b{region, 0, sizeof region};
  void* allocate_field() noexcept { return b.allocate<alignof(field)>(sizeof(field)); }
  void* allocate_text(std::size_t n) noexcept { return b.allocate<1>(n); }
  void reset() noexcept { b.reset(); }
};
struct arena_adapter {
  arena a;
  void* allocate_field() noexcept { return a.allocate(sizeof(field), alignof(field)); }
  void* allocate_text(std::size_t n) noexcept { return a.allocate(n, 1); }
  void reset() noexcept { a.reset(); }
};
struct make_adapter { // make<field>: value-initializes the entry
  arena a;
  void* allocate_field() noexcept { return a.make<field>(); }
  void* allocate_text(std::size_t n) noexcept { return a.allocate(n, 1); }
  void reset() noexcept { a.reset(); }
};
struct span_adapter {
  vtr::alloc::span_arena s{region};
  void* allocate_field() noexcept { return s.allocate(sizeof(field), alignof(field)); }
  void* allocate_text(std::size_t n) noexcept { return s.allocate(n, 1); }
  void reset() noexcept { s.reset(); }
};
struct ref_adapter {
  vtr::alloc::span_arena s{region};
  vtr::alloc::arena_ref r{s};
  void* allocate_field() noexcept { return r.allocate(sizeof(field), alignof(field)); }
  void* allocate_text(std::size_t n) noexcept { return r.allocate(n, 1); }
  void reset() noexcept { s.reset(); }
};
struct none_adapter { // the loop alone: subtracted from the others
  void* allocate_field() noexcept { return region; }
  void* allocate_text(std::size_t n) noexcept { return region + n; }
  void reset() noexcept { vtr::bench::clobber(); }
};

template <class A>
void run(std::uint64_t iters) {
  for (int i = 0; i < 8; ++i)
    text_sizes[i] = text_sizes_v[i];
  // Through a pointer the compiler cannot see through, so the arena's fields are not
  // folded to their initial values.
  static A a;
  A* volatile where = &a;
  A& live = *where;
  for (std::uint64_t i = 0; i < iters; ++i)
    use(live);
}

} // namespace

BENCHMARK("p_none", iters) { run<none_adapter>(iters); }
BENCHMARK("p_bare", iters) { run<bare_adapter>(iters); }
BENCHMARK("p_arena", iters) { run<arena_adapter>(iters); }
BENCHMARK("p_make", iters) { run<make_adapter>(iters); }
BENCHMARK("p_span", iters) { run<span_adapter>(iters); }
BENCHMARK("p_ref", iters) { run<ref_adapter>(iters); }

VTR_BENCH_MAIN
