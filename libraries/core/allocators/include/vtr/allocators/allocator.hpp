// The allocator concept shared by the allocator family (decision 0040), and the
// synchronization policies the family's data structures take.
//
//   void* allocate(std::size_t size, std::size_t align) noexcept;       never nullptr
//   void deallocate(void* p, std::size_t size, std::size_t align) noexcept;
//
// An allocator that has no memory ends the program with what it was asked for
// (vtr/core/out_of_memory.hpp, decision 0295), so its callers have no case for that. One with
// a limit that the program set (limited.hpp) is the exception: it says so with
// `static constexpr bool can_refuse = true`, and nullptr then means that the limit is reached.
// What takes its memory from such a one can refuse too, and says so as well. So a request
// whose size a stranger names is checked before it is made, or goes to one with a limit.
//
// `align` is a power of two, or `natural` (0, the default). The memory is aligned to
// `align`, and never to less than `alignment` (16 bytes, the default `new` alignment).
// `natural` aligns to the size rounded up to a power of two, from 16 up to 64 bytes
// (natural_alignment(n)): a block under 64 bytes never crosses a cache line and a larger
// one starts on one. That is what a caller that knows no type gets (coroutine frames,
// whose operator new is given only the size); a caller that knows its type passes its
// alignment and gets no more padding than that needs. deallocate takes the size and the
// alignment given to allocate (both defaulted alike, so allocate(n) pairs with
// deallocate(p, n)).
//
// Where the size and alignment are constants, the family's types also offer
//   template <std::size_t Size, std::size_t Align = natural> void* allocate() noexcept;
//   template <std::size_t Size, std::size_t Align = natural> void deallocate(void* p) noexcept;
// which do the rounding, the bucket choice and the alignment arithmetic at compile time.
// alloc::allocate<Size, Align>(a) calls that form when `a` has it and the run-time form
// otherwise, and create<T>(a, ...) / destroy(a, p) build an object with T's size and
// alignment that way.
//
// A type whose deallocate never frees anything says so with
// `static constexpr bool deallocate_is_noop = true` (arenas): callers may then skip the
// call. A stateless allocator (an empty class, default constructible) names shared state,
// so any object of it frees what another allocated.
#pragma once

#include <atomic>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <new>
#include <type_traits>
#include <utility>
#include <vtr/allocators/provider.hpp>

// The CPUs a freestanding build's allocators serve (decision 0040): the default pool's
// per-CPU states, and whether the system page heap is synchronized. 1 (the default):
// neither has an atomic instruction. The same in every translation unit of an image.
#ifndef VTR_ALLOC_MAX_CPUS
#define VTR_ALLOC_MAX_CPUS 1
#endif

// The system page heap's chunk, in bytes (decision 0113 items 3 and 6): a power of two the
// heap takes from the system page source (pages.hpp) and gives back when wholly free, each
// aligned to its size. 0 selects one region the platform installs at start, which never
// grows (the builds with no MMU). Integer literal; part of the allocators' configuration
// symbol (pool.hpp), so translation units built with different values do not link.
#ifndef VTR_ALLOC_PAGE_CHUNK_BYTES
#define VTR_ALLOC_PAGE_CHUNK_BYTES 2097152
#endif

// Forces the frame path inline, so a coroutine's constant frame size picks the default
// pool's bucket at compile time (review CA-10). Not under AddressSanitizer: clang-20
// inlines these into a coroutine before splitting it, and ASan then reports
// stack-use-after-scope and heap-use-after-free on the inlined code's stack slots in
// coroutines that are correct (coro_test, with only default_pool::deallocate forced).
#if defined(__SANITIZE_ADDRESS__)
#define VTR_ALLOC_FORCE_INLINE
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define VTR_ALLOC_FORCE_INLINE
#endif
#endif
#ifndef VTR_ALLOC_FORCE_INLINE
#define VTR_ALLOC_FORCE_INLINE [[gnu::always_inline]]
#endif

namespace vtr::alloc {

inline constexpr std::size_t alignment = 16; // the least any allocation is aligned to
inline constexpr std::size_t max_natural_alignment = 64;
inline constexpr std::size_t natural = 0; // the default `align`: natural_alignment(size)
// The largest size or alignment any member of the family accepts; for more there is never
// memory. A size near SIZE_MAX (an overflowed multiplication) must not wrap to a small block
// when rounded up.
inline constexpr std::size_t max_request = SIZE_MAX / 4;

constexpr std::size_t natural_alignment(std::size_t n) noexcept {
  if (n <= alignment)
    return alignment;
  if (n >= max_natural_alignment)
    return max_natural_alignment;
  std::size_t a = alignment;
  while (a < n)
    a *= 2;
  return a;
}
constexpr bool valid_alignment(std::size_t align) noexcept {
  return align == natural || is_pow2(align);
}
// The alignment a request of n bytes gets.
constexpr std::size_t resolve_alignment(std::size_t n, std::size_t align) noexcept {
  if (align == natural)
    return natural_alignment(n);
  return align < alignment ? alignment : align;
}
static_assert(natural_alignment(1) == 16 && natural_alignment(17) == 32 &&
              natural_alignment(33) == 64 && natural_alignment(1000) == 64);

// The page of the page heaps (pages.hpp, chunk_heap.hpp).
inline constexpr std::size_t page_bytes = 4096;

// The order of a tracked page run: the smallest o with 2^o pages holding `bytes` and
// aligned to `align`.
constexpr unsigned page_order(std::size_t bytes, std::size_t align = natural) noexcept {
  const std::size_t count = bytes == 0 ? 1 : (bytes - 1) / page_bytes + 1;
  const auto o = static_cast<unsigned>(std::bit_width(count - 1));
  const unsigned oa =
      align <= page_bytes ? 0 : static_cast<unsigned>(std::countr_zero(align / page_bytes));
  return o > oa ? o : oa;
}
// The bytes of a run of that order; SIZE_MAX when they are more than a size can say.
constexpr std::size_t page_order_bytes(unsigned order) noexcept {
  return order < static_cast<unsigned>(std::countl_zero(page_bytes)) + 1 ? page_bytes << order
                                                                         : SIZE_MAX;
}
static_assert(page_order_bytes(0) == page_bytes && page_order_bytes(200) == SIZE_MAX);

// Allocation only (the untracked page allocator, which cannot give memory back).
template <class A>
concept allocation_source = requires(A& a, std::size_t n) {
  { a.allocate(n, n) } noexcept -> std::same_as<void*>;
};

template <class A>
concept allocator = allocation_source<A> && requires(A& a, void* p, std::size_t n) {
  { a.deallocate(p, n, n) } noexcept -> std::same_as<void>;
};

template <class A>
inline constexpr bool deallocate_is_noop = requires { requires A::deallocate_is_noop; };

// Whether A's allocate can return nullptr, for a limit that the program set (the top of this
// file). A may be a reference: a pool can hold its allocator by one.
template <class A>
inline constexpr bool can_refuse = requires { requires std::remove_reference_t<A>::can_refuse; };

template <class A>
inline constexpr bool is_stateless = std::is_empty_v<A> && std::is_default_constructible_v<A>;

// ---- constant size and alignment

template <class A, std::size_t Size, std::size_t Align>
concept has_static_allocate = requires(A& a) {
  { a.template allocate<Size, Align>() } noexcept -> std::same_as<void*>;
};
template <class A, std::size_t Size, std::size_t Align>
concept has_static_deallocate = requires(A& a, void* p) {
  { a.template deallocate<Size, Align>(p) } noexcept -> std::same_as<void>;
};

// Size bytes aligned to Align from `a`, with the arithmetic done at compile time where `a`
// offers it.
template <std::size_t Size, std::size_t Align = natural, allocation_source A>
[[nodiscard]] void* allocate(A& a) noexcept {
  static_assert(valid_alignment(Align), "the alignment must be a power of two");
  if constexpr (has_static_allocate<A, Size, Align>)
    return a.template allocate<Size, Align>();
  else
    return a.allocate(Size, Align);
}
template <std::size_t Size, std::size_t Align = natural, allocator A>
void deallocate(A& a, void* p) noexcept {
  static_assert(valid_alignment(Align), "the alignment must be a power of two");
  if constexpr (has_static_deallocate<A, Size, Align>)
    a.template deallocate<Size, Align>(p);
  else
    a.deallocate(p, Size, Align);
}

// A T built in memory from `a` (sizeof and alignof T, at compile time). nullptr only when `a`
// can refuse and did.
template <class T, allocation_source A, class... Args>
[[nodiscard]] T* create(A& a, Args&&... args) noexcept {
  void* p = allocate<sizeof(T), alignof(T)>(a);
  if constexpr (can_refuse<A>)
    if (!p)
      return nullptr;
  return ::new (p) T(std::forward<Args>(args)...);
}
// Destroys a T made by create<T>(a) and gives its memory back.
template <class T, allocator A>
void destroy(A& a, T* p) noexcept {
  if (!p)
    return;
  p->~T();
  deallocate<sizeof(T), alignof(T)>(a, p);
}

// A stateful allocator held by reference, so it can be the source of another allocator
// (bucket_pool<allocator_ref<...>>, as default_pool's per-CPU pool over its chunk carver). The
// referenced allocator must outlive it.
template <allocation_source A>
class allocator_ref {
public:
  static constexpr bool deallocate_is_noop = vtr::alloc::deallocate_is_noop<A>;
  static constexpr bool can_refuse = vtr::alloc::can_refuse<A>;
  constexpr allocator_ref(A& a) noexcept : a_(&a) {} // NOLINT(google-explicit-constructor)
  void* allocate(std::size_t n, std::size_t align = natural) noexcept {
    return a_->allocate(n, align);
  }
  void deallocate(void* p, std::size_t n, std::size_t align = natural) noexcept
    requires allocator<A>
  {
    a_->deallocate(p, n, align);
  }
  template <std::size_t Size, std::size_t Align = natural>
  void* allocate() noexcept {
    return vtr::alloc::allocate<Size, Align>(*a_);
  }
  // nullptr when A is full, for an A that can be asked so (free_list_heap).
  void* try_allocate(std::size_t bytes, std::size_t align = natural) noexcept
    requires requires(A& a) { a.try_allocate(bytes, align); }
  {
    return a_->try_allocate(bytes, align);
  }
  template <std::size_t Size, std::size_t Align = natural>
  void deallocate(void* p) noexcept
    requires allocator<A>
  {
    vtr::alloc::deallocate<Size, Align>(*a_, p);
  }
  // Whether `block` is one of A's, where A can say so (first_of.hpp).
  bool owns(const void* block) const noexcept
    requires requires(const A& a) { a.owns(block); }
  {
    return a_->owns(block);
  }
  [[nodiscard]] A& get() const noexcept { return *a_; }
  friend bool operator==(allocator_ref, allocator_ref) noexcept = default;

private:
  A* a_;
};

// An allocator a class keeps for later use: a pointer to a stateful one, nothing at all
// for a stateless one (declare the member [[no_unique_address]]). get() returns a
// reference to the stateful allocator, or a fresh stateless one by value.
template <allocation_source A>
class held_allocator {
public:
  constexpr explicit held_allocator(A& a) noexcept : a_(&a) {}
  [[nodiscard]] A& get() const noexcept { return *a_; }

private:
  A* a_;
};
template <allocation_source A>
  requires is_stateless<A>
class held_allocator<A> {
public:
  constexpr held_allocator() noexcept = default;
  constexpr explicit held_allocator(const A&) noexcept {}
  [[nodiscard]] A get() const noexcept { return A{}; }
};

// Frees `p` to `a` unless a's deallocate does nothing (or a cannot deallocate).
template <class A>
void release_to(A& a, void* p, std::size_t n, std::size_t align = natural) noexcept {
  if constexpr (allocator<A> && !deallocate_is_noop<A>)
    a.deallocate(p, n, align);
}

// Synchronization policies. `concurrent` is std::atomic; `local` has the same interface
// with plain loads and stores, for structures one CPU (or thread) owns. One algorithm
// serves both, and the local instantiation has no atomic instructions.
struct concurrent {
  static constexpr bool is_concurrent = true;
  template <class T>
  using atomic = std::atomic<T>;
};

struct local {
  static constexpr bool is_concurrent = false;
  template <class T>
  class atomic {
  public:
    constexpr atomic() noexcept = default;
    constexpr atomic(T v) noexcept : v_(v) {} // NOLINT(google-explicit-constructor)
    atomic(const atomic&) = delete;
    atomic& operator=(const atomic&) = delete;
    T load(std::memory_order = std::memory_order_seq_cst) const noexcept { return v_; }
    void store(T v, std::memory_order = std::memory_order_seq_cst) noexcept { v_ = v; }
    T exchange(T v, std::memory_order = std::memory_order_seq_cst) noexcept {
      T old = v_;
      v_ = v;
      return old;
    }
    T fetch_add(T d, std::memory_order = std::memory_order_seq_cst) noexcept
      requires std::is_integral_v<T>
    {
      T old = v_;
      v_ = static_cast<T>(v_ + d);
      return old;
    }
    T fetch_sub(T d, std::memory_order = std::memory_order_seq_cst) noexcept
      requires std::is_integral_v<T>
    {
      T old = v_;
      v_ = static_cast<T>(v_ - d);
      return old;
    }
    bool compare_exchange_weak(T& expected, T desired,
                               std::memory_order = std::memory_order_seq_cst,
                               std::memory_order = std::memory_order_seq_cst) noexcept {
      if (v_ == expected) {
        v_ = desired;
        return true;
      }
      expected = v_;
      return false;
    }
    bool compare_exchange_strong(T& expected, T desired,
                                 std::memory_order a = std::memory_order_seq_cst,
                                 std::memory_order b = std::memory_order_seq_cst) noexcept {
      return compare_exchange_weak(expected, desired, a, b);
    }

  private:
    T v_{};
  };
};

template <class S>
concept sync_policy = requires { S::is_concurrent; };

} // namespace vtr::alloc
